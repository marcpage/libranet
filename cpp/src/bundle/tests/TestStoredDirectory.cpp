#include <gtest/gtest.h>
#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>

#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/Layers.hpp"
#include "bundle/PartWriter.hpp"
#include "bundle/Protection.hpp"
#include "bundle/Reader.hpp"
#include "bundle/StoredDirectory.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using bundle::Layers;
using bundle::PartWriter;
using bundle::Protection;
using bundle::Reader;
using bundle::StoredDirectory;
using std::all_of;
using std::get;
using std::holds_alternative;
using std::logic_error;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::size_t;
using std::string;
using std::to_string;
using storage::IDataSource;
using storage::Identifier;
using storage::MemorySource;
using types::Converter;
using types::Megabyte;

namespace {

constexpr size_t max_object_bytes = 4096;
constexpr Protection::Credentials credentials{"", "password"};
constexpr size_t few_files = 3;
// Too many for one object, as their parts' hashes do not compress.
constexpr size_t many_files = 500;

// What the Python node's StoredDirectory names what python_directory() gives,
// and how many chunks it splits it into.
constexpr auto python_bundle =
    "sha256/e9792370395e87c7c2593ee28353da85bf9210b3f04ff72709d6f9a92c7715d5";
constexpr size_t python_chunks = 40;

// The name of a part, a different one for each number.
string part(size_t number) {
    return Identifier::of(Converter::bytes_of(to_string(number))).to_string();
}

// The path of files()'s file of that number.
EntryPath path_of(size_t number) {
    constexpr size_t folders = 7;

    return EntryPath::parse("dir" + to_string(number % folders) + "/file" + to_string(number)
                            + ".txt");
}

// A directory of count files.
Bundle::Directory files(size_t count) {
    Bundle::Directory directory;

    for (size_t number = 0; number < count; ++number) {
        Bundle::Metadata metadata;

        metadata.size = number;
        directory.entries.emplace(path_of(number),
                                  Bundle::File({part(number)}, nullopt, std::move(metadata)));
    }

    return directory;
}

// Many files, an entry of each other kind, one of them at "música/😀", and all
// else a directory records.
Bundle::Directory python_directory() {
    constexpr size_t version = 1000;
    constexpr size_t extension = 1001;
    auto directory = files(many_files);

    directory.entries.emplace(EntryPath::parse("gone.txt"), nullopt);
    directory.entries.emplace(EntryPath::parse("m\u00fasica/\U0001F600"),
                              Bundle::Symlink("../dir0"));
    directory.entries.emplace(EntryPath::parse("empty"), Bundle::DirectoryMarker{});
    directory.properties.created = "2026-01-01T00:00:00Z";
    directory.versions = {part(version)};
    directory.extensions = {part(extension)};
    return directory;
}

// The directory stored under identifier. Throws std::runtime_error when
// nothing is.
Bundle::Directory stored(const IDataSource& store, const Identifier& identifier) {
    const auto body = store.get(identifier);
    const auto content = body ? identifier.content_of(*body, Megabyte) : nullopt;

    if (!content) {
        throw runtime_error("Nothing is stored under " + identifier.to_string());
    }

    return get<Bundle::Directory>(Bundle::parse(Converter::text_of(*content)).contents());
}

// What a reader finds in the directory stored under identifier.
Layers::Entries read_back(const IDataSource& store, const Identifier& identifier) {
    const auto load = [&store](const string& path) -> optional<Bundle> {
        return Bundle(stored(store, Identifier::parse(path)));
    };

    return Layers::resolve(stored(store, identifier), load).entries();
}

// Whether the bundle stored under identifier is read only with credentials.
bool is_protected(const Reader& reader, const Identifier& identifier) {
    const auto unopened = reader.read_stored(identifier);
    const auto opened = reader.read_stored(identifier, credentials);

    return unopened
           && holds_alternative<Bundle::PasswordProtected>(unopened->contents())
           && opened
           && holds_alternative<Bundle::Directory>(opened->contents());
}

// The entries of directory that are not hidden.
Layers::Entries visible(const Bundle::Directory& directory) {
    Layers::Entries entries;

    for (const auto& [path, entry] : directory.entries) {
        if (entry) {
            entries.emplace(path, *entry);
        }
    }

    return entries;
}

} // namespace

TEST(StoredDirectoryTest, OneThatFitsIsStoredWhole) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);
    const auto directory = files(few_files);

    const auto result = StoredDirectory::store(directory, writer);

    EXPECT_EQ(result.chunk_count(), 0U);
    EXPECT_EQ(store->held().size(), 1U);
    EXPECT_EQ(stored(*store, result.identifier()).entries, directory.entries);
}

TEST(StoredDirectoryTest, SplitsAsThePythonNodeDoes) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);

    const auto result = StoredDirectory::store(python_directory(), writer);

    EXPECT_EQ(result.identifier().to_string(), python_bundle);
    EXPECT_EQ(result.chunk_count(), python_chunks);
}

TEST(StoredDirectoryTest, OneThatFitsIsStoredProtected) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);
    const auto directory = files(few_files);

    const auto result = StoredDirectory::store(directory, writer, credentials.password);
    const Reader reader(store, {});
    const auto read = reader.read_stored(result.identifier(), credentials);

    EXPECT_EQ(result.chunk_count(), 0U);
    EXPECT_TRUE(is_protected(reader, result.identifier()));
    EXPECT_EQ(read ? get<Bundle::Directory>(read->contents()).entries : Bundle::Entries(),
              directory.entries);
}

