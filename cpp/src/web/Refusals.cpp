#include "Refusals.hpp"

#include <string>

#include "ConnectionInfo.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "logger/Logger.hpp"

using http::Problem;
using http::Request;
using http::Response;
using std::string;

namespace web {

string Refusals::description_of(const Request& request, const ConnectionInfo& connection) {
    return request.request_line() + " from " + connection.remote_address().to_string() + ":";
}

void Refusals::answer(const Problem& problem, const Request& request,
                      const ConnectionInfo& connection, Response& response) {
    lDebug << "Refused" << description_of(request, connection) << problem.detail();
    problem.answer(response);
}

} // namespace web
