#include "SettingsReader.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "SettingsFile.hpp"
#include "logger/Logger.hpp"
#include "types/Converter.hpp"

using node::SettingsFile;
using node::SettingsReader;
using std::domain_error;
using std::exception;
using std::invalid_argument;
using std::isfinite;
using std::llround;
using std::nullopt;
using std::optional;
using std::out_of_range;
using std::size_t;
using std::stod;
using std::string;
using std::to_string;
using std::uintmax_t;
using std::vector;
using types::Converter;

namespace {

// The number text, what the setting name is given as, is, or nothing when it
// is not all one finite number.
optional<double> finite_number(const string& name, const string& text) {
    size_t used = 0;

    try {
        const auto number = stod(text, &used);

        return used == text.size() && isfinite(number) ? optional(number) : nullopt;
    } catch (const exception& error) {
        lDebug << "Could not read the setting" << name + ":" << error.what();
        return nullopt;
    }
}

} // namespace

namespace node {

SettingsReader::SettingsReader(SettingsFile settings)
    : m_settings(std::move(settings)) {}

bool SettingsReader::has(const string& name) {
    m_used.insert(name);
    return m_settings.has(name);
}

string SettingsReader::text(const string& name, const string& fallback) {
    if (!has(name)) {
        return fallback;
    }

    try {
        return m_settings.value(name);
    } catch (const domain_error& error) {
        lDebug << "Could not read the setting" << name + ":" << error.what();
        throw invalid_argument(name + ": must be one value, not a list");
    }
}

SettingsFile::List SettingsReader::list(const string& name, SettingsFile::List fallback) {
    if (!has(name)) {
        return fallback;
    }

    try {
        return m_settings.list(name);
    } catch (const domain_error& error) {
        lDebug << "Could not read the setting" << name + ":" << error.what();
        throw invalid_argument(name + ": must be a list, not one value");
    }
}

SettingsReader::Milliseconds SettingsReader::seconds(const string& name, Milliseconds fallback_ms,
                                                     Zero zero) {
    constexpr double milliseconds_per_second = 1'000.0;

    if (!has(name)) {
        return fallback_ms;
    }

    const auto value = text(name, "");
    const auto* const least = Zero::Allowed == zero ? "0" : "more than 0";
    const auto refused = [&name, &value, least] {
        return invalid_argument(name + ": must be a number of seconds, " + least + ", not '"
                                + value + "'");
    };
    const auto number = finite_number(name, value);

    if (!number || *number < 0.0 || *number > static_cast<double>(max_seconds)
        || (Zero::Refused == zero && *number <= 0.0)) {
        throw refused();
    }

    const Milliseconds duration_ms(
        static_cast<Milliseconds::rep>(llround(*number * milliseconds_per_second)));

    if (Zero::Refused == zero && duration_ms <= Milliseconds::zero()) {
        throw invalid_argument(name + ": must be at least 0.001 seconds, not '" + value + "'");
    }

    return duration_ms;
}

double SettingsReader::fraction(const string& name, double fallback) {
    if (!has(name)) {
        return fallback;
    }

    const auto value = text(name, "");
    const auto number = finite_number(name, value);

    if (!number || *number < 0.0 || *number > 1.0) {
        throw invalid_argument(name + ": must be a number from 0 to 1, not '" + value + "'");
    }

    return *number;
}

optional<uintmax_t> SettingsReader::optional_whole_number(const string& name, uintmax_t least,
                                                          uintmax_t most) {
    if (!has(name)) {
        return nullopt;
    }

    const auto value = text(name, "");
    const auto refused = [&name, &value, least, most] {
        return invalid_argument(name + ": must be a whole number from " + to_string(least)
                                + " to " + to_string(most) + ", not '" + value + "'");
    };

    uintmax_t number = 0;

    try {
        number = Converter::parse_decimal<uintmax_t>(value);
    } catch (const invalid_argument& error) {
        lDebug << "Could not read the setting" << name + ":" << error.what();
        throw refused();
    } catch (const out_of_range& error) {
        lDebug << "Could not read the setting" << name + ":" << error.what();
        throw refused();
    }

    if (number < least || number > most) {
        throw refused();
    }

    return number;
}

vector<string> SettingsReader::names() const {
    return m_settings.names();
}

bool SettingsReader::is_used(const string& name) const {
    return m_used.find(name) != m_used.end();
}

string SettingsReader::given_text(const string& name) const {
    try {
        return m_settings.value(name);
    } catch (const domain_error& error) {
        lDebug << "Showing the setting" << name << "as a list:" << error.what();

        string listed;

        for (const auto& value : m_settings.list(name)) {
            listed += (listed.empty() ? "" : ", ") + value;
        }

        return "[" + listed + "]";
    }
}

} // namespace node
