#include <gtest/gtest.h>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bundle/AttributeTransfer.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/DirectoryBuilder.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/PartPath.hpp"
#include "bundle/PartWriter.hpp"
#include "io/ExtendedAttributes.hpp"
#include "io/IgnoredPaths.hpp"
#include "io/tests/Fixtures.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using bundle::AttributeTransfer;
using bundle::Bundle;
using bundle::DirectoryBuilder;
using bundle::EntryPath;
using bundle::PartPath;
using bundle::PartWriter;
using fixtures::hello;
using fixtures::hello_hash;
using fixtures::MemorySource;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using io::ExtendedAttributes;
using io::IgnoredPaths;
using std::errc;
using std::get;
using std::ifstream;
using std::make_error_code;
using std::make_shared;
using std::nullopt;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::vector;
using std::chrono::microseconds;
using std::chrono::nanoseconds;
using std::chrono::seconds;
using std::filesystem::create_directories;
using std::filesystem::create_directory_symlink;
using std::filesystem::create_symlink;
using std::filesystem::path;
using std::filesystem::permissions;
using std::filesystem::perms;
using std::filesystem::remove;
using storage::IDataSource;
using storage::Identifier;
using testing::Test;
using types::Converter;

namespace {

using Paths = vector<string>;

constexpr size_t max_object_bytes = 1024;

constexpr auto attribute = "user.libranet.first";

constexpr seconds whole_second(1'700'000'000);
constexpr auto whole_second_text = "2023-11-14T22:13:20Z";
constexpr seconds another_second(1'600'000'000);
constexpr auto another_second_text = "2020-09-13T12:26:40Z";
constexpr auto created_text = "2001-02-03T04:05:06Z";

constexpr auto hello_part =
    "sha256/2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";

// Says when target was last changed, however long before 1970.
void set_modified(const path& target, nanoseconds since_epoch) {
    const auto whole = std::chrono::floor<seconds>(since_epoch);
    timespec when{};

    when.tv_sec = static_cast<decltype(when.tv_sec)>(whole.count());
    when.tv_nsec = static_cast<decltype(when.tv_nsec)>((since_epoch - whole).count());

    const vector<timespec> times{when, when};

    ASSERT_EQ(::utimensat(AT_FDCWD, target.c_str(), times.data(), 0), 0);
}

void set_attribute(const path& target, string_view value) {
    // open() takes the mode of a file it makes as C's variable arguments.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
    const auto descriptor = ::open(target.c_str(), O_RDONLY | O_CLOEXEC);

    ExtendedAttributes::set(descriptor, attribute, Converter::bytes_of(value));
    (void)::close(descriptor);
}

Paths paths_of(const Bundle::Entries& entries) {
    Paths paths;

    for (const auto& [path, entry] : entries) {
        paths.push_back(path.to_string());
    }

    return paths;
}

Paths paths_of(const DirectoryBuilder::ReasonsByPath& skipped) {
    Paths paths;

    for (const auto& [path, reason] : skipped) {
        paths.push_back(path);
    }

    return paths;
}

// The entry at path. Throws when there is none, or it is not a Kind.
template<typename Kind>
Kind entry_at(const Bundle::Entries& entries, const string& path) {
    // value() throws when there is none, which fails the test.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    return get<Kind>(entries.at(EntryPath::parse(path)).value());
}

Bundle::Entries only(const string& path, Bundle::Entry entry) {
    Bundle::Entries entries;

    entries.emplace(EntryPath::parse(path), std::move(entry));
    return entries;
}

// A file holding "hello", last changed at modified, that another node made.
Bundle::File recorded_hello(const string& modified) {
    Bundle::Metadata metadata;

    metadata.size = string_view(hello).size();
    metadata.whole_hash = Bundle::WholeHash{"sha256", hello_hash};
    metadata.properties.created = created_text;
    metadata.properties.modified = modified;
    metadata.properties.writable = true;
    return {{hello_part}, Bundle::Sizes{string_view(hello).size()}, metadata};
}

// One that has no room.
class FullSource final : public MemorySource {
public:
    void put(const Identifier& /*identifier*/, const Data& /*body*/) const override {
        throw system_error(make_error_code(errc::no_space_on_device));
    }
};

// Each test has a folder to build, and a store.
class DirectoryBuilderTest : public Test {
protected:
    void SetUp() override {
        create_directories(folder());
    }

    [[nodiscard]] path folder() const {
        return m_directory.path() / "folder";
    }

    [[nodiscard]] const MemorySource& store() const {
        return *m_store;
    }

    // Writes text to the file at name in the folder.
    void write(const string& name, string_view text, nanoseconds modified = whole_second,
               perms allowed = perms::owner_read | perms::owner_write) const {
        write_file(folder() / name, text);
        permissions(folder() / name, allowed);
        set_modified(folder() / name, modified);
    }

    [[nodiscard]] DirectoryBuilder::Result build(const Bundle::Entries& previous = {},
                                                 const vector<path>& ignored = {}) const {
        return build_into(m_store, previous, ignored);
    }

    [[nodiscard]] DirectoryBuilder::Result
    build_encrypted(const Bundle::Entries& previous = {}) const {
        return build_into(m_store, previous, {}, PartWriter::PartEncryption::Encrypted);
    }

    [[nodiscard]] DirectoryBuilder::Result
    build_into(const IDataSource::Ptr& target, const Bundle::Entries& previous = {},
               const vector<path>& ignored = {},
               PartWriter::PartEncryption part_encryption = PartWriter::PartEncryption::Plain,
               DirectoryBuilder::PartSizes sizes = DirectoryBuilder::PartSizes::Required) const {
        // What the system may add to any file of its own accord is left out.
        const AttributeTransfer attribute_transfer({"com.apple.*", "security.*", "system.*"});
        const DirectoryBuilder builder(PartWriter(target, max_object_bytes, part_encryption),
                                       attribute_transfer,
                                       sizes);

        return builder.build(folder(), IgnoredPaths(ignored), previous);
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<MemorySource> m_store = make_shared<MemorySource>();
};

} // namespace

#if !__APPLE__
// What the Python node's build_directory() makes of the same folder, with
// parts of max_object_bytes. On macOS, it records when each file was created.
TEST_F(DirectoryBuilderTest, BuildsWhatThePythonNodeDoes) {
    constexpr auto python_bundle =
        "sha256/032356ce3e4e79c52fa2a9812ff56cb4006d191bb2de80beb3e975f59d221bf9";
    constexpr size_t app_size = 2500;
    constexpr size_t large_value_size = 1025;
    constexpr nanoseconds with_nanoseconds = whole_second + nanoseconds(123'456'789);
    constexpr nanoseconds before_1970(-1'500'000'000);
    constexpr seconds in_1910(-1'893'456'000);
    constexpr seconds in_2096(4'000'000'000);
    constexpr nanoseconds with_microseconds = another_second + microseconds(5);
    string app;

    while (app.size() < app_size) {
        app += "Libranet ";
    }

    write("index.html", hello);
    set_attribute(folder() / "index.html", string(large_value_size, 'x'));
    set_modified(folder() / "index.html", with_nanoseconds);
    write("js/app.js", app.substr(0, app_size), whole_second, perms::owner_all);
    write("m\u00fasica/\U0001F600.txt", hello, before_1970, perms::owner_read);
    write(".hidden", "", in_2096);
    write("tagged/file", hello, in_1910);
    create_symlink("js/app.js", folder() / "link");
    create_directories(folder() / "empty" / "deeper");
    set_attribute(folder() / "tagged", "red");
    set_modified(folder() / "tagged", with_microseconds);
    set_modified(folder() / "empty" / "deeper", with_microseconds);

    Bundle::Directory directory;

    directory.entries = build().entries;

    const auto text = Bundle(directory).to_json().to_ascii_string();

    EXPECT_EQ(Identifier::of(Converter::bytes_of(text)).to_string(), python_bundle) << text;
}
#endif

TEST_F(DirectoryBuilderTest, FilesAndSymlinksAreKeyedByPath) {
    write("docs/index.html", hello);
    create_symlink("docs/index.html", folder() / "link");
    create_directory_symlink("docs", folder() / "linked");

    const auto entries = build().entries;

    EXPECT_EQ(paths_of(entries), (Paths{"docs/index.html", "link", "linked"}));
    EXPECT_EQ(entry_at<Bundle::Symlink>(entries, "linked").target(), "docs");

    const auto file = entry_at<Bundle::File>(entries, "docs/index.html");

    EXPECT_EQ(file.parts(), Bundle::CasPaths{hello_part});
    EXPECT_EQ(file.metadata().properties.modified, whole_second_text);
    EXPECT_TRUE(file.metadata().properties.writable);
    EXPECT_FALSE(file.metadata().properties.executable);
    EXPECT_TRUE(store().has(Identifier::parse(hello_part)));
}

TEST_F(DirectoryBuilderTest, OnlyFoldersWithNothingBeneathHaveMarkers) {
    write("full/file", hello);
    create_directories(folder() / "empty" / "deeper");
    set_modified(folder() / "empty" / "deeper", whole_second);

    const auto entries = build().entries;

    EXPECT_EQ(paths_of(entries), (Paths{"empty/deeper", "full/file"}));

    const auto marker = entry_at<Bundle::DirectoryMarker>(entries, "empty/deeper");

    EXPECT_EQ(marker.properties.modified, whole_second_text);
    EXPECT_TRUE(marker.properties.writable);
    EXPECT_TRUE(marker.properties.executable);
}

TEST_F(DirectoryBuilderTest, FolderWithAttributesHasAMarker) {
    write("tagged/file", hello);
    set_attribute(folder() / "tagged", "red");

    const auto entries = build().entries;

    EXPECT_EQ(paths_of(entries), (Paths{"tagged", "tagged/file"}));
    EXPECT_EQ(
        entry_at<Bundle::DirectoryMarker>(entries, "tagged").properties.xattrs.by_name().size(),
        1);
}

TEST_F(DirectoryBuilderTest, EmptyFolderHasNoEntries) {
    const auto built = build();

    EXPECT_TRUE(built.entries.empty());
    EXPECT_TRUE(built.skipped.empty());
}

TEST_F(DirectoryBuilderTest, WhatABundleCannotHoldIsLeftOut) {
    create_directories(folder() / "pipes");
    create_symlink("/etc/hosts", folder() / "absolute");
    ASSERT_EQ(::mkfifo((folder() / "pipes" / "fifo").c_str(), S_IRUSR | S_IWUSR), 0);

    const auto built = build();

    EXPECT_EQ(paths_of(built.entries), Paths{"pipes"});
    EXPECT_EQ(paths_of(built.skipped), (Paths{"absolute", "pipes/fifo"}));
    EXPECT_NE(built.skipped.at("absolute").find("must be a relative path"), string::npos);
    EXPECT_EQ(built.skipped.at("pipes/fifo"), "Not a file, a directory, or a symlink");
}

#if !__APPLE__
// macOS lets no file have such a name.
TEST_F(DirectoryBuilderTest, WhatIsNotUtf8IsLeftOut) {
    write("caf\xE9/file", hello);
    write("page", hello);
    create_symlink("caf\xE9", folder() / "link");

    const auto built = build();

    EXPECT_EQ(paths_of(built.entries), Paths{"page"});
    EXPECT_EQ(built.skipped,
              (DirectoryBuilder::ReasonsByPath{{"caf\xE9", "Name is not UTF-8"},
                                               {"link", "Symlink target is not UTF-8"}}));
}
#endif

TEST_F(DirectoryBuilderTest, WhatCannotBeReadIsLeftOut) {
    write("closed/file", hello);
    write("page", hello);
    write("secret", hello, whole_second, perms::none);
    permissions(folder() / "closed", perms::none);

    if (ifstream(folder() / "secret")) {
        permissions(folder() / "closed", perms::owner_all);
        GTEST_SKIP() << "Permissions do not hold this user back";
    }

    const auto built = build();

    permissions(folder() / "closed", perms::owner_all);

    EXPECT_EQ(paths_of(built.entries), Paths{"page"});
    EXPECT_EQ(paths_of(built.skipped), (Paths{"closed", "secret"}));
    EXPECT_NE(built.skipped.at("secret").find("Permission denied"), string::npos);
}

TEST_F(DirectoryBuilderTest, FolderWhoseAttributesFailIsLeftOutWithAllInIt) {
    constexpr size_t large_value_size = 1025;

    write("tagged/deeper/file", "");
    write("tagged-not", "");
    set_attribute(folder() / "tagged", string(large_value_size, 'x'));

    const auto built = build_into(make_shared<FullSource>());

    EXPECT_EQ(paths_of(built.entries), Paths{"tagged-not"});
    EXPECT_EQ(paths_of(built.skipped), Paths{"tagged"});
}

TEST_F(DirectoryBuilderTest, FailingToStoreAFileEndsTheBuild) {
    write("page", hello);

    EXPECT_THROW((void)build_into(make_shared<FullSource>()), system_error);
}

TEST_F(DirectoryBuilderTest, IgnoredPathsArePassedOver) {
    write("data/file", hello);
    write("page", hello);

    const auto built = build({}, {folder() / "data"});

    EXPECT_EQ(paths_of(built.entries), Paths{"page"});
    EXPECT_TRUE(built.skipped.empty());
    EXPECT_THROW((void)build({}, {folder()}), system_error);
}

TEST_F(DirectoryBuilderTest, FolderThatCannotBeListedIsRefused) {
    remove(folder());

    EXPECT_THROW((void)build(), system_error);
}

// Its bytes are not those recorded, which only reading it would show.
TEST_F(DirectoryBuilderTest, FileAsRecordedIsKeptWithoutBeingRead) {
    const auto once = recorded_hello(whole_second_text);
    const Bundle::File recorded(once.parts(), once.sizes(), once.metadata(), {{"sha256/00"}});

    write("file", "world");

    EXPECT_EQ(build(only("file", recorded)).entries, only("file", recorded));
    EXPECT_EQ(store().size(), 0);
}

TEST_F(DirectoryBuilderTest, FileKeptHasTheAttributesItHasNow) {
    write("file", "world");
    set_attribute(folder() / "file", "red");
    set_modified(folder() / "file", whole_second);

    const auto entries = build(only("file", recorded_hello(whole_second_text))).entries;
    const auto file = entry_at<Bundle::File>(entries, "file");

    EXPECT_EQ(file.parts(), Bundle::CasPaths{hello_part});
    EXPECT_EQ(file.metadata().properties.xattrs.by_name(),
              (Bundle::ExtendedAttributes::ByName{{attribute, "cmVk"}}));
}

TEST_F(DirectoryBuilderTest, FileWithTheSameBytesIsNotStored) {
    write("file", hello, another_second);

    const auto entries = build(only("file", recorded_hello(whole_second_text))).entries;

    EXPECT_EQ(entries, only("file", recorded_hello(another_second_text)));
    EXPECT_EQ(store().size(), 0);
}

TEST_F(DirectoryBuilderTest, FileWithOtherPermissionsIsReadAgain) {
    write("file", "world", whole_second, perms::owner_all);

    const auto entries = build(only("file", recorded_hello(whole_second_text))).entries;
    const auto file = entry_at<Bundle::File>(entries, "file");

    EXPECT_NE(file.parts(), Bundle::CasPaths{hello_part});
    EXPECT_TRUE(file.metadata().properties.executable);
}

TEST_F(DirectoryBuilderTest, FileWithOtherBytesIsStored) {
    constexpr auto longer = "hello again";

    write("same-size", "world", another_second);
    write("longer", longer);

    auto previous = only("same-size", recorded_hello(whole_second_text));

    previous.merge(only("longer", recorded_hello(whole_second_text)));

    const auto entries = build(previous).entries;

    for (const auto& [name, text] : {std::pair("same-size", "world"), {"longer", longer}}) {
        const auto file = entry_at<Bundle::File>(entries, name);
        const auto part = Identifier::of(Converter::bytes_of(text));

        EXPECT_EQ(file.parts(), Bundle::CasPaths{part.to_string()});
        EXPECT_EQ(file.metadata().size, string_view(text).size());
        EXPECT_EQ(file.metadata().properties.created, created_text);
        EXPECT_TRUE(store().has(part));
    }
}

TEST_F(DirectoryBuilderTest, EncryptsTheContentsOfFilesAndAttributes) {
    constexpr size_t large_value_size = 1025;

    write("file", hello);
    set_attribute(folder() / "file", string(large_value_size, 'x'));

    const auto entries = build_encrypted().entries;
    const auto file = entry_at<Bundle::File>(entries, "file");
    const auto& value = file.metadata().properties.xattrs.by_name().at(attribute);

    EXPECT_NO_THROW((void)PartPath::parse(file.parts().at(0)));
    EXPECT_NO_THROW((void)PartPath::parse(get<Bundle::CasPaths>(value).at(0)));
    EXPECT_FALSE(store().has(Identifier::parse(hello_part)));
}

// Nothing else of the file has changed, so only how its parts are stored shows
// that it is to be read.
TEST_F(DirectoryBuilderTest, FileWhosePartsAreStoredOtherwiseIsStoredAgain) {
    write("file", hello);

    const auto plain = build().entries;
    const auto encrypted = build_encrypted().entries;

    EXPECT_NE(plain, encrypted);
    EXPECT_EQ(build_encrypted(plain).entries, encrypted);
    EXPECT_EQ(build(encrypted).entries, plain);
}

TEST_F(DirectoryBuilderTest, FileWithEncryptedPartsIsKeptWhenEncrypting) {
    write("file", hello);

    const auto entries = build_encrypted().entries;

    // Of the same size, and last changed at the same time.
    write("file", "world");

    EXPECT_EQ(build_encrypted(entries).entries, entries);
}

TEST_F(DirectoryBuilderTest, FileRecordedWithoutSizesIsStoredAgain) {
    const auto recorded = recorded_hello(whole_second_text);

    write("file", hello);

    const auto entries =
        build(only("file", Bundle::File(recorded.parts(), nullopt, recorded.metadata()))).entries;

    EXPECT_EQ(entries, only("file", recorded));
    EXPECT_GT(store().size(), 0);
}

// Its bytes are not those recorded at first, which only reading it would show.
TEST_F(DirectoryBuilderTest, FileRecordedWithoutSizesIsKeptWhereTheyAreOptional) {
    const auto without_sizes = [](const string& modified) {
        const auto recorded = recorded_hello(modified);

        return only("file", Bundle::File(recorded.parts(), nullopt, recorded.metadata()));
    };
    const auto build_after = [&](const Bundle::Entries& previous) {
        return build_into(make_shared<FullSource>(), previous, {},
                          PartWriter::PartEncryption::Plain,
                          DirectoryBuilder::PartSizes::Optional)
            .entries;
    };
    const auto recorded = without_sizes(whole_second_text);

    write("file", "world");
    EXPECT_EQ(build_after(recorded), recorded);

    write("file", hello, another_second);
    EXPECT_EQ(build_after(recorded), without_sizes(another_second_text));
}

TEST_F(DirectoryBuilderTest, FileRecordedWithoutAHashIsStoredAgainOnceChanged) {
    const auto recorded = recorded_hello(whole_second_text);
    auto metadata = recorded.metadata();

    metadata.whole_hash = nullopt;
    write("file", hello, another_second);

    const auto entries =
        build(only("file", Bundle::File(recorded.parts(), recorded.sizes(), metadata))).entries;

    EXPECT_EQ(entries, only("file", recorded_hello(another_second_text)));
    EXPECT_GT(store().size(), 0);
}

// The Python node records none on Linux, and what was recorded is kept even
// so.
TEST_F(DirectoryBuilderTest, FileRecordedWithoutACreationTimeIsGivenNone) {
    const auto recorded = recorded_hello(whole_second_text);
    auto metadata = recorded.metadata();

    metadata.properties.created = nullopt;
    write("file", "world", another_second);

    const auto entries =
        build(only("file", Bundle::File(recorded.parts(), recorded.sizes(), metadata))).entries;

    EXPECT_EQ(entry_at<Bundle::File>(entries, "file").metadata().properties.created, nullopt);
}

TEST_F(DirectoryBuilderTest, EmptyFolderKeepsItsRecordedCreationTime) {
    Bundle::DirectoryMarker recorded;

    recorded.properties.created = created_text;
    create_directories(folder() / "empty");

    const auto entries = build(only("empty", recorded)).entries;

    EXPECT_EQ(entry_at<Bundle::DirectoryMarker>(entries, "empty").properties.created,
              created_text);
}

TEST_F(DirectoryBuilderTest, FileRecordedAsAnotherKindIsBuiltAfresh) {
    Bundle::DirectoryMarker folder_before;

    folder_before.properties.created = created_text;
    write("deleted", hello);
    write("file", hello);

    auto previous = only("file", folder_before);

    previous.emplace(EntryPath::parse("deleted"), nullopt);

    const auto entries = build(previous).entries;

    EXPECT_NE(entry_at<Bundle::File>(entries, "file").metadata().properties.created,
              created_text);
    EXPECT_EQ(entry_at<Bundle::File>(entries, "deleted").parts(), Bundle::CasPaths{hello_part});
}
