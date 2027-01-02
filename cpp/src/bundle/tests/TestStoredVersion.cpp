#include <gtest/gtest.h>
#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/ExpandedBundle.hpp"
#include "bundle/Layers.hpp"
#include "bundle/PartWriter.hpp"
#include "bundle/Protection.hpp"
#include "bundle/Reader.hpp"
#include "bundle/StoredVersion.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "types/Converter.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using bundle::ExpandedBundle;
using bundle::Layers;
using bundle::PartWriter;
using bundle::Protection;
using bundle::Reader;
using bundle::StoredVersion;
using std::get;
using std::invalid_argument;
using std::logic_error;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using storage::IDataSource;
using storage::Identifier;
using storage::MemorySource;
using types::Converter;

namespace {

using Layering = ExpandedBundle::Layering;

constexpr size_t max_object_bytes = 4096;
constexpr size_t max_layers = 3;
constexpr size_t few_files = 10;
// Too many for one object, as their parts' hashes do not compress.
constexpr size_t many_files = 500;
// Added to a file's number, for a part that no other file has.
constexpr size_t changed = 1000;

// What the Python node's StoredVersion names many_files files, then the same
// with every part changed, then those with one file gone and a symlink added,
// each stored over the last, and how many extensions a reader follows from
// each.
constexpr auto python_whole =
    "sha256/0fdbfb2f53c21d2681852fa52388bf66c0401bc6d16e897dcc3bab09593a4e28";
constexpr size_t python_whole_extensions = 40;
constexpr auto python_split_layer =
    "sha256/f19bf822c5e68f52260266d4971159990f44003d9b3793e0fd53f2b986514e68";
constexpr size_t python_split_layer_extensions = 81;
constexpr auto python_layer =
    "sha256/cb1f49abb8d19304ff7430b1701a9e148e6e4a3de4f859c7356e2ec89f7a853a";
constexpr size_t python_layer_extensions = 82;

// What it names them when each is protected with binary_password, which is not
// text, as a backup's is not.
constexpr string_view binary_password("\xff\0secret", 8);
constexpr auto python_protected_whole =
    "sha256/aa67f7fa00aaad79ea97249924205c6f9e767d1732df165333b511c9c5071096";
constexpr auto python_protected_split_layer =
    "sha256/6ece8135839a66dc53d61418c52bcf62a23fad3b1374fcac6c9e845ffc5874f9";
constexpr auto python_protected_layer =
    "sha256/25f92254cb257d043efbf3349ec258f78e4f3d1986dd0f809da92f4b2388ee19";

// The name of a part, a different one for each number.
string part(size_t number) {
    return Identifier::of(Converter::bytes_of(to_string(number))).to_string();
}

EntryPath path_of(size_t number) {
    constexpr size_t folders = 7;

    return EntryPath::parse("dir" + to_string(number % folders) + "/file" + to_string(number)
                            + ".txt");
}

// Files numbered from 0, each of the part offset past its own number.
Layers::Entries files(size_t count, size_t offset = 0) {
    Layers::Entries entries;

    for (size_t number = 0; number < count; ++number) {
        Bundle::Metadata metadata;

        metadata.size = number;
        entries.emplace(path_of(number),
                        Bundle::File({part(number + offset)}, nullopt, std::move(metadata)));
    }

    return entries;
}

// files(count), all but the first, and a symlink.
Layers::Entries edited_files(size_t count, size_t offset = 0) {
    auto entries = files(count, offset);

    entries.erase(path_of(0));
    entries.emplace(EntryPath::parse("about"), Bundle::Symlink("dir1"));
    return entries;
}

// The version of entries after superseded.
Bundle::Directory version_of(const Layers::Entries& entries,
                             const optional<ExpandedBundle>& superseded = nullopt) {
    Bundle::Directory version;

    version.entries.insert(entries.begin(), entries.end());

    if (superseded) {
        version.versions = {Reader::identifier_of(superseded->name()).to_string()};
    }

    return version;
}

// files(few_files), kept expanded, but stored nowhere.
ExpandedBundle kept(optional<Layering> layering) {
    return {Identifier::parse(part(changed)), files(few_files), std::move(layering)};
}

// The bundle itself. Throws std::runtime_error when it is not held.
Bundle::Directory bundle_of(const IDataSource::Ptr& store, const StoredVersion& stored) {
    const auto found = Reader(store, {}).read_stored(stored.identifier());

    if (!found) {
        throw runtime_error("Not held: " + stored.identifier().to_string());
    }

    return get<Bundle::Directory>(found->contents());
}

// Versions of a directory, each stored over the last, and protected with
// password when there is one, which must outlive this.
class History {
public:
    explicit History(optional<string_view> password = nullopt)
        : m_password(password) {}

