#include <gtest/gtest.h>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "bundle/SignedBundle.hpp"
#include "crypto/IMultiKey.hpp"
#include "crypto/ISignKey.hpp"
#include "crypto/Pem.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "storage/Zlib.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using bundle::SignedBundle;
using crypto::IMultiKey;
using crypto::ISignKey;
using crypto::Pem;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::pair;
using std::runtime_error;
using std::string;
using std::string_view;
using storage::Identifier;
using storage::MemorySource;
using storage::Zlib;
using types::Converter;
using types::Json;

namespace {

// Bundles the Python node signed, with its SignedBundle, and the public keys
// of their signers: a person's RSA key of 2048 bits, a node's Ed25519 key, and
// an RSA key a bit too short to be a person's.
constexpr string_view person_pem =
    "-----BEGIN PUBLIC KEY-----\n"
    "MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAyslIma0rJpjwdOsgV9/2\n"
    "bUK8mg9gwhqAujHmbT3Nn34tTWC9CuWuX/xbxv2p9GTs15jdaTFteNLSqjkN0G4w\n"
    "BeS0kjM9jeFT1vlYP1TMS0ORpl4T/gaqoZoag9822CpmVwFgTfgZzfpKDyWEGuE8\n"
    "M4g+Npj7L1fAh1PcIj+agQVPte4jCkOktcLbIAOWa0Z1ksRIDSfEFqCLyq+9NTE0\n"
    "31j3zQLVtfPj5mfOwFvPvJ0QtAeCmqzAqwzwz5kDl6MVR3l/HyFzg9KXaIGdt0gZ\n"
    "qmm+DRnkkGHBHxtMdaFhX0j/GJZqe+Ovob3AVNOLE2co05ZP3U3kAgIhrAY0iYvG\n"
    "vQIDAQAB\n"
    "-----END PUBLIC KEY-----\n";
constexpr string_view person_bundle =
    R"({"algorithm":"sha256","contents":"{\"name\": \"Zo\u00eb \ud83c\udfac\"}","hash)"
    R"(":"6f4dbc293d03f4d9cb56b2acbb57f6a257fcab8c2017f23260e8e629813c1f41","signatur)"
    R"(e":"ok20VUkPfZvHFsJUWisc91uksFh5RS9aRZ4WzcSmG5PCKYnjp1Ot5kI5HDNHSLHHqrtT0RcM9a)"
    R"(8kR8ZL7oPUZ7BZ+RHEE/cIv1amHGIVlbgHmmnN4+HW8uzOqyb1Rauw5BjaxL2ovZmAU16DE0QcLxW3)"
    R"(fZrN4ChYxoWYyRVmx+xx+yGGODR3XRKtlJ4eupacHj7hA+X/W1ceBggOL2fmxR0ghgCHPJd3OoJuYq)"
    R"(ZtqRX1Ww2nDo/onUhwoB0MdshOOBVK98OpX1Ko9WjNlotM0nBQo8t4uYlIkCsZG9bL4jodSd1ZwKHZ)"
    R"(gLeBuMF9SjqEjSbGBcME9eJBnODnQ86OUA==","signer":"sha256/bd24a0a884d67669d88a5af)"
    R"(d173693ead901e584d98658ef1e38f1f39c215a31"})";
constexpr string_view person_contents = "{\"name\": \"Zo\u00eb \U0001f3ac\"}";

constexpr string_view node_pem =
    "-----BEGIN PUBLIC KEY-----\n"
    "MCowBQYDK2VwAyEAYQYFCtB91gRHwACq2bONn3O5f0ScdTXuHV0AEWY5phU=\n"
    "-----END PUBLIC KEY-----\n";
constexpr string_view node_bundle =
    R"({"algorithm":"sha256","contents":"{\"version\": 1}","hash":"c3aa9744214caf6eb9)"
    R"(93d6f88f3f1dda3e4e60d59f712b6463c4ce2c4b00dfa1","signature":"xc90JMLSlflhKUqoJ)"
    R"(hgekUk9KLDUm/2LXxgAeqwNSuW16zB4/sD59OtBlQ4vVo2+8nXcP/jntnMV0euXUx9NDA==","sign)"
    R"(er":"sha256/16287963972a40f4e17292e62759fef55fc7e979f6aa88f45c395e3d811b06d3"})";
