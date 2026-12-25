#include "OwnPages.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "Registry.hpp"
#include "http/Request.hpp"
#include "types/Converter.hpp"
#include "web/RefererPage.hpp"

using app::OwnPages;
using http::Request;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using types::Converter;
using web::RefererPage;

namespace {

// Whether path, percent-decoded, is /chaos, or beneath it, whatever its case.
bool is_chaos_page(string_view path) {
    const auto lower_path = Converter::lower_case(path);
    const auto chaos_path = "/" + string(OwnPages::chaos_name);

    return lower_path == chaos_path || 0 == lower_path.rfind(chaos_path + '/', 0);
}

// The refusal of a request that error says is from no application's page.
string no_page_refusal(const invalid_argument& error) {
    return "This is served only to this node's own pages: " + string(error.what()) + ".";
}

} // namespace

namespace app {

OwnPages::OwnPages(const Registry& registry)
    : m_registry(&registry) {}

OwnPages::Page OwnPages::page_of(const Request& request) const {
    const auto path = RefererPage::of(request).path();

    if (is_chaos_page(path)) {
        return {string(chaos_name), true};
    }

    // No application is served at a path that is not UTF-8.
    const auto place = Converter::is_utf8(path) ? m_registry->place_of(path) : nullopt;

    if (!place) {
        throw invalid_argument("The Referer names no application's page on this port");
    }

    return {place->name, place->application.is_trusted};
}

optional<string> OwnPages::refusal(const Request& request) const {
    try {
        (void)page_of(request);
    } catch (const invalid_argument& error) {
        return no_page_refusal(error);
    }

    return nullopt;
}

optional<string> OwnPages::application_refusal(const Request& request,
                                               string_view application) const {
    const auto name = Converter::lower_case(application);

    try {
        const auto page = page_of(request);

        if (name == page.application) {
            return nullopt;
        }

        return "This is served only to the pages of the application '" + name
               + "'; the Referer names a page of '" + page.application + "'.";
    } catch (const invalid_argument& error) {
        return no_page_refusal(error);
    }
}

optional<string> OwnPages::trusted_refusal(const Request& request) const {
    try {
        const auto page = page_of(request);

        if (page.is_trusted) {
            return nullopt;
        }

        return "This is served only to the pages of applications the operator trusts; the "
               "Referer names a page of '"
               + page.application + "', which is not trusted.";
    } catch (const invalid_argument& error) {
        return no_page_refusal(error);
    }
}

} // namespace app
