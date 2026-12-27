#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "EntryPath.hpp"
#include "types/Json.hpp"

namespace bundle {

// A bundle, told apart by its shape (BundleSpecification §1).
class Bundle {
public:
    // Text, as "sha256/9f86d0…", its algorithm and hash in lower case (HttpApi
    // §5.4). Checked no further until it is followed, so that one the node
    // cannot read makes only its own content unreadable.
    using CasPaths = std::vector<std::string>;
    using Sizes = std::vector<std::uint64_t>;

    // Of all of a file's bytes (BundleSpecification §2.3), in lower case, and
    // checked no further.
    struct WholeHash {
        std::string algorithm;
        std::string hash;
    };

    // What a file's bundle records about it, where it does
    // (BundleSpecification §2.1).
    struct Metadata {
        std::optional<std::uint64_t> size;
        std::optional<WholeHash> whole_hash;
        std::optional<std::string> content_type;
    };

    // A file bundle, or a directory's entry for a file (BundleSpecification
    // §2).
    class File {
    public:
        // Throws std::invalid_argument for sizes that are not as many as
        // parts, or do not add up to the metadata's size, and for a
        // content_type that is not a media type.
        File(CasPaths parts, std::optional<Sizes> sizes, Metadata metadata);

        [[nodiscard]] const CasPaths& parts() const noexcept;
        // Of each part, once decrypted and decompressed, where recorded.
        [[nodiscard]] const std::optional<Sizes>& sizes() const noexcept;
        [[nodiscard]] const Metadata& metadata() const noexcept;
        // Of the file, where its parts' sizes, or its metadata, record it.
        [[nodiscard]] std::optional<std::uint64_t> size() const noexcept;
        // As a bundle records it, which parse() reads back. Throws
        // std::invalid_argument for a size over the most JSON holds here.
        [[nodiscard]] types::Json to_json() const;

    private:
        CasPaths m_parts;
        std::optional<Sizes> m_sizes;
        Metadata m_metadata;
    };

    class Symlink {
    public:
        // Throws std::invalid_argument for a target that is empty, absolute,
        // or has a NUL.
        explicit Symlink(std::string target);

        // From where the link is. It may lead out of the directory.
        [[nodiscard]] const std::string& target() const noexcept;

    private:
        std::string m_target;
    };

    // That a directory exists (BundleSpecification §3.1).
    struct DirectoryMarker {};

    using Entry = std::variant<File, Symlink, DirectoryMarker>;
    // None hides the path in the extensions beneath (BundleSpecification
    // §4.2).
    using Entries = std::map<EntryPath, std::optional<Entry>>;

    // BundleSpecification §3.
    struct Directory {
        Entries entries;
        CasPaths versions;
        CasPaths extensions;
    };

    // BundleSpecification §5. What it signs is not read.
    struct Signed {};

    // BundleSpecification §6.
    struct PasswordProtected {};

    using Contents = std::variant<File, Directory, Symlink, DirectoryMarker, Signed,
                                  PasswordProtected>;

    // Reads a bundle's bytes, once decompressed. Throws std::invalid_argument,
    // saying why, for what is not a bundle.
    [[nodiscard]] static Bundle parse(std::string_view data);

    explicit Bundle(Contents contents);

    [[nodiscard]] const Contents& contents() const noexcept;

private:
    Contents m_contents;
};

} // namespace bundle
