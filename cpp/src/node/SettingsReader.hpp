#pragma once

#include <chrono>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "SettingsFile.hpp"

namespace node {

// Reads the settings of a file as the kinds of value the node uses, and
// records each name it is asked for, so that those the node does not use can
// be told. Each that reads a setting throws std::invalid_argument, naming it,
// for one that is not of its kind.
class SettingsReader {
public:
    using Milliseconds = std::chrono::milliseconds;

    // Whether a duration may be zero, or must be more.
    enum class Zero : std::uint8_t {
        Allowed,
        Refused,
    };

    // The longest a duration may be: far longer than any setting needs, and
    // short enough that no clock overflows reaching it.
    static constexpr std::uintmax_t max_seconds = 1'000'000'000;

    explicit SettingsReader(SettingsFile settings);

    [[nodiscard]] bool has(const std::string& name);

    // Each gives fallback when the file does not give the setting.
    [[nodiscard]] std::string text(const std::string& name, const std::string& fallback);
    [[nodiscard]] SettingsFile::List list(const std::string& name, SettingsFile::List fallback);
    template<typename Number>
    [[nodiscard]] Number
    whole_number(const std::string& name, Number fallback, std::uintmax_t least,
                 std::uintmax_t most = static_cast<std::uintmax_t>(
                     std::numeric_limits<Number>::max()));

    // A number of seconds, which may have a fraction, to the millisecond.
    [[nodiscard]] Milliseconds seconds(const std::string& name, Milliseconds fallback_ms,
                                       Zero zero = Zero::Refused);

    // A number from 0 to 1, which may have a fraction.
    [[nodiscard]] double fraction(const std::string& name, double fallback);

    // A whole number from least to most, or nothing when the file does not
    // give it.
    [[nodiscard]] std::optional<std::uintmax_t>
    optional_whole_number(const std::string& name, std::uintmax_t least,
                          std::uintmax_t most = std::numeric_limits<std::uintmax_t>::max());

    // Those the file gives, in order.
    [[nodiscard]] std::vector<std::string> names() const;

    // Whether the setting has been read, or looked for with has().
    [[nodiscard]] bool is_used(const std::string& name) const;

    // For the log: one value, or a list of them, as YAML writes one on a line.
    // Throws std::out_of_range if the file does not give it.
    [[nodiscard]] std::string given_text(const std::string& name) const;

private:
    SettingsFile m_settings;
    std::set<std::string> m_used;
};

template<typename Number>
Number SettingsReader::whole_number(const std::string& name, Number fallback, std::uintmax_t least,
                                    std::uintmax_t most) {
    const auto given = optional_whole_number(name, least, most);

    return given ? static_cast<Number>(*given) : fallback;
}

} // namespace node
