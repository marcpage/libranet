#include <gtest/gtest.h>
#include <chrono>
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

#include <sys/resource.h>
#include <sys/stat.h>

#include "backup/DirectoryWriter.hpp"
#include "bundle/AttributeTransfer.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/PartWriter.hpp"
#include "crypto/Base64.hpp"
#include "io/ExtendedAttributes.hpp"
#include "io/IgnoredPaths.hpp"
#include "io/PathInfo.hpp"
#include "io/tests/Fixtures.hpp"
#include "protocol/OnConflict.hpp"
#include "storage/Arrivals.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using backup::DirectoryWriter;
using bundle::AttributeTransfer;
using bundle::Bundle;
using bundle::EntryPath;
using bundle::PartWriter;
using crypto::Base64;
using fixtures::is_logged_by;
using fixtures::MemorySource;
using fixtures::names_in;
using fixtures::read_file;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using io::ExtendedAttributes;
using io::IgnoredPaths;
using io::PathInfo;
using protocol::OnConflict;
using std::errc;
using std::error_code;
using std::function;
using std::int64_t;
using std::invalid_argument;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::shared_ptr;
using std::string;
using std::string_view;
using std::system_error;
using std::vector;
using std::filesystem::create_directories;
using std::filesystem::create_directory_symlink;
using std::filesystem::create_symlink;
using std::filesystem::is_directory;
using std::filesystem::is_symlink;
using std::filesystem::path;
using std::filesystem::perms;
using std::filesystem::read_symlink;
using std::filesystem::status;
using storage::Arrivals;
using storage::Identifier;
using testing::Test;
using types::Converter;

namespace {

using Behavior = OnConflict::Behavior;
using MissingParts = DirectoryWriter::MissingParts;
using Names = vector<string>;

// Small, so that a file of a few words is cut into several parts.
constexpr auto max_object_bytes = 10;

constexpr auto all_read = perms::owner_read | perms::group_read | perms::others_read;
constexpr auto all_search = perms::owner_exec | perms::group_exec | perms::others_exec;

constexpr auto modified = "2026-09-01T08:30:00.000123Z";
constexpr int64_t modified_us = 1'788'251'400'000'123;

constexpr auto attribute_name = "user.libranet.tag";

// Tells a test when it is read from, so that something may happen meanwhile.
class WatchedSource final : public MemorySource {
public:
    [[nodiscard]] optional<Data> get(const Identifier& identifier) const override {
        if (m_on_get) {
            m_on_get();
        }

        return MemorySource::get(identifier);
    }

    void on_get(function<void()> new_on_get) {
        m_on_get = std::move(new_on_get);
    }

private:
    function<void()> m_on_get;
};

// What went wrong with the system in run, or no error.
error_code error_of(const function<void()>& run) {
    try {
        run();
    } catch (const system_error& error) {
        return error.code();
    }

    return {};
}

perms permissions_of(const path& item) {
    return status(item).permissions();
}

// When item was last changed, in microseconds after the epoch.
int64_t modified_of(const path& item) {
    // value() throws when there is none, which fails the test.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    return PathInfo(item).details().value().modified.value().time_since_epoch().count();
}

string value_on(const path& item, const string& name) {
    const auto value = ExtendedAttributes::value(item, name);

    return value ? Converter::text_of(*value) : "none";
}

// Properties with one extended attribute, called name.
Bundle::Properties tagged(const string& name, Bundle::ExtendedAttributes::Value value) {
    Bundle::Properties properties;

    properties.writable = true;
    properties.executable = true;
    properties.xattrs.set(name, std::move(value));
    return properties;
}

Bundle::Properties dated(const string& when) {
    Bundle::Properties properties;

    properties.modified = when;
    return properties;
}

EntryPath at(string_view text) {
    return EntryPath::parse(text);
}

// Each test has a store, and a folder to write in that is not yet there.
class DirectoryWriterTest : public Test {
protected:
    // As a typical user's, whatever the tests are run under.
    static constexpr mode_t usual_umask = 022;

