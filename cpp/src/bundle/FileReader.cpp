#include "FileReader.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "Bundle.hpp"
#include "PartPath.hpp"
#include "crypto/IHasher.hpp"
#include "msg/Channel.hpp"
#include "storage/Arrivals.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataRequested.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Check.hpp"
#include "types/SharedSettings.hpp"

using bundle::Bundle;
using bundle::FileReader;
using bundle::PartPath;
using crypto::IHasher;
using msg::Channel;
using std::back_inserter;
using std::byte;
using std::copy_n;
using std::invalid_argument;
using std::max;
using std::min;
using std::next;
using std::nullopt;
using std::optional;
using std::ptrdiff_t;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::transform;
using std::uint64_t;
using storage::Arrivals;
using storage::DataNotFound;
using storage::DataRequested;
using storage::IDataSource;
using storage::Identifier;
using types::app_wait_setting;
using types::Check;
using types::retry_after_setting;

namespace {

using Data = IDataSource::Data;

// settings, asking again no sooner than it may. Throws invalid_argument for a
// negative time.
FileReader::Settings usable(FileReader::Settings settings) {
    (void)Check::at_least(settings.part_wait_ms, FileReader::Milliseconds::zero(),
                          app_wait_setting);
    (void)Check::at_least(settings.retry_after_ms, FileReader::Milliseconds::zero(),
                          retry_after_setting);
    settings.retry_after_ms = max(settings.retry_after_ms, FileReader::Settings::min_retry_ms);
    return settings;
}

// The part path names, when it is one stored encrypted, and otherwise none.
optional<PartPath> encrypted_part(const string& path) {
    if (std::count(path.begin(), path.end(), '/') <= 1) {
        return nullopt;
    }

    return PartPath::parse(path);
}

// What the part path names is stored under, given what encrypted_part() makes
// of path.
Identifier identifier_of(const string& path, const optional<PartPath>& encrypted) {
    return encrypted ? encrypted->identifier() : Identifier::parse(path);
}

// Throws invalid_argument unless span is within the file, and its parts can be
// found.
void check_span(const Bundle::File& file, const FileReader::Span& span) {
    if (!file.sizes()) {
        throw invalid_argument("A file that does not record its parts' sizes is read only whole");
    }

    const auto file_size = file.size().value_or(0);

    if (span.start > span.stop || span.stop > file_size) {
        throw invalid_argument("A span must be within the file's " + to_string(file_size)
                               + " bytes: " + to_string(span.start) + " up to "
                               + to_string(span.stop));
    }
}

// What makes hashes under algorithm. Throws invalid_argument for one there is
// no hasher for, rather than check a file with another's.
IHasher::Ptr hasher_of(const string& algorithm) {
    if (Identifier::sha256 == algorithm) {
        return IHasher::Sha256();
    }

    throw invalid_argument("A file's hash is under an algorithm the node cannot check: "
                           + algorithm);
}

// What the part body is stored as holds, decrypted if it is encrypted. Throws
// invalid_argument when body is not what identifier names, or the part is not
// what its key names, or holds more than limit bytes.
Data content_of(const Identifier& identifier, const optional<PartPath>& encrypted,
                const Data& body, size_t limit) {
    auto content = identifier.content_of(body, limit);

    if (!content) {
        throw invalid_argument("A part's stored bytes do not match its address, or hold over "
                               + to_string(limit) + " bytes: " + identifier.to_string());
    }

    return encrypted ? encrypted->open(*content, limit) : *std::move(content);
}

} // namespace

