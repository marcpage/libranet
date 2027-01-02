#include <gtest/gtest.h>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>

#include "backup/Build.hpp"
#include "backup/BuildRecord.hpp"
#include "bundle/AttributeTransfer.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/ExpandedBundle.hpp"
#include "bundle/Layers.hpp"
#include "bundle/PartPath.hpp"
#include "bundle/Protection.hpp"
#include "bundle/Reader.hpp"
#include "io/tests/Fixtures.hpp"
#include "protocol/BuildRequest.hpp"
#include "protocol/LocalPath.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using backup::Build;
using backup::BuildRecord;
using bundle::AttributeTransfer;
using bundle::Bundle;
using bundle::EntryPath;
using bundle::ExpandedBundle;
using bundle::Layers;
using bundle::PartPath;
using bundle::Protection;
using bundle::Reader;
using fixtures::hello;
using fixtures::is_logged_by;
using fixtures::MemorySource;
using fixtures::read_file;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using protocol::BuildRequest;
using protocol::LocalPath;
using std::async;
using std::function;
using std::get;
using std::holds_alternative;
using std::launch;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::time_t;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::system_clock;
using std::filesystem::create_directories;
using std::filesystem::create_symlink;
using std::filesystem::last_write_time;
using std::filesystem::path;
using std::filesystem::permissions;
using std::filesystem::perms;
using std::filesystem::remove;
using storage::Identifier;
using testing::Test;
using types::Converter;
using types::Json;

namespace {

constexpr size_t max_object_bytes = 1024;
constexpr Build::Time requested_at(milliseconds(1'791'892'800'250));
constexpr size_t max_layers = 2;
constexpr time_t first_modified = 1'700'000'000;
constexpr time_t later_modified = 1'600'000'000;
constexpr auto given_password = "correct horse";
constexpr double requested_at_seconds = 1'791'892'800.25;

// One that calls a function before each object it is put.
class WatchedSource final : public MemorySource {
public:
    explicit WatchedSource(function<void()> before_put)
        : m_before_put(std::move(before_put)) {}

    void put(const Identifier& identifier, const Data& body) const override {
        m_before_put();
        MemorySource::put(identifier, body);
    }

private:
    function<void()> m_before_put;
};

// Says when target was last changed.
void set_modified(const path& target, time_t when = first_modified) {
    const vector<timespec> times{{when, 0}, {when, 0}};

    ASSERT_EQ(::utimensat(AT_FDCWD, target.c_str(), times.data(), 0), 0);
}

// The path of the one part a file of text is stored as when it is encrypted.
string encrypted_part_of(string_view text) {
    return PartPath::encrypt(Converter::bytes_of(text)).path.to_string();
}

template<typename Entries>
vector<string> paths_of(const Entries& entries) {
    vector<string> paths;

    paths.reserve(entries.size());

    for (const auto& [path, entry] : entries) {
        paths.push_back(path.to_string());
    }

    return paths;
}

Bundle::File file_at(const Layers::Entries& entries, const string& path) {
    return get<Bundle::File>(entries.at(EntryPath::parse(path)));
}

// As above, of a bundle that may hide paths. value() throws for one hidden,
// which fails the test.
Bundle::File file_at(const Bundle::Entries& entries, const string& path) {
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    return get<Bundle::File>(entries.at(EntryPath::parse(path)).value());
}

// Each test has a folder to build, and a store.
class BuildTest : public Test {
protected:
    void SetUp() override {
        create_directories(folder());
    }

    [[nodiscard]] path folder() const {
        return m_directory.path() / "site";
    }

    [[nodiscard]] const shared_ptr<MemorySource>& store() const {
        return m_store;
    }

    [[nodiscard]] BuildRequest request(const optional<string>& password = nullopt) const {
        return BuildRequest(LocalPath::parse(folder().string()), password);
    }

    [[nodiscard]] path record_file() const {
        return m_directory.path() / "site.bundle";
    }

    // What the system may add to any file of its own accord is left out.
    [[nodiscard]] static Build::Settings settings(vector<path> ignored = {}) {
        return {
            max_object_bytes,
            max_layers,
            types::max_decompressed_content_size,
            AttributeTransfer({"com.apple.*", "security.*", "system.*"}),
            std::move(ignored),
        };
    }

    // What is reported once the folder is built.
    [[nodiscard]] Json built(vector<path> ignored = {}) const {
        Build build(request(), requested_at);

        build.run(m_store, settings(std::move(ignored)));
        return build.report();
    }

