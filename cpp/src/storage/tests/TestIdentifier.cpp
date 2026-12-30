#include <gtest/gtest.h>
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "logger/Logger.hpp"
#include "storage/Identifier.hpp"
#include "storage/Zlib.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using fixtures::hello_hash;
using fixtures::KeepingOutput;
using logger::Logger;
using std::byte;
using std::cerr;
using std::invalid_argument;
using std::make_shared;
using std::make_unique;
using std::nullopt;
using std::size_t;
using std::string;
using std::string_view;
using std::toupper;
using std::transform;
using std::vector;
using storage::Identifier;
using storage::Zlib;
using testing::ExitedWithCode;
using types::Converter;
using types::Json;

namespace {

// Enough for a test's content to decompress to.
constexpr size_t enough = 1'024;

// data as a zlib stream, compressed as much as zlib can.
Identifier::Data zlib_of(const Identifier::Data& data) {
    return Zlib::compress(data, Zlib::max_level);
}

// Whether identifier finds none of the content it names in body.
bool finds_nothing(const Identifier& identifier, const Identifier::Data& body) {
    return !identifier.content_of(body, enough).has_value();
}

// Whether Identifier::parse() turns down text as invalid.
bool refused(const string& text) {
    try {
        (void)Identifier::parse(text);
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

// What Identifier::try_parse() makes of text, as text, or "nothing".
string read_from(string_view text) {
    const auto identifier = Identifier::try_parse(text);

    return identifier ? identifier->to_string() : "nothing";
}

// What Identifier::try_from_json() makes of value, as text, or "nothing".
string made_from(const Json& value) {
    const auto identifier = Identifier::try_from_json(value);

    return identifier ? identifier->to_string() : "nothing";
}

// Whether Identifier::try_from_json() makes nothing of value.
bool names_none(const Json& value) {
    return !Identifier::try_from_json(value).has_value();
}

// text, with its letters in upper case.
string upper_case(string text) {
    transform(text.begin(), text.end(), text.begin(), [](char character) {
        return static_cast<char>(toupper(static_cast<unsigned char>(character)));
    });
    return text;
}

// Runs run, writes what it logged to stderr, and ends the program, with as
// many lines as were logged as its status.
template<typename Function>
[[noreturn]] void run_and_exit(Function run) {
    const auto lines = make_shared<vector<string>>();

    Logger::remove_all_outputs();
    Logger::add_output(make_unique<KeepingOutput>(lines));
    Logger::reset_levels(Logger::Level::Warning);
    run();
    Logger::remove_all_outputs();

    for (const auto& line : *lines) {
        cerr << line << '\n';
    }

    std::_Exit(static_cast<int>(lines->size()));
}

// Refuses the text of each identifier, as run_and_exit() runs it.
[[noreturn]] void refuse_and_exit(const vector<string>& texts) {
    run_and_exit([&texts] {
        for (const auto& text : texts) {
            (void)refused(text);
        }
    });
}

// Reads value as an identifier, as run_and_exit() runs it.
[[noreturn]] void read_and_exit(const Json& value) {
    run_and_exit([&value] { (void)Identifier::try_from_json(value); });
}

} // namespace

TEST(IdentifierTest, DefaultIsEmpty) {
    const Identifier identifier;

    EXPECT_EQ(identifier.algorithm(), "");
    EXPECT_EQ(identifier.hash(), "");
    EXPECT_EQ(identifier.to_string(), "/");
}

TEST(IdentifierTest, AlgorithmAndHash) {
    const Identifier identifier("sha256", hello_hash);

    EXPECT_EQ(identifier.algorithm(), "sha256");
    EXPECT_EQ(identifier.hash(), hello_hash);
    EXPECT_EQ(identifier.to_string(), string("sha256/") + hello_hash);
}

TEST(IdentifierTest, FromText) {
    const auto identifier = Identifier::parse(string("sha256/") + hello_hash);

    EXPECT_EQ(identifier.algorithm(), "sha256");
    EXPECT_EQ(identifier.hash(), hello_hash);
}

// Text names an identifier and nothing more, with no slash before the
// algorithm and nothing after the hash.
TEST(IdentifierTest, TextWithMoreThanAnAlgorithmAndAHashIsRefused) {
    const string hash(hello_hash);

    EXPECT_TRUE(refused("/sha256/" + hash));
    EXPECT_TRUE(refused("//sha256/" + hash));
    EXPECT_TRUE(refused("sha256//" + hash));
    EXPECT_TRUE(refused("sha256/" + hash + "/"));
    EXPECT_TRUE(refused("sha256/" + hash + "/more/parts"));
}

TEST(IdentifierTest, FromTextOrNothing) {
    const string hash(hello_hash);

    EXPECT_EQ(read_from("sha256/" + hash), "sha256/" + hash);
    EXPECT_EQ(read_from("sha256/" + upper_case(hash)), "sha256/" + hash);
    EXPECT_EQ(read_from(""), "nothing");
    EXPECT_EQ(read_from("sha256"), "nothing");
    EXPECT_EQ(read_from("sha256/abc123"), "nothing");
    EXPECT_EQ(read_from("md5/" + hash), "nothing");
    EXPECT_EQ(read_from("/sha256/" + hash), "nothing");
    EXPECT_EQ(read_from("sha256/" + hash + "/more"), "nothing");
}

// The algorithm is found whether or not it is supported, and whatever the
// hash is, but only in text that is an algorithm and a hash.
TEST(IdentifierTest, AlgorithmInText) {
    EXPECT_EQ(Identifier::algorithm_in(string("sha256/") + hello_hash), "sha256");
    EXPECT_EQ(Identifier::algorithm_in("md5/0123"), "md5");
    EXPECT_EQ(Identifier::algorithm_in(""), nullopt);
    EXPECT_EQ(Identifier::algorithm_in("md5"), nullopt);
    EXPECT_EQ(Identifier::algorithm_in("/0123"), nullopt);
    EXPECT_EQ(Identifier::algorithm_in("/md5/0123"), nullopt);
    EXPECT_EQ(Identifier::algorithm_in("md5/0123/more"), nullopt);
}

TEST(IdentifierTest, TextWithoutAHashIsRefused) {
    EXPECT_TRUE(refused(""));
    EXPECT_TRUE(refused("///"));
    EXPECT_TRUE(refused("sha256"));
    EXPECT_TRUE(refused("/sha256"));
    EXPECT_TRUE(refused("sha256/"));
}

// An algorithm names a directory in a store, so ".." would reach the
// directory above it (issue #782).
TEST(IdentifierTest, UnsupportedAlgorithmIsRefused) {
    const string hash(hello_hash);

    EXPECT_TRUE(refused("../" + hash));
    EXPECT_TRUE(refused("./" + hash));
    EXPECT_TRUE(refused("/../" + hash));
    EXPECT_TRUE(refused("md5/" + hash));
    EXPECT_TRUE(refused("sha2560/" + hash));
    EXPECT_THROW((void)Identifier("..", hash), invalid_argument);
}

// A SHA-256 hash is 64 hex digits, two for each byte of its digest
// (HttpApi §5.4).
TEST(IdentifierTest, HashThatIsNotHexOfTheDigestsLengthIsRefused) {
    const string hash(hello_hash);

    EXPECT_TRUE(refused("sha256/abc123"));
    EXPECT_TRUE(refused("sha256/" + hash.substr(1)));
    EXPECT_TRUE(refused("sha256/" + hash + "0"));
    EXPECT_TRUE(refused("sha256/" + hash.substr(1) + "g"));
    EXPECT_TRUE(refused("sha256/" + hash.substr(1) + "."));
    EXPECT_TRUE(refused("sha256/" + hash.substr(1) + " "));
    EXPECT_TRUE(refused("sha256/" + hash.substr(2) + "0x"));
    EXPECT_THROW((void)Identifier("sha256", ".."), invalid_argument);
}

// SHA-256, the only algorithm supported, has the longest hash.
TEST(IdentifierTest, LongestHashIsSha256s) {
    EXPECT_EQ(Identifier::longest_hash_digits(), 64U);
}

// Only SHA-256 is supported, named in any case.
TEST(IdentifierTest, OnlySha256IsSupported) {
    EXPECT_TRUE(Identifier::is_supported("sha256"));
    EXPECT_TRUE(Identifier::is_supported("SHA256"));
    EXPECT_FALSE(Identifier::is_supported("SHA2560"));
    EXPECT_FALSE(Identifier::is_supported("md5"));
    EXPECT_FALSE(Identifier::is_supported(""));
}

// Hashes should be in lower case, but upper and mixed case are taken, and
// kept in lower case (HttpApi §5.4).
TEST(IdentifierTest, HashInUpperOrMixedCaseIsKeptInLowerCase) {
    const string hash(hello_hash);
    const auto mixed = hash.substr(0, 32) + upper_case(hash.substr(32));

    const auto upper = Identifier::parse("sha256/" + upper_case(hash));
    const Identifier mixed_case("sha256", mixed);

    EXPECT_EQ(upper.hash(), hello_hash);
    EXPECT_EQ(mixed_case.hash(), hello_hash);
    EXPECT_EQ(mixed_case.to_string(), "sha256/" + hash);
}

// So is the algorithm's name, which names a directory in a store.
TEST(IdentifierTest, AlgorithmInUpperOrMixedCaseIsKeptInLowerCase) {
    const string hash(hello_hash);

    const Identifier mixed_case("Sha256", hash);

    EXPECT_EQ(read_from("SHA256/" + upper_case(hash)), "sha256/" + hash);
    EXPECT_EQ(made_from("SHA256/" + hash), "sha256/" + hash);
    EXPECT_EQ(mixed_case.algorithm(), "sha256");
    EXPECT_TRUE(mixed_case == Identifier("sha256", hash));
}

// An unknown algorithm may mean the node needs updating, so it is logged,
// but only the first, so that requests cannot fill the log. Each death
// test runs in a program of its own, which has logged nothing before.
TEST(IdentifierDeathTest, OnlyTheFirstUnsupportedAlgorithmIsLogged) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    const string hash(hello_hash);

    EXPECT_EXIT(refuse_and_exit({"md5/" + hash, "md5/" + hash, "sha512/" + hash}),
                ExitedWithCode(1), R"(\[WRN\].*hash algorithm md5)");
}

// A hash that is not valid is no sign of an algorithm the node lacks.
TEST(IdentifierDeathTest, HashThatIsNotValidIsNotLogged) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");

