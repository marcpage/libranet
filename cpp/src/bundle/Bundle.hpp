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
    // The members that what is not a Bundle looks for too.
    static constexpr auto contents_member = "contents";
    static constexpr auto extensions_member = "extensions";
    static constexpr auto signature_member = "signature";

    // Text, as "sha256/9f86d0…", its algorithm and hash in lower case (HttpApi
    // §5.4). Checked no further until it is followed, so that one the node
    // cannot read makes only its own content unreadable.
    using CasPaths = std::vector<std::string>;
    using Sizes = std::vector<std::uint64_t>;
    // Of earlier versions of a file, the parts of each (BundleSpecification
    // §2.1).
    using FileVersions = std::vector<CasPaths>;

    // Of all of a file's bytes (BundleSpecification §2.3), in lower case, and
    // checked no further.
    struct WholeHash {
        std::string algorithm;
        std::string hash;

        friend bool operator==(const WholeHash& left, const WholeHash& right);
        friend bool operator!=(const WholeHash& left, const WholeHash& right);
    };

    // Of a file or a directory (BundleSpecification §2.4).
    class ExtendedAttributes {
    public:
        // Its bytes in base64, kept as written, or the parts they are stored
        // in.
        using Value = std::variant<std::string, CasPaths>;
        using ByName = std::map<std::string, Value>;

        // Throws std::invalid_argument for a name that is empty, not UTF-8, or
        // has a NUL, and for text that is not padded base64.
        void set(const std::string& name, Value value);
        [[nodiscard]] const ByName& by_name() const noexcept;

        friend bool operator==(const ExtendedAttributes& left, const ExtendedAttributes& right);
        friend bool operator!=(const ExtendedAttributes& left, const ExtendedAttributes& right);

    private:
        ByName m_by_name;
    };

    // What a bundle records about a file and a directory alike
    // (BundleSpecification §2.1). Serving a file uses none of it, so parse()
    // passes over any of it that cannot be read.
    struct Properties {
        // Timestamps, kept as written.
        std::optional<std::string> created;
        std::optional<std::string> modified;
        bool writable = false;
        bool executable = false;
        ExtendedAttributes xattrs;

        friend bool operator==(const Properties& left, const Properties& right);
        friend bool operator!=(const Properties& left, const Properties& right);
    };

    // What a file's bundle records about it, where it does
    // (BundleSpecification §2.1).
    struct Metadata {
        std::optional<std::uint64_t> size;
        std::optional<WholeHash> whole_hash;
        std::optional<std::string> content_type;
        Properties properties;

        friend bool operator==(const Metadata& left, const Metadata& right);
        friend bool operator!=(const Metadata& left, const Metadata& right);
    };

    // A file bundle, or a directory's entry for a file (BundleSpecification
    // §2).
    class File {
    public:
        // Throws std::invalid_argument for sizes that are not as many as
        // parts, or do not add up to the metadata's size, and for a
        // content_type that is not a media type.
        File(CasPaths parts, std::optional<Sizes> sizes, Metadata metadata,
             FileVersions versions = {});

        [[nodiscard]] const CasPaths& parts() const noexcept;
        // Of each part, once decrypted and decompressed, where recorded.
        [[nodiscard]] const std::optional<Sizes>& sizes() const noexcept;
        [[nodiscard]] const Metadata& metadata() const noexcept;
        // Those this one updates or, where there are several, combines. None
        // where parse() could not read them, as serving a file does not use
        // them.
        [[nodiscard]] const FileVersions& versions() const noexcept;
        // Of the file, where its parts' sizes, or its metadata, record it.
        [[nodiscard]] std::optional<std::uint64_t> size() const noexcept;
        // As a bundle records it, which parse() reads back. Throws
        // std::invalid_argument for a size over the most JSON holds here.
        [[nodiscard]] types::Json to_json() const;

        friend bool operator==(const File& left, const File& right);
        friend bool operator!=(const File& left, const File& right);

    private:
        CasPaths m_parts;
        std::optional<Sizes> m_sizes;
        Metadata m_metadata;
        FileVersions m_versions;
    };

    class Symlink {
    public:
        // Throws std::invalid_argument for a target that is empty, absolute,
        // or has a NUL.
        explicit Symlink(std::string target);

        // From where the link is. It may lead out of the directory.
        [[nodiscard]] const std::string& target() const noexcept;

        friend bool operator==(const Symlink& left, const Symlink& right) noexcept;
        friend bool operator!=(const Symlink& left, const Symlink& right) noexcept;

    private:
        std::string m_target;
    };

    // That a directory exists (BundleSpecification §3.1).
    struct DirectoryMarker {
        Properties properties;

        friend bool operator==(const DirectoryMarker& left, const DirectoryMarker& right);
        friend bool operator!=(const DirectoryMarker& left, const DirectoryMarker& right);
    };

    using Entry = std::variant<File, Symlink, DirectoryMarker>;
    // None hides the path in the extensions beneath (BundleSpecification
    // §4.2).
    using Entries = std::map<EntryPath, std::optional<Entry>>;

    // BundleSpecification §3.
    struct Directory {
        Entries entries;
        CasPaths versions;
        CasPaths extensions;
        Properties properties;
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
    // As parse() reads it, for JSON parsed from UTF-8. Throws as parse() does.
    [[nodiscard]] static Bundle from_json(const types::Json& value);

    explicit Bundle(Contents contents);

    [[nodiscard]] const Contents& contents() const noexcept;
    // As parse() reads back, without what holds only its default. Its text is
    // what the Python node writes when it is written with to_ascii_string()
    // (BundleSpecification §3.2). Throws std::domain_error for a signed or a
    // password-protected bundle, whose contents are not kept, and as
    // File::to_json() does.
    [[nodiscard]] types::Json to_json() const;

private:
    Contents m_contents;
};

} // namespace bundle
