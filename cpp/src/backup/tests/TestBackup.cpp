#include <gtest/gtest.h>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>

#include "backup/Backup.hpp"
#include "backup/JobsFile.hpp"
#include "bundle/AttributeTransfer.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/ExpandedBundle.hpp"
#include "bundle/Layers.hpp"
#include "bundle/PartPath.hpp"
#include "bundle/PartWriter.hpp"
#include "bundle/Protection.hpp"
#include "bundle/Reader.hpp"
#include "bundle/StoredDirectory.hpp"
#include "identity/BackupSecret.hpp"
#include "io/tests/Fixtures.hpp"
#include "protocol/BackupRequest.hpp"
#include "protocol/LocalPath.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using backup::Backup;
using backup::JobsFile;
using bundle::AttributeTransfer;
using bundle::Bundle;
using bundle::EntryPath;
using bundle::ExpandedBundle;
using bundle::Layers;
using bundle::PartPath;
using bundle::PartWriter;
using bundle::Protection;
using bundle::Reader;
using bundle::StoredDirectory;
using fixtures::hello;
using fixtures::is_logged_by;
using fixtures::MemorySource;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using identity::BackupSecret;
using protocol::BackupRequest;
using protocol::LocalPath;
using std::get;
using std::holds_alternative;
using std::invalid_argument;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::pair;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::vector;
using std::chrono::seconds;
using std::filesystem::create_directories;
using std::filesystem::create_symlink;
using std::filesystem::path;
using std::filesystem::permissions;
using std::filesystem::perms;
using std::filesystem::remove;
using storage::Identifier;
using testing::Test;
using types::Converter;