    void SetUp() override {
        m_umask = ::umask(usual_umask);
        create_directories(outside());
    }

    void TearDown() override {
        (void)::umask(m_umask);
    }

    [[nodiscard]] path target() const {
        return m_directory.path() / "target";
    }

    [[nodiscard]] path outside() const {
        return m_directory.path() / "outside";
    }

    [[nodiscard]] WatchedSource& store() const {
        return *m_store;
    }

    // Makes a writer into target().
    [[nodiscard]] DirectoryWriter writer(Behavior behavior = Behavior::Refuse,
                                         const vector<path>& ignored = {},
                                         const AttributeTransfer::Patterns& excluded = {}) {
        return DirectoryWriter(target(), behavior, m_store, m_arrivals, IgnoredPaths(ignored),
                               AttributeTransfer(excluded));
    }

    // The file that holds text, its parts in the store.
    [[nodiscard]] Bundle::File file(string_view text, const Bundle::Properties& properties = {}) {
        const auto stored =
            PartWriter(m_store, max_object_bytes).store_file(Converter::bytes_of(text));
        auto metadata = stored.metadata();

        metadata.properties = properties;
        return {stored.parts(), stored.sizes(), metadata};
    }

    // When a file whose time is recorded as when is said to be changed, in
    // microseconds after the epoch.
    [[nodiscard]] int64_t time_from(const string& when) {
        EXPECT_EQ(writer(Behavior::Overwrite).place_file(at("file"), file("dated", dated(when))),
                  MissingParts{});
        return modified_of(target() / "file");
    }

    // Whether when, a time in 2023, is logged as one that cannot be read, and
    // the file left with the time it was written.
    [[nodiscard]] bool is_left_unset(const string& when) {
        constexpr int64_t end_of_2023_us = 1'704'067'200'000'000;
        int64_t time = 0;
        const auto is_logged = is_logged_by([&] { time = time_from(when); },
                                            "Leaving the time of file unset");

        return is_logged && time > end_of_2023_us;
    }

    [[nodiscard]] perms permissions_given(bool writable, bool executable) {
        Bundle::Properties properties;

        properties.writable = writable;
        properties.executable = executable;
        EXPECT_EQ(writer(Behavior::Overwrite).place_file(at("file"), file("#!", properties)),
                  MissingParts{});
        return permissions_of(target() / "file");
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<WatchedSource> m_store = make_shared<WatchedSource>();
    Arrivals m_arrivals;
    mode_t m_umask = 0;
};

} // namespace

TEST_F(DirectoryWriterTest, AFileIsWrittenFromItsParts) {
    constexpr auto text = "more than one part holds";

    EXPECT_EQ(writer().place_file(at("deep/down/file.txt"), file(text)), MissingParts{});
    EXPECT_EQ(read_file(target() / "deep/down/file.txt"), text);
    EXPECT_EQ(names_in(target() / "deep/down"), Names{"file.txt"});
}

TEST_F(DirectoryWriterTest, AnEmptyFileIsWritten) {
    EXPECT_EQ(writer().place_file(at("empty"), file("")), MissingParts{});
    EXPECT_EQ(read_file(target() / "empty"), "");
}

TEST_F(DirectoryWriterTest, FilesAreEachWrittenInTheirOwnFolder) {
    auto placing = writer();

    for (const auto* const name : {"a/b/1", "a/c/2", "3", "d/4", "a/b/5"}) {
        EXPECT_EQ(placing.place_file(at(name), file(name)), MissingParts{});
    }

    EXPECT_EQ(names_in(target()), (Names{"3", "a", "d"}));
    EXPECT_EQ(names_in(target() / "a/b"), (Names{"1", "5"}));
    EXPECT_EQ(read_file(target() / "a/c/2"), "a/c/2");
    EXPECT_EQ(read_file(target() / "d/4"), "d/4");
}

// A bundle may nest its folders deeper than a process may have files open.
TEST_F(DirectoryWriterTest, ADeepPathHoldsFewFoldersOpen) {
    constexpr auto depth = 300;
    constexpr rlim_t few = 100;
    string deep;
    rlimit usual{};

    for (auto level = 0; level < depth; ++level) {
        deep += "d/";
    }

    auto placing = writer();
    const auto entry = file("deep");

    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &usual), 0);

    const rlimit lowered{few, usual.rlim_max};

    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &lowered), 0);

    const auto error = error_of([&] { (void)placing.place_file(at(deep + "file"), entry); });

    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &usual), 0);
    EXPECT_EQ(error, error_code());
    EXPECT_EQ(read_file(target() / deep / "file"), "deep");
}

