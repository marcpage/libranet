#include <gtest/gtest.h>
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "bundle/Bundle.hpp"
#include "bundle/Layers.hpp"
#include "bundle/PartPath.hpp"
#include "bundle/Protection.hpp"
#include "bundle/Reader.hpp"
#include "crypto/IEncryptKey.hpp"
#include "crypto/IHasher.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "storage/ShunnedContent.hpp"
#include "storage/Zlib.hpp"
#include "types/Converter.hpp"

using bundle::Bundle;
using bundle::Layers;
using bundle::PartPath;
using bundle::Protection;
using bundle::Reader;
using crypto::IEncryptKey;
using crypto::IHasher;
using std::back_inserter;
using std::byte;
using std::get;
using std::get_if;
using std::holds_alternative;
using std::invalid_argument;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using std::transform;
using std::vector;
using storage::IDataSource;
using storage::Identifier;
using storage::MemorySource;
using storage::ShunnedContent;
using storage::Zlib;
using types::Converter;

namespace {

using Credentials = Protection::Credentials;

constexpr auto file_json = R"({"contents": ["sha256/aa", "sha256/bb"]})";

constexpr Credentials user{"alice", "correct horse battery staple"};

// What the Python node made, with its PasswordKey and its PartWriter: a
// directory protected by user's username and password, which names its
// extension, a directory it stored encrypted.
constexpr string_view protected_ciphertext =
    "16511a564b759a9de5ceca6979e61b7782b97b2ad5a70e7653b5b5f11f5021d26d391343d6b754d4"
    "edff824507c842ffead2ebbbeb6bafef63f15d92fc6f7a61c198c833823b06d57238b2994da7cc3e"
    "667f56ed90d23fcca27eeacd1482f37b3fed9486fe2bc40fc777a0e1462edb93eb86f6232b7e8be4"
    "d1c46aa75ffd5a0b5d7d47f3068219feb2cca3bcfa6fdcebd89f5c1b3b6bb149702b8ad51fd82dcc"
    "850726ae2cb69dd3a1ed38a5a3bfb0ed";
constexpr string_view protected_scheme = "PW-ARGON2ID-AES256-CBC";
constexpr string_view extension_id =
    "sha256/d168470c8bb011748937eee21bc56a7864f62aa8fb3f7ca25c28a96e8bdff87d";
constexpr string_view extension_ciphertext =
    "974b64483e1d5ec849bf98c56617caddea98a6c8daecebd1ad0e1c8a1170f8f490fd8dada6980e62"
    "957d6040e26f82bb";

// The bytes that lowercase hex names, as text.
string bytes(string_view hex) {
    constexpr size_t digits_per_byte = 2;
    string data;

    for (size_t start = 0; start < hex.size(); start += digits_per_byte) {
        data.push_back(
            static_cast<char>(Converter::parse_hex(hex.substr(start, digits_per_byte))));
    }

    return data;
}

Identifier identifier_of(const string& text) {
    return Identifier::of(Converter::bytes_of(text));
}

// Stores text as it is, and names it.
Identifier put(const IDataSource& store, const string& text) {
    auto identifier = identifier_of(text);

    store.put(identifier, Converter::bytes_of(text));
    return identifier;
}

// Stores text compressed, and names it.
Identifier put_compressed(const IDataSource& store, const string& text) {
    auto identifier = identifier_of(text);

    store.put(identifier, Zlib::compress(Converter::bytes_of(text), Zlib::max_level));
    return identifier;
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
    const auto identifier = put(store, encrypted(text, key));

    return PartPath::parse(identifier.to_string() + "/AES256-CBC/" + Converter::hex_of(key));
}

// text protected by password alone (BundleSpecification §6.1).
string protected_by(string_view password, const string& text) {
    const auto key = IHasher::Sha256()->digest(Converter::bytes_of(password));

    return encrypted(text, key) + '\0' + "PW-SHA256-AES256-CBC";
}

// What protected_by() gives, protected again.
string protected_twice_by(string_view password, const string& text) {
    const auto once = Zlib::compress(Converter::bytes_of(protected_by(password, text)),
                                     Zlib::max_level);

    return protected_by(password, Converter::text_of(once));
}

// The key path names what is encrypted with.
string key_of(const PartPath& path) {
    const auto text = path.to_string();

    return text.substr(text.rfind('/') + 1);
}

// The path that names what path does, with another key.
PartPath with_another_key(const PartPath& path) {
    const string key(64, 'b');

    return PartPath::parse(path.identifier().to_string() + "/AES256-CBC/" + key);
}

// A directory of one file, at path, that extends what extensions name.
string directory_json(const string& path, const vector<string>& extensions) {
    string names;

    for (const auto& extension : extensions) {
        names += (names.empty() ? "\"" : ", \"") + extension + "\"";
    }

    return R"({"contents": {")" + path + R"(": {"contents": []}}, "extensions": [)" + names + "]}";
}

// What the bundle holds. Throws std::bad_variant_access when some of it is
// missing.
Reader::ContentsPtr contents_of(Reader& reader, const Reader::Name& name,
                                const optional<Credentials>& credentials = nullopt) {
    return get<Reader::ContentsPtr>(reader.read(name, credentials));
}

// The paths of what the directory bundle holds.
vector<string> paths_in(Reader& reader, const Reader::Name& name,
                        const optional<Credentials>& credentials = nullopt) {
    const auto contents = contents_of(reader, name, credentials);
    vector<string> paths;

    for (const auto& [path, entry] : get<Layers::Entries>(*contents)) {
        paths.push_back(path.to_string());
    }

    return paths;
}

// Whether the bundle is a directory of one file, at path.
bool holds_only(Reader& reader, const Reader::Name& name, const string& path,
                const optional<Credentials>& credentials = nullopt) {
    return paths_in(reader, name, credentials) == vector<string>{path};
}

// What is missing of the bundle, or nothing when it is all held.
vector<string> missing_from(Reader& reader, const Reader::Name& name) {
    const auto result = reader.read(name);
    const auto* const missing = get_if<Reader::Missing>(&result);
    vector<string> names;

    if (nullptr != missing) {
        transform(missing->begin(), missing->end(), back_inserter(names),
                  [](const auto& lacked) { return lacked.to_string(); });
    }

    return names;
}

// Why the bundle cannot be read, or nothing if it can.
string refusal(Reader& reader, const Reader::Name& name,
               const optional<Credentials>& credentials = nullopt) {
    try {
        (void)reader.read(name, credentials);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

// Why the bundle cannot be read as it is stored, or nothing if it can.
string stored_refusal(const Reader& reader, const Reader::Name& name,
                      const optional<Credentials>& credentials = nullopt) {
    try {
        (void)reader.read_stored(name, credentials);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

// What the bundle holds as it is stored. Throws invalid_argument when it is
// missing.
Bundle::Contents stored_contents(const Reader& reader, const Reader::Name& name,
                                 const optional<Credentials>& credentials = nullopt) {
    const auto bundle = reader.read_stored(name, credentials);

    if (!bundle) {
        throw invalid_argument("The bundle is missing");
    }

    return bundle->contents();
}

// Whether the bundle, as it is stored, is a directory of one file, at path,
// that extends what extensions name.
bool is_stored_as(const Reader& reader, const Reader::Name& name, const string& path,
                  const vector<string>& extensions,
                  const optional<Credentials>& credentials = nullopt) {
    const auto contents = stored_contents(reader, name, credentials);
    const auto* const directory = get_if<Bundle::Directory>(&contents);

    return nullptr != directory && directory->extensions == extensions
           && directory->entries.size() == 1
           && directory->entries.begin()->first.to_string() == path;
}

// Why a bundle of text cannot be read, or nothing if it can.
string refusal_of(const string& text) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});

    return refusal(reader, put(*store, text));
}

bool contains(const string& text, const string& part) {
    return text.find(part) != string::npos;
}

} // namespace

TEST(ReaderTest, FileBundle) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});

    const auto contents = contents_of(reader, put(*store, file_json));

    EXPECT_EQ(get<Bundle::File>(*contents).parts(),
              (Bundle::CasPaths{"sha256/aa", "sha256/bb"}));
}

