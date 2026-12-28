#include "Problem.hpp"

#include <chrono>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "HeaderNames.hpp"
#include "Request.hpp"
#include "Response.hpp"
#include "ResponseCode.hpp"
#include "types/Json.hpp"

using http::Problem;
using http::ResponseCode;
using std::initializer_list;
using std::invalid_argument;
using std::optional;
using std::string;
using std::string_view;
using std::chrono::milliseconds;
using types::Json;

namespace {

using Type = Problem::Type;

// What HttpApi §17.2 says of a problem type.
struct Definition {
    string_view name; // The last segment of its URI
    string_view title;
};

Definition definition_of(Type type) {
    switch (type) {
        case Type::InvalidContentAddress:
            return {"invalid-content-address", "Invalid content address"};
        case Type::InvalidSearchPrefix: return {"invalid-search-prefix", "Invalid search prefix"};
        case Type::ContentUnavailable:
            return {"content-unavailable", "Content temporarily unavailable"};
        case Type::ContentTooLarge: return {"content-too-large", "Content too large"};
        case Type::SignatureRequired: return {"signature-required", "Signature required"};
        case Type::InvalidSignature: return {"invalid-signature", "Invalid signature"};
        case Type::InvalidList: return {"invalid-list", "Invalid list"};
        case Type::CredentialRequired: return {"credential-required", "Credential required"};
        case Type::InvalidRequest: return {"invalid-request", "Invalid request"};
        case Type::UnusableBundle: return {"unusable-bundle", "Unusable bundle"};
        case Type::BundleAuthenticationRequired:
            return {"bundle-authentication-required", "Authentication required"};
        case Type::SessionRequired: return {"session-required", "Session required"};
        case Type::InvalidBundleSignature:
            return {"invalid-bundle-signature", "Invalid bundle signature"};
        case Type::WrongKey: return {"wrong-key", "Wrong key"};
    }

    throw invalid_argument("Not a problem type: " + std::to_string(static_cast<int>(type)));
}

ResponseCode::Status checked(ResponseCode::Status status) {
    const ResponseCode code(status);

    if (!code.is_error()) {
        throw invalid_argument("A problem's status must be an error: "
                               + std::to_string(code.code()));
    }

    return status;
}

Type checked(Type type) {
    (void)definition_of(type);
    return type;
}

} // namespace

namespace http {

Problem::Problem(ResponseCode::Status status, string detail)
    : m_status(checked(status))
    , m_detail(std::move(detail)) {}

Problem::Problem(Type type, ResponseCode::Status status, string detail)
    : m_type(checked(type))
    , m_status(checked(status))
    , m_detail(std::move(detail)) {}

optional<Problem::Type> Problem::type() const noexcept {
    return m_type;
}

string Problem::type_uri() const {
    if (!m_type) {
        return string(about_blank);
    }

    return string(type_base) + string(definition_of(*m_type).name);
}

string_view Problem::title() const {
    if (!m_type) {
        return ResponseCode::default_reason_phrase(m_status);
    }

    return definition_of(*m_type).title;
}

ResponseCode::Status Problem::status() const noexcept {
    return m_status;
}

const string& Problem::detail() const noexcept {
    return m_detail;
}

Json Problem::to_json() const {
    Json::Object members;

    members["type"] = type_uri();
    members["title"] = string(title());
    members["status"] = ResponseCode(m_status).code();
    members["detail"] = m_detail;
    return Json(std::move(members));
}

void Problem::answer(Response& response) const {
    response.answer(m_status, content_type, to_json().to_string());
}

void Problem::answer_not_found(Response& response) {
    Problem(ResponseCode::Status::NotFound, "No resource exists at this path.").answer(response);
}

void Problem::answer_method_not_allowed(const Request& request,
                                        initializer_list<string_view> allowed,
                                        Response& response) {
    const Problem problem(ResponseCode::Status::MethodNotAllowed,
                          string(request.method()) + " is not supported for this resource.");

    // Mistaken: the problem keeps its own copy of the detail, not a view of
    // the temporary. cppcheck loses Problem's constructors in a file that
    // names it with `using`.
    // cppcheck-suppress danglingTemporaryLifetime
    problem.answer(response);

    string methods;

    for (const auto method : allowed) {
        if (!methods.empty()) {
            methods += ", ";
        }

        methods += method;
    }

    response.headers().set(allow_header, methods);
}

bool Problem::accept_or_answer(string_view path, const Request& request, string_view method,
                               Response& response) {
    if (request.path() != path) {
        answer_not_found(response);
        return false;
    }

    if (request.method() != method) {
        answer_method_not_allowed(request, {method}, response);
        return false;
    }

    return true;
}

// The answer is not to be kept, as a retry is meant to find the content
// (HttpApi §20). The problem's retry_after repeats Retry-After (§17.2), and
// each carries whole seconds.
void Problem::answer_unavailable(string detail,
                                 milliseconds retry_after_ms,
                                 Response& response) {
    const Problem problem(Type::ContentUnavailable, ResponseCode::Status::ServiceUnavailable,
                          std::move(detail));
    auto body = problem.to_json();
    const auto seconds = std::chrono::ceil<std::chrono::seconds>(retry_after_ms).count();

    body["retry_after"] = seconds;
    response.answer(problem.status(), content_type, body.to_string());
    response.headers().set(retry_after_header, std::to_string(seconds));
    response.headers().set(cache_control_header, "no-store");
}

} // namespace http