namespace {

using Counts = pair<size_t, size_t>;
using Paths = vector<string>;
using Publish = Backup::Publish;

constexpr size_t max_object_bytes = 1024;
constexpr size_t max_layers = 2;

constexpr seconds first_modified(1'700'000'000);
constexpr seconds later_modified(1'600'000'000);
constexpr auto later_modified_text = "2020-09-13T12:26:40Z";

constexpr JobsFile::Time first_look(seconds(1'791'892'800));

string secret() {
    return string(BackupSecret::size, 's');
}

// Says when target was last changed.
void set_modified(const path& target, seconds since_epoch) {
    timespec when{};

    when.tv_sec = static_cast<decltype(when.tv_sec)>(since_epoch.count());

    const vector<timespec> times{when, when};

    ASSERT_EQ(::utimensat(AT_FDCWD, target.c_str(), times.data(), 0), 0);
}

// The path of the one encrypted part that a file of text is stored as.
string part_of(string_view text) {
    return PartPath::encrypt(Converter::bytes_of(text)).path.to_string();
}

template<typename Entries>
Paths paths_of(const Entries& entries) {
    Paths paths;

    for (const auto& [path, entry] : entries) {
        paths.push_back(path.to_string());
    }

    return paths;
}

Bundle::File file_at(const Layers::Entries& entries, const string& path) {
    return get<Bundle::File>(entries.at(EntryPath::parse(path)));
}

// What the look gave to be kept. Throws when it gave nothing, which fails the
// test.
ExpandedBundle expanded_by(const Backup::Result& result) {
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    return result.expanded.value();
}

// How many layers and extensions are recorded. Throws when they are not, which
// fails the test.
Counts layering_of(const JobsFile::Latest& latest) {
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    const auto& layering = latest.layering.value();

    return {layering.layer_count, layering.extension_count};
}

// Each test has a folder of two files, a symlink, and an empty folder, a job
// to back it up, and a store. What a look makes of the job is kept for the
// next, as the node keeps it.
class BackupTest : public Test {
protected:
    void SetUp() override {
        write("index.html", hello);
        write("docs/notes.txt", "some notes");
        create_symlink("index.html", folder() / "home");
        create_directories(folder() / "empty");
        permissions(folder() / "empty", perms::owner_all);
        set_modified(folder() / "empty", first_modified);
    }

    [[nodiscard]] path folder() const {
        return m_directory.path() / "folder";
    }

    [[nodiscard]] const shared_ptr<MemorySource>& store() const {
        return m_store;
    }

    void write(const string& name, string_view text, seconds modified = first_modified) const {
        write_file(folder() / name, text);
        permissions(folder() / name, perms::owner_read | perms::owner_write);
        set_modified(folder() / name, modified);
    }

    // What the system may add to any file of its own accord is left out.
    [[nodiscard]] Backup::Settings settings() const {
        return {
            max_object_bytes,
            max_layers,
            types::max_decompressed_content_size,
            AttributeTransfer({"com.apple.*", "security.*", "system.*"}),
            {folder() / "ignored"},
        };
    }

    Backup::Result look(Publish publish = Publish::ContentChanges) {
        const Backup backup(m_job, m_expanded);
        auto result = backup.run(m_store, secret(), settings(), m_now, publish);

        m_now += seconds(1);
        m_job.latest = result.latest;

        if (result.expanded) {
            m_expanded = result.expanded;
        }

        return result;
    }

    // As when what was kept expanded is lost.
    void forget_expanded() {
        m_expanded = nullopt;
    }

    // As when the bundle is the job's latest, made by another look.
    void supersede(const Identifier& bundle) {
        m_job.latest = JobsFile::Latest{bundle, first_look, "another digest", 0, nullopt};
        m_expanded = nullopt;
    }

    [[nodiscard]] const JobsFile::Job& job() const {
        return m_job;
    }

    // The bundle itself, opened with the secret.
    [[nodiscard]] Bundle::Directory top(const Identifier& bundle) const {
        const auto password = secret();
        const auto read =
            Reader(m_store, {}).read_stored(bundle, Protection::Credentials{"", password});

        // value() throws when there is none, which fails the test.
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
        return get<Bundle::Directory>(read.value().contents());
    }

    // The bundle read back from the store.
    [[nodiscard]] ExpandedBundle read_back(const Identifier& bundle) const {
        const auto password = secret();

        // value() throws when there is none, which fails the test.
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
        return ExpandedBundle::read(Reader(m_store, {}), bundle,
                                    Protection::Credentials{"", password})
            .value();
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<MemorySource> m_store = make_shared<MemorySource>();
    JobsFile::Job m_job{BackupRequest(LocalPath::parse(folder().string())), nullopt};
    optional<ExpandedBundle> m_expanded;
    JobsFile::Time m_now = first_look;
};

} // namespace

#if !__APPLE__
// What the Python node's back_up() makes of the same folder, with the same
// secret and settings. On macOS, it records when each file was created.
TEST_F(BackupTest, MakesWhatThePythonNodeDoes) {
    const auto first = look().latest;

    EXPECT_EQ(first.bundle.to_string(),
              "sha256/5444ef0c2cb95e19e5482b1291e2c53a378cbc0c2e45708f87c8b97ff7cdd891");
    EXPECT_EQ(first.entries_digest,
              "103e8ee53114929a68e030aced6762661e87fa3aebfdec4e4c8e9cd30105d593");

    write("index.html", "hello again", later_modified);

    const auto second = look().latest;

    EXPECT_EQ(second.bundle.to_string(),
              "sha256/b6f3be7774272ce86bcdce04b08a952da77418c3af05dd483b4c3426da8c2dbf");
    EXPECT_EQ(second.entries_digest,
              "92237c3bb2f359c53b0978d7b063fcc6c6be5349bdace96d9e05a00a3f1e5318");
}
#endif

TEST_F(BackupTest, FirstBackupHoldsTheFolderEncrypted) {
    const auto result = look();
    const auto& latest = result.latest;
    const auto bundle = read_back(latest.bundle);
    const auto unopened = Reader(store(), {}).read_stored(latest.bundle);

    EXPECT_EQ(paths_of(bundle.entries()), (Paths{"docs/notes.txt", "empty", "home", "index.html"}));
    EXPECT_EQ(file_at(bundle.entries(), "index.html").parts(), Bundle::CasPaths{part_of(hello)});
    EXPECT_TRUE(unopened && holds_alternative<Bundle::PasswordProtected>(unopened->contents()));
    EXPECT_TRUE(top(latest.bundle).versions.empty());
    EXPECT_EQ(latest.made_at, first_look);
    EXPECT_EQ(latest.skipped_count, 0);
    EXPECT_EQ(layering_of(latest), Counts(0, 0));
    EXPECT_EQ(expanded_by(result).to_json(), bundle.to_json());
}

TEST_F(BackupTest, UnchangedFolderKeepsItsBundle) {
    const auto first = look().latest;
    const auto stored = store()->size();
    const auto second = look();

    EXPECT_EQ(second.latest.bundle, first.bundle);
    EXPECT_EQ(second.latest.made_at, first.made_at);
    EXPECT_EQ(second.latest.entries_digest, first.entries_digest);
    EXPECT_FALSE(second.expanded.has_value());
    EXPECT_EQ(look(Publish::AnyChange).latest.bundle, first.bundle);

    EXPECT_EQ(store()->size(), stored);
}

TEST_F(BackupTest, ChangedContentIsStoredAsALayerOverTheLast) {
    const auto first = look().latest;

    write("index.html", "hello again");
    remove(folder() / "docs" / "notes.txt");
    remove(folder() / "docs");

    const auto second = look();
    const auto layer = top(second.latest.bundle);
    const auto bundle = read_back(second.latest.bundle);

    EXPECT_EQ(paths_of(layer.entries), (Paths{"docs/notes.txt", "index.html"}));
    EXPECT_EQ(layer.versions, Bundle::CasPaths{first.bundle.to_string()});
    EXPECT_EQ(layer.extensions, Bundle::CasPaths{first.bundle.to_string()});
    EXPECT_EQ(paths_of(bundle.entries()), (Paths{"empty", "home", "index.html"}));
    EXPECT_EQ(second.latest.made_at, first_look + seconds(1));
    EXPECT_EQ(layering_of(second.latest), Counts(1, 1));
    EXPECT_EQ(expanded_by(second).to_json(), bundle.to_json());
}

TEST_F(BackupTest, PastTheMostLayersABackupIsStoredWhole) {
    (void)look();

    for (size_t layers = 1; layers <= max_layers; ++layers) {
        write("index.html", string(layers, 'x'));
        EXPECT_EQ(top(look().latest.bundle).extensions.size(), layers);
    }

    write("index.html", "whole");
    EXPECT_TRUE(top(look().latest.bundle).extensions.empty());
}

// MARK: Metadata

TEST_F(BackupTest, ChangeToMetadataAloneIsHeldBack) {
    const auto first = look().latest;
    const auto stored = store()->size();

    write("index.html", hello, later_modified);

    const auto second = look();

    EXPECT_EQ(second.latest.bundle, first.bundle);
    EXPECT_EQ(second.latest.made_at, first.made_at);
    EXPECT_EQ(store()->size(), stored);
    EXPECT_EQ(paths_of(expanded_by(second).held_back()), Paths{"index.html"});
    EXPECT_EQ(expanded_by(second).entries(), read_back(first.bundle).entries());

    // Its bytes are not those recorded, which only reading it would show.
    write("index.html", "world", later_modified);

    const auto third = look();

    EXPECT_EQ(third.latest.bundle, first.bundle);
    EXPECT_FALSE(third.expanded.has_value());
}

TEST_F(BackupTest, ChangeToContentPublishesWhatWasHeldBack) {
    (void)look();
    write("index.html", hello, later_modified);
    (void)look();
    write("docs/notes.txt", "other notes");

    const auto result = look();
    const auto layer = top(result.latest.bundle);
    const auto index = file_at(read_back(result.latest.bundle).entries(), "index.html");

    EXPECT_EQ(paths_of(layer.entries), (Paths{"docs/notes.txt", "index.html"}));
    EXPECT_EQ(index.metadata().properties.modified, later_modified_text);
    EXPECT_TRUE(expanded_by(result).held_back().empty());
}

TEST_F(BackupTest, BackupAskedForPublishesMetadata) {
    const auto first = look().latest;

    write("index.html", hello, later_modified);
    (void)look();

    // Held back by the look before, and unchanged since.
    const auto second = look(Publish::AnyChange);

    EXPECT_NE(second.latest.bundle, first.bundle);
    EXPECT_EQ(paths_of(top(second.latest.bundle).entries), Paths{"index.html"});

    write("index.html", hello);
    EXPECT_NE(look(Publish::AnyChange).latest.bundle, second.latest.bundle);
}

TEST_F(BackupTest, MetadataChangedBackIsNoLongerHeldBack) {
    const auto first = look();

    write("index.html", hello, later_modified);
    (void)look();
    write("index.html", hello);

    const auto third = look();

    EXPECT_EQ(third.latest.bundle, first.latest.bundle);
    EXPECT_EQ(expanded_by(third).to_json(), expanded_by(first).to_json());
}

// MARK: The last bundle

TEST_F(BackupTest, BundleNotKeptExpandedIsReadBack) {
    const auto first = look();

    forget_expanded();
    // Its bytes are not those recorded, which only reading it would show.
    write("index.html", "world");

    const auto second = look();

    EXPECT_EQ(second.latest.bundle, first.latest.bundle);
    EXPECT_EQ(expanded_by(second).to_json(), expanded_by(first).to_json());
}

TEST_F(BackupTest, BundleKeptExpandedIsNotReadBack) {
    const auto first = look().latest;

    ASSERT_TRUE(store()->remove(first.bundle));
    write("docs/notes.txt", "other notes");

    const auto second = look().latest;

    EXPECT_EQ(top(second.bundle).extensions, Bundle::CasPaths{first.bundle.to_string()});
}

TEST_F(BackupTest, UnchangedFolderIsToldByItsDigestWithoutItsBundle) {
    const auto first = look();

    forget_expanded();
    ASSERT_TRUE(store()->remove(first.latest.bundle));

    auto second = first;

    EXPECT_TRUE(is_logged_by([&] { second = look(); },
                             "Every file is read, since " + first.latest.bundle.to_string()));
    EXPECT_EQ(second.latest.bundle, first.latest.bundle);
    EXPECT_EQ(expanded_by(second).entries(), expanded_by(first).entries());
    EXPECT_EQ(expanded_by(second).layering(), nullopt);
}

// Whether only metadata changed cannot be told.
TEST_F(BackupTest, AnyChangeIsStoredWholeWithoutTheLastBundle) {
    const auto first = look().latest;

    forget_expanded();
    ASSERT_TRUE(store()->remove(first.bundle));
    write("index.html", hello, later_modified);

    const auto second = look().latest;
    const auto bundle = top(second.bundle);

    EXPECT_NE(second.bundle, first.bundle);
    EXPECT_EQ(bundle.entries.size(), 4);
    EXPECT_TRUE(bundle.extensions.empty());
    EXPECT_EQ(bundle.versions, Bundle::CasPaths{first.bundle.to_string()});
}

TEST_F(BackupTest, LastBundleThatCannotBeReadIsNotBuiltFrom) {
    const auto damaged = Converter::bytes_of("a movie");
    const auto identifier = Identifier::of(damaged);

    store()->put(identifier, damaged);
    supersede(identifier);

    const auto bundle = top(look().latest.bundle);

    EXPECT_EQ(bundle.entries.size(), 4);
    EXPECT_TRUE(bundle.extensions.empty());
    EXPECT_EQ(bundle.versions, Bundle::CasPaths{identifier.to_string()});
}

// As the Python node made backups before it recorded them.
TEST_F(BackupTest, FileRecordedWithoutPartSizesIsKeptWithoutThem) {
    const auto entries = read_back(look().latest.bundle).entries();
    const auto recorded = file_at(entries, "index.html");
    const Bundle::File without_sizes(recorded.parts(), nullopt, recorded.metadata());
    Bundle::Directory older;

    older.entries.insert(entries.begin(), entries.end());
    older.entries.insert_or_assign(EntryPath::parse("index.html"), without_sizes);
    supersede(StoredDirectory::store(older, PartWriter(store(), max_object_bytes), secret())
                  .identifier());
    // Its bytes are not those recorded, which only reading it would show.
    write("index.html", "world");
    write("docs/notes.txt", "other notes");

    EXPECT_EQ(file_at(read_back(look().latest.bundle).entries(), "index.html"), without_sizes);
}

TEST_F(BackupTest, AnotherBundleKeptExpandedIsRefused) {
    const auto first = look();
    auto other = job();

    write("index.html", "hello again");
    other.latest = look().latest;

    EXPECT_THROW(Backup(other, first.expanded), invalid_argument);
    other.latest = nullopt;
    EXPECT_THROW(Backup(other, first.expanded), invalid_argument);
}

// MARK: The folder

TEST_F(BackupTest, WhatIsLeftOutIsCountedEvenWhenTheBundleIsKept) {
    const auto first = look().latest;

    create_symlink("/elsewhere", folder() / "absolute");

    const auto second = look();

    EXPECT_EQ(second.latest.bundle, first.bundle);
    EXPECT_EQ(second.latest.skipped_count, 1);
    EXPECT_EQ(second.skipped.count("absolute"), 1);

    write("index.html", "hello again");
    EXPECT_EQ(look().latest.skipped_count, 1);
}

TEST_F(BackupTest, IgnoredPathsAreNotThere) {
    const auto first = look().latest;

    write("ignored/own.txt", hello);

    const auto second = look().latest;

    EXPECT_EQ(second.bundle, first.bundle);
    EXPECT_EQ(second.skipped_count, 0);
}

TEST_F(BackupTest, MissingFolderCannotBeBackedUp) {
    std::filesystem::remove_all(folder());

    EXPECT_THROW((void)look(), system_error);
}
