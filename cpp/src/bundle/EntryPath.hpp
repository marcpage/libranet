#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace bundle {

// Where an entry is within a directory bundle, as "docs/index.html"
// (BundleSpecification §3.1).
class EntryPath {
public:
    // Throws std::invalid_argument, saying why, for text with a segment that
    // is empty, ".", or "..", as one that starts or ends with "/" has, or
    // with a NUL.
    [[nodiscard]] static EntryPath parse(std::string_view text);
    // Nothing for text that parse() refuses.
    [[nodiscard]] static std::optional<EntryPath> try_parse(std::string_view text);

    [[nodiscard]] const std::string& to_string() const noexcept;

    // Byte for byte (BundleSpecification §1).
    friend bool operator==(const EntryPath& left, const EntryPath& right) noexcept;
    friend bool operator!=(const EntryPath& left, const EntryPath& right) noexcept;
    friend bool operator<(const EntryPath& left, const EntryPath& right) noexcept;

private:
    std::string m_path;

    explicit EntryPath(std::string path);
};

} // namespace bundle