TEST(ReaderTest, BundleStoredCompressed) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});

    const auto contents = contents_of(reader, put_compressed(*store, file_json));

    EXPECT_TRUE(holds_alternative<Bundle::File>(*contents));
}

TEST(ReaderTest, DirectoryWithItsExtensions) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto lowest = put_compressed(*store, directory_json("lowest", {}));
    const auto middle = put(*store, directory_json("middle", {lowest.to_string()}));
    const auto top = put(*store, directory_json("top", {middle.to_string()}));

    EXPECT_EQ(paths_in(reader, top), (vector<string>{"lowest", "middle", "top"}));
}

TEST(ReaderTest, PasswordProtectedBundleIsToldApart) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto text = string("\xFF\0PW-SHA256-AES256-CBC", 22);

    const auto contents = contents_of(reader, put(*store, text));

    EXPECT_TRUE(holds_alternative<Bundle::PasswordProtected>(*contents));
}

TEST(ReaderTest, MissingBundleIsNamedUntilItIsStored) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto identifier = identifier_of(file_json);

    EXPECT_EQ(missing_from(reader, identifier), vector<string>{identifier.to_string()});

    put(*store, file_json);

    EXPECT_TRUE(missing_from(reader, identifier).empty());
}

TEST(ReaderTest, EveryMissingExtensionIsNamedAtOnce) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto first_json = directory_json("first", {});
    const auto second_json = directory_json("second", {});
    const auto first = identifier_of(first_json).to_string();
    const auto second = identifier_of(second_json).to_string();
    const auto held = put(*store, directory_json("held", {second})).to_string();
    const auto top = put(*store, directory_json("top", {first, held}));

    EXPECT_EQ(missing_from(reader, top), (vector<string>{first, second}));

    put(*store, first_json);

    EXPECT_EQ(missing_from(reader, top), vector<string>{second});

    put(*store, second_json);

    EXPECT_EQ(paths_in(reader, top),
              (vector<string>{"first", "held", "second", "top"}));
}

