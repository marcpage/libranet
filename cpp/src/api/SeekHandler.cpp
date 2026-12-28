#include "SeekHandler.hpp"

#include <cstddef>
#include <string>

#include "PostedList.hpp"
#include "http/ApiPaths.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "protocol/SeekList.hpp"
#include "web/ConnectionInfo.hpp"

using api::PostedList;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::seek_path;
using protocol::SeekList;
using std::size_t;
using web::ConnectionInfo;

namespace {

using Status = ResponseCode::Status;

// Takes what a peer seeks, which nothing here acts on yet, so that the peer
// is answered as the specification asks (HttpApi §10.7). The list is
// decompressed to no more than max_decompressed_list_bytes.
void answer_post(size_t max_decompressed_list_bytes, const Request& request, Response& response,
                 const ConnectionInfo& connection) {
    const auto list =
        PostedList::read<SeekList>(request, response, connection, max_decompressed_list_bytes);

    if (!list) {
        return;
    }

    lInfo << connection.sender() << "seeks" << list->data().size() << "identifiers and"
          << list->search().size() << "prefixes";
    response.set_status_code(Status::Accepted);
}

} // namespace

namespace api {

SeekHandler::SeekHandler(size_t max_decompressed_list_bytes, size_t max_served_bytes)
    : m_max_decompressed_list_bytes(max_decompressed_list_bytes)
    , m_max_served_bytes(max_served_bytes)
    , m_body(SeekList().body(m_max_served_bytes).text) {}

void SeekHandler::set_list(const SeekList& new_list) {
    m_body.set_text(new_list.body(m_max_served_bytes).text);
}

void SeekHandler::operator()(const Request& request, Response& response,
                             const ConnectionInfo& connection) const {
    m_body.serve(seek_path, request, response, [&] {
        answer_post(m_max_decompressed_list_bytes, request, response, connection);
    });
}

} // namespace api
