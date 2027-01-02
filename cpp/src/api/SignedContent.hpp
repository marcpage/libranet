#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "bundle/FileReader.hpp"
#include "http/Response.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"

namespace api {

// Reads blocks that may hold signed bundles, and answers with what a signed
// bundle signs, once it checks (HttpApi §11.5). Safe to use from any thread.
// cppcheck-suppress noConstructor
class SignedContent {
public:
    using Clock = storage::Arrivals::Clock;

    // part_settings says how long a request waits in all for what the store
    // lacks, and when a client answered 503 is to ask again. arrivals must
    // outlive this. Throws std::invalid_argument for no store, or a negative
    // time.
    SignedContent(storage::IDataSource::Ptr store, storage::Arrivals& arrivals,
                  std::size_t max_decompressed_content_bytes,
                  bundle::FileReader::Settings part_settings);

    // Until when a request that came now waits.
    [[nodiscard]] Clock::time_point deadline_from_now() const;

    // What the block identifier names holds, decompressed, without a drop's
    // nonce (HttpApi §9); or nothing, having answered 503 when it does not
    // come by deadline, 404 when it is shunned, or 400 when it cannot be
    // read. Throws what the store throws, and std::bad_alloc if zlib runs out
    // of memory.
    [[nodiscard]] std::optional<std::string> read(const storage::Identifier& identifier,
                                                  Clock::time_point deadline,
                                                  http::Response& response) const;
    // Answers with who signed the bundle in text, which the block identifier
    // names held, and what it signs; or 503 when the signer's key does not
    // come by deadline, 404 when that is shunned, or 400 when text is no signed bundle, or does not
    // check. Throws what the store throws.
    void answer(const storage::Identifier& identifier, std::string_view text,
                Clock::time_point deadline, http::Response& response) const;

    ~SignedContent() = default;
    SignedContent(SignedContent&&) noexcept = default;
    SignedContent& operator=(SignedContent&&) noexcept = default;

    SignedContent(const SignedContent&) = delete;
    SignedContent& operator=(const SignedContent&) = delete;

private:
    storage::IDataSource::Ptr m_store;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    storage::Arrivals* m_arrivals;
    // As above.
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_max_decompressed_content_bytes;
    bundle::FileReader::Settings m_part_settings;
};

} // namespace api
