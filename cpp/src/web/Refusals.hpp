#pragma once

#include <stdexcept>
#include <string>

#include "ConnectionInfo.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"

namespace web {

// How a handler turns a request down, so that each is logged alike.
class Refusals {
public:
    // request, and who sent it on connection, as a refusal is logged:
    // "GET /data/client from 192.0.2.1:50000:".
    [[nodiscard]] static std::string description_of(const http::Request& request,
                                                    const ConnectionInfo& connection);
    // Answers request, on connection, with problem, which says why it is
    // refused, and logs it.
    static void answer(const http::Problem& problem, const http::Request& request,
                       const ConnectionInfo& connection, http::Response& response);
    // Answers 400 as above, with a problem of type, saying what error does.
    static void answer_invalid(http::Problem::Type type, const std::invalid_argument& error,
                               const http::Request& request, const ConnectionInfo& connection,
                               http::Response& response);
    // Whether request, on connection, says its body is JSON. When it does not,
    // it has been answered 415. A page of another site can send a form's types
    // without asking this node first, and JSON it cannot (HttpApi §2.3.3).
    [[nodiscard]] static bool accept_json_or_answer(const http::Request& request,
                                                    const ConnectionInfo& connection,
                                                    http::Response& response);

    Refusals() = delete;
    ~Refusals() = delete;
    Refusals(const Refusals&) = delete;
    Refusals& operator=(const Refusals&) = delete;
    Refusals(Refusals&&) = delete;
    Refusals& operator=(Refusals&&) = delete;
};

} // namespace web
