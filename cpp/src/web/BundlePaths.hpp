#pragma once

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "ConnectionInfo.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/Layers.hpp"
#include "bundle/Reader.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/ShunnedContent.hpp"

namespace web {

// What is at a path in a bundle, for each handler that serves what bundles
// hold (HttpApi §12.1, §13.2). Safe to use from any thread.
// cppcheck-suppress noConstructor
class BundlePaths {
public:
    using Clock = storage::Arrivals::Clock;

    // The node cannot read a bundle, or a file of one.
    class Unusable : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    // Where a path leads, by way of no symlink.
    struct Place {
        std::string path;                           // Empty for the root
        const bundle::Bundle::File* file = nullptr; // Null for a directory
    };

    // Where path, empty for the root, leads among a directory's entries, which
    // must outlive what comes back. None when it leads nowhere, climbs out of
    // the bundle, or follows too many symlinks. Throws std::invalid_argument
    // for a path with a NUL.
    [[nodiscard]] static std::optional<Place> place_of(const bundle::Layers::Entries& entries,
                                                       std::string_view path);

    // Answers 302, naming path, which is not percent-encoded, after before,
    // which is written as it is. The answer does not say to keep it, as what a
    // path leads to may change.
    static void answer_moved(const std::string& path, http::Response& response,
                             std::string_view before = "");

    // Has the node look for each of missing, and waits for them. Whether to
    // look in store again comes back: when they are all there, or it is time
    // to ask for them again, after retry_after_ms, but not past deadline, nor
    // once the node is stopping. Throws what the store throws.
    [[nodiscard]] static bool await_all(const storage::IDataSource& store,
                                        storage::Arrivals& arrivals,
                                        bundle::FileReader::Milliseconds retry_after_ms,
                                        const bundle::Reader::Missing& missing,
                                        Clock::time_point deadline);

    // Whether any of needed is shunned, having then answered 404, as for
    // content the node does not hold, without saying why (HttpApi §5.5). With
    // no list, nothing is shunned.
    [[nodiscard]] static bool answer_if_shunned(const storage::ShunnedContent::Ptr& shunned,
                                                const bundle::Reader::Missing& needed,
                                                http::Response& response);

    // A request waits up to part_settings.part_wait_ms in all for what the
    // store lacks before its answer begins. One answered 503 is told to ask
    // again after part_settings.retry_after_ms. arrivals must outlive this,
    // and each body it gives a connection to send. Throws
    // std::invalid_argument for no store, a limit of zero, or a negative time.
    BundlePaths(storage::IDataSource::Ptr store, storage::Arrivals& arrivals,
                bundle::Reader::Limits limits,
                const bundle::FileReader::Settings& part_settings);

    // When a request that comes now stops waiting.
    [[nodiscard]] Clock::time_point deadline_from_now() const;

    // What bundle holds, once the store has all of it, or null when it does
    // not by deadline, having answered 503, or when it or an extension is
    // shunned, having answered 404. Throws Unusable, what the store
    // throws, and std::bad_alloc if zlib runs out of memory.
    [[nodiscard]] bundle::Reader::ContentsPtr contents(const bundle::Reader::Name& bundle,
                                                       Clock::time_point deadline,
                                                       http::Response& response);

    // Has connection send file, which path names, or the range of it request
    // asks for (HttpApi §19), as it is read, once the first part sent is
    // here. Answers 503 when that is not by deadline, and 416 for a range that
    // holds none of the file. Throws as contents() does, having answered
    // nothing.
    void answer_file(const bundle::Bundle::File& file, const std::string& path,
                     const http::Request& request, Clock::time_point deadline,
                     http::Response& response, ConnectionInfo& connection) const;

    ~BundlePaths() = default;

    BundlePaths(const BundlePaths&) = delete;
    BundlePaths& operator=(const BundlePaths&) = delete;
    BundlePaths(BundlePaths&&) = delete;
    BundlePaths& operator=(BundlePaths&&) = delete;

private:
    storage::IDataSource::Ptr m_store;
    // Mistaken: cppcheck loses the constructor in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    storage::Arrivals* m_arrivals;
    bundle::FileReader::Settings m_part_settings;
    bundle::Reader m_reader;
};

} // namespace web
