#include <gtest/gtest.h>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "backup/BuildRecord.hpp"
#include "backup/Restore.hpp"
#include "bundle/AttributeTransfer.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/PartWriter.hpp"
#include "bundle/Reader.hpp"
#include "bundle/StoredDirectory.hpp"
#include "identity/BackupSecret.hpp"
#include "io/PathInfo.hpp"
#include "io/tests/Fixtures.hpp"
#include "protocol/LocalPath.hpp"
#include "protocol/OnConflict.hpp"
#include "protocol/RestoreRequest.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using backup::BuildRecord;
using backup::Restore;
using bundle::AttributeTransfer;
using bundle::Bundle;
using bundle::EntryPath;
using bundle::PartWriter;
using bundle::Reader;
using bundle::StoredDirectory;
using fixtures::is_logged_by;
using fixtures::MemorySource;
using fixtures::names_in;
using fixtures::read_file;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using identity::BackupSecret;
using io::PathInfo;
using protocol::LocalPath;
using protocol::OnConflict;
using protocol::RestoreRequest;
using std::function;
using std::generic_category;
using std::int64_t;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::to_string;
using std::vector;
using std::chrono::milliseconds;
using std::filesystem::create_directories;
using std::filesystem::exists;
using std::filesystem::path;
using std::filesystem::permissions;
using std::filesystem::perms;
using std::filesystem::read_symlink;
using std::filesystem::status;
using storage::Identifier;
using testing::Test;
using types::Converter;
using types::Json;
using types::max_decompressed_content_size;
using namespace std::chrono_literals;

namespace {

using Behavior = OnConflict::Behavior;
using Identifiers = Restore::Identifiers;
using Names = vector<string>;
using Time = Restore::Clock::time_point;

constexpr auto ask_interval = 1800s;
// Longer than two ask intervals, and not a whole number of them.
constexpr auto give_up_after = 4000s;
constexpr auto resume_after = 10s;
// After its first pass, and before it would next ask.
constexpr auto a_while = 1000s;

constexpr milliseconds requested_at_ms{1'789'000'000'500};
constexpr double requested_at = 1'789'000'000.5;

constexpr auto modified = "2026-09-01T08:30:00.000123Z";
constexpr int64_t modified_us = 1'788'251'400'000'123;

// So that a file of a few words is cut into several parts.
constexpr auto small_object_bytes = 48;
constexpr auto max_object_bytes = 1'048'576;

// Runs something before each read of an object.
class WatchedSource final : public MemorySource {
public:
    [[nodiscard]] optional<Data> get(const Identifier& identifier) const override {
        if (m_on_get) {
            m_on_get(identifier);
        }

        return MemorySource::get(identifier);
    }

    void on_get(function<void(const Identifier&)> new_on_get) {
        m_on_get = std::move(new_on_get);
    }

private:
    function<void(const Identifier&)> m_on_get;
};

Identifier identifier_of(string_view text) {
    return Identifier::of(Converter::bytes_of(text));
}

Bundle::Properties usual() {
    Bundle::Properties properties;

    properties.writable = true;
    properties.executable = true;
    return properties;
}

Bundle::Properties dated() {
    auto properties = usual();

    properties.modified = modified;
    return properties;
}

// Of a folder that nothing can be put in once it has them.
Bundle::Properties locked() {
    auto properties = dated();

    properties.writable = false;
    return properties;
}

Bundle::Properties with_attribute_in(const string& part) {
    auto properties = usual();

    properties.xattrs.set("user.libranet.tag", Bundle::CasPaths{part});
    return properties;
}

int64_t modified_of(const path& item) {
    // value() throws when there is none, which fails the test.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    return PathInfo(item).details().value().modified.value().time_since_epoch().count();
}

// Each test has a store, and a folder to restore into that is not yet there.
class RestoreTest : public Test {
protected:
    void TearDown() override {
        // So that it can be removed.
        if (exists(target() / "locked")) {
            permissions(target() / "locked", perms::owner_all);
        }
    }

