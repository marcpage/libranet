#pragma once

#include <cstddef>
#include <optional>
#include <stdexcept>

#include "SignatureGuard.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "web/ConnectionInfo.hpp"

namespace api {

// A list a peer posts, as a protocol::NodeList, a protocol::SeekList, or
// protocol::SearchResults.
class PostedList {
public:
    // The List the body of request, on connection, holds, decompressed to no
    // more than max_decompressed_list_bytes; or nothing when request is not
    // signed, having answered 401, or its body holds none, having answered 400
    // saying why (HttpApi §10.5, §10.7.2).
    template<typename List>
    [[nodiscard]] static std::optional<List> read(const http::Request& request,
                                                  http::Response& response,
                                                  const web::ConnectionInfo& connection,
                                                  std::size_t max_decompressed_list_bytes);

    PostedList() = delete;
    ~PostedList() = delete;
    PostedList(const PostedList&) = delete;
    PostedList& operator=(const PostedList&) = delete;
    PostedList(PostedList&&) = delete;
    PostedList& operator=(PostedList&&) = delete;

private:
    static void _refuse(const std::invalid_argument& error, const http::Request& request,
                        http::Response& response, const web::ConnectionInfo& connection);
};

template<typename List>
std::optional<List> PostedList::read(const http::Request& request, http::Response& response,
                                     const web::ConnectionInfo& connection,
                                     std::size_t max_decompressed_list_bytes) {
    if (!SignatureGuard::accept_or_answer(request, response)) {
        return std::nullopt;
    }

    try {
        return List::from_body(request.body(), max_decompressed_list_bytes);
    } catch (const std::invalid_argument& error) {
        _refuse(error, request, response, connection);
        return std::nullopt;
    }
}

} // namespace api
