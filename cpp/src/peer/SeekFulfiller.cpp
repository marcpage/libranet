#include "SeekFulfiller.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <exception>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "AnsweredList.hpp"
#include "Batches.hpp"
#include "DataPath.hpp"
#include "Parallel.hpp"
#include "PeerSession.hpp"
#include "http/ApiPaths.hpp"
#include "http/HeaderNames.hpp"
#include "http/HeaderValues.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "protocol/SearchResults.hpp"
#include "protocol/SeekList.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/SearchAnswers.hpp"
#include "types/Check.hpp"
#include "types/Converter.hpp"
#include "types/SharedSettings.hpp"

using http::content_encoding_header;
using http::deflate_encoding;
using http::get_method;
using http::json_content_type;
using http::post_method;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::search_path_prefix;
using http::seek_path;
using peer::AnsweredList;
using peer::Batches;
using peer::DataPath;
using peer::Parallel;
using peer::PeerSession;
using peer::SeekFulfiller;
using protocol::SearchResults;
using protocol::SeekList;
using std::back_inserter;
using std::copy_if;
using std::exception;
using std::map;
using std::optional;
using std::scoped_lock;
using std::set;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::transform;
using std::vector;
using storage::HashPrefix;
using storage::IDataSource;
using storage::Identifier;
using storage::SearchAnswers;
using types::Check;
using types::Converter;
using types::pipeline_depth_setting;
using types::seek_refresh_setting;

namespace {

using Matches = map<string, vector<Identifier>>; // By prefix
using Status = ResponseCode::Status;

// settings, once each is known to be one that can be worked with. Throws
// invalid_argument, naming the setting, for one that cannot.
SeekFulfiller::Settings checked(const SeekFulfiller::Settings& settings) {
    (void)Check::positive(settings.refresh_ms, seek_refresh_setting);
    (void)Check::positive(settings.pipeline_depth, pipeline_depth_setting);
    return settings;
}

// What store holds whose hash begins with a prefix, for a search of it.
SearchAnswers::FindHeld held_in(const IDataSource::Ptr& store) {
    return [store](const HashPrefix& prefix) { return store->starting_with(prefix); };
}

// The request for a node's seek list.
Request seek_get() {
    return Request::make(get_method, string(seek_path));
}

// The post naming identifiers, best match first, for the search entry
// prefix, as a search's answer is sent (HttpApi §10.7.2): compressed only
// where it must be to stay within 1 MiB, and then said to be.
Request post_of(const string& prefix, const vector<Identifier>& identifiers) {
    auto body = SearchResults(identifiers).body();
    auto request = Request::make(post_method, string(search_path_prefix) + prefix,
                                 std::move(body.text), json_content_type);

    if (body.compressed) {
        request.headers().set(content_encoding_header, deflate_encoding);
    }

    return request;
}

// Whether answer says a put was taken: the content was stored, or was held.
bool is_taken(const Response& answer) {
    return answer.code().is_success();
}

// What a search of each of searches finds in found, best first, less what
// pushed names, by prefix, each once.
Matches matches_of(SearchAnswers& found, const vector<HashPrefix>& searches,
                   const set<string>& pushed) {
    Matches matches;

    for (const auto& prefix : searches) {
        auto [matching, is_new] = matches.try_emplace(prefix.to_string());

        if (!is_new) {
            continue;
        }

        for (auto& identifier : found.answer(prefix)) {
            if (pushed.end() == pushed.find(identifier.to_string())) {
                matching->second.push_back(std::move(identifier));
            }
        }
    }

    return matches;
}

} // namespace

