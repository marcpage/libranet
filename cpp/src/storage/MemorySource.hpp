#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "HashPrefix.hpp"
#include "IDataSource.hpp"
#include "Identifier.hpp"

namespace storage {

// Keeps in memory what the node makes as it starts. It is put to before other
// threads have it, and only read after, so nothing guards it.
class MemorySource : public IDataSource {
public:
    [[nodiscard]] bool has(const Identifier& identifier) const override;
    [[nodiscard]] std::optional<Data> get(const Identifier& identifier) const override;
    void put(const Identifier& identifier, const Data& body) const override;
    [[nodiscard]] bool remove(const Identifier& identifier) const override;
    [[nodiscard]] std::uintmax_t size() const override;
    [[nodiscard]] std::vector<Held> held() const override;
    [[nodiscard]] Identifiers starting_with(const HashPrefix& prefix) const override;

    MemorySource() = default;
    ~MemorySource() override = default;

    MemorySource(const MemorySource&) = delete;
    MemorySource& operator=(const MemorySource&) = delete;
    MemorySource(MemorySource&&) = delete;
    MemorySource& operator=(MemorySource&&) = delete;

private:
    // By identifier. Mutable, as put() and remove() are const in IDataSource.
    mutable std::map<std::string, Data> m_bodies;
};

} // namespace storage
