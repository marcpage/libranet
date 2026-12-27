#include "SearchHandler.hpp"

#include <cstddef>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "http/ApiPaths.hpp"
#include "http/HeaderNames.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "protocol/SearchResults.hpp"
#include "stats/Recorder.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/SearchAnswered.hpp"
#include "storage/SearchAnswers.hpp"
#include "types/Check.hpp"
#include "types/Converter.hpp"
#include "web/ConnectionInfo.hpp"

using http::get_method;
using http::post_method;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::search_path_prefix;
using http::search_relays_header;
using msg::Channel;
using protocol::SearchResults;
using stats::Recorder;
using std::initializer_list;
using std::invalid_argument;
using std::nullopt;
using std::numeric_limits;
using std::optional;
using std::out_of_range;
using std::shared_ptr;
using std::size_t;
using std::string_view;
using storage::HashPrefix;
using storage::SearchAnswered;
using storage::SearchAnswers;
using types::Check;
using types::Converter;
using web::ConnectionInfo;

namespace {

using Status = ResponseCode::Status;
using SearchRequested = Recorder::SearchRequested;

// The methods /data/search/{prefix} takes, as Allow names them.
constexpr initializer_list<string_view> allowed_methods{get_method, post_method};

// The prefix request names, not yet checked, when its path is
// /data/search/{prefix}, the prefix not empty; nothing otherwise.
optional<string_view> search_path(const Request& request) {
    const auto path = request.path();

    if (path.substr(0, search_path_prefix.size()) != search_path_prefix) {
        return nullopt;
    }

    const auto prefix = path.substr(search_path_prefix.size());

    if (prefix.empty() || string_view::npos != prefix.find('/')) {
        return nullopt;
    }

    return prefix;
}

// The prefix text, from the path of request on connection, names, or
// nothing when it names none, having answered 400 saying why.
optional<HashPrefix> prefix_of(string_view text, const Request& request, Response& response,
                               const ConnectionInfo& connection) {
    try {
        return HashPrefix::parse(text);
    } catch (const invalid_argument& error) {
        lDebug << "Refused" << request.method() << request.uri() << "from"
               << connection.remote_address().to_string() + ":" << error.what();
        Problem(Problem::Type::InvalidSearchPrefix, Status::BadRequest, error.what())
            .answer(response);
        return nullopt;
    }
}

// How many times more request says the search it asks may be passed on, as
// a whole number: none when it says nothing usable, and as many as can be
// counted when it says more, which the node then holds to what it allows
// (HttpApi §6).
size_t relays_of(const Request& request) {
    const auto said = request.headers().get(search_relays_header);

    if (!said) {
        return 0;
    }

    try {
        return Converter::parse_decimal<size_t>(*said);
    } catch (const invalid_argument&) {
        return 0;
    } catch (const out_of_range&) {
        return numeric_limits<size_t>::max();
    }
}

// What the body of request, on connection, names, read as a search's answer
// that decompresses to no more than limit bytes, or nothing when it is none,
// having answered 400 saying why (HttpApi §10.7.2).
optional<SearchResults> named_in(const Request& request, size_t limit, Response& response,
                                 const ConnectionInfo& connection) {
    try {
        return SearchResults::from_body(request.body(), limit);
    } catch (const invalid_argument& error) {
        lDebug << "Refused the search answer from"
               << connection.remote_address().to_string() + ":" << error.what();
        Problem(Problem::Type::InvalidList, Status::BadRequest, error.what()).answer(response);
        return nullopt;
    }
}

// What is known now that matches prefix, best first, and tells the node's
// other parts of the search, so that they search its peers too, as far as
// the node that asked allows.
void answer_get(SearchAnswers& answers, const HashPrefix& prefix, const Request& request,
                Response& response, const ConnectionInfo& connection) {
    const auto& node = connection.node();

    SearchResults(answers.answer(prefix)).answer(response);
    Channel::post(SearchRequested{prefix, node, node ? relays_of(request) : 0});
}

// Tells the node's other parts what the node whose signature the
// connection carries named for prefix, decompressed to no more than
// decompressed_bytes; or says why not.
void answer_post(size_t decompressed_bytes, const HashPrefix& prefix, const Request& request,
                 Response& response, const ConnectionInfo& connection) {
    const auto& node = connection.node();

    if (!node) {
        Problem(Problem::Type::SignatureRequired, Status::Unauthorized,
                "This request must carry the sending node's verified signature.")
            .answer(response);
        return;
    }

    const auto named = named_in(request, decompressed_bytes, response, connection);

    if (!named) {
        return;
    }

    if (!named->results().empty()) {
        Channel::post(SearchAnswered{prefix, *node, named->results()});
    }

    response.set_status_code(Status::Accepted);
}

} // namespace

namespace api {

SearchHandler::SearchHandler(shared_ptr<SearchAnswers> answers, size_t decompressed_bytes)
    : m_answers(Check::present(std::move(answers), "A SearchHandler's answers"))
    , m_decompressed_bytes(decompressed_bytes) {}

void SearchHandler::operator()(const Request& request, Response& response,
                               const ConnectionInfo& connection) const {
    const auto path = search_path(request);

    if (!path) {
        Problem::answer_not_found(response);
        return;
    }

    const auto method = request.method();

    if (get_method != method && post_method != method) {
        Problem::answer_method_not_allowed(request, allowed_methods, response);
        return;
    }

    const auto prefix = prefix_of(*path, request, response, connection);

    if (!prefix) {
        return;
    }

    if (get_method == method) {
        answer_get(*m_answers, *prefix, request, response, connection);
    } else {
        answer_post(m_decompressed_bytes, *prefix, request, response, connection);
    }
}

} // namespace api
