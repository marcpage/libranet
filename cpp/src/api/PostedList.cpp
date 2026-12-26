#include "PostedList.hpp"

#include <stdexcept>

#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "web/ConnectionInfo.hpp"

using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using std::invalid_argument;
using web::ConnectionInfo;

namespace api {

void PostedList::_refuse(const invalid_argument& error, const Request& request, Response& response,
                         const ConnectionInfo& connection) {
    lDebug << "Refused the list posted to" << request.path() << "from"
           << connection.remote_address().to_string() + ":" << error.what();
    Problem(Problem::Type::InvalidList, ResponseCode::Status::BadRequest, error.what())
        .answer(response);
}

} // namespace api
