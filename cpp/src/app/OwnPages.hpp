#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "Registry.hpp"
#include "http/Request.hpp"

namespace app {

// Which application's page a request came from, as its Referer names it
// (HttpApi §2.5). As web::RefererPage says, this is not a protection. No
// refusal gives the page's path, which could be one not to be repeated.
class OwnPages {
public:
    struct Page {
        // Its name in Registry, or chaos_name.
        std::string application;
        bool is_trusted = false;
    };

    // The Chaos page's (§13.6.6), which is in no Registry. It counts as a
    // trusted application's.
    static constexpr std::string_view chaos_name = "chaos";

    // registry must outlive this. Each method below throws what it throws when
    // its file cannot be read.
    explicit OwnPages(const Registry& registry);

    // Throws std::invalid_argument when request names no application's page,
    // as one beneath /config is not.
    [[nodiscard]] Page page_of(const http::Request& request) const;

    // Each is why request is refused, or nothing when it is not.

    // Unless it is from any application's page.
    [[nodiscard]] std::optional<std::string> refusal(const http::Request& request) const;
    // Unless it is from a page of application, whatever the name's case.
    [[nodiscard]] std::optional<std::string>
    application_refusal(const http::Request& request, std::string_view application) const;
    // Unless it is from a page of a trusted application.
    [[nodiscard]] std::optional<std::string> trusted_refusal(const http::Request& request) const;

private:
    const Registry* m_registry;
};

} // namespace app
