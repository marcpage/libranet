#pragma once

#include <cstddef>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include "Bundle.hpp"
#include "Layers.hpp"
#include "PartPath.hpp"
#include "Protection.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/ShunnedContent.hpp"
#include "types/Constants.hpp"

namespace bundle {

// Reads bundles from the store by their names, and keeps those last read. Safe
// to use from any thread.
class Reader {
public:
    // A bundle's id, or, for one stored encrypted, its id and key
    // (BundleSpecification §7).
    using Name = std::variant<storage::Identifier, PartPath>;
    // A file bundle's one file, or a directory's entries with its extensions
    // overlaid. A password-protected bundle is told apart from one the node
    // cannot read, since a client is answered otherwise (HttpApi §12.1).
    using Contents = std::variant<Bundle::File, Layers::Entries, Bundle::PasswordProtected>;
    using ContentsPtr = std::shared_ptr<const Contents>;
    // What the store lacks: the bundle, or else each extension found to be
    // missing. More may be found beneath those once they are held. When any of
    // them is shunned, only those that are.
    using Missing = storage::IDataSource::Identifiers;
    using Result = std::variant<ContentsPtr, Missing>;

    struct Limits {
        // As the Python node's is.
        static constexpr std::size_t default_max_cached_bundles = 8;

        // Of the bundle, and of each extension, once decompressed.
        std::size_t max_bundle_bytes = types::max_decompressed_content_size;
        std::size_t max_cached_bundles = default_max_cached_bundles;
    };

    // What the path of an extension or a part names. Throws
    // std::invalid_argument for one the node cannot read, without showing it,
    // as it may hold a key.
    [[nodiscard]] static Name parse_name(std::string_view path);
    // Of what is stored, which for a bundle stored encrypted is its
    // ciphertext. name must outlive what comes back.
    [[nodiscard]] static const storage::Identifier& identifier_of(const Name& name);
    // What body, stored under name, holds: decrypted if it is encrypted, and
    // otherwise body itself, whatever its size. Throws std::invalid_argument,
    // showing no key, when body is not what name names, or holds more than
    // limit bytes once decompressed.
    [[nodiscard]] static storage::IDataSource::Data
    content_of(const Name& name, const storage::IDataSource::Data& body, std::size_t limit);

    // What is shunned is missing to read(), whether the store holds it or this
    // has kept it. With none, nothing is shunned. Throws std::invalid_argument
    // for no store, or for a limit of zero.
    Reader(storage::IDataSource::Ptr store, Limits limits,
           storage::ShunnedContent::Ptr shunned = nullptr);

    // The bundle, and each extension, is opened with credentials when it is
    // password-protected. Given none, a password-protected bundle comes back
    // unopened. Throws std::invalid_argument, saying why, but showing no key
    // or password, for what is not a file or a directory bundle, is one the
    // node cannot read, or is one credentials do not open. Throws what the
    // store throws, and std::bad_alloc if zlib runs out of memory.
    [[nodiscard]] Result
    read(const Name& name,
         const std::optional<Protection::Credentials>& credentials = std::nullopt);

    // The bundle itself, or none when the store lacks it. The versions and
    // extensions of a directory are not read, and a path it hides is null.
    // Each call reads the store. Throws as read() does.
    [[nodiscard]] std::optional<Bundle>
    read_stored(const Name& name,
                const std::optional<Protection::Credentials>& credentials = std::nullopt) const;

    ~Reader() = default;

    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    Reader(Reader&&) = delete;
    Reader& operator=(Reader&&) = delete;

private:
    struct Cached {
        std::string cache_key;
        ContentsPtr contents;
        // Of the bundle, and each extension overlaid on it.
        storage::IDataSource::Identifiers identifiers;
    };

    storage::IDataSource::Ptr m_store;
    Limits m_limits;
    storage::ShunnedContent::Ptr m_shunned;
    std::mutex m_mutex;
    std::list<Cached> m_cached; // The last read first; guarded by m_mutex

    [[nodiscard]] std::optional<Cached> _find_cached(const std::string& cache_key);
    void _cache(Cached newest);
    [[nodiscard]] Missing
    _shunned_among(const storage::IDataSource::Identifiers& identifiers) const;
};

} // namespace bundle
