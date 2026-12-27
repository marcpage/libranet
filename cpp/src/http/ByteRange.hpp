#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace http {

// The one range of a file's bytes a Range field asks for (RFC 9110 §14.2,
// HttpApi §19), cut at the end of the file.
class ByteRange {
public:
    // The bytes from start up to stop, which is not among them.
    struct Span {
        std::uint64_t start{0};
        std::uint64_t stop{0};
    };

    // As Accept-Ranges names it too.
    static constexpr std::string_view unit = "bytes";

    // The range a Range field's value asks for, or none when the field is to
    // be ignored: it names another unit or more than one range, or cannot be
    // read.
    [[nodiscard]] static std::optional<ByteRange> parse(std::string_view text,
                                                        std::uint64_t file_size);

    // Throws std::invalid_argument for a span that is not within the file.
    ByteRange(Span span, std::uint64_t file_size);

    [[nodiscard]] std::uint64_t start() const noexcept;
    [[nodiscard]] std::uint64_t size() const noexcept;
    [[nodiscard]] std::uint64_t file_size() const noexcept;
    // Whether it holds any bytes; one that holds none is answered 416.
    [[nodiscard]] bool is_satisfiable() const noexcept;
    // The Content-Range field's value, for a 206, or for a 416 when the range
    // is not satisfiable.
    [[nodiscard]] std::string content_range() const;

private:
    Span m_span;
    std::uint64_t m_file_size{0};

    [[nodiscard]] static std::optional<std::string_view> _only_element(std::string_view list);
    [[nodiscard]] static std::optional<Span> _span_of(std::string_view range,
                                                      std::uint64_t file_size);
    [[nodiscard]] static bool _is_digits(std::string_view text);
    [[nodiscard]] static std::uint64_t _number_of(std::string_view digits);
};

} // namespace http
