#pragma once

#include <memory>
#include <mutex>
#include <set>
#include <string>

#include "Identifier.hpp"

namespace storage {

// The content being handed off, to be deleted once a peer takes it. The node
// must not tell a peer it holds any of it: two nodes handing the same content
// to each other would both delete it. Any thread may use it.
class Departures {
public:
    using Ptr = std::shared_ptr<Departures>;

    // Counts its content as departing for as long as it lasts, which must be
    // from before the content is offered until after it is deleted, or kept.
    class Departure {
    public:
        // Throws std::invalid_argument for no departures.
        Departure(Ptr departures, const Identifier& identifier);
        ~Departure();

        Departure(const Departure&) = delete;
        Departure& operator=(const Departure&) = delete;
        Departure(Departure&&) = delete;
        Departure& operator=(Departure&&) = delete;

    private:
        Ptr m_departures;
        std::multiset<std::string>::const_iterator m_entry;
    };

    [[nodiscard]] bool includes(const Identifier& identifier) const;

private:
    mutable std::mutex m_mutex;
    std::multiset<std::string> m_departing; // Guarded by m_mutex
};

} // namespace storage