    [[nodiscard]] path scratch() const { return m_directory.path(); }
    [[nodiscard]] path target() const { return scratch() / "target"; }
    [[nodiscard]] path record() const { return scratch() / "target.bundle"; }
    [[nodiscard]] WatchedSource& store() const { return *m_store; }
    [[nodiscard]] const path& secret_file() const { return m_secret->file(); }
    [[nodiscard]] static Time now() { return Time(1h); }

    // The file that holds text, its parts in the store.
    [[nodiscard]] Bundle::File file(string_view text, const Bundle::Properties& properties = {},
                                    PartWriter::PartEncryption part_encryption =
                                        PartWriter::PartEncryption::Plain) const {
        const auto stored =
            PartWriter(m_store, small_object_bytes, part_encryption)
                .store_file(Converter::bytes_of(text));
        auto metadata = stored.metadata();

        metadata.properties = properties;
        metadata.properties.writable = true;
        return {stored.parts(), stored.sizes(), metadata};
    }

    void add(string_view item, Bundle::Entry entry) {
        m_entries.insert_or_assign(EntryPath::parse(item), std::move(entry));
    }

    void add_link(string_view item, const string& leads_to) {
        add(item, Bundle::Symlink(leads_to));
    }

    // A bundle of all that was added, each of its objects at most max_bytes.
    [[nodiscard]] Identifier plain(size_t max_bytes = max_object_bytes) const {
        return _stored(nullopt, max_bytes);
    }

    // The same, as a backup is protected.
    [[nodiscard]] Identifier protect(size_t max_bytes = max_object_bytes) {
        return _stored(m_secret->bytes(), max_bytes);
    }

    [[nodiscard]] RestoreRequest request(const Identifier& bundle,
                                         Behavior on_conflict = Behavior::Refuse) const {
        return {bundle, LocalPath::parse(target().string()), on_conflict};
    }

    [[nodiscard]] Restore asked(const Identifier& bundle,
                                Behavior on_conflict = Behavior::Refuse) const {
        return Restore(request(bundle, on_conflict), Restore::Time(requested_at_ms),
                       {ask_interval, give_up_after, resume_after}, now());
    }

    // Makes a pass, and returns what it asks for.
    Identifiers pass(Restore& restore, Time when = now()) {
        restore.mark_running();
        return restore.run(m_store, *m_secret, m_settings, when);
    }

    // What a restore asked for of bundle reports after one pass.
    [[nodiscard]] Json restored(const Identifier& bundle,
                                Behavior on_conflict = Behavior::Refuse) {
        auto restore = asked(bundle, on_conflict);

        (void)pass(restore);
        return restore.report();
    }

    // Takes identifier out of the store, and returns what puts it back.
    [[nodiscard]] function<void()> lose(const Identifier& identifier) const {
        const auto body = m_store->get(identifier);

        EXPECT_TRUE(body && m_store->remove(identifier));
        // Named anew, as what is captured from a const is const, and so is
        // copied where it could be moved.
        return [store = m_store, identifier = identifier, body = body] {
            store->put(identifier, body.value());
        };
    }

    // As another node has another.
    void change_secret() { m_secret = make_shared<BackupSecret>(scratch() / "other"); }
    void ignore(const path& ignored) { m_settings.ignored.push_back(ignored); }
    void limit_bundles(size_t max_bytes) { m_settings.max_bundle_bytes = max_bytes; }

private:
    ScratchDirectory m_directory;
    shared_ptr<WatchedSource> m_store = make_shared<WatchedSource>();
    shared_ptr<BackupSecret> m_secret = make_shared<BackupSecret>(scratch() / "data");
    Restore::Settings m_settings{max_decompressed_content_size, AttributeTransfer({}), {}};
    Bundle::Entries m_entries;

    [[nodiscard]] Identifier _stored(optional<string_view> password, size_t max_bytes) const {
        Bundle::Directory directory;

        directory.entries = m_entries;
        return StoredDirectory::store(std::move(directory), PartWriter(m_store, max_bytes),
                                      password)
            .identifier();
    }
};

// Whether report is of a failure whose reason holds why.
testing::AssertionResult is_failure(const Json& report, string_view why) {
    if (Json("failed") == report.at("status")
        && string::npos != report.at("error").string().find(why)) {
        return testing::AssertionSuccess();
    }

    return testing::AssertionFailure() << report.to_string();
}

} // namespace

