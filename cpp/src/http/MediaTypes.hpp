#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace http {

// HttpApi §5, §7.
constexpr std::string_view json_content_type = "application/json";
constexpr std::string_view octet_stream_content_type = "application/octet-stream";

// Media types (RFC 9110 §8.3.1): what is one, and which files are served as
// (HttpApi §13), from a table of the node's own, so that it does not depend
// on its host's.
class MediaTypes {
public:
    // bundle_content_type, the content_type the file's bundle records for it,
    // or, where it records none, the type of path's extension, in either case:
    // application/octet-stream for a name that is not known, or that says the
    // file is compressed.
    [[nodiscard]] static std::string
    for_file(std::string_view path,
             const std::optional<std::string>& bundle_content_type = std::nullopt);

    // Whether text is a media type, with any parameters. It is sent in a
    // header, so it may have no control character, nor any beyond ASCII.
    [[nodiscard]] static bool is_media_type(std::string_view text);

    MediaTypes() = delete;
    ~MediaTypes() = delete;
    MediaTypes(const MediaTypes&) = delete;
    MediaTypes& operator=(const MediaTypes&) = delete;
    MediaTypes(MediaTypes&&) = delete;
    MediaTypes& operator=(MediaTypes&&) = delete;
};

} // namespace http
