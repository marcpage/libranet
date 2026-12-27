#include "ServedBody.hpp"

#include <mutex>
#include <string>
#include <utility>

#include "http/MediaTypes.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"

using http::json_content_type;
using http::Response;
using http::ResponseCode;
using std::mutex;
using std::scoped_lock;
using std::string;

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
    response.answer(ResponseCode::Status::Ok, json_content_type, copy_of(m_mutex, m_text));
}

} // namespace api
