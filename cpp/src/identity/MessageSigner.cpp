#include "MessageSigner.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "http/HeaderNames.hpp"
#include "http/Methods.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/StructuredField.hpp"
#include "identity/ContentDigest.hpp"
#include "identity/NodeIdentity.hpp"
#include "identity/SignatureBase.hpp"
#include "types/Check.hpp"

using http::content_digest_header;
using http::head_method;
using http::Request;
using http::Response;
using http::signature_header;
using http::signature_input_header;
using http::StructuredField;
using identity::ContentDigest;
using identity::NodeIdentity;
using identity::SignatureBase;
using std::nullopt;
using std::string;
using types::Check;

namespace {

// Adds to message the Content-Digest of its body, when it has one, and the
// signature identity makes of it at created. The digest goes first, as the
// signature covers it.
template<typename Message>
void sign_as(const NodeIdentity& identity, SignatureBase::Time created, Message& message) {
    if (!message.body().empty()) {
        message.headers().set(content_digest_header,
                              ContentDigest::of(message.body()).to_string());
    }

    const auto base = SignatureBase::of(message, {created, identity.id().to_string(), nullopt});
    StructuredField signature_input;
    StructuredField signature;

    signature_input.set(string(SignatureBase::label), base.signature_params());
    signature.set(string(SignatureBase::label),
                  StructuredField::Item{identity.sign(base.to_string()), {}});
    message.headers().set(signature_input_header, signature_input.to_string());
    message.headers().set(signature_header, signature.to_string());
}

} // namespace

namespace identity {

MessageSigner::MessageSigner(const NodeIdentity& identity, ClockFunction clock)
    : m_identity(&identity)
    , m_clock(Check::present(std::move(clock), "A MessageSigner's clock")) {}

void MessageSigner::sign(Request& request) const {
    sign_as(*m_identity, m_clock(), request);
}

void MessageSigner::sign(Response& response) const {
    sign_as(*m_identity, m_clock(), response);
}

void MessageSigner::sign_answer(const Request& request, Response& response) const {
    if (head_method != request.method()) {
        sign(response);
        return;
    }

    auto body = string(response.body());

    response.set_body("");
    sign(response);
    response.set_body(std::move(body));
}

} // namespace identity
