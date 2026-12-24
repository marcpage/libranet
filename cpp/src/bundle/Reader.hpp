#pragma once

#include <cstddef>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <variant>

#include "Bundle.hpp"
#include "Layers.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"

namespace bundle {

// Reads bundles from the store by their ids, and keeps those last read. Safe
// to use from any thread.
class Reader {
public:
    // A file bundle's one file, or a directory's entries with its extensions
    // overlaid. A password-protected bundle is told apart from one the node
    // cannot read, since a client is answered otherwise (HttpApi §12.1).
    using Contents = std::variant<Bundle::File, Layers::Entries, Bundle::PasswordProtected>;
    using ContentsPtr = std::shared_ptr<const Contents>;
    // What the store lacks: the bundle, or else each extension found to be
    // missing. More may be found beneath those once they are held.
    using Missing = storage::IDataSource::Identifiers;
    using Result = std::variant<ContentsPtr, Missing>;

    struct Limits {
        // As the Python node's is.
        static constexpr std::size_t default_cached_bundles = 8;

        // Of the bundle, and of each extension, once decompressed.
        std::size_t bundle_bytes = types::max_decompressed_content_size;
        std::size_t cached_bundles = default_cached_bundles;
    };

    // Throws std::invalid_argument for no store, or for a limit of zero.
    Reader(storage::IDataSource::Ptr store, Limits limits);

    // Throws std::invalid_argument, saying why, for what is not a file or a
    // directory bundle, or is one the node cannot read. Throws what the store
    // throws, and std::bad_alloc if zlib runs out of memory.
    [[nodiscard]] Result read(const storage::Identifier& identifier);

    ~Reader() = default;

    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    Reader(Reader&&) = delete;
    Reader& operator=(Reader&&) = delete;

private:
    struct Cached {
        std::string bundle_id;
        ContentsPtr contents;
    };

    storage::IDataSource::Ptr m_store;
    Limits m_limits;
    std::mutex m_mutex;
    std::list<Cached> m_cached; // The last read first; guarded by m_mutex

    // Null when it is not cached.
    [[nodiscard]] ContentsPtr _find_cached(const std::string& bundle_id);
    void _cache(const std::string& bundle_id, ContentsPtr contents);
};

} // namespace bundle
