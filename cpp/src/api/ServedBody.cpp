#include "ServedBody.hpp"

#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"

using http::get_method;
using http::json_content_type;
using http::post_method;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using std::function;
using std::mutex;
using std::scoped_lock;
using std::string;
using std::string_view;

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

void ServedBody::serve(string_view path, const Request& request, Response& response,
                       const function<void()>& take_posted) const {
    if (request.path() != path) {
        Problem::answer_not_found(response);
        return;
    }

    const auto method = request.method();

    if (get_method == method) {
        answer(response);
    } else if (post_method == method) {
        take_posted();
    } else {
        Problem::answer_method_not_allowed(request, {get_method, post_method}, response);
    }
}

} // namespace api
