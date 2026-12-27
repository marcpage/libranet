#include "RefererPage.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "http/HeaderNames.hpp"
#include "http/Headers.hpp"
#include "http/Request.hpp"
#include "http/Url.hpp"
#include "types/Converter.hpp"

using http::Headers;
using http::host_header;
using http::referer_header;
using http::Request;
using http::Url;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using std::to_string;
using types::Converter;

namespace {

// The page referer, as a Referer header gives it, names: an address of a page
// served over HTTP. Nothing when it names none.
optional<Url> page_named_by(string_view referer) {
    auto page = Url::parse(Headers::trim_whitespace(referer));

    if (!page || page->host().empty()) {
        return nullopt;
    }

    const auto scheme = Converter::lower_case(page->scheme());

    if ("http" != scheme && "https" != scheme) {
        return nullopt;
    }

    return page;
}

// Whether page is at the host and port host, as a Host header gives it,
// names. A port host leaves out is the default of page's scheme. The scheme
// is not compared, since host carries none.
bool is_at(const Url& page, string_view host) {
    auto here = Url::parse(Headers::trim_whitespace(host));

    if (!here || !here->scheme().empty() || here->host().empty()) {
        return false;
    }

    here->set_scheme(string(page.scheme()));
    return Converter::equal_ignoring_case(page.host(), here->host())
           && page.effective_port() == here->effective_port();
}

// The host and port of page, as a refusal names them. Never its path, which
// could be a page's the operator would not have repeated.
string host_and_port(const Url& page) {
    const auto host = string(page.host());
    const auto port = to_string(page.effective_port().value_or(0));

    return (string::npos == host.find(':') ? host : "[" + host + "]") + ":" + port;
}

} // namespace

namespace web {

RefererPage RefererPage::of(const Request& request) {
    const auto& headers = request.headers();
    const auto referer = headers.get(referer_header);

    if (!referer) {
        throw invalid_argument("The request carries no Referer");
    }

    const auto page = page_named_by(*referer);

    if (!page) {
        throw invalid_argument("The Referer is not an address of a page served over HTTP");
    }

    const auto host = headers.get(host_header).value_or("");

    if (!is_at(*page, host)) {
        throw invalid_argument("The Referer names a page at " + host_and_port(*page)
                               + ", and the Host header names '" + string(host) + "'");
    }

    return RefererPage(page->path());
}

const string& RefererPage::path() const noexcept {
    return m_path;
}

RefererPage::RefererPage(string path)
    : m_path(std::move(path)) {}

} // namespace web
