#pragma once

#include <functional>
#include <mutex>
#include <string>
#include <string_view>

#include "http/Request.hpp"
#include "http/Response.hpp"

namespace api {

// JSON the node serves, which any thread may replace while others answer
// with it.
class ServedBody {
public:
    explicit ServedBody(std::string text);

    void set_text(std::string new_text);
    // With 200.
    void answer(http::Response& response) const;
    // Answers request, where path is served with this: a GET as answer()
    // does, and a POST by calling take_posted, which answers it. Any other
    // path is answered 404, and any other method 405.
    void serve(std::string_view path, const http::Request& request, http::Response& response,
               const std::function<void()>& take_posted) const;

    ~ServedBody() = default;

    ServedBody(const ServedBody&) = delete;
    ServedBody& operator=(const ServedBody&) = delete;
    ServedBody(ServedBody&&) = delete;
    ServedBody& operator=(ServedBody&&) = delete;

private:
    mutable std::mutex m_mutex;
    std::string m_text; // Guarded by m_mutex
};

} // namespace api