    // The bundle the folder is built as with password, or with none.
    [[nodiscard]] string bundle_built(const optional<string>& password = nullopt) const {
        Build build(request(password), requested_at);

        build.run(m_store, settings());

        const auto report = build.report();

        EXPECT_EQ(report.at("status").string(), "done") << report.to_string();
        return report.at("bundle").string();
    }

    // Writes text to name in the folder, with what a bundle records of it set.
    void write(const string& name, string_view text, time_t modified = first_modified) const {
        write_file(folder() / name, text);
        permissions(folder() / name, perms::owner_read | perms::owner_write);
        set_modified(folder() / name, modified);
    }

    // The record beside the folder. value() throws when there is none, which
    // fails the test.
    [[nodiscard]] BuildRecord record() const {
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
        return BuildRecord::load(record_file()).value();
    }

    // Makes the record what an earlier Python node wrote, without the entries.
    void forget_entries() const {
        const auto bundle = Reader::identifier_of(record().name()).to_string();
        const Json earlier(Json::Object{{"bundle", bundle}});

        write_file(record_file(), earlier.to_string());
    }

    void let_go_of(const string& bundle) const {
        ASSERT_TRUE(m_store->remove(Identifier::parse(bundle)));
    }

    // The bundle itself, opened with password when it is protected.
    [[nodiscard]] Bundle::Directory top(const string& bundle, string_view password = "") const {
        const Protection::Credentials credentials{"", password};
        const auto read =
            Reader(m_store, {}).read_stored(Identifier::parse(bundle), credentials);

        // value() throws when there is none, which fails the test.
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
        return get<Bundle::Directory>(read.value().contents());
    }

    // The bundle and all it extends, read back from the store.
    [[nodiscard]] ExpandedBundle read_back(const string& bundle, string_view password = "") const {
        // value() throws when there is none, which fails the test.
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
        return ExpandedBundle::read(Reader(m_store, {}), Identifier::parse(bundle),
                                    Protection::Credentials{"", password})
            .value();
    }

    // That bundle, the last built, with password or with none, is no layer
    // over earlier, and is protected, encrypted, and recorded as the password
    // says.
    void expect_whole(const string& bundle, const optional<string>& password,
                      const string& earlier) const {
        const auto directory = top(bundle, password.value_or(""));
        const auto parts = file_at(directory.entries, "index.html").parts();

        EXPECT_EQ(directory.versions, Bundle::CasPaths{earlier});
        EXPECT_TRUE(directory.extensions.empty());
        EXPECT_EQ(is_plain(bundle), !password);
        EXPECT_EQ(parts == Bundle::CasPaths{encrypted_part_of(hello)}, password.has_value());
        EXPECT_EQ(record().is_protected(), password.has_value());
    }

