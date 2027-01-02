#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "HashPrefix.hpp"
#include "IDataSource.hpp"
#include "Identifier.hpp"
#include "ShunnedContent.hpp"

namespace storage {

// Another source, as if it held nothing that is shunned (HighLevelDesign
// §4.11).
class UnshunnedSource : public IDataSource {
public:
    // Throws std::invalid_argument for no store, or no shunned.
    UnshunnedSource(IDataSource::Ptr store, ShunnedContent::Ptr shunned);

    [[nodiscard]] bool has(const Identifier& identifier) const override;
    [[nodiscard]] std::optional<Data> get(const Identifier& identifier) const override;
    // Does nothing for what is shunned.
    void put(const Identifier& identifier, const Data& body) const override;
    // Leaves what is shunned in the store.
    [[nodiscard]] bool remove(const Identifier& identifier) const override;
    [[nodiscard]] std::uintmax_t size() const override;
    [[nodiscard]] std::vector<Held> held() const override;
    [[nodiscard]] Identifiers starting_with(const HashPrefix& prefix) const override;

    ~UnshunnedSource() override = default;

    UnshunnedSource(const UnshunnedSource&) = delete;
    UnshunnedSource& operator=(const UnshunnedSource&) = delete;
    UnshunnedSource(UnshunnedSource&&) = delete;
    UnshunnedSource& operator=(UnshunnedSource&&) = delete;

private:
    IDataSource::Ptr m_store;
    ShunnedContent::Ptr m_shunned;
};

} // namespace storage