    EXPECT_EXIT(refuse_and_exit({"sha256/abc123", "sha256"}), ExitedWithCode(0), "");
}

// Nor is text that is not an algorithm and a hash, whatever it starts with.
TEST(IdentifierDeathTest, TextWithMoreThanAnAlgorithmAndAHashIsNotLogged) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    const string hash(hello_hash);

    EXPECT_EXIT(refuse_and_exit({"/md5/" + hash, "md5/" + hash + "/more", "md5"}),
                ExitedWithCode(0), "");
}

// JSON text with no algorithm before its slash names none the node lacks.
TEST(IdentifierDeathTest, JsonWithNoAlgorithmIsNotLogged) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    const auto text = string("/sha256/") + hello_hash;

    EXPECT_EXIT(read_and_exit(Json(text)), ExitedWithCode(0), "");
}

// An identifier in JSON, as a list or a search answer names one, is a
// string of an algorithm and a hash (HttpApi §6.1).
TEST(IdentifierTest, FromJson) {
    const string hash(hello_hash);

    EXPECT_EQ(made_from("sha256/" + hash), "sha256/" + hash);
    EXPECT_EQ(made_from("sha256/" + upper_case(hash)), "sha256/" + hash);
}

TEST(IdentifierTest, JsonThatIsNoStringIsNothing) {
    EXPECT_TRUE(names_none(nullptr));
    EXPECT_TRUE(names_none(true));
    EXPECT_TRUE(names_none(1));
    EXPECT_TRUE(names_none(Json::Array{}));
    EXPECT_TRUE(names_none(Json::Object{}));
}