constexpr string_view node_id =
    "sha256/16287963972a40f4e17292e62759fef55fc7e979f6aa88f45c395e3d811b06d3";
constexpr string_view node_contents = R"({"version": 1})";

constexpr string_view short_key_pem =
    "-----BEGIN PUBLIC KEY-----\n"
    "MIIBITANBgkqhkiG9w0BAQEFAAOCAQ4AMIIBCQKCAQBMP612N2lGece5Xnfj3+4P\n"
    "2CAWCb0VT9fWAUYNdDZmFXL4HFla5V6T69lw2DAhBASgwHX8GhMYUJNV/r7Pa34P\n"
    "YtPNaNeQJSQmaHAdWnGDHNqRoIuP3QYa/Wvf1VhxETl1vQZeFI8qWKRlTwjCg084\n"
    "OcQJzCtRNbGDyySqyBRw6vHHRmT3hVQbec3/+kf3o+EJwNsZEdRbnExMgM8aof9F\n"
    "Unj/ndR86i76BdWYDt+pQAqcNrFyG0n5yMmqvSubC5BuGFxbFoOK4ZQOiCMgyccL\n"
    "FW1KUWtIGVuQQMlMW0+bJyEhqhN+nmGrWGtfjMEZTtddRc1GHIMZ4KB4sOgzRxy7\n"
    "AgMBAAE=\n"
    "-----END PUBLIC KEY-----\n";
constexpr string_view short_key_bundle =
    R"({"algorithm":"sha256","contents":"{\"version\": 1}","hash":"c3aa9744214caf6eb9)"
    R"(93d6f88f3f1dda3e4e60d59f712b6463c4ce2c4b00dfa1","signature":"JXVeCcNwdh2Uf4EW1)"
    R"(SRLSjg5TYJCk3V2TLcwLXfn0Qa/T02GpMZqOTx1AwPtEytX8xXGL63UZWaIZhpyiXu+yQfrrg9CKDD)"
    R"(4LaCVqFAq7AguNhZrWmh0QbEYxv/AGpTM2ZT9LOsGowHuMQQWJ1HFqeCyLhGZ0xKBYRia/NoZOf7Jy)"
    R"(XYXIO/5Jh0d2qnP3DBNDL/lm0JkonnS/o9JtGvvFlEadgXhrq7xDe+4YlMsTMXhAX4DTXUUZp/c7IW)"
    R"(pno6JrDbpOE1kx8ma2cFa1R7nMv/4d2gArEaXJMjCpiusqw21Q36kcqaasBWve7qG+XHxhGD/LPXO6)"
    R"(xHhliAJAzxOGQ==","signer":"sha256/5c8b04cc7ef2bdf05badd45eb33e4c124550215294ff)"
    R"(78521475e4e086deb291"})";

// An X25519 public key: the same size as an Ed25519 one, for key agreement.
constexpr string_view x25519_pem =
    "-----BEGIN PUBLIC KEY-----\n"
    "MCowBQYDK2VuAyEAj0DFrbaPJWJK5bIU6nZ6bslNgp09e14a0bpvPiE4KF8=\n"
    "-----END PUBLIC KEY-----\n";

// The Ed25519 public key that is the point of order 1, under which the
// signature after it, that point and a zero, verifies for anything.
constexpr string_view small_order_pem =
    "-----BEGIN PUBLIC KEY-----\n"
    "MCowBQYDK2VwAyEAAQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\n"
    "-----END PUBLIC KEY-----\n";
constexpr string_view small_order_signature =
    "AQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA==";

// Puts text in store as content, and gives its identifier.
Identifier put(const MemorySource& store, string_view text) {
    const auto content = Converter::bytes_of(text);
    const auto identifier = Identifier::of(content);

    store.put(identifier, content);
    return identifier;
}

// What bundle holds, checked under pem, the one key in the store.
optional<string> contents_under(string_view bundle, string_view pem) {
    const MemorySource store;

    (void)put(store, pem);
    return SignedBundle::parse(bundle).contents(store);
}