TEST_F(DirectoryWriterTest, AFileHasTheTimeRecorded) {
    EXPECT_EQ(writer().place_file(at("file"), file("dated", dated(modified))), MissingParts{});
    EXPECT_EQ(modified_of(target() / "file"), modified_us);
}

TEST_F(DirectoryWriterTest, ATimeMayBeWrittenInAnyWayRfc3339Allows) {
    constexpr int64_t whole_us = 1'788'251'400'000'000;

    EXPECT_EQ(time_from("2026-09-01T08:30:00Z"), whole_us);
    EXPECT_EQ(time_from("2026-09-01t08:30:00z"), whole_us);
    EXPECT_EQ(time_from("2026-09-01T10:00:00+01:30"), whole_us);
    EXPECT_EQ(time_from("2026-08-31T23:30:00-09:00"), whole_us);
    EXPECT_EQ(time_from("2026-09-01T08:30:00.5Z"), whole_us + 500'000);
    EXPECT_EQ(time_from("2026-09-01T08:30:00.000123999Z"), modified_us);
    // As the Python node takes one with no zone.
    EXPECT_EQ(time_from("2026-09-01T08:30:00"), whole_us);
    EXPECT_EQ(time_from("1969-12-31T23:59:59.75Z"), -250'000);
}

TEST_F(DirectoryWriterTest, ATimeThatCannotBeReadIsLoggedAndLeftUnset) {
    constexpr auto far_too_long = 100'000;

    EXPECT_TRUE(is_left_unset("not a time"));
    EXPECT_TRUE(is_left_unset(""));
    EXPECT_TRUE(is_left_unset("2023-02-29T08:30:00Z"));
    EXPECT_TRUE(is_left_unset("2023-13-01T08:30:00Z"));
    EXPECT_TRUE(is_left_unset("2023-02-01T24:00:00Z"));
    EXPECT_TRUE(is_left_unset("2023-02-01T08:30:60Z"));
    EXPECT_TRUE(is_left_unset("2023-02-01T08:30:00+24:00"));
    EXPECT_TRUE(is_left_unset("2023-02-01T08:30:00Z and more"));
    EXPECT_TRUE(is_left_unset("2023-02-01T08:30:00." + string(far_too_long, '1') + "Z"));
}

TEST_F(DirectoryWriterTest, AFileIsItsOwnersAloneWithWhatIsRecordedOfIt) {
    // So that nothing but the writer keeps others out.
    (void)::umask(0);

    EXPECT_EQ(permissions_given(true, false), perms::owner_read | perms::owner_write);
    EXPECT_EQ(permissions_given(true, true), perms::owner_all);
    EXPECT_EQ(permissions_given(false, false), perms::owner_read);
    EXPECT_EQ(permissions_given(false, true), perms::owner_read | perms::owner_exec);
}

TEST_F(DirectoryWriterTest, AFileIsItsOwnersAloneAsItIsWritten) {
    auto seen = perms::unknown;
    const auto entry = file("private");

    auto placing = writer();

    store().on_get([&] {
        seen = permissions_of(target() / names_in(target()).at(0));
    });

    EXPECT_EQ(placing.place_file(at("file"), entry), MissingParts{});
    EXPECT_EQ(seen, perms::owner_read | perms::owner_write);
}

TEST_F(DirectoryWriterTest, AFileThatDoesNotMatchItsHashIsNotLeft) {
    const auto honest = file("honest");
    const auto another = Identifier::of(Converter::bytes_of("another"));
    auto metadata = honest.metadata();

    metadata.whole_hash = Bundle::WholeHash{"sha256", another.hash()};

    const Bundle::File forged(honest.parts(), honest.sizes(), metadata);

    EXPECT_THROW((void)writer().place_file(at("forged"), forged), runtime_error);
    EXPECT_EQ(names_in(target()), Names{});
}

TEST_F(DirectoryWriterTest, AFileThatIsNotItsSizeIsNotLeft) {
    const auto honest = file("honest");
    auto metadata = honest.metadata();

    metadata.size = honest.size().value_or(0) + 1;

    const Bundle::File forged(honest.parts(), nullopt, metadata);

    EXPECT_THROW((void)writer().place_file(at("forged"), forged), runtime_error);
    EXPECT_EQ(names_in(target()), Names{});
}

TEST_F(DirectoryWriterTest, NamesEachPartTheStoreLacksAndWritesNothing) {
    const auto lost = Identifier::of(Converter::bytes_of("0123456789"));
    const auto fork = Identifier::of(Converter::bytes_of("fork"));
    const auto properties = tagged(attribute_name, Bundle::CasPaths{fork.to_string()});
    const auto entry = file("0123456789 and the rest", properties);

    EXPECT_TRUE(store().remove(lost));

    EXPECT_EQ(writer().place_file(at("folder/file"), entry), (MissingParts{lost, fork}));
    EXPECT_EQ(writer().place_directory(at("folder"), properties), MissingParts{fork});
    EXPECT_EQ(names_in(target()), Names{});
}

TEST_F(DirectoryWriterTest, NamesAPartTheStoreLetsGoOfMeanwhile) {
    const auto lost = Identifier::of(Converter::bytes_of("let go"));
    const auto entry = file("let go");
    auto placing = writer();

    store().on_get([&] { (void)store().remove(lost); });

    EXPECT_EQ(placing.place_file(at("file"), entry), MissingParts{lost});
    EXPECT_EQ(names_in(target()), Names{});
}

TEST_F(DirectoryWriterTest, APartTheNodeCannotReadIsRefused) {
    const Bundle::File unreadable({"unknown/part"}, nullopt, {});

    EXPECT_THROW((void)writer().place_file(at("file"), unreadable), invalid_argument);
    EXPECT_EQ(names_in(target()), Names{});
}

TEST_F(DirectoryWriterTest, ASymlinkIsMadeAsRecorded) {
    writer().place_symlink(at("docs/link"), Bundle::Symlink("../readme.txt"));

    EXPECT_EQ(read_symlink(target() / "docs/link"), "../readme.txt");
    EXPECT_EQ(names_in(target() / "docs"), Names{"link"});
}

TEST_F(DirectoryWriterTest, AFolderHasTheTimeAndPermissionsRecorded) {
    auto properties = dated(modified);

    properties.executable = true;

    EXPECT_EQ(writer().place_directory(at("a/b"), properties), MissingParts{});
    EXPECT_EQ(permissions_of(target() / "a/b"), (all_read | all_search));
    EXPECT_EQ(modified_of(target() / "a/b"), modified_us);
}

TEST_F(DirectoryWriterTest, OnlyThoseWhoMayReadAFolderMaySearchIt) {
    constexpr mode_t others_kept_out = 027;
    auto properties = dated(modified);

    properties.writable = true;
    properties.executable = true;
    (void)::umask(others_kept_out);

    EXPECT_EQ(writer().place_directory(at("folder"), properties), MissingParts{});
    EXPECT_EQ(permissions_of(target() / "folder"),
              (perms::owner_all | perms::group_read | perms::group_exec));
}

TEST_F(DirectoryWriterTest, WhatIsThereIsNotReplacedUnlessItMayBe) {
    write_file(target() / "kept", "mine");

    auto placing = writer();

    EXPECT_EQ(error_of([&] { (void)placing.place_file(at("kept"), file("theirs")); }),
              errc::file_exists);
    EXPECT_EQ(error_of([&] { placing.place_symlink(at("kept"), Bundle::Symlink("away")); }),
              errc::file_exists);
    EXPECT_EQ(error_of([&] { (void)placing.place_file(at("kept/file"), file("theirs")); }),
              errc::file_exists);
    EXPECT_EQ(error_of([&] { (void)placing.place_directory(at("kept"), {}); }),
              errc::file_exists);
    EXPECT_EQ(read_file(target() / "kept"), "mine");
    EXPECT_EQ(names_in(target()), Names{"kept"});
}

TEST_F(DirectoryWriterTest, WhatComesToBeThereMeanwhileIsNotReplaced) {
    const auto entry = file("theirs");
    auto placing = writer();

    store().on_get([this] { write_file(target() / "file", "mine"); });

    EXPECT_EQ(error_of([&] { (void)placing.place_file(at("file"), entry); }), errc::file_exists);
    EXPECT_EQ(read_file(target() / "file"), "mine");
    EXPECT_EQ(names_in(target()), Names{"file"});
}

TEST_F(DirectoryWriterTest, AFileOrSymlinkIsReplacedWhenItMayBe) {
    write_file(target() / "file", "mine");
    write_file(outside() / "precious", "precious");
    create_symlink(outside() / "precious", target() / "link");

    auto placing = writer(Behavior::Overwrite);

    EXPECT_EQ(placing.place_file(at("link"), file("theirs")), MissingParts{});
    placing.place_symlink(at("file"), Bundle::Symlink("link"));

    EXPECT_FALSE(is_symlink(target() / "link"));
    EXPECT_EQ(read_file(target() / "link"), "theirs");
    EXPECT_EQ(read_symlink(target() / "file"), "link");
    EXPECT_EQ(read_file(outside() / "precious"), "precious");
}

TEST_F(DirectoryWriterTest, AFileIsReplacedByAFolderWhenItMayBe) {
    write_file(target() / "docs", "not a folder");

    EXPECT_EQ(writer(Behavior::Overwrite).place_file(at("docs/notes"), file("notes")),
              MissingParts{});
    EXPECT_EQ(read_file(target() / "docs/notes"), "notes");
}

TEST_F(DirectoryWriterTest, AFolderIsNeverReplaced) {
    write_file(target() / "taken/inside", "inside");

    auto placing = writer(Behavior::Overwrite);

    EXPECT_EQ(error_of([&] { (void)placing.place_file(at("taken"), file("theirs")); }),
              errc::is_a_directory);
    EXPECT_EQ(error_of([&] { placing.place_symlink(at("taken"), Bundle::Symlink("away")); }),
              errc::is_a_directory);
    EXPECT_EQ(read_file(target() / "taken/inside"), "inside");
    EXPECT_EQ(names_in(target()), Names{"taken"});
}

TEST_F(DirectoryWriterTest, NothingIsWrittenThroughASymlink) {
    create_directories(target());
    create_directory_symlink(outside(), target() / "there");

    auto placing = writer();

    placing.place_symlink(at("made"), Bundle::Symlink("../outside"));

    for (const auto* const name : {"there/file", "made/file"}) {
        EXPECT_EQ(error_of([&] { (void)placing.place_file(at(name), file("theirs")); }),
                  errc::file_exists);
    }

    EXPECT_EQ(names_in(outside()), Names{});
}

TEST_F(DirectoryWriterTest, ASymlinkIsReplacedByAFolderAndNotFollowed) {
    create_directories(target());
    create_directory_symlink(outside(), target() / "there");

    EXPECT_EQ(writer(Behavior::Overwrite).place_file(at("there/file"), file("theirs")),
              MissingParts{});
    EXPECT_EQ(names_in(outside()), Names{});
    EXPECT_FALSE(is_symlink(target() / "there"));
    EXPECT_EQ(read_file(target() / "there/file"), "theirs");
}

TEST_F(DirectoryWriterTest, NothingIsWrittenInAnIgnoredFolder) {
    const auto node = target() / "node";

    create_directories(node);

    auto placing = writer(Behavior::Overwrite, {node});

    EXPECT_EQ(error_of([&] { (void)placing.place_file(at("node/file"), file("theirs")); }),
              errc::permission_denied);
    EXPECT_EQ(error_of([&] { (void)placing.place_directory(at("node"), {}); }),
              errc::permission_denied);
    EXPECT_EQ(error_of([&] { (void)placing.place_directory(at("node/deeper"), {}); }),
              errc::permission_denied);
    EXPECT_EQ(placing.place_file(at("beside"), file("theirs")), MissingParts{});
    EXPECT_EQ(names_in(node), Names{});
}

TEST_F(DirectoryWriterTest, TheFolderIsNotMadeWithinAnIgnoredOne) {
    EXPECT_EQ(error_of([this] { (void)writer(Behavior::Refuse, {target().parent_path()}); }),
              errc::no_such_file_or_directory);
    EXPECT_FALSE(exists(target()));
}

TEST_F(DirectoryWriterTest, TheFolderMayBeGivenThroughASymlink) {
    create_directory_symlink(outside(), target());

    EXPECT_EQ(writer().place_file(at("file"), file("text")), MissingParts{});
    EXPECT_EQ(read_file(outside() / "file"), "text");
}

TEST_F(DirectoryWriterTest, AFileInPlaceOfTheFolderIsRefused) {
    write_file(target(), "a file");

    // Which error it is differs from one standard library to the next.
    EXPECT_THROW((void)writer(Behavior::Overwrite), system_error);
    EXPECT_EQ(read_file(target()), "a file");
}

TEST_F(DirectoryWriterTest, ExtendedAttributesAreSetEvenOnWhatCannotBeWritten) {
    auto properties = tagged(attribute_name, Base64::encode("red"));

    properties.writable = false;
    properties.modified = modified;

    auto placing = writer();

    EXPECT_EQ(placing.place_file(at("file"), file("text", properties)), MissingParts{});
    EXPECT_EQ(placing.place_directory(at("folder"), properties), MissingParts{});

    for (const auto* const name : {"file", "folder"}) {
        EXPECT_EQ(value_on(target() / name, attribute_name), "red");
        EXPECT_EQ(modified_of(target() / name), modified_us);
    }

    EXPECT_TRUE(placing.unset_attributes().empty());
}

TEST_F(DirectoryWriterTest, ExcludedExtendedAttributesAreNeitherSetNorNeeded) {
    const auto lacked = Identifier::of(Converter::bytes_of("lacked")).to_string();
    const auto entry = file("text", tagged(attribute_name, Bundle::CasPaths{lacked}));

    EXPECT_EQ(writer(Behavior::Refuse, {}, {"user.*"}).place_file(at("file"), entry),
              MissingParts{});
    EXPECT_EQ(value_on(target() / "file", attribute_name), "none");
}

TEST_F(DirectoryWriterTest, CountsTheEntriesEachRefusedAttributeIsUnsetOn) {
    const auto too_long = "user." + string(300, 'n');
    const auto properties = tagged(too_long, Base64::encode("red"));
    auto placing = writer();

    EXPECT_EQ(placing.place_file(at("file"), file("text", properties)), MissingParts{});
    EXPECT_EQ(placing.place_directory(at("folder"), properties), MissingParts{});

    ASSERT_EQ(placing.unset_attributes().size(), 1);

    const auto& [name_and_reason, count] = *placing.unset_attributes().begin();

    EXPECT_EQ(name_and_reason.first, too_long);
    EXPECT_FALSE(name_and_reason.second.empty());
    EXPECT_EQ(count, 2);
    EXPECT_TRUE(is_directory(target() / "folder"));
}
