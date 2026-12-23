#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace http {

// The media types files are served as (HTTP API §13), from a table of the
// node's own, so that it does not depend on its host's.
class MediaTypes {
public:
    // bundle_content_type, the content_type the file's bundle records for it,
    // or, where it records none, the type of path's extension, in either case:
    // application/octet-stream for a name that is not known, or that says the
    // file is compressed.
    [[nodiscard]] static std::string
    for_file(std::string_view path,
             const std::optional<std::string>& bundle_content_type = std::nullopt);

    MediaTypes() = delete;
    ~MediaTypes() = delete;
    MediaTypes(const MediaTypes&) = delete;
    MediaTypes& operator=(const MediaTypes&) = delete;
    MediaTypes(MediaTypes&&) = delete;
    MediaTypes& operator=(MediaTypes&&) = delete;
};

} // namespace http
