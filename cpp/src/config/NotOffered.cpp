#include "NotOffered.hpp"

#include <string>
#include <string_view>

#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "http/Url.hpp"
#include "web/ConnectionInfo.hpp"

using config::NotOffered;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::Url;
using std::string;
using std::string_view;
using web::ConnectionInfo;

namespace {

using Status = ResponseCode::Status;

// Whether path is feature's.
bool has(const NotOffered::Feature& feature, string_view path) {
    return feature.beneath ? Url::is_at_or_beneath(path, feature.path) : path == feature.path;
}

} // namespace

namespace config {

NotOffered::NotOffered(const Feature& feature) noexcept
    : m_feature(feature) {}

void NotOffered::operator()(const Request& request, Response& response,
                            const ConnectionInfo& /*connection*/) const {
    if (!has(m_feature, request.path())) {
        Problem::answer_not_found(response);
        return;
    }

    Problem(Status::NotFound, "This node does not offer " + string(m_feature.name) + " yet.")
        .answer(response);
}

} // namespace config