TEST(ReaderTest, WhatIsNoFileOrDirectoryIsRefused) {
    const string reason = "Neither a file nor a directory bundle: sha256/";

    EXPECT_TRUE(contains(refusal_of(R"({"contents": "elsewhere"})"), reason));
    EXPECT_TRUE(contains(refusal_of("{}"), reason));
    EXPECT_TRUE(contains(refusal_of(R"({"contents": "{}", "signature": ""})"), reason));
}

TEST(ReaderTest, WhatIsNotABundleIsRefused) {
    const string text = "not a bundle";
    const auto reason = refusal_of(text);

    EXPECT_TRUE(contains(reason, "must be JSON"));
    EXPECT_TRUE(contains(reason, identifier_of(text).to_string()));
}

TEST(ReaderTest, ExtensionThatIsNotABundleIsNamed) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto extension = put(*store, "not a bundle").to_string();
    const auto top = put(*store, directory_json("top", {extension}));

    EXPECT_TRUE(contains(refusal(reader, top), extension));
}

TEST(ReaderTest, ExtensionThatCannotBeFollowedIsRefused) {
    EXPECT_TRUE(contains(refusal_of(directory_json("top", {"sha256/aa"})), "not hex digits"));
    EXPECT_TRUE(contains(refusal_of(directory_json("top", {"sha256"})), "{algorithm}/{hash}"));
}

TEST(ReaderTest, EncryptedExtensionIsReadWithItsKey) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto extension = put_encrypted(*store, directory_json("extension", {}));
    const auto top = put(*store, directory_json("top", {extension.to_string()}));

    EXPECT_EQ(paths_in(reader, top), (vector<string>{"extension", "top"}));
}

TEST(ReaderTest, MissingEncryptedExtensionIsNamedWithoutItsKey) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto extension = put_encrypted(*store, directory_json("extension", {}));
    const auto top = put(*store, directory_json("top", {extension.to_string()}));

    ASSERT_TRUE(store->remove(extension.identifier()));

    EXPECT_EQ(missing_from(reader, top),
              vector<string>{extension.identifier().to_string()});
}