TEST(StoredDirectoryTest, EachChunkIsStoredProtected) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);
    const auto directory = files(many_files);

    const auto result = StoredDirectory::store(directory, writer, credentials.password);
    const auto held = store->held();
    const Reader reader(store, {});

    EXPECT_GT(result.chunk_count(), 1U);
    EXPECT_EQ(held.size(), result.chunk_count() + 1);

    for (const auto& object : held) {
        EXPECT_LE(object.size, max_object_bytes);
        EXPECT_TRUE(is_protected(reader, object.identifier));
    }
}

TEST(StoredDirectoryTest, OneSplitKeepsAllButItsEntries) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);
    const auto directory = python_directory();

    const auto result = StoredDirectory::store(directory, writer);
    const auto top = stored(*store, result.identifier());

    EXPECT_TRUE(top.entries.empty());
    EXPECT_EQ(top.properties, directory.properties);
    EXPECT_EQ(top.versions, directory.versions);
    ASSERT_EQ(top.extensions.size(), result.chunk_count() + 1);
    EXPECT_EQ(top.extensions.back(), directory.extensions.front());
}

TEST(StoredDirectoryTest, OneSplitReadsBackAsItWas) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);
    const auto directory = files(many_files);

    const auto result = StoredDirectory::store(directory, writer);

    EXPECT_GT(result.chunk_count(), 1U);
    EXPECT_EQ(read_back(*store, result.identifier()), visible(directory));
}

// Its extension has one path that it has too, and one that it hides.
TEST(StoredDirectoryTest, OneSplitStillRanksAboveItsExtensions) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);
    const auto hidden = EntryPath::parse("gone.txt");
    Bundle::Directory lower;
    auto directory = files(many_files);

    lower.entries.emplace(path_of(0), Bundle::Symlink("lower"));
    lower.entries.emplace(hidden, Bundle::Symlink("lower"));
    directory.entries.emplace(hidden, nullopt);
    directory.extensions = {StoredDirectory::store(lower, writer).identifier().to_string()};

    const auto result = StoredDirectory::store(directory, writer);

    EXPECT_GT(result.chunk_count(), 1U);
    EXPECT_EQ(read_back(*store, result.identifier()), visible(directory));
}

TEST(StoredDirectoryTest, NothingStoredIsOverTheLimit) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);

    (void)StoredDirectory::store(files(many_files), writer);

    const auto held = store->held();

    EXPECT_TRUE(all_of(held.begin(), held.end(), [](const IDataSource::Held& object) {
        return object.size <= max_object_bytes;
    }));
}

// The chunk with the change, one after it at most, and the bundle that lists
// them.
TEST(StoredDirectoryTest, AChangeToOneEntryStoresLittle) {
    constexpr size_t changed_file = 255;
    constexpr size_t most_stored = 3;
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);
    auto directory = files(many_files);

    (void)StoredDirectory::store(directory, writer);

    const auto before = store->held();

    directory.entries.insert_or_assign(path_of(changed_file), Bundle::Symlink("elsewhere"));

    const auto result = StoredDirectory::store(directory, writer);

    EXPECT_LE(store->held().size(), before.size() + most_stored);
    EXPECT_EQ(read_back(*store, result.identifier()), visible(directory));
}

TEST(StoredDirectoryTest, AnEntryTooLargeAloneIsRefused) {
    constexpr size_t part_count = 200;
    const PartWriter writer(make_shared<MemorySource>(), max_object_bytes);
    Bundle::CasPaths parts;
    auto directory = files(few_files);

    for (size_t number = 0; number < part_count; ++number) {
        parts.push_back(part(number));
    }

    directory.entries.emplace(EntryPath::parse("large"),
                              Bundle::File(std::move(parts), nullopt, {}));

    EXPECT_THROW((void)StoredDirectory::store(directory, writer), logic_error);
}

// Too small for the room a chunk leaves for what is around its entries.
TEST(StoredDirectoryTest, ALimitNoEntryFitsIsRefused) {
    const PartWriter writer(make_shared<MemorySource>(), 1);

    EXPECT_THROW((void)StoredDirectory::store(files(few_files), writer), logic_error);
}

TEST(StoredDirectoryTest, MoreExtensionsThanAReaderFollowsAreRefused) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, Megabyte);
    auto directory = files(few_files);

    directory.extensions.assign(Layers::max_extensions + 1, part(0));
    EXPECT_THROW((void)StoredDirectory::store(directory, writer), logic_error);
    EXPECT_TRUE(store->held().empty());

    directory.extensions.pop_back();
    EXPECT_EQ(StoredDirectory::store(directory, writer).chunk_count(), 0U);
}

TEST(StoredDirectoryTest, ChunksCountAmongTheExtensionsAReaderFollows) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);
    auto directory = files(many_files);

    directory.extensions.assign(Layers::max_extensions - 1, part(0));

    EXPECT_THROW((void)StoredDirectory::store(directory, writer), logic_error);
    EXPECT_TRUE(store->held().empty());
}