TEST_F(RestoreTest, IsDueAtOnceAndSaysHowItGoes) {
    const auto bundle = plain();
    auto restore = asked(bundle);
    Json expected(Json::Object{
        {"restore_id", request(bundle).restore_id()},
        {"bundle", bundle.to_string()},
        {"directory", target().string()},
        {"on_conflict", "refuse"},
        {"status", "waiting"},
        {"error", nullptr},
        {"requested_at", requested_at},
        {"finished_at", nullptr},
        {"restored", 0},
        {"skipped", 0},
        {"missing", 0},
    });

    EXPECT_EQ(restore.report(), expected);
    EXPECT_EQ(restore.due_at(), now());

    restore.mark_running();
    expected["status"] = "running";
    EXPECT_EQ(restore.report(), expected);
    EXPECT_EQ(restore.due_at(), nullopt);
}

TEST_F(RestoreTest, ABackupIsRestored) {
    constexpr auto text = "more than one part holds, as each is encrypted and so smaller";

    add("docs/notes.txt", file(text, dated(), PartWriter::PartEncryption::Encrypted));
    add("empty", Bundle::DirectoryMarker{dated()});
    add_link("link", "docs/notes.txt");

    const auto report = restored(protect());

    EXPECT_EQ(report.at("status"), Json("done"));
    EXPECT_EQ(report.at("restored"), Json(3));
    EXPECT_EQ(report.at("skipped"), Json(0));
    EXPECT_TRUE(report.at("error").is_null());
    EXPECT_GT(report.at("finished_at").real(), requested_at - 1'000'000'000);
    EXPECT_EQ(read_file(target() / "docs/notes.txt"), text);
    EXPECT_EQ(modified_of(target() / "docs/notes.txt"), modified_us);
    EXPECT_EQ(modified_of(target() / "empty"), modified_us);
    EXPECT_EQ(read_symlink(target() / "link"), "docs/notes.txt");
}

TEST_F(RestoreTest, ABackupInManyObjectsIsRestored) {
    constexpr auto files = 64;
    constexpr size_t small_bundle_bytes = 2048;

    for (auto number = 0; number < files; ++number) {
        add("file-" + to_string(number), file(to_string(number)));
    }

    const auto bundle = protect(small_bundle_bytes);

    EXPECT_EQ(restored(bundle).at("restored"), Json(files));
    EXPECT_EQ(names_in(target()).size(), files);

    // Only the bundle is held, so each object it extends is asked for.
    for (const auto& held : store().held()) {
        if (held.identifier != bundle) {
            EXPECT_TRUE(store().remove(held.identifier));
        }
    }

    auto restore = asked(bundle, Behavior::Overwrite);

    EXPECT_GT(pass(restore).size(), 1);
}

TEST_F(RestoreTest, ABackupOfAnotherNodeFails) {
    add("file", file("text"));

    const auto bundle = protect();

    change_secret();

    EXPECT_TRUE(is_failure(restored(bundle), ""));
    EXPECT_FALSE(exists(target()));
}

TEST_F(RestoreTest, TheSecretIsNotNeededForAPlainBundle) {
    add("file", file("text"));

    EXPECT_EQ(restored(plain()).at("status"), Json("done"));
    EXPECT_FALSE(exists(secret_file()));
}

TEST_F(RestoreTest, AFolderThatIsNotEmptyIsRefusedBeforeAnythingIsAskedFor) {
    write_file(target() / "mine", "mine");

    auto restore = asked(identifier_of("never held"));

    EXPECT_EQ(pass(restore), Identifiers{});
    EXPECT_TRUE(is_failure(restore.report(), "ot empty"));
    EXPECT_EQ(restore.due_at(), nullopt);
    EXPECT_EQ(names_in(target()), Names{"mine"});
}

TEST_F(RestoreTest, AnEmptyFolderIsRestoredInto) {
    create_directories(target());
    add("file", file("text"));

    EXPECT_EQ(restored(plain()).at("status"), Json("done"));
    EXPECT_EQ(names_in(target()), Names{"file"});
}

TEST_F(RestoreTest, AFileInPlaceOfTheFolderIsRefused) {
    write_file(target(), "");
    add("file", file("text"));

    EXPECT_TRUE(is_failure(restored(plain()), ""));
    EXPECT_TRUE(is_failure(restored(plain(), Behavior::Overwrite), ""));
    EXPECT_EQ(read_file(target()), "");
}

TEST_F(RestoreTest, OverwritingReplacesWhatIsInTheWayAndKeepsTheRest) {
    write_file(target() / "file", "mine");
    write_file(target() / "kept", "mine");
    add("file", file("theirs"));

    EXPECT_EQ(restored(plain(), Behavior::Overwrite).at("restored"), Json(1));
    EXPECT_EQ(read_file(target() / "file"), "theirs");
    EXPECT_EQ(read_file(target() / "kept"), "mine");
}

TEST_F(RestoreTest, WhatAFolderIsInTheWayOfIsLeftOut) {
    write_file(target() / "taken/inside", "mine");
    add("file", file("theirs"));
    add("taken", file("theirs"));

    const auto report = restored(plain(), Behavior::Overwrite);

    EXPECT_EQ(report.at("status"), Json("done"));
    EXPECT_EQ(report.at("restored"), Json(1));
    EXPECT_EQ(report.at("skipped"), Json(1));
    EXPECT_EQ(read_file(target() / "taken/inside"), "mine");
}

TEST_F(RestoreTest, AFolderWithinAnIgnoredOneIsRefused) {
    ignore(scratch());
    add("file", file("text"));

    EXPECT_TRUE(is_failure(restored(plain(), Behavior::Overwrite), ""));
    EXPECT_FALSE(exists(target()));
}

TEST_F(RestoreTest, ABundleTheStoreLacksIsWaitedFor) {
    add("file", file("text"));

    const auto bundle = plain();
    const auto find = lose(bundle);
    auto restore = asked(bundle);

    EXPECT_EQ(pass(restore), Identifiers{bundle});
    EXPECT_EQ(restore.report().at("status"), Json("waiting"));
    EXPECT_EQ(restore.report().at("missing"), Json(1));
    EXPECT_EQ(restore.due_at(), now() + ask_interval);
    EXPECT_FALSE(exists(target()));

    find();

    EXPECT_TRUE(restore.note_arrival(bundle, now() + 1s));
    EXPECT_EQ(restore.due_at(), now() + 1s);
    EXPECT_EQ(pass(restore, now() + 1s), Identifiers{});
    EXPECT_EQ(restore.report().at("status"), Json("done"));
    EXPECT_EQ(read_file(target() / "file"), "text");
}

TEST_F(RestoreTest, WhatIsHeldIsRestoredWhileTheRestIsWaitedFor) {
    add("far", file("far"));
    add("near", file("near"));

    const auto far = identifier_of("far");
    const auto bundle = plain();
    const auto find = lose(far);
    auto restore = asked(bundle);

    EXPECT_EQ(pass(restore), Identifiers{far});
    EXPECT_EQ(names_in(target()), Names{"near"});
    EXPECT_EQ(restore.report().at("restored"), Json(1));

    find();
    EXPECT_TRUE(restore.note_arrival(far, now() + 1s));
    (void)pass(restore, now() + 1s);

    EXPECT_EQ(restore.report().at("restored"), Json(2));
    EXPECT_EQ(read_file(target() / "far"), "far");
}

TEST_F(RestoreTest, MoreIsWaitedForBrieflyOnceSomeArrives) {
    add("first", file("first"));
    add("second", file("second"));

    const auto bundle = plain();
    const auto find = lose(identifier_of("first"));

    (void)lose(identifier_of("second"));

    auto restore = asked(bundle);

    EXPECT_EQ(pass(restore).size(), 2);

    find();
    EXPECT_TRUE(restore.note_arrival(identifier_of("first"), now() + 1s));
    EXPECT_EQ(restore.due_at(), now() + 1s + resume_after);
    EXPECT_EQ(restore.report().at("missing"), Json(1));

    // What it asked for before is not asked for again so soon.
    EXPECT_EQ(pass(restore, now() + a_while), Identifiers{});
    EXPECT_EQ(names_in(target()), Names{"first"});
    EXPECT_EQ(restore.due_at(), now() + ask_interval);
}

TEST_F(RestoreTest, WhatArrivesThatItDoesNotLackChangesNothing) {
    const auto bundle = identifier_of("never held");
    auto restore = asked(bundle);

    (void)pass(restore);

    EXPECT_FALSE(restore.note_arrival(identifier_of("another"), now() + 1s));
    EXPECT_EQ(restore.due_at(), now() + ask_interval);
}

TEST_F(RestoreTest, WhatArrivesDuringAPassIsNotMissed) {
    add("far", file("far"));
    add("near", file("near"));

    const auto bundle = plain();
    const auto find = lose(identifier_of("far"));
    auto restore = asked(bundle);

    // By when the second file is read, the first has been found to be lacked.
    store().on_get([&find](const Identifier& identifier) {
        if (identifier == identifier_of("near")) {
            find();
        }
    });
    (void)pass(restore);

    EXPECT_EQ(names_in(target()), Names{"near"});
    EXPECT_EQ(restore.due_at(), now() + resume_after);
}

TEST_F(RestoreTest, AllItLacksIsAskedForAgainInTime) {
    const auto bundle = identifier_of("never held");
    auto restore = asked(bundle);

    (void)pass(restore);

    EXPECT_EQ(pass(restore, now() + ask_interval), Identifiers{bundle});
    EXPECT_EQ(restore.due_at(), now() + 2 * ask_interval);
}

TEST_F(RestoreTest, AskingAgainCarriesItOnAtOnceAsNowAsked) {
    const auto bundle = identifier_of("never held");
    auto restore = asked(bundle);

    (void)pass(restore);

    EXPECT_TRUE(restore.ask_again(request(bundle, Behavior::Overwrite), now() + 1s));
    EXPECT_EQ(restore.due_at(), now() + 1s);
    EXPECT_EQ(restore.report().at("on_conflict"), Json("overwrite"));
    EXPECT_EQ(pass(restore, now() + 1s), Identifiers{bundle});

    // The time before it gives up starts again too.
    (void)pass(restore, now() + give_up_after);
    EXPECT_EQ(restore.report().at("status"), Json("waiting"));
}

TEST_F(RestoreTest, GivesUpNamingEachEntryNotRestored) {
    add("far", file("far"));
    add("near", file("near"));

    const auto far = identifier_of("far");
    const auto bundle = plain();
    const auto find = lose(far);
    auto restore = asked(bundle);

    (void)pass(restore);
    (void)pass(restore, now() + ask_interval);
    (void)pass(restore, now() + 2 * ask_interval);
    EXPECT_EQ(restore.due_at(), now() + give_up_after);

    EXPECT_TRUE(is_logged_by([&] {
        EXPECT_EQ(pass(restore, now() + give_up_after), Identifiers{});
    }, "Did not restore far into " + target().string() + ", lacking " + far.to_string()));

    EXPECT_TRUE(is_failure(restore.report(), "in 4000 seconds; 1 entries lacking 1 objects"));
    EXPECT_EQ(restore.report().at("missing"), Json(0));
    EXPECT_FALSE(restore.report().at("finished_at").is_null());
    EXPECT_EQ(restore.due_at(), nullopt);

    // Asked for again, it carries on where it left off.
    find();
    EXPECT_TRUE(restore.ask_again(request(bundle), now() + give_up_after));
    EXPECT_EQ(restore.report().at("status"), Json("waiting"));
    EXPECT_TRUE(restore.report().at("error").is_null());
    EXPECT_TRUE(restore.report().at("finished_at").is_null());
    (void)pass(restore, now() + give_up_after);
    EXPECT_EQ(restore.report().at("status"), Json("done"));
    EXPECT_EQ(restore.report().at("restored"), Json(2));
}

TEST_F(RestoreTest, GivesUpOnABundleItNeverRead) {
    const auto bundle = identifier_of("never held");
    auto restore = asked(bundle);

    (void)pass(restore);
    (void)pass(restore, now() + give_up_after);

    EXPECT_TRUE(is_failure(restore.report(), "cannot be read without " + bundle.to_string()));
    EXPECT_FALSE(exists(target()));
}

TEST_F(RestoreTest, DoesNotGiveUpWhileAnyOfItArrives) {
    // Of two parts, so that the first completes nothing.
    const auto far = file(string(small_object_bytes, 'a') + "b");
    const auto first = Identifier::parse(far.parts().at(0));

    add("far", far);

    const auto bundle = plain();
    const auto find = lose(first);

    (void)lose(Identifier::parse(far.parts().at(1)));

    auto restore = asked(bundle);

    (void)pass(restore);
    find();
    EXPECT_TRUE(restore.note_arrival(first, now() + a_while));
    (void)pass(restore, now() + give_up_after);

    EXPECT_EQ(restore.report().at("status"), Json("waiting"));
    EXPECT_EQ(restore.due_at(), now() + a_while + give_up_after);

    (void)pass(restore, now() + a_while + give_up_after);
    EXPECT_TRUE(is_failure(restore.report(), "Gave up"));
}

TEST_F(RestoreTest, DoesNotGiveUpWhenSomethingCameThatItWasNotToldOf) {
    add("first", file("first"));
    add("second", file("second"));

    const auto bundle = plain();
    const auto find = lose(identifier_of("first"));

    (void)lose(identifier_of("second"));

    auto restore = asked(bundle);

    (void)pass(restore);
    find();
    (void)pass(restore, now() + give_up_after);

    EXPECT_EQ(restore.report().at("status"), Json("waiting"));
}

TEST_F(RestoreTest, OneThatIsDoneOrFailedIsNotCarriedOn) {
    const auto bundle = plain();
    auto done = asked(bundle);

    (void)pass(done);
    EXPECT_FALSE(done.ask_again(request(bundle), now()));
    EXPECT_EQ(done.report().at("status"), Json("done"));

    write_file(target() / "mine", "mine");

    auto failed = asked(bundle);

    (void)pass(failed);
    EXPECT_FALSE(failed.ask_again(request(bundle), now()));
    EXPECT_EQ(failed.report().at("status"), Json("failed"));
}

TEST_F(RestoreTest, EntriesBeneathAFileOrSymlinkAreLeftOut) {
    add("a", file("a"));
    add("a/b", file("b"));
    add_link("link", "a");
    add("link/c/d", file("d"));
    add("e/f", file("f"));

    const auto report = restored(plain());

    EXPECT_EQ(report.at("status"), Json("done"));
    EXPECT_EQ(report.at("skipped"), Json(2));
    EXPECT_EQ(names_in(target()), (Names{"a", "e", "link"}));
    EXPECT_EQ(read_file(target() / "a"), "a");
}

TEST_F(RestoreTest, SymlinksThatLeadOutOfTheFolderAreLeftOut) {
    constexpr auto longest_followed = 4096;

    add_link("climbs", "..");
    add_link("here", ".");
    add_link("climbs-by-another", "here/..");
    // Nothing is there now, but a folder could be.
    add_link("climbs-by-nothing", "nothing/../..");
    add_link("loop", "loop");
    add_link("long", string(longest_followed + 1, 'a'));
    add("file", file("text"));
    add_link("nowhere", "file/../..");
    add_link("dangling", "nothing");

    const auto report = restored(plain());

    EXPECT_EQ(report.at("status"), Json("done"));
    EXPECT_EQ(report.at("skipped"), Json(5));
    EXPECT_EQ(names_in(target()), (Names{"dangling", "file", "here", "nowhere"}));
}

TEST_F(RestoreTest, WhatIsLeftOutIsLogged) {
    add_link("climbs", "..");

    const auto bundle = plain();

    EXPECT_TRUE(is_logged_by([&] { (void)restored(bundle); },
                             "Left climbs out of " + target().string()));
}

TEST_F(RestoreTest, AFileThatFailsItsChecksIsLeftOut) {
    const auto honest = file("honest");
    auto metadata = honest.metadata();

    metadata.whole_hash = Bundle::WholeHash{"sha256", identifier_of("another").hash()};
    add("forged", Bundle::File(honest.parts(), honest.sizes(), metadata));
    add("unreadable", Bundle::File({"unknown/part"}, nullopt, {}));
    add("honest", honest);

    const auto report = restored(plain());

    EXPECT_EQ(report.at("status"), Json("done"));
    EXPECT_EQ(report.at("skipped"), Json(2));
    EXPECT_EQ(names_in(target()), Names{"honest"});
}

TEST_F(RestoreTest, RunningOutOfSpaceFailsIt) {
    add("a", file("text"));
    add("b", file("text"));

    const auto bundle = plain();
    auto restore = asked(bundle);

    store().on_get([](const Identifier& identifier) {
        if (identifier == identifier_of("text")) {
            throw system_error(ENOSPC, generic_category(), "Cannot write");
        }
    });
    (void)pass(restore);

    EXPECT_TRUE(is_failure(restore.report(), "Cannot write"));
    EXPECT_EQ(restore.report().at("skipped"), Json(0));
}

TEST_F(RestoreTest, StoppedItEndsBetweenTwoPartsOfAFile) {
    const auto big = file(string(small_object_bytes, 'a') + "b");
    string last_read;

    add("before", file("before"));
    add("big", big);
    add_link("link", "before");
    add("later", file("later"));

    const auto bundle = plain();
    auto restore = asked(bundle);

    store().on_get([&](const Identifier& identifier) {
        last_read = identifier.to_string();

        if (last_read == big.parts().at(0)) {
            restore.stop();
        }
    });

    EXPECT_FALSE(is_logged_by([&] { (void)pass(restore); }, " out of "));
    EXPECT_EQ(last_read, big.parts().at(0));
    EXPECT_EQ(names_in(target()), Names{"before"});
    EXPECT_TRUE(is_failure(restore.report(), "stopped"));
    EXPECT_EQ(restore.report().at("skipped"), Json(0));
}

// As its store may be stopped with it.
TEST_F(RestoreTest, StoppedItLeavesOutNothingItsStoreRefuses) {
    add("file", file("text"));

    const auto bundle = plain();
    auto restore = asked(bundle);

    store().on_get([&restore](const Identifier& identifier) {
        if (identifier == identifier_of("text")) {
            restore.stop();
            throw runtime_error("The store was stopped");
        }
    });

    EXPECT_FALSE(is_logged_by([&] { (void)pass(restore); }, " out of "));
    EXPECT_TRUE(is_failure(restore.report(), "stopped"));
    EXPECT_EQ(restore.report().at("skipped"), Json(0));
}

TEST_F(RestoreTest, StoppedBeforeAPassItWritesNothing) {
    add_link("link", "nowhere");

    const auto bundle = plain();
    auto restore = asked(bundle);

    restore.stop();
    (void)pass(restore);

    EXPECT_TRUE(is_failure(restore.report(), "stopped"));
    EXPECT_FALSE(exists(target()));
}

TEST_F(RestoreTest, AFolderIsGivenItsPropertiesOnceNothingBeneathItWaits) {
    add("locked", Bundle::DirectoryMarker{locked()});
    add("locked/deep", Bundle::DirectoryMarker{dated()});
    add("locked/deep/far", file("far"));
    add("other", Bundle::DirectoryMarker{dated()});

    const auto far = identifier_of("far");
    const auto bundle = plain();
    const auto find = lose(far);
    auto restore = asked(bundle);

    EXPECT_EQ(pass(restore), Identifiers{far});
    EXPECT_EQ(names_in(target()), Names{"other"});

    find();
    (void)pass(restore, now() + 1s);

    EXPECT_EQ(restore.report().at("status"), Json("done"));
    EXPECT_EQ(restore.report().at("skipped"), Json(0));
    EXPECT_EQ(modified_of(target() / "locked"), modified_us);
    EXPECT_EQ(modified_of(target() / "locked/deep"), modified_us);
    EXPECT_EQ(status(target() / "locked").permissions() & perms::owner_write, perms::none);
}

TEST_F(RestoreTest, AFolderWaitsForThoseBeneathItThatLackSomething) {
    const auto tag = PartWriter(
                         make_shared<MemorySource>(), max_object_bytes)
                         .store(Converter::bytes_of("tag"));

    add("locked", Bundle::DirectoryMarker{locked()});
    add("locked/tagged", Bundle::DirectoryMarker{with_attribute_in(tag.to_string())});

    auto restore = asked(plain());

    EXPECT_EQ(pass(restore), Identifiers{tag});
    EXPECT_EQ(names_in(target()), Names{});

    store().put(tag, Converter::bytes_of("tag"));
    (void)pass(restore, now() + 1s);

    EXPECT_EQ(restore.report().at("restored"), Json(2));
    EXPECT_EQ(names_in(target() / "locked"), Names{"tagged"});
    EXPECT_EQ(modified_of(target() / "locked"), modified_us);
}

TEST_F(RestoreTest, AnAttributeThatCannotBeSetIsLoggedAndTheFileRestored) {
    constexpr auto too_long = 300;
    Bundle::Properties properties;

    properties.xattrs.set("user." + string(too_long, 'n'), string("MQ=="));
    add("file", file("text", properties));

    const auto bundle = plain();

    EXPECT_TRUE(is_logged_by([&] {
        EXPECT_EQ(restored(bundle).at("restored"), Json(1));
    }, "unset on 1 entries in " + target().string()));
}

TEST_F(RestoreTest, WhatIsNotAFolderFails) {
    const auto text = file("text").to_json().to_string();
    const auto body = Converter::bytes_of(text);

    store().put(Identifier::of(body), body);

    EXPECT_TRUE(is_failure(restored(Identifier::of(body)), "not a directory"));
    EXPECT_FALSE(exists(target()));
}

TEST_F(RestoreTest, ABundleLargerThanItMayReadFails) {
    add("file", file("text"));
    limit_bundles(1);

    EXPECT_TRUE(is_failure(restored(plain()), ""));
    EXPECT_TRUE(is_failure(restored(protect()), ""));
}

TEST_F(RestoreTest, APlainBundleIsRecordedBesideTheFolder) {
    add("file", file("text"));

    const auto bundle = plain();

    (void)restored(bundle);

    const auto recorded = BuildRecord::load(record());
    const auto expanded = recorded ? recorded->expanded() : nullopt;

    if (!recorded || !expanded) {
        FAIL() << "Nothing is recorded";
    }

    EXPECT_EQ(Reader::identifier_of(expanded->name()), bundle);
    EXPECT_EQ(expanded->entries().size(), 1);
    EXPECT_FALSE(recorded->is_protected());
}

TEST_F(RestoreTest, ABackupIsNotRecorded) {
    write_file(record(), "not a record");
    add("file", file("text"));

    EXPECT_EQ(restored(protect()).at("status"), Json("done"));
    EXPECT_EQ(read_file(record()), "not a record");
}

TEST_F(RestoreTest, WhatIsNotARecordWhereOneGoesFailsItBeforeItWrites) {
    write_file(record(), "not a record");
    add("file", file("text"));

    EXPECT_TRUE(is_failure(restored(plain()), "ot a build record"));
    EXPECT_FALSE(exists(target()));
    EXPECT_EQ(read_file(record()), "not a record");
}

TEST_F(RestoreTest, NothingIsRecordedUntilItIsDone) {
    add("file", file("text"));

    const auto bundle = plain();
    const auto find = lose(identifier_of("text"));
    auto restore = asked(bundle);

    (void)pass(restore);
    EXPECT_FALSE(exists(record()));

    // It is kept, whenever it came.
    write_file(record(), "not a record");
    find();
    (void)pass(restore, now() + 1s);

    EXPECT_TRUE(is_failure(restore.report(), "ot a build record"));
    EXPECT_EQ(read_file(record()), "not a record");
}