// A string in JSON is read as any other text is.
TEST(IdentifierTest, JsonTextThatNamesNoIdentifierIsNothing) {
    const string hash(hello_hash);

    EXPECT_TRUE(names_none(""));
    EXPECT_TRUE(names_none("sha256"));
    EXPECT_TRUE(names_none("sha256/"));
    EXPECT_TRUE(names_none("sha256/abc123"));
    EXPECT_TRUE(names_none("md5/" + hash));
    EXPECT_TRUE(names_none("/sha256/" + hash));
    EXPECT_TRUE(names_none("sha256/" + hash + "/more"));
}

// The SHA-256 digests are those `shasum -a 256` gives for the same bytes.
TEST(IdentifierTest, FromDataIsItsSha256) {
    const auto identifier = Identifier::of(Converter::bytes_of("hello"));
    const auto empty = Identifier::of(Identifier::Data{});

    EXPECT_EQ(identifier.to_string(),
              "sha256/2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824");
    EXPECT_EQ(empty.to_string(),
              "sha256/e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

// Content sent as it is, with no compression.
TEST(IdentifierTest, ContentAsItIsIsGivenBack) {
    const Identifier identifier("sha256", hello_hash);
    const auto empty = Identifier::of(Identifier::Data{});

    const auto content = Converter::bytes_of("hello");

    EXPECT_EQ(identifier.content_of(content, enough), content);
    EXPECT_EQ(empty.content_of(Identifier::Data{}, enough), Identifier::Data{});
}

// Content sent as a zlib stream, at any level (HttpApi §8).
TEST(IdentifierTest, CompressedContentIsGivenBackDecompressed) {
    const Identifier identifier("sha256", hello_hash);
    const auto empty = Identifier::of(Identifier::Data{});

    for (auto level = Zlib::min_level; level <= Zlib::max_level; ++level) {
        const auto compressed = Zlib::compress(Converter::bytes_of("hello"), level);

        EXPECT_EQ(identifier.content_of(compressed, enough), Converter::bytes_of("hello")) << level;
    }

    EXPECT_EQ(empty.content_of(zlib_of(Identifier::Data{}), 0), Identifier::Data{});
}

// Content that is itself a zlib stream is named by the hash of the stream,
// and is given back as it is, not decompressed.
TEST(IdentifierTest, ContentThatIsAZlibStreamIsGivenBackAsItIs) {
    const auto compressed = zlib_of(Converter::bytes_of("hello"));
    const auto identifier = Identifier::of(compressed);

    EXPECT_EQ(identifier.content_of(compressed, enough), compressed);
}

// The limit bounds only what a stream decompresses to.
TEST(IdentifierTest, ContentAsItIsIsNotLimited) {
    const Identifier identifier("sha256", hello_hash);

    EXPECT_EQ(identifier.content_of(Converter::bytes_of("hello"), 0), Converter::bytes_of("hello"));
}

TEST(IdentifierTest, CompressedContentPastTheLimitIsNothing) {
    const auto content = Converter::bytes_of(string(enough, 'x'));
    const auto identifier = Identifier::of(content);
    const auto compressed = zlib_of(content);

    EXPECT_EQ(identifier.content_of(compressed, enough), content);
    EXPECT_FALSE(identifier.content_of(compressed, enough - 1).has_value());
}

// Neither the content, nor one zlib stream of it (HighLevelDesign §4.1.1).
// A stream is decompressed once, so a stream of a stream of the content is
// not it.
TEST(IdentifierTest, OtherContentIsNothing) {
    const Identifier identifier("sha256", hello_hash);
    const auto compressed = zlib_of(Converter::bytes_of("hello"));
    auto with_more = compressed;

    with_more.push_back(byte{0});

    EXPECT_TRUE(finds_nothing(identifier, Converter::bytes_of("world")));
    EXPECT_TRUE(finds_nothing(identifier, Converter::bytes_of("hello!")));
    EXPECT_TRUE(finds_nothing(identifier, Identifier::Data{}));
    EXPECT_TRUE(finds_nothing(identifier, zlib_of(Converter::bytes_of("world"))));
    EXPECT_TRUE(finds_nothing(identifier, with_more));
    EXPECT_TRUE(finds_nothing(identifier, zlib_of(compressed)));
}

// An identifier made with no algorithm or hash names no content.
TEST(IdentifierTest, DefaultNamesNoContent) {
    const Identifier identifier;

    EXPECT_TRUE(finds_nothing(identifier, Identifier::Data{}));
    EXPECT_TRUE(finds_nothing(identifier, zlib_of(Identifier::Data{})));
}

TEST(IdentifierTest, CopyAndMove) {
    Identifier original("sha256", hello_hash);
    const auto text = string("sha256/") + hello_hash;

    Identifier copy(original);
    Identifier assigned;
    assigned = copy;
    Identifier moved(std::move(copy));
    Identifier move_assigned;
    move_assigned = std::move(assigned);

    EXPECT_EQ(original.to_string(), text);
    EXPECT_EQ(moved.to_string(), text);
    EXPECT_EQ(move_assigned.to_string(), text);
}

// The hash is kept in lower case, so the case it was given in is no part of
// it.
TEST(IdentifierTest, SameAlgorithmAndHashIsEqual) {
    const auto identifier = Identifier::of(Converter::bytes_of("hello"));
    const Identifier upper_case(
        "sha256", "2CF24DBA5FB0A30E26E83B2AC5B9E29E1B161E5C1FA7425E73043362938B9824");

    EXPECT_TRUE(identifier == upper_case);
    EXPECT_FALSE(identifier != upper_case);
    EXPECT_TRUE(Identifier() == Identifier());
}

TEST(IdentifierTest, AnotherHashIsNotEqual) {
    const auto identifier = Identifier::of(Converter::bytes_of("hello"));
    const auto other = Identifier::of(Converter::bytes_of("world"));

    EXPECT_TRUE(identifier != other);
    EXPECT_FALSE(identifier == other);
    EXPECT_TRUE(identifier != Identifier());
}

// As their text is ordered: "hello" hashes to 2cf2..., and "world" to
// 486e....
TEST(IdentifierTest, OrderedByAlgorithmThenHash) {
    const auto identifier = Identifier::of(Converter::bytes_of("hello"));
    const auto other = Identifier::of(Converter::bytes_of("world"));

    EXPECT_TRUE(identifier < other);
    EXPECT_FALSE(other < identifier);
    EXPECT_FALSE(identifier < Identifier("sha256", hello_hash));
    EXPECT_TRUE(Identifier() < identifier);
}

// "hello" hashes to 2cf24dba5fb0a30e....
TEST(IdentifierTest, LeadingBitsAreTheHashsFirst) {
    const Identifier identifier("sha256", hello_hash);

    EXPECT_EQ(identifier.leading_bits(1), 0U);
    EXPECT_EQ(identifier.leading_bits(3), 1U);
    EXPECT_EQ(identifier.leading_bits(8), 0x2CU);
    EXPECT_EQ(identifier.leading_bits(10), 0xB3U);
    EXPECT_EQ(identifier.leading_bits(64), 0x2CF24DBA5FB0A30EU);
    EXPECT_THROW((void)Identifier().leading_bits(1), invalid_argument);
}