TEST(ReaderTest, EncryptedExtensionIsRefusedUnderAnotherKey) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto extension = with_another_key(put_encrypted(*store, directory_json("one", {})));
    const auto top = put(*store, directory_json("top", {extension.to_string()}));

    const auto reason = refusal(reader, top);

    EXPECT_TRUE(contains(reason, extension.identifier().to_string()));
    EXPECT_FALSE(contains(reason, key_of(extension)));
}

TEST(ReaderTest, ExtensionUnderACipherTheNodeLacksIsRefusedWithoutItsKey) {
    const string key(64, 'b');
    const auto path = identifier_of("ciphertext").to_string() + "/DES-CBC/" + key;

    const auto reason = refusal_of(directory_json("top", {path}));

    EXPECT_TRUE(contains(reason, "cipher must be AES256-CBC"));
    EXPECT_FALSE(contains(reason, key));
}

TEST(ReaderTest, PathNamesWhatItIsStoredAs) {
    const MemorySource store;
    const auto plain = identifier_of(file_json).to_string();
    const auto encrypted = put_encrypted(store, file_json);

    EXPECT_TRUE(holds_alternative<Identifier>(Reader::parse_name(plain)));
    EXPECT_EQ(Reader::identifier_of(Reader::parse_name(plain)).to_string(), plain);
    EXPECT_EQ(get<PartPath>(Reader::parse_name(encrypted.to_string())).to_string(),
              encrypted.to_string());
    EXPECT_THROW((void)Reader::parse_name("sha256"), invalid_argument);
}

TEST(ReaderTest, BundleIsStoredAsItsIdentifierWhetherOrNotItIsEncrypted) {
    const MemorySource store;
    const auto plain = put(store, file_json);
    const auto path = put_encrypted(store, file_json);

    EXPECT_EQ(Reader::identifier_of(plain).to_string(), plain.to_string());
    EXPECT_EQ(Reader::identifier_of(path).to_string(), path.identifier().to_string());
}

TEST(ReaderTest, EncryptedBundleIsReadWithItsKey) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});

    EXPECT_TRUE(holds_only(reader, put_encrypted(*store, directory_json("top", {})), "top"));
}

TEST(ReaderTest, MissingEncryptedBundleIsNamedWithoutItsKey) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto path = put_encrypted(*store, file_json);

    ASSERT_TRUE(store->remove(path.identifier()));

    EXPECT_EQ(missing_from(reader, path),
              vector<string>{path.identifier().to_string()});
}

// Though it was read with its key, and is cached.
TEST(ReaderTest, EncryptedBundleIsReadOnlyWithItsKey) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto path = put_encrypted(*store, file_json);
    const auto wrong = with_another_key(path);

    (void)contents_of(reader, path);

    const auto reason = refusal(reader, wrong);

    EXPECT_TRUE(contains(reason, path.identifier().to_string()));
    EXPECT_FALSE(contains(reason, key_of(wrong)));
    EXPECT_TRUE(contains(refusal(reader, path.identifier()), "must be JSON"));
}

TEST(ReaderTest, EncryptedBundleOverTheLimitIsRefused) {
    const auto store = make_shared<MemorySource>();
    const auto text = string(file_json);
    const auto path = put_encrypted(*store, text);
    Reader::Limits exact;
    Reader::Limits short_by_one;

    exact.max_bundle_bytes = text.size();
    short_by_one.max_bundle_bytes = text.size() - 1;

    Reader roomy(store, exact);
    Reader cramped(store, short_by_one);

    EXPECT_EQ(refusal(roomy, path), "");
    EXPECT_TRUE(contains(refusal(cramped, path), "holds over 39 bytes"));
}

TEST(ReaderTest, OpensWhatThePythonNodeProtected) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto top = put(*store, bytes(protected_ciphertext) + '\0'
                                     + string(protected_scheme));

    store->put(Identifier::parse(extension_id), Converter::bytes_of(bytes(extension_ciphertext)));

    EXPECT_EQ(paths_in(reader, top, user), (vector<string>{"beneath", "top"}));
}

