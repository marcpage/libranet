#pragma once

#include <mutex>
#include <string>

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
