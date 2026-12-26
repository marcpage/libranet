#include "ServedBody.hpp"

#include <mutex>
#include <string>
#include <utility>

#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "types/Constants.hpp"

using http::Response;
using http::ResponseCode;
using std::mutex;
using std::scoped_lock;
using std::string;
using types::json_content_type;

namespace {

// A copy of text, which guard guards, so that it is held no longer than it
// takes to copy.
string copy_of(mutex& guard, const string& text) {
    const scoped_lock lock(guard);

    return text;
}

} // namespace

namespace api {

ServedBody::ServedBody(string text)
    : m_text(std::move(text)) {}

void ServedBody::set_text(string new_text) {
    const scoped_lock lock(m_mutex);

    m_text = std::move(new_text);
}

void ServedBody::answer(Response& response) const {
    response.set_status_code(ResponseCode::Status::Ok);
    response.headers().set("Content-Type", string(json_content_type));
    response.set_body(copy_of(m_mutex, m_text));
}

} // namespace api