TEST(ReaderTest, PasswordOpensExtensionsToo) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto extension =
        put(*store, protected_by(user.password, directory_json("extension", {})));
    const auto top = put(
        *store, protected_by(user.password, directory_json("top", {extension.to_string()})));

    EXPECT_EQ(paths_in(reader, top, user), (vector<string>{"extension", "top"}));
}

TEST(ReaderTest, BundleWithNoPasswordIsReadWhenGivenOne) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});

    EXPECT_TRUE(holds_only(reader, put(*store, directory_json("top", {})), "top", user));
}

// Though it was opened, and is cached.
TEST(ReaderTest, ProtectedBundleIsOpenedOnlyWithItsPassword) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const Credentials right{"ab", "cd"};
    const Credentials wrong{"ab", "wrong password"};
    // The same text as the right ones, run together.
    const Credentials divided_otherwise{"a", "bcd"};
    const auto identifier = put(*store, protected_by(right.password, directory_json("top", {})));

    EXPECT_TRUE(holds_only(reader, identifier, "top", right));

    const auto reason = refusal(reader, identifier, wrong);

    EXPECT_TRUE(contains(reason, "does not open"));
    EXPECT_TRUE(contains(reason, identifier.to_string()));
    EXPECT_FALSE(contains(reason, string(wrong.password)));
    EXPECT_TRUE(contains(refusal(reader, identifier, divided_otherwise), "does not open"));
    EXPECT_TRUE(holds_alternative<Bundle::PasswordProtected>(
        *contents_of(reader, identifier)));
}

// Were it called protected, a client would be asked again for the password it
// gave.
TEST(ReaderTest, BundleProtectedTwiceIsRefused) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto twice = put(*store, protected_twice_by(user.password, file_json));

    EXPECT_TRUE(contains(refusal(reader, twice, user), "Neither a file nor a directory bundle"));
}

// So that a costly key is not derived again for each file read from it.
TEST(ReaderTest, ProtectedBundleOpenedIsKept) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto identifier = put(*store, protected_by(user.password, file_json));
    const auto contents = contents_of(reader, identifier, user);

    ASSERT_TRUE(holds_alternative<Bundle::File>(*contents));
    ASSERT_TRUE(store->remove(identifier));

    EXPECT_EQ(contents_of(reader, identifier, user), contents);
}

TEST(ReaderTest, WhatDoesNotMatchItsAddressIsRefused) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto identifier = identifier_of(file_json);

    store->put(identifier, Converter::bytes_of("{\"contents\": []}"));

    EXPECT_TRUE(contains(refusal(reader, identifier), "does not match its address"));
}

TEST(ReaderTest, BundleOverTheLimitIsRefused) {
    const auto store = make_shared<MemorySource>();
    const auto text = string(file_json);
    Reader::Limits exact;
    Reader::Limits short_by_one;

    exact.max_bundle_bytes = text.size();
    short_by_one.max_bundle_bytes = text.size() - 1;

    Reader roomy(store, exact);
    Reader cramped(store, short_by_one);

    const auto identifier = put(*store, text);

    EXPECT_EQ(refusal(roomy, identifier), "");
    EXPECT_TRUE(contains(refusal(cramped, identifier), "holds over 39 bytes"));

    put_compressed(*store, text);

    // Another reader, as the first has it cached.
    Reader roomy_again(store, exact);

    EXPECT_EQ(refusal(roomy_again, identifier), "");
    EXPECT_TRUE(contains(refusal(cramped, identifier), "holds over 39 bytes"));
}

TEST(ReaderTest, BundleReadIsKept) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto extension = put(*store, directory_json("extension", {}));
    const auto top = put(*store, directory_json("top", {extension.to_string()}));
    const auto contents = contents_of(reader, top);

    ASSERT_TRUE(store->remove(top));
    ASSERT_TRUE(store->remove(extension));

    EXPECT_EQ(contents_of(reader, top), contents);
    // Read only as part of another.
    EXPECT_FALSE(missing_from(reader, extension).empty());
}

