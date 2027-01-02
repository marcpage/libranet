#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "Bundle.hpp"
#include "Reader.hpp"
#include "crypto/IHasher.hpp"
#include "io/IReader.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/ShunnedContent.hpp"
#include "types/Constants.hpp"
#include "types/SharedSettings.hpp"

namespace bundle {

// Reads a file, or a span of one, from its parts, holding one at a time. None
// of a part's bytes are read out before it is checked, nor any of a whole
// file's last part before the file is (BundleSpecification §2.3).
class FileReader final : public io::IReader {
public:
    using Clock = storage::Arrivals::Clock;
    using Milliseconds = std::chrono::milliseconds;

    // The bytes from start up to stop, which is not among them.
    struct Span {
        std::uint64_t start = 0;
        std::uint64_t stop = 0;
    };

    struct Settings {
        // As the Python node's are.
        static constexpr Milliseconds default_part_wait_ms{10'000};
        static constexpr Milliseconds default_retry_after_ms = types::default_retry_after_ms;
        static constexpr std::size_t default_read_ahead_parts = 8;
        // So that a node set to ask again at once does not ask without rest.
        static constexpr Milliseconds min_retry_ms{250};

        // How long read_some() waits for each part the store lacks.
        Milliseconds part_wait_ms = default_part_wait_ms;
        // How long after a part is asked for it is asked for again. One under
        // min_retry_ms is taken as that.
        Milliseconds retry_after_ms = default_retry_after_ms;
        // How many parts after the one being read are asked for with it.
        std::size_t read_ahead_parts = default_read_ahead_parts;
        // Once decompressed.
        std::size_t max_part_bytes = types::max_decompressed_content_size;
        // Neither read, even when the store holds it, nor asked for. With none,
        // nothing is shunned.
        storage::ShunnedContent::Ptr shunned = nullptr;
    };

    // Gives back settings. Throws std::invalid_argument for a negative time.
    [[nodiscard]] static Settings checked(const Settings& settings);

    // Reads the whole file, unless given a span. arrivals must outlive this.
    // Throws std::invalid_argument for a span that is not within the file, or
    // of a file that does not record its sizes; for a part, or a whole file's
    // hash, named in a way the node cannot read; for an empty file that does
    // not match its metadata; and for no store, or a negative setting.
    FileReader(const Bundle::File& file, const std::optional<Span>& span,
               storage::IDataSource::Ptr store, storage::Arrivals& arrivals,
               const Settings& settings);

    // How many bytes there are to read in all, where the file records it.
    [[nodiscard]] std::optional<std::uint64_t> size() const noexcept;

    // What the store lacks of the parts still to be read, each once.
    [[nodiscard]] storage::IDataSource::Identifiers missing_parts() const;

    // Whether the first part is here by deadline, or there is none to wait
    // for, so that a request can be refused before any of its answer is sent.
    // Throws what read_some() throws, but for a part that did not come.
    [[nodiscard]] bool await_first_part(Clock::time_point deadline);

    // Throws std::runtime_error for a part that is shunned, or does not come in
    // time, or that does not match its address or its size, and for a whole file that does
    // not match its metadata. Throws what the store throws.
    [[nodiscard]] std::optional<std::size_t> read_some(std::byte* data, std::size_t size) override;

private:
    using Data = storage::IDataSource::Data;

    // A part, and which of its bytes are read.
    struct Piece {
        Reader::Name name;
        std::optional<std::uint64_t> size; // The part's, where recorded
        std::optional<Span> span;          // None for all of it
    };

    std::vector<Piece> m_pieces;
    std::optional<std::uint64_t> m_size;
    storage::IDataSource::Ptr m_store;
    // Mistaken: cppcheck loses the constructor in files `using` the class.
    // cppcheck-suppress uninitMemberVarPrivate
    storage::Arrivals* m_arrivals;
    Settings m_settings;

    std::size_t m_next_piece = 0;
    std::size_t m_requested_pieces = 0;
    // When each part lacked may be asked for again, by its identifier.
    std::map<std::string, Clock::time_point> m_ask_again_at;

    Data m_part;                     // What is read of the piece before m_next_piece
    std::size_t m_part_position = 0; // The next of its bytes to read out

    // cppcheck-suppress uninitMemberVarPrivate
    bool m_is_whole;
    crypto::IHasher::Ptr m_hasher; // None unless a whole file with a hash is read
    std::string m_whole_hash;
    std::uint64_t m_bytes_checked = 0;

    void _add_pieces(const Bundle::File& file);
    void _add_pieces(const Bundle::File& file, const Bundle::Sizes& sizes, const Span& span);
    [[nodiscard]] bool _load_next_part(Clock::time_point deadline);
    [[nodiscard]] std::optional<Data> _fetch(const storage::Identifier& identifier,
                                             Clock::time_point deadline);
    void _request_ahead();
    [[nodiscard]] bool _is_shunned(const storage::Identifier& identifier) const;
    [[nodiscard]] Clock::time_point _request_part(const storage::Identifier& identifier);
    void _check_file(const Data& part);
};

} // namespace bundle
