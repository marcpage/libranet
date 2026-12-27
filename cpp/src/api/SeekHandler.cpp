#include "SeekHandler.hpp"

#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>

#include "PostedList.hpp"
#include "http/ApiPaths.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "protocol/SeekList.hpp"
#include "web/ConnectionInfo.hpp"

using api::PostedList;
using http::get_method;
using http::post_method;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::seek_path;
using protocol::SeekList;
using std::initializer_list;
using std::size_t;
using std::string;
using std::string_view;
using web::ConnectionInfo;

namespace {

using Status = ResponseCode::Status;

// The methods /data/seek takes, as Allow names them.
constexpr initializer_list<string_view> allowed_methods{get_method, post_method};

// The node whose signature the connection carries, or, when it carries
// none, the address it came from.
string sender_of(const ConnectionInfo& connection) {
    if (const auto& node = connection.node()) {
        return node->to_string();
    }

    return connection.remote_address().to_string();
}

// Takes what a peer seeks, which nothing here acts on yet, so that the peer
// is answered as the specification asks (HttpApi §10.7). The list is
// decompressed to no more than list_bytes.
void answer_post(size_t list_bytes, const Request& request, Response& response,
                 const ConnectionInfo& connection) {
    const auto list = PostedList::read<SeekList>(request, response, connection, list_bytes);

    if (!list) {
        return;
    }

    lInfo << sender_of(connection) << "seeks" << list->data().size() << "identifiers and"
          << list->search().size() << "prefixes";
    response.set_status_code(Status::Accepted);
}

} // namespace

namespace api {

SeekHandler::SeekHandler(size_t list_bytes, size_t served_bytes)
    : m_list_bytes(list_bytes)
    , m_served_bytes(served_bytes)
    , m_body(SeekList().body(m_served_bytes).text) {}

void SeekHandler::set_list(const SeekList& new_list) {
    m_body.set_text(new_list.body(m_served_bytes).text);
}

void SeekHandler::operator()(const Request& request, Response& response,
                             const ConnectionInfo& connection) const {
    if (request.path() != seek_path) {
        Problem::answer_not_found(response);
        return;
    }

    const auto method = request.method();

    if (get_method == method) {
        m_body.answer(response);
    } else if (post_method == method) {
        answer_post(m_list_bytes, request, response, connection);
    } else {
        Problem::answer_method_not_allowed(request, allowed_methods, response);
    }
}

} // namespace api