namespace bundle {

FileReader::FileReader(const Bundle::File& file, const optional<Span>& span,
                       IDataSource::Ptr store, Arrivals& arrivals, const Settings& settings)
    : m_size(file.size())
    , m_store(Check::present(std::move(store), "The store of a file's parts"))
    , m_arrivals(&arrivals)
    , m_settings(usable(settings))
    , m_is_whole(!span || (0 == span->start && m_size == span->stop)) {
    if (span) {
        check_span(file, *span);
        m_size = span->stop - span->start;
    }

    const auto& sizes = file.sizes();

    if (sizes) {
        _add_pieces(file, *sizes, span.value_or(Span{0, m_size.value_or(0)}));
    } else {
        _add_pieces(file);
    }

    const auto& whole_hash = file.metadata().whole_hash;

    if (m_is_whole && whole_hash) {
        m_hasher = hasher_of(whole_hash->algorithm);
        m_whole_hash = Identifier(whole_hash->algorithm, whole_hash->hash).hash();
    }

    if (m_is_whole && m_pieces.empty()) {
        _check_file({});
    }
}

optional<uint64_t> FileReader::size() const noexcept {
    return m_size;
}

IDataSource::Identifiers FileReader::missing_parts() const {
    std::set<Identifier> seen;
    IDataSource::Identifiers missing;

    for (auto index = m_next_piece; index < m_pieces.size(); ++index) {
        const auto& identifier = m_pieces.at(index).identifier;

        if (seen.insert(identifier).second && !m_store->has(identifier)) {
            missing.push_back(identifier);
        }
    }

    return missing;
}

bool FileReader::await_first_part(Clock::time_point deadline) {
    const auto has_begun = m_next_piece > 0;

    return has_begun || m_pieces.empty() || _load_next_part(deadline);
}

optional<size_t> FileReader::read_some(byte* data, size_t size) {
    if (0 == size) {
        return size_t{0};
    }

    while (m_part_position >= m_part.size()) {
        if (m_next_piece >= m_pieces.size()) {
            return nullopt;
        }

        if (!_load_next_part(Clock::now() + m_settings.part_wait_ms)) {
            throw runtime_error("A part did not come in time: "
                                + m_pieces.at(m_next_piece).identifier.to_string());
        }
    }

    const auto count = min(size, m_part.size() - m_part_position);

    copy_n(next(m_part.begin(), static_cast<ptrdiff_t>(m_part_position)), count, data);
    m_part_position += count;
    return count;
}

// Every part, whole, of a file that does not record their sizes.
void FileReader::_add_pieces(const Bundle::File& file) {
    const auto& paths = file.parts();

    transform(paths.begin(), paths.end(), back_inserter(m_pieces),
              [](const string& path) {
        auto encrypted = encrypted_part(path);
        auto identifier = identifier_of(path, encrypted);

        return Piece{std::move(identifier), std::move(encrypted), nullopt, nullopt};
    });
}

// Each part that holds any of span, and what it holds of it.
void FileReader::_add_pieces(const Bundle::File& file, const Bundle::Sizes& sizes,
                             const Span& span) {
    uint64_t part_start = 0;

    for (size_t index = 0; index < sizes.size() && part_start < span.stop; ++index) {
        const auto part_size = sizes.at(index);
        const auto part_stop = part_start + part_size;

        if (part_size > 0 && part_stop > span.start) {
            const auto& path = file.parts().at(index);
            const auto held_start = max(span.start, part_start) - part_start;
            const auto held_stop = min(span.stop, part_stop) - part_start;
            const Span held{held_start, held_stop};

            auto encrypted = encrypted_part(path);
            auto identifier = identifier_of(path, encrypted);

            m_pieces.push_back({std::move(identifier), std::move(encrypted), part_size, held});
        }

        part_start = part_stop;
    }
}

// Whether the next part came by deadline, and is now the one read out. Throws
// runtime_error when it, or the file it ends, is not what it must be. It is
// then still the next, so that a reader that failed never seems to end.
bool FileReader::_load_next_part(Clock::time_point deadline) {
    const auto& piece = m_pieces.at(m_next_piece);
    const auto body = _fetch(piece.identifier, deadline);

    if (!body) {
        return false;
    }

    Data part;

    try {
        part = content_of(piece.identifier, piece.encrypted, *body, m_settings.max_part_bytes);

        if (piece.size && part.size() != *piece.size) {
            throw invalid_argument("A part is " + to_string(part.size())
                                   + " bytes, not its size, " + to_string(*piece.size) + ": "
                                   + piece.identifier.to_string());
        }

        if (m_is_whole) {
            _check_file(part);
        }
    } catch (const invalid_argument& error) {
        throw runtime_error(error.what());
    }

    const auto held = piece.span.value_or(Span{0, part.size()});

    part.resize(static_cast<size_t>(held.stop));
    m_part = std::move(part);
    m_part_position = static_cast<size_t>(held.start);
    ++m_next_piece;
    return true;
}

// The next piece's body as stored, waited for until deadline, or none if it
// did not come by then, or the node is stopping.
optional<FileReader::Data> FileReader::_fetch(const Identifier& identifier,
                                              Clock::time_point deadline) {
    while (true) {
        _request_ahead();

        auto body = m_store->get(identifier);

        if (body) {
            return body;
        }

        const auto until = min(deadline, _request_part(identifier));
        const auto arrived = m_arrivals->await(identifier, until, [this, &identifier, &body] {
            body = m_store->get(identifier);
            return body.has_value();
        });

        if (body) {
            return body;
        }

        const auto now = Clock::now();

        // A wait cut short is one the arrivals were stopped in.
        if (!arrived && (now >= deadline || now < until)) {
            return nullopt;
        }
    }
}

// Asks for each part the store lacks of the next piece's and those read ahead,
// and posts each as requested the first time it is one of them, held or not,
// so that none of a file being read is let go of.
void FileReader::_request_ahead() {
    const auto after_next = m_pieces.size() - m_next_piece - 1;
    const auto stop = m_next_piece + 1 + min(m_settings.read_ahead_parts, after_next);

    for (auto index = m_next_piece; index < stop; ++index) {
        const auto& identifier = m_pieces.at(index).identifier;

        if (index >= m_requested_pieces) {
            Channel::post(DataRequested{identifier});
            m_requested_pieces = index + 1;
        }

        if (!m_store->has(identifier)) {
            (void)_request_part(identifier);
        }
    }
}

// Has the node look for what identifier names, unless it was asked to too
// lately to be asked again. When it may be asked again comes back.
FileReader::Clock::time_point FileReader::_request_part(const Identifier& identifier) {
    const auto now = Clock::now();
    auto& ask_again = m_ask_again_at.try_emplace(identifier.to_string(), now).first->second;

    if (now >= ask_again) {
        ask_again = now + m_settings.retry_after_ms;
        Channel::post(DataNotFound{identifier});
    }

    return ask_again;
}

// Takes in the next part of a whole file, and checks the file once it is the
// last. Throws invalid_argument when the file is not its size, or does not
// match its hash, having taken in nothing, so that a part read again after it
// failed fails again.
void FileReader::_check_file(const Data& part) {
    const auto is_last = m_next_piece + 1 >= m_pieces.size();
    const auto total = m_bytes_checked + part.size();

    if (m_size && (total > *m_size || (is_last && total < *m_size))) {
        throw invalid_argument("A file's parts do not add up to its size, "
                               + to_string(*m_size) + " bytes");
    }

    if (m_hasher) {
        auto hasher = m_hasher->clone();

        hasher->update(part);

        if (is_last && hasher->hex_digest() != m_whole_hash) {
            throw invalid_argument("A file does not match its hash: " + m_whole_hash);
        }

        m_hasher = std::move(hasher);
    }

    m_bytes_checked = total;
}

} // namespace bundle