// What is kept of it is no longer given, though the store still holds it all.
TEST(ReaderTest, ShunnedBundleIsMissingThoughItIsKept) {
    const auto store = make_shared<MemorySource>();
    const auto shunned = make_shared<ShunnedContent>();
    Reader reader(store, {}, shunned);
    const auto bundle = put(*store, file_json);

    EXPECT_TRUE(missing_from(reader, bundle).empty());

    shunned->shun(bundle);

    EXPECT_EQ(missing_from(reader, bundle), vector<string>{bundle.to_string()});
}

TEST(ReaderTest, ShunnedExtensionIsMissingThoughItIsKept) {
    const auto store = make_shared<MemorySource>();
    const auto shunned = make_shared<ShunnedContent>();
    Reader reader(store, {}, shunned);
    const auto lowest = put(*store, directory_json("lowest", {}));
    const auto middle = put(*store, directory_json("middle", {lowest.to_string()}));
    const auto top = put(*store, directory_json("top", {middle.to_string()}));

    EXPECT_TRUE(missing_from(reader, top).empty());

    shunned->shun(lowest);

    EXPECT_EQ(missing_from(reader, top), vector<string>{lowest.to_string()});
}

// So that no one waits for the others, without which it cannot be read either.
TEST(ReaderTest, OnlyWhatIsShunnedIsNamedWhenMoreIsMissing) {
    const auto store = make_shared<MemorySource>();
    const auto unheld = identifier_of(directory_json("unheld", {}));
    const auto extension = put(*store, directory_json("extension", {}));
    Reader reader(store, {}, make_shared<ShunnedContent>(vector{extension}));
    const auto top =
        put(*store, directory_json("top", {unheld.to_string(), extension.to_string()}));

    EXPECT_EQ(missing_from(reader, top), vector<string>{extension.to_string()});
}

TEST(ReaderTest, BundleReadLongestAgoIsLetGo) {
    const auto store = make_shared<MemorySource>();
    Reader::Limits limits;
    limits.max_cached_bundles = 2;
    Reader reader(store, limits);
    const auto first = put(*store, directory_json("first", {}));
    const auto second = put(*store, directory_json("second", {}));
    const auto third = put(*store, directory_json("third", {}));

    (void)contents_of(reader, first);
    (void)contents_of(reader, second);
    (void)contents_of(reader, first);
    (void)contents_of(reader, third);

    ASSERT_TRUE(store->remove(first));
    ASSERT_TRUE(store->remove(second));
    ASSERT_TRUE(store->remove(third));

    EXPECT_TRUE(missing_from(reader, first).empty());
    EXPECT_FALSE(missing_from(reader, second).empty());
    EXPECT_TRUE(missing_from(reader, third).empty());
}

TEST(ReaderTest, StoredDirectoryListsWhatItNames) {
    const auto store = make_shared<MemorySource>();
    const Reader reader(store, {});
    const auto top = put(*store, R"({"contents": {"changed": {"contents": []}, "gone": null},
                                     "versions": ["sha256/aa"],
                                     "extensions": ["sha256/bb", "sha256/cc"]})");

    const auto directory = get<Bundle::Directory>(stored_contents(reader, top));

    ASSERT_EQ(directory.entries.size(), 2);
    EXPECT_TRUE(directory.entries.begin()->second.has_value());
    EXPECT_FALSE(directory.entries.rbegin()->second.has_value());
    EXPECT_EQ(directory.versions, Bundle::CasPaths{"sha256/aa"});
    EXPECT_EQ(directory.extensions, (Bundle::CasPaths{"sha256/bb", "sha256/cc"}));
}

// Though it was read with its extension overlaid, and is cached.
TEST(ReaderTest, StoredDirectoryIsWithoutItsExtensionsEntries) {
    const auto store = make_shared<MemorySource>();
    Reader reader(store, {});
    const auto extension = put(*store, directory_json("extension", {})).to_string();
    const auto top = put(*store, directory_json("top", {extension}));

    ASSERT_EQ(paths_in(reader, top), (vector<string>{"extension", "top"}));

    EXPECT_TRUE(is_stored_as(reader, top, "top", {extension}));
}

