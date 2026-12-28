#include "PostedList.hpp"

#include <stdexcept>

#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Refusals.hpp"

using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using std::invalid_argument;
using web::ConnectionInfo;
using web::Refusals;

namespace api {

void PostedList::_refuse(const invalid_argument& error, const Request& request, Response& response,
                         const ConnectionInfo& connection) {
    Refusals::answer(
        Problem(Problem::Type::InvalidList, ResponseCode::Status::BadRequest, error.what()),
        request, connection, response);
}

} // namespace api