namespace peer {

SeekFulfiller::SeekFulfiller(IDataSource::Ptr store, const Settings& settings, ClockFunction clock)
    : m_store(Check::present(std::move(store), "A seek fulfiller's store"))
    , m_settings(checked(settings))
    , m_clock(Check::present(std::move(clock), "A seek fulfiller's clock"))
    , m_held_matches(held_in(m_store), m_settings.search_min_bits, m_settings.refresh_ms,
                     m_clock, m_settings.max_search_results, m_settings.shunned) {}

optional<SeekList> SeekFulfiller::seek_list_in(const Response& answer,
                                               const PeerSession& session) const {
    return AnsweredList::read<SeekList>(answer, m_settings.max_decompressed_list_bytes,
                                        SeekList::kind, session.description());
}

void SeekFulfiller::fulfill(PeerSession& session, const SeekList& seek) {
    const auto now = m_clock();

    {
        const scoped_lock lock(m_mutex);

        m_served.insert_or_assign(session.node_id().to_string(), Served{{}, {}, now});
    }

    _fulfill(session, seek);
}

size_t SeekFulfiller::refresh(const Sessions& sessions) {
    return Parallel::sum(_take_due(sessions), [this](const shared_ptr<PeerSession>& session) {
        return _refresh(*session);
    });
}

size_t SeekFulfiller::pipeline_depth() const noexcept {
    return m_settings.pipeline_depth;
}

size_t SeekFulfiller::max_decompressed_list_bytes() const noexcept {
    return m_settings.max_decompressed_list_bytes;
}

// Of sessions, those that are open and whose node's list is due to be read,
// the first of each node's, each now marked as read now. What was pushed and
// named to a node none is open to is let go once its list is due.
SeekFulfiller::Sessions SeekFulfiller::_take_due(const Sessions& sessions) {
    ByNode open;

    for (const auto& session : sessions) {
        if (session && session->is_open()) {
            open.emplace(session->node_id().to_string(), session);
        }
    }

    const auto now = m_clock();
    const scoped_lock lock(m_mutex);
    Sessions due;

    _forget_closed(open, now);

    for (const auto& [node_id, session] : open) {
        auto [served, is_new] = m_served.try_emplace(node_id);

        if (is_new || now - served->second.read_at >= m_settings.refresh_ms) {
            served->second.read_at = now;
            due.push_back(session);
        }
    }

    return due;
}

// Lets go of what was pushed and named to each node that is not among open,
// and whose list is due at now. The caller holds m_mutex.
void SeekFulfiller::_forget_closed(const ByNode& open, Clock::time_point now) {
    for (auto served = m_served.begin(); served != m_served.end();) {
        if (open.end() == open.find(served->first)
            && now - served->second.read_at >= m_settings.refresh_ms) {
            served = m_served.erase(served);
        } else {
            ++served;
        }
    }
}

// Reads the seek list of the node of session again and fulfills it, and says
// whether it was read. What fails is logged.
bool SeekFulfiller::_refresh(PeerSession& session) {
    try {
        const auto answers = session.exchange({seek_get()});
        const auto seek = seek_list_in(answers.at(0), session);

        if (seek) {
            _fulfill(session, *seek);
        }

        return seek.has_value();
    } catch (const exception& error) {
        lInfo << "Could not fulfill the seek list of" << session.description() + ":"
              << error.what();
        return false;
    }
}

// Puts what seek names that the store holds, then names what matches the
// searches it names.
void SeekFulfiller::_fulfill(PeerSession& session, const SeekList& seek) {
    _push(session, seek.data());
    _post_matches(session, seek.search());
}

// Puts to the node of session each of sought that the store holds and that
// has not been pushed to it, once, in batches of peers.pipeline_depth.
void SeekFulfiller::_push(PeerSession& session, const vector<Identifier>& sought) {
    const auto pushed = _pushed_to(session.node_id().to_string());
    set<string> chosen;
    vector<Identifier> wanted;

    for (const auto& identifier : sought) {
        const auto name = identifier.to_string();

        if (pushed.end() == pushed.find(name) && m_store->has(identifier)
            && chosen.insert(name).second) {
            wanted.push_back(identifier);
        }
    }

    for (const auto& batch : Batches::of(wanted, m_settings.pipeline_depth)) {
        _push_batch(session, batch);
    }
}

// Puts to the node of session each of batch the store still holds, and notes
// each as pushed to it once it is answered. One not taken is logged.
void SeekFulfiller::_push_batch(PeerSession& session, const vector<Identifier>& batch) {
    vector<Identifier> sent;
    vector<Request> puts;

    for (const auto& identifier : batch) {
        if (const auto body = m_store->get(identifier)) {
            puts.push_back(DataPath::put(identifier, Converter::text_of(*body)));
            sent.push_back(identifier);
        }
    }

    if (puts.empty()) {
        return;
    }

    const auto answers = session.exchange(std::move(puts));

    _note_pushed(session.node_id().to_string(), sent);

    for (size_t index = 0; index < answers.size(); ++index) {
        if (!is_taken(answers.at(index))) {
            lDebug << session.description() << "did not take" << sent.at(index).to_string()
                   << "but answered" << answers.at(index).status_code();
        }
    }
}

// Posts to the node of session, for each of searches, what the store holds
// that a search of it finds, less what has been pushed to the node, or named
// to it while the entry has been listed, in batches of peers.pipeline_depth.
// What is posted counts as named from now on. One not accepted is logged.
void SeekFulfiller::_post_matches(PeerSession& session, const vector<HashPrefix>& searches) {
    const auto node_id = session.node_id().to_string();
    const auto unnamed =
        _claim_unnamed(node_id, matches_of(m_held_matches, searches, _pushed_to(node_id)));
    vector<string> prefixes;

    for (const auto& [prefix, identifiers] : unnamed) {
        if (!identifiers.empty()) {
            prefixes.push_back(prefix);
        }
    }

    for (const auto& batch : Batches::of(prefixes, m_settings.pipeline_depth)) {
        vector<Request> posts;

        posts.reserve(batch.size());
        transform(batch.begin(), batch.end(), back_inserter(posts),
                  [&unnamed](const string& prefix) {
            return post_of(prefix, unnamed.at(prefix));
        });

        const auto answers = session.exchange(std::move(posts));

        for (size_t index = 0; index < answers.size(); ++index) {
            if (answers.at(index).code() != Status::Accepted) {
                lDebug << session.description() << "took no identifiers for" << batch.at(index)
                       << "but answered" << answers.at(index).status_code();
            }
        }
    }
}

// What has been pushed to node_id on the connection to it now.
set<string> SeekFulfiller::_pushed_to(const string& node_id) {
    const scoped_lock lock(m_mutex);
    const auto served = m_served.find(node_id);

    if (m_served.end() == served) {
        return {};
    }

    return served->second.pushed;
}

// Notes that identifiers were pushed to node_id, unless what was pushed to it
// has been let go, as its connection has ended.
void SeekFulfiller::_note_pushed(const string& node_id, const vector<Identifier>& identifiers) {
    const scoped_lock lock(m_mutex);
    const auto served = m_served.find(node_id);

    if (m_served.end() == served) {
        return;
    }

    for (const auto& identifier : identifiers) {
        served->second.pushed.insert(identifier.to_string());
    }
}

// Of matches, by prefix, what has not been named to node_id while the prefix
// has been listed, which counts as named from now on. What was named for a
// prefix matches leaves out is let go, as the entry is no longer listed, so
// that what matches it is named again if it is listed again.
SeekFulfiller::Matches SeekFulfiller::_claim_unnamed(const string& node_id,
                                                     const Matches& matches) {
    const scoped_lock lock(m_mutex);
    const auto served = m_served.find(node_id);
    map<string, set<string>> named;
    Matches unnamed;

    if (m_served.end() == served) {
        return matches;
    }

    for (const auto& [prefix, matching] : matches) {
        const auto before = served->second.named.find(prefix);
        auto& listed = named[prefix];
        auto& fresh = unnamed[prefix];

        if (served->second.named.end() != before) {
            listed = before->second;
        }

        copy_if(matching.begin(), matching.end(), back_inserter(fresh),
                [&listed](const Identifier& identifier) {
            return listed.insert(identifier.to_string()).second;
        });
    }

    served->second.named = std::move(named);
    return unnamed;
}

} // namespace peer
