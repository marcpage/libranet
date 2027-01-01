#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace protocol {

// A path on this machine, as a request to /config names it: absolute, and
// normalized, so that one folder has one spelling.
class LocalPath {
public:
    // Leaves out "." segments, and each "/" that is repeated or at the end.
    // Throws std::invalid_argument, saying why, for text that is not an
    // absolute path, or has a ".." segment or a NUL.
    [[nodiscard]] static LocalPath parse(std::string_view text);

    // What a request is known by, from the parts that make it unique, such as
    // the bundle and the path a restore names: 16 hex digits, the same as the
    // Python node gives it.
    [[nodiscard]] static std::string request_id(const std::vector<std::string_view>& parts);

    // The id text spells in hex digits of either case, as request_id() gives
    // it, or nothing for text that spells none.
    [[nodiscard]] static std::optional<std::string> try_parse_request_id(std::string_view text);

    [[nodiscard]] const std::string& to_string() const noexcept;

private:
    std::string m_path;

    explicit LocalPath(std::string path);
};

} // namespace protocol
