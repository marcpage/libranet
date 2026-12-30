#pragma once

#include <string>
#include <utility>

#include "http/HeaderNames.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "net/Address.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

// What more than one of the api tests uses: requests, a connection they may
// come on, what a handler answers them with, and the problems its answers
// describe.
namespace fixtures {

inline http::Request request_of(std::string method, std::string uri, std::string body = "") {
    http::Request request;

    request.set_method(std::move(method));
    request.set_uri(std::move(uri));
    request.set_body(std::move(body));
    return request;
}

// request, with the headers of a signature, as one SignatureGuard let past
// carries: they are not checked again.
inline http::Request with_signature(http::Request request) {
    request.headers().set(http::signature_input_header, "libranet=()");
    request.headers().set(http::signature_header, "libranet=:AA==:");
    return request;
}

// A connection that carries no node's signature. It came from an address set
// aside for documentation (RFC 5737), and a port the system might pick for a
// client, and reached another such address, at the port a node might listen
// on.
inline web::ConnectionInfo unsigned_connection() {
    constexpr net::Address::Port remote_port = 50'000;
    constexpr net::Address::Port local_port = 8'080;

    return {net::Address("192.0.2.1", remote_port), net::Address("198.51.100.1", local_port)};
}

template<typename Handler>
http::Response answer(const Handler& handler, const http::Request& request,
                      web::ConnectionInfo connection = unsigned_connection()) {
    http::Response response;

    handler(request, response, connection);
    return response;
}

// The status handler answers request with, on a connection that carries no
// node's signature.
template<typename Handler>
int status_of(const Handler& handler, const http::Request& request) {
    return answer(handler, request).status_code();
}

inline std::string problem_type(const http::Response& response) {
    return types::Json::parse(response.body()).at("type").string();
}

} // namespace fixtures
