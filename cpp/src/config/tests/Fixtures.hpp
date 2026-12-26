#pragma once

#include <string>
#include <utility>

#include "http/Request.hpp"
#include "peer/PeerConnection.hpp"

// What more than one of the config tests uses: requests, and the timeouts
// of a dial.
namespace fixtures {

// A request of method for uri, with nothing else.
inline http::Request request_of(std::string method, std::string uri) {
    http::Request request;

    request.set_method(std::move(method));
    request.set_uri(std::move(uri));
    return request;
}

// The Python node's timeouts, as peer::Connections is given them by default.
inline peer::PeerConnection::Limits python_limits() {
    return {};
}

} // namespace fixtures
