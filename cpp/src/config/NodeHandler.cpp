#include "NodeHandler.hpp"

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "net/Address.hpp"
#include "storage/Identifier.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using config::NodeHandler;
using http::get_method;
using http::json_content_type;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using net::Address;
using std::invalid_argument;
using std::string;
using std::vector;
using storage::Identifier;
using types::Json;
using web::ConnectionInfo;

namespace {

using Status = ResponseCode::Status;

// The endpoint the node advertises: the first of own_endpoints. Throws
// invalid_argument when there is none.
const string& advertised(const vector<string>& own_endpoints) {
    if (own_endpoints.empty()) {
        throw invalid_argument("The node must be named at an endpoint to say where it is reached");
    }

    return own_endpoints.front();
}

// What a GET of /config/api/node is answered: the node's id, where its main
// port listens, and the endpoint it advertises, as the Python node names
// them.
string description_of(const Identifier& own_id, const Address& main_address,
                      const vector<string>& own_endpoints) {
    return Json(Json::Object{
                    {"node_id", Json(own_id.to_string())},
                    {"listen_address", Json(main_address.host())},
                    {"listen_port", Json(int{main_address.port()})},
                    {"advertised_endpoint", Json(advertised(own_endpoints))},
                })
        .to_string();
}

} // namespace

namespace config {

NodeHandler::NodeHandler(const Identifier& own_id, const Address& main_address,
                         const vector<string>& own_endpoints)
    : m_body(description_of(own_id, main_address, own_endpoints)) {}

void NodeHandler::operator()(const Request& request, Response& response,
                             const ConnectionInfo& /*connection*/) const {
    if (request.path() != path) {
        Problem::answer_not_found(response);
        return;
    }

    if (get_method != request.method()) {
        Problem::answer_method_not_allowed(request, {get_method}, response);
        return;
    }

    response.answer(Status::Ok, json_content_type, m_body);
}

} // namespace config
