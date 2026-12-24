#pragma once

#include <string>
#include <string_view>

#include "http/Request.hpp"

namespace web {

// The page a request's Referer names, at the host and port its Host names
// (HTTP API §2.5). A script names the page it stands in for, as curl -e does,
// so this is not a protection: it keeps out a request that no page made.
class RefererPage {
public:
    static constexpr std::string_view referer_header = "Referer";

    // A port either header leaves out is the default of the Referer's scheme,
    // which is not compared, since Host carries none. Throws
    // std::invalid_argument when request names no page there, never giving
    // the path it names, which could be one not to be repeated.
    [[nodiscard]] static RefererPage of(const http::Request& request);

    // Percent-decoded, without a query.
    [[nodiscard]] const std::string& path() const noexcept;

private:
    std::string m_path;

    explicit RefererPage(std::string path);
};

} // namespace web
