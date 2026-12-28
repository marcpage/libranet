#include "HandOff.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

#include "DataPath.hpp"
#include "PeerSession.hpp"
#include "logger/Logger.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Check.hpp"
#include "types/Converter.hpp"

using peer::DataPath;
using peer::PeerSession;
using std::find_if;
using std::nullopt;
using std::optional;
using std::string;
using storage::IDataSource;
using storage::Identifier;
using types::Check;
using types::Converter;

namespace {

// Whether session's node took identifier's content, offered as body. It did
// not when it could not be asked: its connection closed or failed, or its
// answer could not be read or shown to come from it, each of which ends the
// session.
bool took(PeerSession& session, const Identifier& identifier, const string& body) {
    const auto answer = session.try_ask(DataPath::put(identifier, body));

    if (!answer) {
        return false;
    }

    if (!answer->code().is_success()) {
        lDebug << session.address().to_string() << "did not take" << identifier.to_string()
               << ": it answered" << answer->status_code();
        return false;
    }

    return true;
}

} // namespace

namespace peer {

HandOff::HandOff(IDataSource::Ptr store, Peers peers)
    : m_store(Check::present(std::move(store), "A hand-off's store"))
    , m_peers(Check::present(std::move(peers), "A hand-off's peers")) {}

optional<Identifier> HandOff::hand_off(const Identifier& identifier) const {
    const auto stored = m_store->get(identifier);

    if (!stored) {
        lDebug << "Not handing off" << identifier.to_string() << ", which is not held";
        return nullopt;
    }

    const auto body = Converter::text_of(*stored);
    const auto ranked = PeerSession::open_by_best_match(m_peers(), identifier);
    const auto taker = find_if(ranked.begin(), ranked.end(),
                               [&identifier, &body](const Session& session) {
        return took(*session, identifier, body);
    });

    if (taker != ranked.end()) {
        return (*taker)->node_id();
    }

    lDebug << "No peer took" << identifier.to_string();
    return nullopt;
}

} // namespace peer