// The node's bundle, with value as its field key.
string node_bundle_with(const string& key, const Json& value) {
    auto bundle = Json::parse(node_bundle);

    bundle[key] = value;
    return bundle.to_string();
}

// A bundle of the node's contents that pem's key is said to have signed.
string signed_by(string_view pem, string_view signature) {
    auto bundle = Json::parse(node_bundle);

    bundle["signer"] = Identifier::of(Converter::bytes_of(pem)).to_string();
    bundle["signature"] = string(signature);
    return bundle.to_string();
}

// Whether SignedBundle::parse() turns down data, giving reason among its why.
bool refused(string_view data, const string& reason) {
    try {
        (void)SignedBundle::parse(data);
    } catch (const invalid_argument& error) {
        return string(error.what()).find(reason) != string::npos;
    }

    return false;
}

// Whether bundle does not check under pem, giving reason among its why.
bool unverified(string_view bundle, string_view pem, const string& reason) {
    try {
        (void)contents_under(bundle, pem);
    } catch (const SignedBundle::Unverified& error) {
        return string(error.what()).find(reason) != string::npos;
    }

    return false;
}

// What a reader makes of text signed with key, once it is written, and read
// under the key's public half.
optional<string> read_back(const string& text, const ISignKey& key) {
    return contents_under(SignedBundle::sign(text, key).to_string(), key.public_pem());
}

} // namespace

TEST(SignedBundleTest, ChecksWhatAPersonSigned) {
    EXPECT_EQ(contents_under(person_bundle, person_pem), person_contents);
}

TEST(SignedBundleTest, ChecksWhatANodeSigned) {
    EXPECT_EQ(contents_under(node_bundle, node_pem), node_contents);
}

TEST(SignedBundleTest, NamesItsSigner) {
    EXPECT_EQ(SignedBundle::parse(node_bundle).signer().to_string(), node_id);
}

TEST(SignedBundleTest, SignerWhoseKeyIsNotHeldGivesNothing) {
    EXPECT_EQ(contents_under(node_bundle, person_pem), nullopt);
}

TEST(SignedBundleTest, KeyMayBeStoredCompressed) {
    const MemorySource store;

    store.put(Identifier::parse(node_id),
              Zlib::compress(Converter::bytes_of(node_pem), Zlib::max_level));

    EXPECT_EQ(SignedBundle::parse(node_bundle).contents(store), node_contents);
}

TEST(SignedBundleTest, WhatIsNotASignedBundleIsRefused) {
    const string reason = "object with a \"signature\"";

    EXPECT_TRUE(refused("[]", reason));
    EXPECT_TRUE(refused("{}", reason));
    EXPECT_TRUE(refused("\"signature\"", reason));
    EXPECT_TRUE(refused("\xff", "UTF-8"));
    EXPECT_THROW((void)SignedBundle::parse("signature"), invalid_argument);
    EXPECT_THROW((void)SignedBundle::parse(""), invalid_argument);
}

TEST(SignedBundleTest, EachFieldMustBeAString) {
    for (const string key : {"algorithm", "contents", "hash", "signature", "signer"}) {
        const auto reason = "\"" + key + "\" must be a string";
        auto without = Json::parse(node_bundle).object();

        EXPECT_TRUE(refused(node_bundle_with(key, 1), reason));
        EXPECT_TRUE(refused(node_bundle_with(key, nullptr), reason));

        without.erase(key);
        EXPECT_TRUE(refused(Json(without).to_string(), "\"" + key + "\""));
    }
}

TEST(SignedBundleTest, BadFieldsAreRefused) {
    EXPECT_TRUE(refused(node_bundle_with("algorithm", "sha512"), "not sha512"));
    EXPECT_TRUE(refused(node_bundle_with("signature", "?"), "must be base64"));
    EXPECT_TRUE(refused(node_bundle_with("signer", ""), "path of a key"));
    EXPECT_TRUE(refused(node_bundle_with("signer", "sha256/00"), "path of a key"));
    EXPECT_TRUE(refused(node_bundle_with("signer", string(node_id) + "/more"),
                        "path of a key"));
}

