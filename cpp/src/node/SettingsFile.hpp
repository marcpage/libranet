#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace node {

// The settings a YAML file gives, laid out as the Python node's libranet.yaml
// is. A setting is named by its section and name, as
// "storage.max_storage_bytes", and kept as the text the file gives.
class SettingsFile {
public:
    using List = std::vector<std::string>;
    using Value = std::variant<std::string, List>;
    using Milliseconds = std::chrono::milliseconds;

    // Whether a duration may be zero, or must be more.
    enum class Zero : std::uint8_t {
        Allowed,
        Refused,
    };

    // Far more than the Python node's few hundred settings, and a bound on
    // what an alias that repeats a list can make it hold.
    static constexpr std::size_t max_values = 10'000;

    // The longest a duration may be: far longer than any setting needs, and
    // short enough that no clock overflows reaching it.
    static constexpr double most_seconds = 1e9;

    // A document with nothing in it has no settings. Throws
    // std::invalid_argument for text that is not one YAML document of sections
    // of settings, holds what is not UTF-8, or gives more than max_values
    // values.
    [[nodiscard]] static SettingsFile parse(std::string_view text);

    // Throws std::runtime_error if it cannot be read, and
    // std::invalid_argument, naming the file, for what parse() refuses.
    [[nodiscard]] static SettingsFile load(const std::filesystem::path& file);

    // In order.
    [[nodiscard]] std::vector<std::string> names() const;
    [[nodiscard]] bool has(const std::string& name) const;

    // Throws std::out_of_range if there is no such setting, and
    // std::domain_error if it is a list.
    [[nodiscard]] const std::string& value(const std::string& name) const;

    // Throws std::out_of_range if there is no such setting, and
    // std::domain_error if it is a single value.
    [[nodiscard]] const List& list(const std::string& name) const;

    // One value, or a list of them as YAML writes one on a line. Throws
    // std::out_of_range if there is no such setting.
    [[nodiscard]] std::string as_given(const std::string& name) const;

    // Each gives fallback if there is no such setting, and throws
    // std::invalid_argument, naming it, for one that is not as it must be: a
    // list, a number not from least to most, or not a number of seconds, which
    // may have a fraction, and is read to the millisecond.
    [[nodiscard]] std::string text(const std::string& name, const std::string& fallback) const;
    template<typename Number>
    [[nodiscard]] Number whole(const std::string& name, Number fallback, std::uintmax_t least,
                               std::uintmax_t most = static_cast<std::uintmax_t>(
                                   std::numeric_limits<Number>::max())) const;
    [[nodiscard]] Milliseconds seconds(const std::string& name, Milliseconds fallback,
                                       Zero zero = Zero::Refused) const;
    // As whole(), but also throws std::invalid_argument if there is no such
    // setting.
    [[nodiscard]] std::uintmax_t whole_given(const std::string& name, std::uintmax_t least,
                                             std::uintmax_t most) const;

    // As YAML, which parse() reads back as the same settings.
    [[nodiscard]] std::string to_string() const;

    friend bool operator==(const SettingsFile& left, const SettingsFile& right);
    friend bool operator!=(const SettingsFile& left, const SettingsFile& right);

    SettingsFile() = default;

private:
    std::map<std::string, Value> m_settings;

    explicit SettingsFile(std::map<std::string, Value> settings);
};

template<typename Number>
inline Number SettingsFile::whole(const std::string& name, Number fallback, std::uintmax_t least,
                                  std::uintmax_t most) const {
    if (!has(name)) {
        return fallback;
    }

    return static_cast<Number>(whole_given(name, least, most));
}

} // namespace node
