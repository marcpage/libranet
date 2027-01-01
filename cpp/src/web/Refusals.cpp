#include "Refusals.hpp"

#include <stdexcept>
#include <string>

#include "ConnectionInfo.hpp"
#include "http/HeaderNames.hpp"
#include "http/MediaTypes.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "types/Converter.hpp"

using http::content_type_header;
using http::json_content_type;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using std::invalid_argument;
using std::string;
using types::Converter;

namespace {

// What is wrong with the Content-Type of request, whose body does not say it
// is JSON.
string media_type_fault(const Request& request) {
    const auto named = Converter::trimmed(request.headers().get(content_type_header, ""));
    const auto instead = named.empty() ? string("and this request names none")
                                       : "not " + string(named);

    return "A request body's Content-Type must be " + string(json_content_type) + ", " + instead;
}

} // namespace

namespace web {

string Refusals::description_of(const Request& request, const ConnectionInfo& connection) {
    return request.request_line() + " from " + connection.remote_address().to_string() + ":";
}

void Refusals::answer(const Problem& problem, const Request& request,
                      const ConnectionInfo& connection, Response& response) {
    lDebug << "Refused" << description_of(request, connection) << problem.detail();
    problem.answer(response);
}

void Refusals::answer_invalid(Problem::Type type, const invalid_argument& error,
                              const Request& request, const ConnectionInfo& connection,
                              Response& response) {
    answer(Problem(type, ResponseCode::Status::BadRequest, error.what()), request, connection,
           response);
}

bool Refusals::accept_json_or_answer(const Request& request, const ConnectionInfo& connection,
                                     Response& response) {
    if (request.carries_json()) {
        return true;
    }

    answer(Problem(ResponseCode::Status::UnsupportedMediaType, media_type_fault(request)), request,
           connection, response);
    return false;
}

} // namespace web