TEST(ReaderTest, StoredFileBundle) {
    const auto store = make_shared<MemorySource>();
    const Reader reader(store, {});

    const auto contents = stored_contents(reader, put_compressed(*store, file_json));

    EXPECT_EQ(get<Bundle::File>(contents).parts(),
              (Bundle::CasPaths{"sha256/aa", "sha256/bb"}));
}

TEST(ReaderTest, StoredBundleIsNoneUntilItIsHeld) {
    const auto store = make_shared<MemorySource>();
    const Reader reader(store, {});
    const auto identifier = identifier_of(file_json);

    EXPECT_FALSE(reader.read_stored(identifier).has_value());

    put(*store, file_json);

    EXPECT_TRUE(reader.read_stored(identifier).has_value());
}

TEST(ReaderTest, StoredBundleIsOpenedWithItsPassword) {
    const auto store = make_shared<MemorySource>();
    const Reader reader(store, {});
    const Credentials wrong{"alice", "wrong password"};
    const auto top =
        put(*store, protected_by(user.password, directory_json("top", {"sha256/aa"})));

    EXPECT_TRUE(is_stored_as(reader, top, "top", {"sha256/aa"}, user));
    EXPECT_TRUE(contains(stored_refusal(reader, top, wrong), "does not open"));
    EXPECT_TRUE(holds_alternative<Bundle::PasswordProtected>(stored_contents(reader, top)));
}

TEST(ReaderTest, StoredBundleIsReadWithItsKey) {
    const auto store = make_shared<MemorySource>();
    const Reader reader(store, {});
    const auto path = put_encrypted(*store, directory_json("top", {"sha256/aa"}));

    EXPECT_TRUE(is_stored_as(reader, path, "top", {"sha256/aa"}));
}

TEST(ReaderTest, StoredBundleThatIsNoFileOrDirectoryIsRefused) {
    const auto store = make_shared<MemorySource>();
    const Reader reader(store, {});
    const string reason = "Neither a file nor a directory bundle: sha256/";
    const auto link = put(*store, R"({"contents": "elsewhere"})");
    const auto twice = put(*store, protected_twice_by(user.password, file_json));

    EXPECT_TRUE(contains(stored_refusal(reader, link), reason));
    EXPECT_TRUE(contains(stored_refusal(reader, twice, user), reason));
}

TEST(ReaderTest, NeedsAStoreAndRoom) {
    const auto store = make_shared<MemorySource>();
    Reader::Limits no_bytes;
    Reader::Limits no_bundles;

    no_bytes.max_bundle_bytes = 0;
    no_bundles.max_cached_bundles = 0;

    EXPECT_THROW(Reader(nullptr, {}), invalid_argument);
    EXPECT_THROW(Reader(store, no_bytes), invalid_argument);
    EXPECT_THROW(Reader(store, no_bundles), invalid_argument);
}

// Each thread reads two bundles by turns where only one is cached, so that
// they are cached, found, and let go of at once, which ThreadSanitizer checks.
TEST(ReaderTest, ThreadsReadAtOnce) {
    constexpr size_t thread_count = 8;
    constexpr size_t read_count = 100;
    const auto store = make_shared<MemorySource>();
    Reader::Limits limits;
    limits.max_cached_bundles = 1;
    Reader reader(store, limits);
    const auto first = put(*store, directory_json("first", {}));
    const auto second = put(*store, directory_json("second", {}));
    vector<size_t> right(thread_count);
    vector<std::thread> threads;

    threads.reserve(thread_count);

    for (size_t index = 0; index < thread_count; ++index) {
        threads.emplace_back([&, index] {
            for (size_t round = 0; round < read_count; ++round) {
                if (holds_only(reader, first, "first") && holds_only(reader, second, "second")) {
                    ++right.at(index);
                }
            }
        });
    }

    for (auto& thread : threads) {
        thread.join();
    }

    EXPECT_EQ(right, vector<size_t>(thread_count, read_count));
}