    // Stores entries as the next version.
    StoredVersion add(const Layers::Entries& entries, size_t most_layers = max_layers) {
        auto stored =
            StoredVersion::store(version_of(entries, m_last), m_last, m_writer, most_layers,
                                 m_password);

        m_last = stored.expanded(entries);
        return stored;
    }

    // Stores entries as the version after superseded.
    StoredVersion add_over(const ExpandedBundle& superseded, const Layers::Entries& entries) {
        m_last = superseded;
        return add(entries);
    }

    [[nodiscard]] Bundle::Directory top(const StoredVersion& stored) const {
        return bundle_of(m_store, stored);
    }

    // It with its extensions overlaid. Throws std::runtime_error when any of
    // it is not held.
    [[nodiscard]] ExpandedBundle read_back(const StoredVersion& stored) const {
        optional<Protection::Credentials> credentials;

        if (m_password) {
            credentials = Protection::Credentials{"", *m_password};
        }

        auto found = ExpandedBundle::read(Reader(m_store, {}), stored.identifier(), credentials);

        if (!found) {
            throw runtime_error("Not held: " + stored.identifier().to_string());
        }

        return *std::move(found);
    }

private:
    shared_ptr<MemorySource> m_store = make_shared<MemorySource>();
    PartWriter m_writer{m_store, max_object_bytes};
    optional<ExpandedBundle> m_last;
    optional<string_view> m_password;
};

} // namespace

TEST(StoredVersionTest, FirstVersionIsStoredWhole) {
    History history;

    const auto stored = history.add(files(few_files));

    EXPECT_EQ(stored.layering(), Layering());
    EXPECT_EQ(history.top(stored).entries, version_of(files(few_files)).entries);
}

TEST(StoredVersionTest, StoresWhatThePythonNodeDoes) {
    History history;

    const auto whole = history.add(files(many_files));
    const auto split_layer = history.add(files(many_files, changed));
    const auto layer = history.add(edited_files(many_files, changed));

    EXPECT_EQ(whole.identifier().to_string(), python_whole);
    EXPECT_EQ(whole.layering(), (Layering{{}, python_whole_extensions}));
    EXPECT_EQ(split_layer.identifier().to_string(), python_split_layer);
    EXPECT_EQ(split_layer.layering(), (Layering{{python_whole}, python_split_layer_extensions}));
    EXPECT_EQ(layer.identifier().to_string(), python_layer);
    EXPECT_EQ(layer.layering(),
              (Layering{{python_split_layer, python_whole}, python_layer_extensions}));
}

TEST(StoredVersionTest, ProtectsWhatThePythonNodeDoes) {
    History history(binary_password);

    const auto whole = history.add(files(many_files));
    const auto split_layer = history.add(files(many_files, changed));
    const auto layer = history.add(edited_files(many_files, changed));

    EXPECT_EQ(whole.identifier().to_string(), python_protected_whole);
    EXPECT_EQ(whole.layering(), (Layering{{}, python_whole_extensions}));
    EXPECT_EQ(split_layer.identifier().to_string(), python_protected_split_layer);
    EXPECT_EQ(split_layer.layering(),
              (Layering{{python_protected_whole}, python_split_layer_extensions}));
    EXPECT_EQ(layer.identifier().to_string(), python_protected_layer);
    EXPECT_EQ(layer.layering(),
              (Layering{{python_protected_split_layer, python_protected_whole},
                        python_layer_extensions}));
}

TEST(StoredVersionTest, ProtectedReadsBackAsItIsExpanded) {
    const auto entries = edited_files(many_files, changed);
    History history(binary_password);

    (void)history.add(files(many_files));

    const auto stored = history.add(entries);

    EXPECT_EQ(history.read_back(stored).to_json(), stored.expanded(entries).to_json());
}

TEST(StoredVersionTest, LayerHoldsOnlyWhatDiffers) {
    const Bundle::Entries expected = {
        {EntryPath::parse("about"), Bundle::Symlink("dir1")},
        {path_of(0), nullopt},
    };
    History history;

    const auto first = history.add(files(few_files));
    const auto layer = history.top(history.add(edited_files(few_files)));

    EXPECT_EQ(layer.entries, expected);
    EXPECT_EQ(layer.extensions, Bundle::CasPaths{first.identifier().to_string()});
    EXPECT_EQ(layer.versions, Bundle::CasPaths{first.identifier().to_string()});
}

TEST(StoredVersionTest, LayerKeepsTheDirectorysProperties) {
    auto version = version_of(edited_files(few_files));
    const auto store = make_shared<MemorySource>();

    version.properties.created = "2026-01-01T00:00:00Z";

    const auto stored = StoredVersion::store(version, kept(Layering{}),
                                             PartWriter(store, max_object_bytes), max_layers);

    EXPECT_EQ(stored.layering().beneath.size(), 1U);
    EXPECT_EQ(bundle_of(store, stored).properties, version.properties);
}

