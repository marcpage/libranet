#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "io/IReader.hpp"
#include "io/MeteredReader.hpp"
#include "types/Converter.hpp"

using io::IReader;
using io::LimitExceeded;
using io::MeteredReader;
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

// A reader of the text it is given, as much as fits each read.
class StringReader final : public IReader {
public:
    explicit StringReader(string data)
        : m_data(std::move(data)) {}

    [[nodiscard]] optional<size_t> read_some(byte* data,
                                             size_t size) override {
        if (m_position >= m_data.size()) {
            return nullopt;
        }

        const auto count = min(size, m_data.size() - m_position);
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
    size_t m_position{0};
};

} // namespace

TEST(MeteredReaderTest, RejectsNullUpstream) {
    constexpr auto byte_limit = 10;

    EXPECT_THROW(MeteredReader(nullptr, byte_limit), invalid_argument);
}

TEST(MeteredReaderTest, TracksBytesReadAndRemaining) {
    constexpr auto byte_limit = 6;
    MeteredReader reader(make_unique<StringReader>("abcdef"), byte_limit);

    EXPECT_EQ(reader.bytes_read(), 0U);
    EXPECT_EQ(reader.remaining(), 6U);

    EXPECT_EQ(Converter::text_of(reader.read_exact(4)), "abcd");
    EXPECT_EQ(reader.bytes_read(), 4U);
    EXPECT_EQ(reader.remaining(), 2U);
}

TEST(MeteredReaderTest, ThrowsLimitExceededWhenLimitIsCrossed) {
    constexpr auto byte_limit = 5;
    MeteredReader reader(make_unique<StringReader>("abcdefghij"), byte_limit);

    EXPECT_EQ(Converter::text_of(reader.read_exact(3)), "abc");
    EXPECT_THROW((void)reader.read_line(IReader::EolAction::MayHaveEol), LimitExceeded);
}

TEST(MeteredReaderTest, ResetRestoresBudgetAndClearsCount) {
    constexpr auto byte_limit = 6;
    constexpr auto new_byte_limit = 12;
    MeteredReader reader(make_unique<StringReader>("head\r\nbody-payload"), byte_limit);

    EXPECT_EQ(reader.read_line(IReader::EolAction::MayHaveEol), "head");
    EXPECT_EQ(reader.bytes_read(), 6U);
    EXPECT_EQ(reader.remaining(), 0U);

    reader.reset(new_byte_limit);
    EXPECT_EQ(reader.bytes_read(), 0U);
    EXPECT_EQ(reader.remaining(), 12U);
    EXPECT_EQ(Converter::text_of(reader.read_exact(new_byte_limit)), "body-payload");
}

// The end of the input, before the limit, is not counted against it.
TEST(MeteredReaderTest, EndOfInputBeforeTheLimitGivesNothing) {
    constexpr auto byte_limit = 6;
    MeteredReader reader(make_unique<StringReader>("ab"), byte_limit);
    array<byte, 4> data{};

    EXPECT_EQ(reader.read_some(data.data(), 0), 0U);
    EXPECT_EQ(reader.read_some(data.data(), data.size()), 2U);
    EXPECT_FALSE(reader.read_some(data.data(), 2).has_value());
    EXPECT_EQ(reader.bytes_read(), 2U);
}
