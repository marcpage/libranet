#pragma once

#include <memory>
#include <mutex>
#include <set>
#include <vector>

#include "Identifier.hpp"

namespace storage {

// The content the node will not hold (HighLevelDesign §4.11), which it must
// not tell any other node. Nothing is ever taken off the list. Any thread may
// use it.
class ShunnedContent {
public:
    using Ptr = std::shared_ptr<ShunnedContent>;
    using Identifiers = std::vector<Identifier>;

    // Posts nothing of those it starts with.
    explicit ShunnedContent(const Identifiers& identifiers = {});

    [[nodiscard]] bool includes(const Identifier& identifier) const;
    // Posts data.shunned, unless identifier was shunned already.
    void shun(const Identifier& identifier);

private:
    mutable std::mutex m_mutex;
    std::set<Identifier> m_shunned; // Guarded by m_mutex
};

} // namespace storage
