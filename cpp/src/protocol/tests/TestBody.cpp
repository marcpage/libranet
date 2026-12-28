#include <gtest/gtest.h>
#include <cstddef>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "logger/ILogOutput.hpp"
#include "logger/Logger.hpp"
#include "protocol/Body.hpp"
#include "storage/Zlib.hpp"
#include "types/Converter.hpp"

using logger::ILogOutput;
using logger::Logger;
using protocol::Body;
using std::invalid_argument;
using std::make_shared;
using std::make_unique;
using std::mt19937;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::vector;
using storage::Zlib;
using types::Converter;

namespace {

constexpr string_view kind = "test list";

// Enough for a test's list to decompress to.
constexpr size_t enough = 1'048'576;

// text as one zlib stream.
string compressed(string_view text) {
    return Converter::text_of(Zlib::compress(Converter::bytes_of(text), Zlib::balanced_level));
}

// What Body::read() says of text it turns down, or nothing when it does not.
string refusal(string_view text, size_t limit = enough) {
    try {
        (void)Body::read(text, limit, kind);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

// count strings of length lowercase letters, which compress to little less
// than five bits a letter.
vector<string> random_words(size_t count, size_t length) {
    constexpr string_view letters = "abcdefghijklmnopqrstuvwxyz";
    // The same each time, so that a failure can be repeated.
    mt19937 random; // NOLINT(bugprone-random-generator-seed,cert-msc32-c,cert-msc51-cpp)
    vector<string> words(count);

    for (auto& word : words) {
        while (word.size() < length) {
            word.push_back(letters.at(random() % letters.size()));
        }
    }

    return words;
}

// The JSON array of the first count of words.
string json_of(const vector<string>& words, size_t count) {
    string text = "[";

    for (size_t index = 0; index < count; ++index) {
        text += (0 == index ? "\"" : ",\"") + words.at(index) + "\"";
    }

    return text + "]";
}

// words as Body::write() writes them in less than limit bytes.
Body written(const vector<string>& words, size_t limit) {
    return Body::write(kind, words.size(), [&words](size_t count) {
        return json_of(words, count);
    }, limit);
}

// How many entries body names.
size_t count_in(const Body& body) {
    return Body::read(body.text, enough, kind).size();
}

// Whether the first count of words fit in less than limit bytes, compressed
// or not.
bool fits(const vector<string>& words, size_t count, size_t limit) {
    const auto json = json_of(words, count);

    return json.size() < limit || compressed(json).size() < limit;
}

// Keeps each line it is given, where a test can read them while the Logger
// owns it.
class KeepingOutput : public ILogOutput {
public:
    explicit KeepingOutput(shared_ptr<vector<string>> lines)
        : m_lines(std::move(lines)) {}

    void log(string_view line) override {
        m_lines->emplace_back(line);
    }

private:
    shared_ptr<vector<string>> m_lines;
};

// What is logged at Debug and above as words are written in less than limit
// bytes.
vector<string> logged_writing(const vector<string>& words, size_t limit) {
    const auto lines = make_shared<vector<string>>();

    Logger::remove_all_outputs();
    Logger::add_output(make_unique<KeepingOutput>(lines));
    Logger::reset_levels(Logger::Level::Debug);
    (void)written(words, limit);
    Logger::remove_all_outputs();
    Logger::reset_levels(Logger::Level::Info);
    return *lines;
}

} // namespace

// MARK: Reading

TEST(BodyTest, ReadsJson) {
    EXPECT_EQ(Body::read(R"( {"a": [1]} )", enough, kind).to_string(), R"({"a":[1]})");
}

// JSON as it is was not decompressed, so the limit is not for it.
TEST(BodyTest, ReadsJsonLongerThanTheLimit) {
    EXPECT_EQ(Body::read("[1,2,3]", 1, kind).to_string(), "[1,2,3]");
}

TEST(BodyTest, ReadsCompressedJson) {
    EXPECT_EQ(Body::read(compressed("[1,2]"), enough, kind).to_string(), "[1,2]");
}

TEST(BodyTest, CompressedPastTheLimitIsRefused) {
    constexpr string_view json = "[1,2]";

    EXPECT_EQ(refusal(compressed(json), json.size()), "");
    EXPECT_EQ(refusal(compressed(json), json.size() - 1),
              "A test list must be JSON, or one zlib stream of JSON of no more than 4 bytes");
}

TEST(BodyTest, NeitherJsonNorCompressedJsonIsRefused) {
    const auto stream = compressed("[1,2]");

    EXPECT_NE(refusal(""), "");
    EXPECT_NE(refusal("not JSON"), "");
    EXPECT_NE(refusal(stream + "x"), "");
    EXPECT_NE(refusal(stream.substr(0, stream.size() - 1)), "");
    EXPECT_NE(refusal(compressed("not JSON")), "");
}

// MARK: Writing

TEST(BodyTest, CompressedOnlyWhenJsonDoesNotFit) {
    const vector<string> alike(100, "aaaa");
    const auto json = json_of(alike, alike.size());

    const auto as_json = written(alike, json.size() + 1);
    const auto as_stream = written(alike, json.size());

    EXPECT_FALSE(as_json.compressed);
    EXPECT_EQ(as_json.text, json);
    EXPECT_TRUE(as_stream.compressed);
    EXPECT_EQ(as_stream.text, compressed(json));
}

TEST(BodyTest, LimitIsOneMebibyteUnlessGiven) {
    const auto words = random_words(3, Body::max_size / 2);

    const auto body = Body::write(kind, words.size(), [&words](size_t count) {
        return json_of(words, count);
    });

    EXPECT_EQ(Body::max_size, 1'048'576U);
    EXPECT_LT(body.text.size(), Body::max_size);
    EXPECT_TRUE(body.compressed);
}

TEST(BodyTest, AsManyAsFitAreWritten) {
    constexpr size_t limit = 10'000;
    const auto words = random_words(1'000, 40);

    const auto body = written(words, limit);
    const auto kept = count_in(body);

    EXPECT_LT(body.text.size(), limit);
    EXPECT_LT(kept, words.size());
    EXPECT_FALSE(fits(words, kept + 1, limit));
    EXPECT_EQ(Body::read(body.text, enough, kind).to_string(), json_of(words, kept));
}

// Entries that differ in size make a poor guess of where the limit falls,
// which must neither miss an entry that fits nor take an attempt for each.
TEST(BodyTest, FewAttemptsAreMadeWhereEntriesDifferInSize) {
    constexpr size_t limit = 20'000;
    constexpr size_t most_attempts = 40;
    constexpr size_t count = 10'000;
    constexpr size_t largest = 500'000;
    auto words = random_words(count, 3);
    size_t attempts = 0;

    words.back() = random_words(1, largest).front();

    const auto body = Body::write(kind, words.size(), [&](size_t first) {
        ++attempts;
        return json_of(words, first);
    }, limit);

    EXPECT_FALSE(fits(words, count_in(body) + 1, limit));
    EXPECT_LE(attempts, most_attempts);
}

TEST(BodyTest, NothingFittingIsRefused) {
    const vector<string> words{"word"};

    EXPECT_EQ(written(words, 3).text, "[]");
    EXPECT_THROW((void)written(words, 2), invalid_argument);
    EXPECT_THROW((void)written({}, 2), invalid_argument);
}

TEST(BodyTest, WhatIsLeftOutIsLoggedOnce) {
    const vector<string> words{"word", "another"};

    const auto lines = logged_writing(words, 3);

    ASSERT_EQ(lines.size(), 1U);
    EXPECT_NE(lines.front().find("first 0 of 2 entries of a test list"), string::npos);
    EXPECT_TRUE(logged_writing(words, enough).empty());
}
