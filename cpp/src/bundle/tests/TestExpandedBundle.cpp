#include <gtest/gtest.h>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/ExpandedBundle.hpp"
#include "bundle/Layers.hpp"
#include "bundle/PartPath.hpp"
#include "bundle/Reader.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using bundle::ExpandedBundle;
using bundle::Layers;
using bundle::PartPath;
using bundle::Reader;
using std::get;
using std::invalid_argument;
using std::make_shared;
using std::map;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::size_t;
using std::string;
using storage::IDataSource;
using storage::Identifier;
using storage::MemorySource;
using types::Converter;
using types::Json;

namespace {

using Layering = ExpandedBundle::Layering;

constexpr auto hash_digits = 64;

// What the Python node's Superseded.value() gives for kept(), its members
// sorted.
constexpr auto python_json =
    R"({"beneath":["sha256/bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"],)"
    R"("bundle":"sha256/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",)"
    R"("contents":{"about":{"contents":"pages/about.html"},)"
    R"("empty":{"metadata":{"writable":true}},)"
    R"("index.html":{"contents":[)"
    R"("sha256/1111111111111111111111111111111111111111111111111111111111111111"],)"
    R"("metadata":{"modified":"2026-09-01T08:30:00Z","size":1}}},)"
    R"("layering":{"extensions":4,"layers":1}})";

// A path naming content whose hash is digit over and over.
string cas_path(char digit) {
    return "sha256/" + string(hash_digits, digit);
}

// A bundle stored encrypted, named with its key.
string encrypted_path() {
    return cas_path('a') + "/AES256-CBC/" + string(hash_digits, 'e');
}

Bundle::File file(char digit, const string& modified = "2026-09-01T08:30:00Z") {
    Bundle::Metadata metadata;

    metadata.size = 1;
    metadata.properties.modified = modified;
    return {{cas_path(digit)}, nullopt, std::move(metadata)};
}

Bundle::DirectoryMarker writable_directory() {
    Bundle::DirectoryMarker marker;

    marker.properties.writable = true;
    return marker;
}

Layers::Entries entries_of(const map<string, Bundle::Entry>& by_path) {
    Layers::Entries entries;

    for (const auto& [path, entry] : by_path) {
        entries.emplace(EntryPath::parse(path), entry);
    }

    return entries;
}

// A file, a symlink, and a directory.
map<string, Bundle::Entry> each_kind() {
    return {
        {"index.html", file('1')},
        {"about", Bundle::Symlink("pages/about.html")},
        {"empty", writable_directory()},
    };
}

// each_kind() with entry at path, too or in place of what is there.
Layers::Entries each_kind_with(const string& path, const Bundle::Entry& entry) {
    auto by_path = each_kind();

    by_path.insert_or_assign(path, entry);
    return entries_of(by_path);
}

ExpandedBundle expanded(const map<string, Bundle::Entry>& by_path) {
    return {Reader::parse_name(cas_path('a')), entries_of(by_path), nullopt};
}

// A layer over a whole bundle of three chunks.
ExpandedBundle kept() {
    constexpr size_t extension_count = 4;

    return {Reader::parse_name(cas_path('a')), entries_of(each_kind()),
            Layering{{cas_path('b')}, extension_count}};
}

// python_json with value at key.
Json python_json_with(const string& key, Json value) {
    auto json = Json::parse(python_json);

    json[key] = std::move(value);
    return json;
}

// Whether from_json() turns value down.
bool refused(const Json& value) {
    try {
        (void)ExpandedBundle::from_json(value);
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

// Stores contents, and gives the path naming it.
string put(const IDataSource& store, Bundle::Contents contents) {
    const auto data = Converter::bytes_of(Bundle(std::move(contents)).to_json().to_ascii_string());
    const auto identifier = Identifier::of(data);

    store.put(identifier, data);
    return identifier.to_string();
}

// A directory of one file, that lists versions and extensions.
Bundle::Directory directory(const string& path, char digit, Bundle::CasPaths versions = {},
                            Bundle::CasPaths extensions = {}) {
    Bundle::Directory made;

    made.entries.emplace(EntryPath::parse(path), file(digit));
    made.versions = std::move(versions);
    made.extensions = std::move(extensions);
    return made;
}

optional<ExpandedBundle> read(const IDataSource::Ptr& store, const string& path) {
    return ExpandedBundle::read(Reader(store, {}), Reader::parse_name(path));
}

// What read() gives. Throws std::runtime_error when it gives none.
ExpandedBundle read_back(const IDataSource::Ptr& store, const string& path) {
    auto found = read(store, path);

    if (!found) {
        throw runtime_error("Not held: " + path);
    }

    return *std::move(found);
}

} // namespace

TEST(ExpandedBundleTest, KeepsWhatItIsGiven) {
    const auto bundle = kept();

    EXPECT_EQ(get<Identifier>(bundle.name()).to_string(), cas_path('a'));
    EXPECT_EQ(bundle.entries(), entries_of(each_kind()));
    EXPECT_EQ(bundle.layering(), (Layering{{cas_path('b')}, 4}));
}

TEST(ExpandedBundleTest, LayeringsAreComparedByAllTheyHold) {
    EXPECT_NE((Layering{{cas_path('b')}, 2}), (Layering{{cas_path('c')}, 2}));
    EXPECT_NE((Layering{{cas_path('b')}, 2}), (Layering{{cas_path('b')}, 3}));
}

TEST(ExpandedBundleTest, FewerExtensionsThanLayersAreRefused) {
    EXPECT_THROW(ExpandedBundle(Reader::parse_name(cas_path('a')), {},
                                Layering{{cas_path('b')}, 0}),
                 invalid_argument);
}

// MARK: What changed

TEST(ExpandedBundleTest, SameEntriesChangeNothing) {
    EXPECT_TRUE(kept().changes(entries_of(each_kind())).empty());
    EXPECT_FALSE(kept().changes_content(entries_of(each_kind())));
}

TEST(ExpandedBundleTest, ChangesHoldWhatIsNewOrDiffersAndHideWhatIsGone) {
    const auto version = entries_of({
        {"index.html", file('2')},
        {"empty", writable_directory()},
        {"new.html", file('3')},
    });
    const Bundle::Entries expected = {
        {EntryPath::parse("about"), nullopt},
        {EntryPath::parse("index.html"), file('2')},
        {EntryPath::parse("new.html"), file('3')},
    };

    EXPECT_EQ(kept().changes(version), expected);
}

TEST(ExpandedBundleTest, MetadataAloneIsAChangeButNotToContent) {
    const auto touched = each_kind_with("index.html", file('1', "2026-09-02T08:30:00Z"));
    const auto locked = each_kind_with("empty", Bundle::DirectoryMarker{});

    EXPECT_EQ(kept().changes(touched).size(), 1);
    EXPECT_FALSE(kept().changes_content(touched));
    EXPECT_EQ(kept().changes(locked).size(), 1);
    EXPECT_FALSE(kept().changes_content(locked));
}

TEST(ExpandedBundleTest, PathsKindsPartsAndTargetsAreContent) {
    auto without_link = entries_of(each_kind());
    without_link.erase(EntryPath::parse("about"));

    EXPECT_TRUE(kept().changes_content(without_link));
    EXPECT_TRUE(kept().changes_content(each_kind_with("new.html", file('1'))));
    EXPECT_TRUE(kept().changes_content(each_kind_with("index.html", file('2'))));
    EXPECT_TRUE(kept().changes_content(each_kind_with("about", Bundle::Symlink("other.html"))));
    EXPECT_TRUE(kept().changes_content(each_kind_with("about", file('1'))));
    EXPECT_TRUE(kept().changes_content(each_kind_with("about", Bundle::DirectoryMarker{})));
    EXPECT_TRUE(kept().changes_content(each_kind_with("empty", Bundle::Symlink("about"))));
}

TEST(ExpandedBundleTest, DirectoryIsThereWithOrWithoutItsOwnEntry) {
    const auto implied = expanded({{"docs/deep/a.html", file('1')}});
    const auto marked = entries_of({
        {"docs", writable_directory()},
        {"docs/deep", writable_directory()},
        {"docs/deep/a.html", file('1')},
    });

    EXPECT_FALSE(implied.changes_content(marked));
    EXPECT_TRUE(implied.changes_content(entries_of({{"docs/deep", writable_directory()}})));
    // Emptied, a folder that was only implied is gone.
    EXPECT_TRUE(implied.changes_content({}));
}

TEST(ExpandedBundleTest, IsSeenWithWhatIsHeldBackOverlaid) {
    auto bundle = kept();
    const auto touched = file('1', "2026-09-02T08:30:00Z");
    const Bundle::Entries expected = {
        {EntryPath::parse("empty"), writable_directory()},
        {EntryPath::parse("index.html"), touched},
    };

    EXPECT_TRUE(bundle.held_back().empty());
    EXPECT_EQ(bundle.last_seen_entries().size(), each_kind().size());

    bundle.hold_back(
        {{EntryPath::parse("index.html"), touched}, {EntryPath::parse("about"), nullopt}});

    EXPECT_EQ(bundle.last_seen_entries(), expected);
    EXPECT_EQ(bundle.held_back().size(), 2);
    EXPECT_EQ(bundle.entries(), entries_of(each_kind()));
}

// MARK: JSON

TEST(ExpandedBundleTest, WritesWhatThePythonNodeDoes) {
    EXPECT_EQ(kept().to_json().to_ascii_string(), python_json);
}

TEST(ExpandedBundleTest, ReadsWhatThePythonNodeWrites) {
    const auto read = ExpandedBundle::from_json(Json::parse(python_json));

    EXPECT_EQ(get<Identifier>(read.name()).to_string(), cas_path('a'));
    EXPECT_EQ(read.entries(), kept().entries());
    EXPECT_EQ(read.layering(), kept().layering());
}

TEST(ExpandedBundleTest, UnknownLayeringIsWrittenAsNullAndReadBack) {
    const auto json = expanded(each_kind()).to_json();

    EXPECT_TRUE(json.at("layering").is_null());
    EXPECT_EQ(json.at("beneath"), Json(Json::Array()));
    EXPECT_EQ(ExpandedBundle::from_json(json).layering(), nullopt);
}

TEST(ExpandedBundleTest, EncryptedBundleKeepsItsKey) {
    const auto read = ExpandedBundle::from_json(python_json_with("bundle", encrypted_path()));

    EXPECT_EQ(get<PartPath>(read.name()).to_string(), encrypted_path());
    EXPECT_EQ(read.to_json().at("bundle").string(), encrypted_path());
}

TEST(ExpandedBundleTest, HashesBeneathAreReadInLowerCase) {
    const auto read = ExpandedBundle::from_json(
        python_json_with("beneath", Json::Array{"SHA256/" + string(hash_digits, 'B')}));

    EXPECT_EQ(read.layering(), kept().layering());
}

TEST(ExpandedBundleTest, WhatIsHeldBackIsWrittenAsThePythonNodeDoesAndReadBack) {
    constexpr auto python_held_back =
        R"({"about":null,"index.html":{"contents":[)"
        R"("sha256/1111111111111111111111111111111111111111111111111111111111111111"],)"
        R"("metadata":{"modified":"2026-09-02T08:30:00Z","size":1}}})";
    auto bundle = kept();

    bundle.hold_back({
        {EntryPath::parse("index.html"), file('1', "2026-09-02T08:30:00Z")},
        {EntryPath::parse("about"), nullopt},
    });

    const auto json = bundle.to_json();
    const auto read = ExpandedBundle::from_json(json);

    EXPECT_EQ(json.at("held_back").to_ascii_string(), python_held_back);
    EXPECT_EQ(read.held_back(), bundle.held_back());
    EXPECT_EQ(read.entries(), bundle.entries());
}

TEST(ExpandedBundleTest, OtherMembersArePassedOver) {
    EXPECT_FALSE(refused(python_json_with("protected", true)));
}

TEST(ExpandedBundleTest, UnusableJsonIsRefused) {
    EXPECT_TRUE(refused(Json()));
    EXPECT_TRUE(refused(Json::Array()));
    EXPECT_TRUE(refused(Json::Object()));
    EXPECT_TRUE(refused(python_json_with("bundle", 7)));
    EXPECT_TRUE(refused(python_json_with("bundle", "not an identifier")));
    EXPECT_TRUE(refused(python_json_with("beneath", nullptr)));
    EXPECT_TRUE(refused(python_json_with("beneath", Json::Array{Json(7)})));
}

TEST(ExpandedBundleTest, UnusableContentsAreRefused) {
    EXPECT_TRUE(refused(python_json_with("contents", nullptr)));
    EXPECT_TRUE(refused(python_json_with("contents", Json::Array())));
    EXPECT_TRUE(refused(python_json_with("contents", "a/link")));
    EXPECT_TRUE(refused(python_json_with("contents", Json::Object{{"../a", Json::Object()}})));
    EXPECT_TRUE(refused(python_json_with("contents", Json::Object{{"gone", nullptr}})));
}

TEST(ExpandedBundleTest, UnusableHeldBackIsRefused) {
    EXPECT_TRUE(refused(python_json_with("held_back", nullptr)));
    EXPECT_TRUE(refused(python_json_with("held_back", Json::Array())));
    EXPECT_TRUE(refused(python_json_with("held_back", "a/link")));
    EXPECT_TRUE(refused(python_json_with("held_back", Json::Object{{"../a", nullptr}})));
}

TEST(ExpandedBundleTest, UnusableLayeringIsRefused) {
    // As many layers as are beneath it, so that only what it lacks, or its
    // extensions, are wrong.
    EXPECT_TRUE(refused(python_json_with("layering", 1)));
    EXPECT_TRUE(refused(python_json_with("layering", Json::Object{{"layers", 1}})));
    EXPECT_TRUE(refused(python_json_with("layering", Json::Object{{"extensions", 1}})));
    EXPECT_TRUE(refused(
        python_json_with("layering", Json::Object{{"layers", 1}, {"extensions", 0}})));
    EXPECT_TRUE(refused(
        python_json_with("layering", Json::Object{{"layers", 1}, {"extensions", -1}})));
    EXPECT_TRUE(refused(
        python_json_with("layering", Json::Object{{"layers", 1}, {"extensions", "4"}})));
    // Other than what is beneath it.
    EXPECT_TRUE(refused(
        python_json_with("layering", Json::Object{{"layers", 2}, {"extensions", 4}})));
    EXPECT_TRUE(refused(python_json_with("layering", nullptr)));
}

TEST(ExpandedBundleTest, NoErrorShowsAKey) {
    // A digit short.
    const auto key = string(hash_digits - 1, 'e');
    string message;

    try {
        (void)ExpandedBundle::from_json(
            python_json_with("bundle", cas_path('a') + "/AES256-CBC/" + key));
    } catch (const invalid_argument& error) {
        message = error.what();
    }

    EXPECT_FALSE(message.empty());
    EXPECT_EQ(message.find(key), string::npos);
}

// MARK: Read from the store

TEST(ExpandedBundleTest, WholeBundleReachesItsChunks) {
    const auto store = make_shared<MemorySource>();
    const auto first_chunk = put(*store, directory("a", '1'));
    const auto second_chunk = put(*store, directory("b", '2'));
    const auto earlier = put(*store, directory("old", '3'));
    const auto whole = put(*store, directory("c", '3', {earlier}, {first_chunk, second_chunk}));

    const auto found = read_back(store, whole);

    EXPECT_EQ(get<Identifier>(found.name()).to_string(), whole);
    EXPECT_EQ(found.entries(), entries_of({{"a", file('1')}, {"b", file('2')}, {"c", file('3')}}));
    EXPECT_EQ(found.layering(), (Layering{{}, 2}));
}

TEST(ExpandedBundleTest, LayerSitsOverWhatItListsFromItsVersionOn) {
    const auto store = make_shared<MemorySource>();
    const auto base_chunk = put(*store, directory("a", '1'));
    const auto base = put(*store, directory("b", '1', {}, {base_chunk}));
    const auto lower = put(*store, directory("a", '2', {base}, {base}));
    const auto own_chunk = put(*store, directory("b", '3'));
    const auto upper = put(*store, directory("c", '3', {lower}, {own_chunk, lower, base}));

    const auto found = read_back(store, upper);

    EXPECT_EQ(found.entries(), entries_of({{"a", file('2')}, {"b", file('3')}, {"c", file('3')}}));
    EXPECT_EQ(found.layering(), (Layering{{lower, base}, 4}));
}

TEST(ExpandedBundleTest, LayerListedTwiceLeavesLayeringUnknown) {
    const auto store = make_shared<MemorySource>();
    const auto base = put(*store, directory("a", '1'));
    const auto upper = put(*store, directory("b", '2', {base}, {base, base}));

    const auto found = read_back(store, upper);

    EXPECT_EQ(found.entries(), entries_of({{"a", file('1')}, {"b", file('2')}}));
    EXPECT_EQ(found.layering(), nullopt);
}

TEST(ExpandedBundleTest, NothingIsReadWhenAnyOfItIsMissing) {
    const auto store = make_shared<MemorySource>();
    const auto upper = put(*store, directory("b", '2', {}, {cas_path('f')}));

    EXPECT_FALSE(read(store, cas_path('f')).has_value());
    EXPECT_FALSE(read(store, upper).has_value());
}

TEST(ExpandedBundleTest, WhatIsNotADirectoryIsRefused) {
    const auto store = make_shared<MemorySource>();

    EXPECT_THROW((void)read(store, put(*store, file('1'))), invalid_argument);
}
