#include "AnsweredList.hpp"

#include <stdexcept>
#include <string>
#include <string_view>

#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"

using http::Response;
using http::ResponseCode;
using std::invalid_argument;
using std::string;
using std::string_view;

namespace peer {

bool AnsweredList::_is_sent(const Response& answer, string_view kind, string_view sender) {
    if (answer.code() == ResponseCode::Status::Ok) {
        return true;
    }

    lDebug << sender << "sent no" << kind << "but answered" << answer.status_code();
    return false;
}

void AnsweredList::_ignore(const invalid_argument& error, string_view kind, string_view sender) {
    lDebug << "Ignoring the" << kind << "from" << string(sender) + ":" << error.what();
}

} // namespace peer
