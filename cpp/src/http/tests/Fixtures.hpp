#pragma once

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "io/BufferedReader.hpp"
#include "io/IReader.hpp"
#include "io/MeteredReader.hpp"

// What the tests and fuzzers that read HTTP from text use: a reader of it, as
// a connection's.
namespace fixtures {

// A reader of the text it is given, at most max_chunk bytes a read, as a
// connection's bytes arrive a few at a time.
class StringReader final : public io::IReader {
public:
    static constexpr std::size_t chunk_size = 7;

    explicit StringReader(std::string data, std::size_t max_chunk = chunk_size)
        : m_data(std::move(data))
        , m_max_chunk(max_chunk) {}

    [[nodiscard]] std::optional<std::size_t> read_some(std::byte* data,
                                                       std::size_t size) override {
        if (m_position >= m_data.size()) {
            return std::nullopt;
        }

        const auto count = std::min({size, m_max_chunk, m_data.size() - m_position});
        const auto first = m_data.begin() + static_cast<std::string::difference_type>(m_position);

        std::transform(first, first + static_cast<std::string::difference_type>(count), data,
                       [](char single_byte) {
            return static_cast<std::byte>(single_byte);
        });
        m_position += count;
        return count;
    }

private:
    std::string m_data;
    std::size_t m_max_chunk;
    std::size_t m_position{0};
};

// A reader of the text as a connection's, over a buffer, over the bytes as
// they arrive. It reads nothing until it is reset() to a limit, as
// Request::read() and Response::read() do.
inline io::MeteredReader connection_of(std::string text) {
    return io::MeteredReader(
        std::make_unique<io::BufferedReader>(std::make_unique<StringReader>(std::move(text))), 0);
}

// The Request or Response that text holds. Throws what its read() does, and
// std::invalid_argument for text that ends before it does.
template<typename Message>
Message message_of(std::string text) {
    auto reader = connection_of(std::move(text));
    auto message = Message::read(reader, typename Message::Limits{});

    if (!message) {
        throw std::invalid_argument("The text ends before the message does");
    }

    return std::move(*message);
}

} // namespace fixtures
