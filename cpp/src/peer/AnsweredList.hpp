#pragma once

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string_view>

#include "http/Response.hpp"

namespace peer {

// A list a peer answers a request with, as a protocol::NodeList, a
// protocol::SeekList, or protocol::SearchResults.
class AnsweredList {
public:
    // The List answer, from sender, holds, decompressed to no more than
    // max_decompressed_list_bytes; or nothing when it is not 200 OK, or holds none that can be
    // read, having logged why, calling the list kind.
    template<typename List>
    [[nodiscard]] static std::optional<List> read(const http::Response& answer,
                                                  std::size_t max_decompressed_list_bytes,
                                                  std::string_view kind, std::string_view sender);

    AnsweredList() = delete;
    ~AnsweredList() = delete;
    AnsweredList(const AnsweredList&) = delete;
    AnsweredList& operator=(const AnsweredList&) = delete;
    AnsweredList(AnsweredList&&) = delete;
    AnsweredList& operator=(AnsweredList&&) = delete;

private:
    [[nodiscard]] static bool _is_sent(const http::Response& answer, std::string_view kind,
                                       std::string_view sender);
    static void _ignore(const std::invalid_argument& error, std::string_view kind,
                        std::string_view sender);
};

template<typename List>
std::optional<List> AnsweredList::read(const http::Response& answer,
                                       std::size_t max_decompressed_list_bytes,
                                       std::string_view kind, std::string_view sender) {
    if (!_is_sent(answer, kind, sender)) {
        return std::nullopt;
    }

    try {
        return List::from_body(answer.body(), max_decompressed_list_bytes);
    } catch (const std::invalid_argument& error) {
        _ignore(error, kind, sender);
        return std::nullopt;
    }
}

} // namespace peer