TEST(SignedBundleTest, HashMustBeOfTheContents) {
    const string reason = "not the hash of its \"contents\"";

    EXPECT_TRUE(unverified(node_bundle_with("contents", R"({"version": 2})"), node_pem, reason));
    EXPECT_TRUE(unverified(node_bundle_with("hash", ""), node_pem, reason));
    // Before its signer's key is asked for.
    EXPECT_TRUE(unverified(node_bundle_with("hash", ""), person_pem, reason));
}

TEST(SignedBundleTest, SignatureMustBeOfTheContents) {
    const string reason = "does not verify";
    const string other = R"({"version": 2})";
    const auto other_hash = Identifier::of(Converter::bytes_of(other)).hash();

    for (const auto& [bundle, pem] :
         {pair(person_bundle, person_pem), pair(node_bundle, node_pem)}) {
        auto changed = Json::parse(bundle);

        changed["contents"] = other;
        changed["hash"] = other_hash;
        EXPECT_TRUE(unverified(changed.to_string(), pem, reason));
        EXPECT_TRUE(unverified(signed_by(pem, ""), pem, reason));
    }

    // Signed, but by another.
    const auto person_signature = Json::parse(person_bundle).at("signature").string();

    EXPECT_TRUE(unverified(signed_by(node_pem, person_signature), node_pem, reason));
}

TEST(SignedBundleTest, SignerMustBeAKeyThatMaySign) {
    const string reason = "is no key that may sign";
    const auto private_pem = ISignKey::Ed25519()->private_pem();
    const auto pkcs1_pem = Pem::wrap("RSA PUBLIC KEY", "");

    EXPECT_TRUE(unverified(short_key_bundle, short_key_pem, "under 2048 bits"));
    EXPECT_TRUE(unverified(signed_by(small_order_pem, small_order_signature), small_order_pem,
                           "small order"));
    EXPECT_TRUE(unverified(signed_by(x25519_pem, ""), x25519_pem, reason));
    EXPECT_TRUE(unverified(signed_by("not a key", ""), "not a key", reason));
    EXPECT_TRUE(unverified(signed_by(private_pem, ""), private_pem, "labeled PRIVATE KEY"));
    EXPECT_TRUE(unverified(signed_by(pkcs1_pem, ""), pkcs1_pem, "labeled RSA PUBLIC KEY"));
}

TEST(SignedBundleTest, KeyHeldMustBeTheSigners) {
    const MemorySource store;

    store.put(Identifier::parse(node_id), Converter::bytes_of(person_pem));

    EXPECT_THROW((void)SignedBundle::parse(node_bundle).contents(store),
                 SignedBundle::Unverified);
}

TEST(SignedBundleTest, IsWrittenAsThePythonNodeWritesIt) {
    EXPECT_EQ(SignedBundle::parse(person_bundle).to_string(), person_bundle);
    EXPECT_EQ(SignedBundle::parse(node_bundle).to_string(), node_bundle);
}

TEST(SignedBundleTest, SignsAsAPerson) {
    constexpr auto bits = 2'048;
    const auto key = IMultiKey::Rsa(bits)->RsaPssSha256();

    EXPECT_EQ(read_back(string(person_contents), *key), person_contents);
}

TEST(SignedBundleTest, SignsAsANode) {
    EXPECT_EQ(read_back(string(node_contents), *ISignKey::Ed25519()), node_contents);
}

TEST(SignedBundleTest, SignerIsTheIdOfTheKeyThatSigned) {
    const auto key = ISignKey::Ed25519();

    EXPECT_EQ(SignedBundle::sign("{}", *key).signer(),
              Identifier::of(Converter::bytes_of(key->public_pem())));
}

TEST(SignedBundleTest, OnlyUtf8IsSigned) {
    EXPECT_THROW((void)SignedBundle::sign("\xff", *ISignKey::Ed25519()), invalid_argument);
}

TEST(SignedBundleTest, PublicKeySignsNothing) {
    EXPECT_THROW((void)SignedBundle::sign("{}", *ISignKey::from_pem(person_pem)), runtime_error);
}