    // Whether the bundle can be read without a password.
    [[nodiscard]] bool is_plain(const string& bundle) const {
        const auto read = Reader(m_store, {}).read_stored(Identifier::parse(bundle));

        return read && !holds_alternative<Bundle::PasswordProtected>(read->contents());
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<MemorySource> m_store = make_shared<MemorySource>();
};

} // namespace

TEST_F(BuildTest, WaitsUntilItBegins) {
    Build build(request(), requested_at);
    const Json waiting(Json::Object{
        {"build_id", request().build_id()},
        {"directory", folder().string()},
        {"protected", false},
        {"status", "waiting"},
        {"error", nullptr},
        {"requested_at", requested_at_seconds},
        {"finished_at", nullptr},
        {"bundle", nullptr},
        {"previous", nullptr},
        {"skipped", 0},
    });

    EXPECT_EQ(build.report(), waiting);

    build.mark_running();

    EXPECT_EQ(build.report().at("status").string(), "running");
}

TEST_F(BuildTest, BuiltFolderIsReportedAsDone) {
    write_file(folder() / "index.html", hello);
    create_symlink("/elsewhere", folder() / "absolute");

    const auto before = system_clock::now();
    const auto report = built();
    const auto after = system_clock::now();
    const std::chrono::duration<double> finished_at(report.at("finished_at").real());

    EXPECT_EQ(report.at("status").string(), "done");
    EXPECT_TRUE(report.at("error").is_null());
    EXPECT_TRUE(report.at("previous").is_null());
    EXPECT_EQ(report.at("skipped").integer(), 1);
    EXPECT_TRUE(store()->has(Identifier::parse(report.at("bundle").string())));
    // A double holds a time of today's to less than a microsecond.
    EXPECT_GE(finished_at + milliseconds(1), before.time_since_epoch());
    EXPECT_LE(finished_at - milliseconds(1), after.time_since_epoch());
}

TEST_F(BuildTest, BuildsWhatThePythonNodeDoes) {
    write_file(folder() / "index.html", hello);
    write_file(folder() / "images" / "logo.png", "\x89PNG");
    create_directories(folder() / "empty");
    create_symlink("index.html", folder() / "home");
    permissions(folder() / "index.html", perms::owner_read | perms::owner_write);
    permissions(folder() / "images" / "logo.png", perms::owner_read | perms::owner_write);
    permissions(folder() / "empty", perms::owner_all);
    set_modified(folder() / "index.html");
    set_modified(folder() / "images" / "logo.png");
    set_modified(folder() / "empty");

    const auto report = built();

    EXPECT_EQ(report.at("status").string(), "done");
    EXPECT_EQ(report.at("skipped").integer(), 0);

#if !__APPLE__
    // What the Python node's Build makes of the same folder, with parts of
    // max_object_bytes. On macOS, it records when each file was created, so no
    // one bundle can be expected there.
    EXPECT_EQ(report.at("bundle").string(),
              "sha256/e7fad7be39d32ccb5826e7bca4d22d9cc160e004bc9ec80a6214aefbfeb11182");
#endif
}

#if !__APPLE__
// What the Python node's Build makes of the same folder, with the same
// password and settings. On macOS, it records when each file was created.
TEST_F(BuildTest, MakesTheVersionsThePythonNodeDoes) {
    write("index.html", hello);
    write("kept.html", "kept");
    EXPECT_EQ(bundle_built(),
              "sha256/139412453969d6f0e27df8289a08cd911f1b39ce4fc8bb68903f2a21e7e54cb4");

    write("index.html", "hello again", later_modified);
    EXPECT_EQ(bundle_built(),
              "sha256/2841a463cf16341eb055c1e4c1b5f67d73ed06824bd24031ba1ee984aa56df98");
    EXPECT_EQ(bundle_built(given_password),
              "sha256/d6e5da2bf4621b7aef219558a920b7723211376c4740dd280221968191dfb2cb");

    write("index.html", "goodbye");
    EXPECT_EQ(bundle_built(given_password),
              "sha256/af4a0c0237a65e7a506a6c7800aafe866a1fc49a326d4321fd390eab1caedeba");
}
#endif

TEST_F(BuildTest, WhatIsLeftOutIsLogged) {
    create_symlink("/elsewhere", folder() / "absolute");

    EXPECT_TRUE(is_logged_by([this] { (void)built(); },
                             "Left absolute out of the build of " + folder().string()));
}

TEST_F(BuildTest, IgnoredPathsAreNotThere) {
    write_file(folder() / "index.html", hello);

    const auto without = built();

    write_file(folder() / "node" / "config.yaml", hello);

    const auto ignoring = built({folder() / "node"});

    EXPECT_EQ(ignoring.at("bundle"), without.at("bundle"));
    EXPECT_EQ(ignoring.at("skipped").integer(), 0);
}

TEST_F(BuildTest, MissingFolderFails) {
    remove(folder());

    const auto report = built();

    EXPECT_EQ(report.at("status").string(), "failed");
    EXPECT_FALSE(report.at("error").string().empty());
    EXPECT_TRUE(report.at("finished_at").is_real());
    EXPECT_TRUE(report.at("bundle").is_null());
    EXPECT_TRUE(is_logged_by([this] { (void)built(); }, "Could not build " + folder().string()));
}

TEST_F(BuildTest, StoreThatFailsFailsTheBuild) {
    const auto full =
        make_shared<WatchedSource>([] { throw runtime_error("Storage stayed full"); });
    Build build(request(), requested_at);

    write_file(folder() / "index.html", hello);
    build.run(full, settings());

    EXPECT_EQ(build.report().at("status").string(), "failed");
    EXPECT_EQ(build.report().at("error").string(), "Storage stayed full");
}

TEST_F(BuildTest, PasswordIsNeitherLoggedNorReported) {
    Build build(request(given_password), requested_at);

    write("index.html", hello);

    EXPECT_FALSE(is_logged_by([&] { build.run(store(), settings()); }, given_password));

    const auto report = build.report();

    EXPECT_EQ(report.at("status").string(), "done");
    EXPECT_TRUE(report.at("protected").boolean());
    EXPECT_EQ(report.to_string().find(given_password), string::npos);
}

TEST_F(BuildTest, FirstBuildIsRecordedBesideTheFolder) {
    write("index.html", hello);

    const auto bundle = bundle_built();

    EXPECT_EQ(read_file(record_file()),
              BuildRecord(read_back(bundle), false).to_json().to_file_text());
    EXPECT_TRUE(top(bundle).versions.empty());
}

TEST_F(BuildTest, UnchangedFolderKeepsItsBundle) {
    write("index.html", hello);

    const auto first = bundle_built();

    // It is neither read nor stored again, even once it is let go of.
    let_go_of(first);
    set_modified(record_file(), later_modified);

    const auto recorded = last_write_time(record_file());
    const auto held = store()->held().size();
    const auto report = built();

    EXPECT_EQ(report.at("bundle").string(), first);
    EXPECT_EQ(report.at("previous").string(), first);
    EXPECT_EQ(store()->held().size(), held);
    EXPECT_EQ(last_write_time(record_file()), recorded);
}

TEST_F(BuildTest, ChangedFolderIsALayerOverTheLast) {
    write("index.html", hello);
    write("kept.html", "kept");
    write("removed.html", "removed");

    const auto first = bundle_built();

    write("index.html", "hello again");
    remove(folder() / "removed.html");

    const auto report = built();
    const auto second = report.at("bundle").string();
    const auto layer = top(second);

    EXPECT_EQ(report.at("previous").string(), first);
    EXPECT_EQ(paths_of(layer.entries), (vector<string>{"index.html", "removed.html"}));
    EXPECT_EQ(layer.versions, Bundle::CasPaths{first});
    EXPECT_EQ(layer.extensions, Bundle::CasPaths{first});
    EXPECT_EQ(paths_of(read_back(second).entries()), (vector<string>{"index.html", "kept.html"}));
    EXPECT_EQ(record().to_json(), BuildRecord(read_back(second), false).to_json());
}

TEST_F(BuildTest, UnchangedFileIsNotReadAgain) {
    write("index.html", hello);
    write("kept.html", "kept");

    const auto first = bundle_built();
    const auto part = file_at(read_back(first).entries(), "kept.html").parts().front();

    // Reading the file again would store its part again.
    let_go_of(part);
    write("index.html", "hello again");

    EXPECT_NE(bundle_built(), first);
    EXPECT_FALSE(store()->has(Identifier::parse(part)));
}

TEST_F(BuildTest, PastTheMostLayersABuildIsStoredWhole) {
    write("index.html", hello);
    (void)bundle_built();

    for (size_t layers = 1; layers <= max_layers; ++layers) {
        write("index.html", string(layers, 'x'));
        EXPECT_EQ(top(bundle_built()).extensions.size(), layers);
    }

    write("index.html", "whole");
    EXPECT_TRUE(top(bundle_built()).extensions.empty());
}

TEST_F(BuildTest, PasswordProtectsTheBundleAndItsParts) {
    write("index.html", hello);

    const auto bundle = bundle_built(given_password);
    const auto opened = read_back(bundle, given_password);

    EXPECT_FALSE(is_plain(bundle));
    EXPECT_EQ(file_at(opened.entries(), "index.html").parts(),
              Bundle::CasPaths{encrypted_part_of(hello)});
    EXPECT_FALSE(store()->has(Identifier("sha256", fixtures::hello_hash)));
    EXPECT_EQ(record().to_json(), BuildRecord(opened, true).to_json());
}

TEST_F(BuildTest, SamePasswordKeepsTheBundleOfAnUnchangedFolder) {
    write("index.html", hello);

    EXPECT_EQ(bundle_built(given_password), bundle_built(given_password));
}

TEST_F(BuildTest, SamePasswordMakesALayer) {
    write("index.html", hello);

    const auto first = bundle_built(given_password);

    write("index.html", "hello again");

    const auto second = bundle_built(given_password);

    EXPECT_FALSE(is_plain(second));
    EXPECT_EQ(top(second, given_password).extensions, Bundle::CasPaths{first});
    EXPECT_TRUE(record().is_protected());
}

// Whoever can read the new bundle can then read all it holds.
TEST_F(BuildTest, ProtectedOtherwiseItIsStoredWholeThoughNothingChanged) {
    write("index.html", hello);

    const auto first = bundle_built();
    const auto second = bundle_built(given_password);
    const auto third = bundle_built("battery staple");

    expect_whole(second, given_password, first);
    expect_whole(third, "battery staple", second);
    expect_whole(bundle_built(), nullopt, third);
}

// Whether the password opens it cannot be told.
TEST_F(BuildTest, ProtectedBundleNoLongerHeldIsSupersededWhole) {
    write("index.html", hello);

    const auto first = bundle_built(given_password);

    let_go_of(first);
    write("index.html", "hello again");

    string second;

    EXPECT_TRUE(is_logged_by([&] { second = bundle_built(given_password); },
                             first + " cannot be opened with the password given"));
    EXPECT_TRUE(top(second, given_password).extensions.empty());
    EXPECT_EQ(top(second, given_password).versions, Bundle::CasPaths{first});
}

TEST_F(BuildTest, RecordWithoutEntriesHasItsBundleReadBack) {
    for (const auto& given : {optional<string>(), optional<string>(given_password)}) {
        write("index.html", hello);

        const auto first = bundle_built(given);
        const auto recorded = read_file(record_file());

        forget_entries();

        // With the entries from now on.
        EXPECT_EQ(bundle_built(given), first);
        EXPECT_EQ(read_file(record_file()), recorded);

        forget_entries();
        write("index.html", "hello again");

        EXPECT_EQ(top(bundle_built(given), given.value_or("")).extensions.front(), first);
    }
}

TEST_F(BuildTest, RecordedBundleThatCannotBeReadIsSupersededWhole) {
    write("index.html", hello);

    const auto first = bundle_built(given_password);
    string second;

    forget_entries();

    EXPECT_TRUE(is_logged_by([&] { second = bundle_built(); },
                             "Every file is read, since " + first + " cannot be built from"));
    EXPECT_TRUE(top(second).extensions.empty());
    EXPECT_EQ(top(second).versions, Bundle::CasPaths{first});

    forget_entries();
    let_go_of(second);

    const auto third = bundle_built();

    EXPECT_TRUE(top(third).extensions.empty());
    EXPECT_EQ(top(third).versions, Bundle::CasPaths{second});
}

TEST_F(BuildTest, FileThatIsNoRecordFailsTheBuildAndIsKept) {
    write("index.html", hello);
    write_file(record_file(), "someone's own");

    const auto report = built();

    EXPECT_EQ(report.at("status").string(), "failed");
    EXPECT_NE(report.at("error").string().find("Not a build record"), string::npos);
    EXPECT_EQ(read_file(record_file()), "someone's own");
    EXPECT_TRUE(store()->held().empty());
}

// As when it is put there while the folder is built.
TEST_F(BuildTest, FileThatIsNoRecordPutThereMeanwhileIsKept) {
    const auto watched =
        make_shared<WatchedSource>([this] { write_file(record_file(), "someone's own"); });
    Build build(request(), requested_at);

    write("index.html", hello);
    build.run(watched, settings());

    EXPECT_EQ(build.report().at("status").string(), "failed");
    EXPECT_EQ(read_file(record_file()), "someone's own");
}

TEST_F(BuildTest, FailedBuildKeepsTheRecord) {
    const auto full =
        make_shared<WatchedSource>([] { throw runtime_error("Storage stayed full"); });

    write("index.html", hello);
    (void)bundle_built();

    const auto recorded = read_file(record_file());
    Build build(request(), requested_at);

    write("index.html", "hello again");
    build.run(full, settings());

    EXPECT_EQ(build.report().at("status").string(), "failed");
    EXPECT_EQ(read_file(record_file()), recorded);
}

TEST_F(BuildTest, AnotherThreadMayAskWhileItRuns) {
    Build build(request(), requested_at);
    vector<string> statuses;
    const auto watched = make_shared<WatchedSource>([&] {
        statuses.push_back(async(launch::async, [&build] {
            return build.report().at("status").string();
        }).get());
    });

    write_file(folder() / "index.html", hello);
    build.mark_running();
    build.run(watched, settings());

    // One for the file's part, and one for the bundle.
    EXPECT_EQ(statuses, (vector<string>{"running", "running"}));
    EXPECT_EQ(build.report().at("status").string(), "done");
}
