#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "io/BufferedReader.hpp"
#include "io/IReader.hpp"
#include "types/Converter.hpp"

using io::BufferedReader;
using io::IReader;
using std::array;
using std::byte;
using std::invalid_argument;
using std::make_unique;
using std::min;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::transform;
using types::Converter;

namespace {

// A reader of the text it is given, at most max_chunk bytes a read, which
// counts its reads.
class StringReader final : public IReader {
public:
    static constexpr auto chunk_size = 64;

    explicit StringReader(string data, size_t max_chunk = chunk_size)
        : m_data(std::move(data))
        , m_max_chunk(max_chunk) {}

    [[nodiscard]] size_t reads() const noexcept {
        return m_reads;
    }

    [[nodiscard]] optional<size_t> read_some(byte* data,
                                             size_t size) override {
        ++m_reads;

        if (m_position >= m_data.size()) {
            return nullopt;
        }

        const auto count = min({size, m_max_chunk, m_data.size() - m_position});
        const auto first = m_data.begin() + static_cast<string::difference_type>(m_position);

        transform(first, first + static_cast<string::difference_type>(count), data,
                  [](char single_byte) {
            return static_cast<byte>(single_byte);
        });
        m_position += count;
        return count;
    }

private:
    string m_data;
    size_t m_max_chunk;
    size_t m_position{0};
    size_t m_reads{0};
};

} // namespace

TEST(BufferedReaderTest, RejectsNullUpstreamOrZeroBufferSize) {
    constexpr auto buffer_size = 16;

    EXPECT_THROW(BufferedReader(nullptr, buffer_size), invalid_argument);
    EXPECT_THROW(BufferedReader(make_unique<StringReader>("abc"), 0), invalid_argument);
}

TEST(BufferedReaderTest, BuffersUpstreamReadsAndTracksBufferedBytes) {
    constexpr auto chunk_size = 64;
    constexpr auto buffer_size = 16;
    constexpr auto first_size = 5;
    constexpr auto second_size = 6;
    auto upstream = make_unique<StringReader>("hello world", chunk_size);
    const auto* raw_upstream = upstream.get();
    BufferedReader reader(std::move(upstream), buffer_size);

    EXPECT_EQ(Converter::text_of(reader.read_exact(first_size)), "hello");
    EXPECT_EQ(raw_upstream->reads(), 1U);
    EXPECT_EQ(reader.buffered_bytes(), 6U);
    EXPECT_EQ(Converter::text_of(reader.read_exact(second_size)), " world");
    EXPECT_EQ(reader.buffered_bytes(), 0U);
}

TEST(BufferedReaderTest, ReadUntilAcrossBufferRefills) {
    BufferedReader reader(make_unique<StringReader>("one|two|three", 4), 4);

    EXPECT_EQ(reader.read_until('|'), "one|");
    EXPECT_EQ(reader.read_until('|'), "two|");
    EXPECT_EQ(reader.read_until('|'), "three");
}

TEST(BufferedReaderTest, ReadLineHandlesCrLfAndEof) {
    constexpr auto chunk_size = 8;
    BufferedReader reader(make_unique<StringReader>("line1\r\nline2\nfinal", chunk_size),
                          chunk_size);

    EXPECT_EQ(reader.read_line(IReader::EolAction::MayHaveEol), "line1");
    EXPECT_EQ(reader.read_line(IReader::EolAction::MayHaveEol), "line2");
    EXPECT_EQ(reader.read_line(IReader::EolAction::MayHaveEol), "final");
    EXPECT_EQ(reader.read_line(IReader::EolAction::MayHaveEol), "");
}

// A line the input ends in, before its \n, is not a line when one must end.
TEST(BufferedReaderTest, ReadLineThatMustEndRefusesTheLastUnended) {
    constexpr auto chunk_size = 8;
    BufferedReader reader(make_unique<StringReader>("line1\r\nfinal", chunk_size),
                          chunk_size);

    EXPECT_EQ(reader.read_line(IReader::EolAction::MustHaveEol), "line1");
    EXPECT_FALSE(reader.read_line(IReader::EolAction::MustHaveEol).has_value());
    EXPECT_FALSE(reader.read_line(IReader::EolAction::MustHaveEol).has_value());
}

// A read as large as the buffer, with nothing buffered, goes straight to the
// upstream reader, rather than through the buffer a piece at a time.
TEST(BufferedReaderTest, ReadAsLargeAsTheBufferIsNotBuffered) {
    constexpr auto buffer_size = 4;
    constexpr auto size = 6;
    auto upstream = make_unique<StringReader>("abcdefgh");
    const auto* raw_upstream = upstream.get();
    BufferedReader reader(std::move(upstream), buffer_size);

    EXPECT_EQ(Converter::text_of(reader.read_exact(size)), "abcdef");
    EXPECT_EQ(raw_upstream->reads(), 1U);
    EXPECT_EQ(reader.buffered_bytes(), 0U);
}

TEST(BufferedReaderTest, ReadAtTheEndGivesNothing) {
    constexpr auto buffer_size = 8;
    BufferedReader reader(make_unique<StringReader>("ab"), buffer_size);
    array<byte, 4> data{};

    EXPECT_EQ(reader.read_some(data.data(), 0), 0U);
    EXPECT_EQ(reader.read_some(data.data(), data.size()), 2U);
    EXPECT_FALSE(reader.read_some(data.data(), data.size()).has_value());
    EXPECT_TRUE(reader.read_exact(1).empty());
}
