#include <gtest/gtest.h>
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "bundle/NeededObjects.hpp"
#include "bundle/PartPath.hpp"
#include "bundle/Protection.hpp"
#include "bundle/Reader.hpp"
#include "crypto/IEncryptKey.hpp"
#include "crypto/IHasher.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using bundle::NeededObjects;
using bundle::PartPath;
using bundle::Protection;
using bundle::Reader;
using crypto::IEncryptKey;
using crypto::IHasher;
using std::byte;
using std::inserter;
using std::invalid_argument;
using std::is_sorted;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::set;
using std::size_t;
using std::string;
using std::string_view;
using std::transform;
using std::vector;
using storage::IDataSource;
using storage::Identifier;
using storage::MemorySource;
using types::Converter;
using types::max_decompressed_content_size;

namespace {

using Credentials = Protection::Credentials;
using Names = set<string>;

constexpr Credentials user{"alice", "correct horse battery staple"};

// What text would be stored under.
string name_of(const string& text) {
    return Identifier::of(Converter::bytes_of(text)).to_string();
}

// Stores text, and names it.
string put(const IDataSource& store, const string& text) {
    auto name = name_of(text);

    store.put(Identifier::parse(name), Converter::bytes_of(text));
    return name;
}

// What plaintext encrypts to under key, as text.
string encrypted(const string& plaintext, const vector<byte>& key) {
    const auto cipher =
        IEncryptKey::Aes(key, IEncryptKey::AesMode::Cbc, IEncryptKey::AesPadding::Pkcs7);

    return Converter::text_of(cipher->encrypt(plaintext, {}));
}

// Stores text encrypted under its own hash (BundleSpecification §7.2), and
// names it with that key.
PartPath put_encrypted(const IDataSource& store, const string& text) {
    const auto key = IHasher::Sha256()->digest(Converter::bytes_of(text));
    const auto name = put(store, encrypted(text, key));

    return PartPath::parse(name + "/AES256-CBC/" + Converter::hex_of(key));
}

// text protected by user's password alone (BundleSpecification §6.1).
string protected_by_password(const string& text) {
    const auto key = IHasher::Sha256()->digest(Converter::bytes_of(user.password));

    return encrypted(text, key) + '\0' + "PW-SHA256-AES256-CBC";
}

// A file bundle, or a directory's entry, of one part.
string file_json(const string& part) {
    return R"({"contents": [")" + part + R"("]})";
}

// A directory of entries, as JSON, over the extension named, if one is.
string directory_json(const string& entries, const string& extension = "") {
    const auto extensions = extension.empty() ? "" : "\"" + extension + "\"";

    return R"({"contents": {)" + entries + R"(}, "extensions": [)" + extensions + "]}";
}

// An extended attribute whose value is stored as part, as metadata records it.
string attribute_json(const string& part) {
    return R"("metadata": {"xattrs": {"user.tag": [")" + part + R"("]}})";
}

Names names_of(const NeededObjects::Identifiers& identifiers) {
    Names names;

    transform(identifiers.begin(), identifiers.end(), inserter(names, names.end()),
              [](const auto& identifier) { return identifier.to_string(); });
    return names;
}

NeededObjects needed_by(const Reader::Name& name, const IDataSource::Ptr& store,
                        const optional<Credentials>& credentials = nullopt) {
    return NeededObjects::of(name, store, max_decompressed_content_size, credentials);
}

NeededObjects needed_by(const string& name, const IDataSource::Ptr& store,
                        const optional<Credentials>& credentials = nullopt) {
    return needed_by(Reader::Name(Identifier::parse(name)), store, credentials);
}

// Whether objects are those names name, with none missing.
bool are_only(const NeededObjects& objects, const Names& names) {
    return objects.missing().empty() && names_of(objects.identifiers()) == names;
}

// Whether what is missing is what names name, and nothing is listed as needed.
bool lack_only(const NeededObjects& objects, const Names& names) {
    return objects.identifiers().empty() && names_of(objects.missing()) == names;
}

// Why what name needs cannot be told, or nothing if it can.
string refusal(const string& name, const IDataSource::Ptr& store,
               size_t limit = max_decompressed_content_size) {
    try {
        (void)NeededObjects::of(Identifier::parse(name), store, limit);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

bool contains(const string& text, string_view part) {
    return text.find(part) != string::npos;
}

} // namespace

TEST(NeededObjectsTest, FileNeedsItselfItsPartsAndItsAttributes) {
    const auto store = make_shared<MemorySource>();
    const auto part = put(*store, "a part");
    const auto tag = put(*store, "a tag");
    const auto file =
        put(*store, R"({"contents": [")" + part + R"("], )" + attribute_json(tag) + "}");

    EXPECT_TRUE(are_only(needed_by(file, store), {file, part, tag}));
}

TEST(NeededObjectsTest, DirectoryNeedsWhatEachEntryDoes) {
    const auto store = make_shared<MemorySource>();
    const auto part = put(*store, "a part");
    const auto tag = put(*store, "a file's tag");
    const auto marker_tag = put(*store, "a directory's tag");
    const auto top_tag = put(*store, "the bundle's tag");
    const auto top = put(*store, R"({"contents": {"file": {"contents": [")" + part + R"("], )"
                                     + attribute_json(tag) + R"(}, "folder": {)"
                                     + attribute_json(marker_tag)
                                     + R"(}, "link": {"contents": "file"}}, )"
                                     + attribute_json(top_tag) + "}");

    EXPECT_TRUE(are_only(needed_by(top, store), {top, part, tag, marker_tag, top_tag}));
}

TEST(NeededObjectsTest, ObjectsAreListedOnceInOrder) {
    const auto store = make_shared<MemorySource>();
    const auto shared = file_json(put(*store, "shared"));
    const auto other = file_json(put(*store, "other"));
    const auto top = put(*store, directory_json(R"("a": )" + shared + R"(, "b": )" + other
                                                + R"(, "c": )" + shared));

    const auto needed = needed_by(top, store);
    const auto& identifiers = needed.identifiers();

    EXPECT_EQ(identifiers.size(), 3);
    EXPECT_TRUE(is_sorted(identifiers.begin(), identifiers.end()));
}

TEST(NeededObjectsTest, ExtensionsAreNeededButNotWhatIsHiddenInThem) {
    const auto store = make_shared<MemorySource>();
    const auto kept = put(*store, "kept");
    const auto lowest = put(*store, directory_json(R"("kept": )" + file_json(kept)
                                                   + R"(, "gone": )"
                                                   + file_json(name_of("gone"))));
    const auto middle = put(
        *store, directory_json(R"("changed": )" + file_json(name_of("before")), lowest));
    const auto changed = put(*store, "after");
    const auto top = put(*store, directory_json(R"("gone": null, "changed": )"
                                                    + file_json(changed),
                                                middle));

    EXPECT_TRUE(are_only(needed_by(top, store), {top, middle, lowest, kept, changed}));
}

TEST(NeededObjectsTest, SupersededBundlesAndVersionsAreNotNeeded) {
    const auto store = make_shared<MemorySource>();
    const auto part = put(*store, "a part");
    const auto earlier = name_of("earlier");
    const auto top = put(*store, R"({"contents": {"file": {"contents": [")" + part
                                     + R"("], "versions": [[")" + earlier
                                     + R"("]]}}, "versions": [")" + earlier + R"("]})");

    EXPECT_TRUE(are_only(needed_by(top, store), {top, part}));
}

