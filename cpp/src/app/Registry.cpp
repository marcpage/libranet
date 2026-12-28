#include "Registry.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "OwnPages.hpp"
#include "Shipped.hpp"
#include "http/ApiPaths.hpp"
#include "http/Url.hpp"
#include "types/Converter.hpp"

using app::OwnPages;
using app::Registry;
using http::config_api_path;
using http::config_path;
using http::Url;
using std::array;
using std::find;
using std::invalid_argument;
using std::min;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using types::Converter;

namespace {

constexpr char separator = '/';

// HttpApi §2.
constexpr array<string_view, 4> reserved_names{
    "data",
    "web",
    OwnPages::chaos_name,
    Registry::config_name,
};

// Whether name, in lower case, is reserved.
bool is_reserved(string_view name) {
    return find(reserved_names.begin(), reserved_names.end(), name) != reserved_names.end();
}

bool is_segment(string_view name) {
    return !name.empty() && "." != name && ".." != name
           && string_view::npos == name.find(separator) && string_view::npos == name.find('\0');
}

// Throws invalid_argument for a name, in lower case, that no application may
// have.
void check_name(const string& name) {
    if (is_reserved(name) && Registry::config_name != name) {
        throw invalid_argument("An application must not have a reserved name: " + name);
    }

    if (!is_segment(name) && Registry::root_name != name) {
        throw invalid_argument("An application's name must be one path segment, or \"/\": "
                               + name);
    }
}

// A path's first segment, in lower case, and what follows it.
struct SplitPath {
    string name;
    string rest;
};

SplitPath split(string_view path) {
    const auto name_start = 0 == path.find(separator) ? 1U : 0U;
    const auto name_end = min(path.find(separator, name_start), path.size());

    return {
        Converter::lower_case(path.substr(name_start, name_end - name_start)),
        string(path.substr(name_end)),
    };
}

// Whether rest, what follows /config in a path, is /api, or is beneath it.
bool is_api(string_view rest) {
    constexpr auto api = config_api_path.substr(config_path.size());

    return Url::is_at_or_beneath(rest, api);
}

} // namespace

namespace app {

Registry::Registry(const Shipped::BundlesByName& bundles) {
    for (const auto& [given_name, bundle] : bundles) {
        const auto name = Converter::lower_case(given_name);

        check_name(name);

        const Application application{bundle, config_name != name};

        if (!m_applications.emplace(name, application).second) {
            throw invalid_argument("Two applications must not have the same name: " + name);
        }
    }
}

const Registry::Applications& Registry::applications() const noexcept {
    return m_applications;
}

optional<Registry::Place> Registry::place_of(string_view path) const {
    const auto [name, rest] = split(path);

    if (is_reserved(name)) {
        return nullopt;
    }

    const auto named = m_applications.find(name);

    if (m_applications.end() != named) {
        return Place{name, named->second, rest};
    }

    const auto root = m_applications.find(string(root_name));

    if (m_applications.end() == root) {
        return nullopt;
    }

    return Place{root->first, root->second, string(path)};
}

optional<Registry::Place> Registry::config_place_of(string_view path) const {
    const auto [name, rest] = split(path);
    const auto config = m_applications.find(string(config_name));

    if (config_name != name || m_applications.end() == config || is_api(rest)) {
        return nullopt;
    }

    return Place{name, config->second, rest};
}

} // namespace app