TEST(StoredVersionTest, ReadsBackAsItIsExpanded) {
    History history;

    (void)history.add(files(many_files));
    (void)history.add(files(many_files, changed));

    const auto entries = edited_files(many_files, changed);
    const auto stored = history.add(entries);
    const auto read = history.read_back(stored);

    EXPECT_EQ(read.entries(), entries);
    EXPECT_EQ(read.layering(), stored.layering());
    EXPECT_EQ(read.to_json(), stored.expanded(entries).to_json());
}

TEST(StoredVersionTest, PastTheMostLayersAVersionIsStoredWhole) {
    History history;

    (void)history.add(files(few_files));

    for (size_t layers = 1; layers <= max_layers; ++layers) {
        EXPECT_EQ(history.add(files(few_files + layers)).layering().beneath.size(), layers);
    }

    const auto entries = files(few_files, changed);
    const auto whole = history.add(entries);

    EXPECT_EQ(whole.layering(), Layering());
    EXPECT_EQ(history.top(whole).entries, version_of(entries).entries);
    EXPECT_TRUE(history.top(whole).extensions.empty());
    // The count starts again.
    EXPECT_EQ(history.add(files(few_files)).layering().beneath.size(), 1U);
}

TEST(StoredVersionTest, WithNoLayersAllowedAVersionIsStoredWhole) {
    History history;

    (void)history.add(files(few_files), 0);

    EXPECT_EQ(history.add(edited_files(few_files), 0).layering(), Layering());
}

TEST(StoredVersionTest, OverOneWhoseLayeringIsNotKnownAVersionIsStoredWhole) {
    History history;

    EXPECT_EQ(history.add_over(kept(nullopt), edited_files(few_files)).layering(), Layering());
}

TEST(StoredVersionTest, OverAnEncryptedOneAVersionIsStoredWhole) {
    constexpr size_t key_digits = 64;
    const auto name =
        Reader::parse_name(part(changed) + "/AES256-CBC/" + string(key_digits, 'e'));
    History history;

    const auto stored =
        history.add_over(ExpandedBundle(name, files(few_files), Layering{}),
                         edited_files(few_files));

    EXPECT_EQ(stored.layering(), Layering());
    EXPECT_TRUE(history.top(stored).extensions.empty());
}

TEST(StoredVersionTest, LayerReachesNoMoreExtensionsThanAReaderFollows) {
    History history;

    const auto at_the_limit = history.add_over(kept(Layering{{}, Layers::max_extensions - 1}),
                                               edited_files(few_files));
    const auto past_it =
        history.add_over(kept(Layering{{}, Layers::max_extensions}), edited_files(few_files));

    EXPECT_EQ(at_the_limit.layering(), (Layering{{part(changed)}, Layers::max_extensions}));
    EXPECT_EQ(past_it.layering(), Layering());
}

// The chunks of a layer count too.
TEST(StoredVersionTest, SplitLayerReachesNoMoreExtensionsThanAReaderFollows) {
    const auto entries = files(many_files, changed);
    History history;

    const auto chunk_count =
        history.add_over(kept(Layering{}), entries).layering().extension_count - 1;
    const auto most_beneath = Layers::max_extensions - chunk_count - 1;
    const auto at_the_limit = history.add_over(kept(Layering{{}, most_beneath}), entries);
    const auto past_it = history.add_over(kept(Layering{{}, most_beneath + 1}), entries);

    EXPECT_GT(chunk_count, 1U);
    EXPECT_EQ(at_the_limit.layering(), (Layering{{part(changed)}, Layers::max_extensions}));
    EXPECT_TRUE(past_it.layering().beneath.empty());
    EXPECT_EQ(history.read_back(past_it).entries(), entries);
}

TEST(StoredVersionTest, EntryTooLargeAloneIsRefused) {
    constexpr size_t part_count = 200;
    Bundle::CasPaths parts;
    auto entries = files(few_files);
    History history;

    for (size_t number = 0; number < part_count; ++number) {
        parts.push_back(part(number));
    }

    entries.emplace(EntryPath::parse("large"), Bundle::File(std::move(parts), nullopt, {}));

    EXPECT_THROW((void)history.add_over(kept(Layering{}), entries), logic_error);
}

TEST(StoredVersionTest, VersionThatIsNotWholeIsRefused) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);
    auto hiding = version_of(files(few_files));
    auto extending = version_of(files(few_files));

    hiding.entries.insert_or_assign(path_of(0), nullopt);
    extending.extensions = {part(0)};

    EXPECT_THROW((void)StoredVersion::store(hiding, nullopt, writer, max_layers),
                 invalid_argument);
    EXPECT_THROW((void)StoredVersion::store(extending, nullopt, writer, max_layers),
                 invalid_argument);
    EXPECT_TRUE(store->held().empty());
}