TEST(NeededObjectsTest, EncryptedObjectsAreNamedAsTheyAreStored) {
    const auto store = make_shared<MemorySource>();
    const auto part = put_encrypted(*store, "a part");
    const auto extension = put_encrypted(
        *store, directory_json(R"("file": )" + file_json(part.to_string())));
    const auto top = put_encrypted(*store, directory_json("", extension.to_string()));

    EXPECT_TRUE(are_only(needed_by(top, store),
                         {top.identifier().to_string(), extension.identifier().to_string(),
                          part.identifier().to_string()}));
}

TEST(NeededObjectsTest, ProtectedBundleIsReadWithItsPassword) {
    const auto store = make_shared<MemorySource>();
    const auto part = put(*store, "a part");
    const auto extension =
        put(*store, protected_by_password(directory_json(R"("file": )" + file_json(part))));
    const auto top = put(*store, protected_by_password(directory_json("", extension)));

    EXPECT_TRUE(are_only(needed_by(top, store, user), {top, extension, part}));
}

TEST(NeededObjectsTest, ProtectedBundleIsRefusedWithoutItsPassword) {
    const auto store = make_shared<MemorySource>();
    const auto top = put(*store, protected_by_password(directory_json("")));
    const auto reason = refusal(top, store);

    EXPECT_TRUE(contains(reason, "password"));
    EXPECT_TRUE(contains(reason, top));
}

TEST(NeededObjectsTest, MissingBundleIsNamed) {
    const auto name = name_of("never stored");

    EXPECT_TRUE(lack_only(needed_by(name, make_shared<MemorySource>()), {name}));
}

TEST(NeededObjectsTest, EveryMissingExtensionIsNamedBeforeAnyPart) {
    const auto store = make_shared<MemorySource>();
    const auto first = name_of("first");
    const auto second = name_of("second");
    const auto top = put(*store, directory_json(R"("file": )" + file_json(name_of("part")),
                                                first + R"(", ")" + second));

    EXPECT_TRUE(lack_only(needed_by(top, store), {first, second}));
}

TEST(NeededObjectsTest, EveryMissingPartIsNamed) {
    const auto store = make_shared<MemorySource>();
    const auto held = put(*store, "held");
    const auto part = name_of("part");
    const auto tag = name_of("tag");
    const auto top = put(*store, directory_json(R"("held": )" + file_json(held)
                                                + R"(, "lacking": {"contents": [")" + part
                                                + R"("], )" + attribute_json(tag) + "}"));

    EXPECT_TRUE(lack_only(needed_by(top, store), {part, tag}));
}

TEST(NeededObjectsTest, MissingEncryptedPartIsNamedWithoutItsKey) {
    const auto store = make_shared<MemorySource>();
    const auto part = put_encrypted(*store, "a part");
    const auto file = put(*store, file_json(part.to_string()));

    ASSERT_TRUE(store->remove(part.identifier()));

    EXPECT_TRUE(lack_only(needed_by(file, store), {part.identifier().to_string()}));
}

TEST(NeededObjectsTest, PartThatCannotBeFollowedIsRefusedWithoutItsKey) {
    const auto store = make_shared<MemorySource>();
    const string key(64, 'b');
    const auto file = put(*store, file_json(name_of("part") + "/DES-CBC/" + key));
    const auto reason = refusal(file, store);

    EXPECT_TRUE(contains(reason, "cipher must be AES256-CBC"));
    EXPECT_TRUE(contains(reason, file));
    EXPECT_FALSE(contains(reason, key));
}

TEST(NeededObjectsTest, BundleOverTheLimitIsRefused) {
    const auto store = make_shared<MemorySource>();
    const auto text = directory_json("");
    const auto top = put(*store, text);

    EXPECT_EQ(refusal(top, store, text.size()), "");
    EXPECT_TRUE(contains(refusal(top, store, text.size() - 1), "holds over"));
}

TEST(NeededObjectsTest, StoreIsRequired) {
    EXPECT_FALSE(refusal(name_of("bundle"), nullptr).empty());
}
