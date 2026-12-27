#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "io/IReader.hpp"
#include "io/SocketReader.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "types/Converter.hpp"

using io::IReader;
using io::SocketReader;
using net::Address;
using net::ISocket;
using std::array;
using std::byte;
using std::logic_error;
using std::min;
using std::numeric_limits;
using std::size_t;
using std::string;
using std::string_view;
using std::transform;
using std::vector;
using types::Converter;

namespace {

// A socket that reads the text it is given, at most chunk_limit bytes a
// read. It cannot listen, accept, or say its addresses, and sends nothing.
class ScriptedSocket final : public ISocket {
public:
    ScriptedSocket(string input, size_t chunk_limit);

    void listen([[maybe_unused]] int backlog) override {
        throw logic_error("ScriptedSocket cannot listen");
    }

    [[nodiscard]] Ptr accept() override {
        throw logic_error("ScriptedSocket cannot accept");
    }

    size_t send([[maybe_unused]] string_view data) override {
        return 0;
    }

    bool receive(vector<byte>& buffer) override {
        const auto count = min({buffer.size(), m_chunk_limit, m_input.size() - m_read});
        const auto first = m_input.begin() + static_cast<string::difference_type>(m_read);

        buffer.resize(count);
        transform(first, first + static_cast<string::difference_type>(count),
                  buffer.begin(), [](char character) {
            return static_cast<byte>(character);
        });
        m_read += count;
        return count > 0;
    }

    [[nodiscard]] Address local_address() const override {
        throw logic_error("ScriptedSocket has no address");
    }

    [[nodiscard]] Address remote_address() const override {
        throw logic_error("ScriptedSocket has no address");
    }

    [[nodiscard]] bool is_open() const noexcept override {
        return true;
    }

    void set_receive_timeout([[maybe_unused]] Milliseconds timeout) override {}
    void set_send_timeout([[maybe_unused]] Milliseconds timeout) override {}
    void shutdown() override {}
    void close() override {}

private:
    string m_input;
    size_t m_read{0};
    size_t m_chunk_limit;
};

ScriptedSocket::ScriptedSocket(string input, size_t chunk_limit)
    : m_input(std::move(input))
    , m_chunk_limit(chunk_limit) {}

} // namespace

TEST(SocketReaderTest, ReadExactReadsAcrossPartialReceives) {
    constexpr auto size = 5;
    ScriptedSocket socket("abcdef", 2);
    SocketReader reader(socket);

    EXPECT_EQ(Converter::text_of(reader.read_exact(size)), "abcde");
}

TEST(SocketReaderTest, ReadExactStopsAtEof) {
    constexpr auto chunk_limit = 8;
    constexpr auto size = 10;
    ScriptedSocket socket("hi", chunk_limit);
    SocketReader reader(socket);

    EXPECT_EQ(Converter::text_of(reader.read_exact(size)), "hi");
}

// A size far larger than what is sent takes no more memory than is sent.
TEST(SocketReaderTest, ReadExactOfAnyLengthStopsAtEof) {
    ScriptedSocket socket("partial", 4);
    SocketReader reader(socket);

    const auto read = reader.read_exact(numeric_limits<size_t>::max());

    EXPECT_EQ(Converter::text_of(read), "partial");
}

TEST(SocketReaderTest, ReadUntilStopsAtDelimiter) {
    ScriptedSocket socket("alpha,beta,gamma", 3);
    SocketReader reader(socket);

    EXPECT_EQ(reader.read_until(','), "alpha,");
    EXPECT_EQ(reader.read_until(','), "beta,");
    EXPECT_EQ(reader.read_until(','), "gamma");
}

TEST(SocketReaderTest, ReadLineStripsCrLfAndLf) {
    ScriptedSocket socket("first\r\nsecond\nlast", 4);
    SocketReader reader(socket);

    EXPECT_EQ(reader.read_line(IReader::EolAction::MayHaveEol), "first");
    EXPECT_EQ(reader.read_line(IReader::EolAction::MayHaveEol), "second");
    EXPECT_EQ(reader.read_line(IReader::EolAction::MayHaveEol), "last");
    EXPECT_EQ(reader.read_line(IReader::EolAction::MayHaveEol), "");
}

TEST(SocketReaderTest, EmptySocketReturnsEmptyOnRead) {
    ScriptedSocket socket("", 4);
    SocketReader reader(socket);
    array<byte, 4> data{};

    EXPECT_EQ(reader.read_some(data.data(), 0), 0U);
    EXPECT_FALSE(reader.read_some(data.data(), data.size()).has_value());
    EXPECT_TRUE(reader.read_exact(4).empty());
    EXPECT_EQ(reader.read_line(IReader::EolAction::MayHaveEol), "");
}
