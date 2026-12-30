#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include "HashPrefix.hpp"
#include "IDataSource.hpp"
#include "Identifier.hpp"

namespace storage {

// Reads from every source, writes to the first added, and removes from all, so
// that what is removed is not still found in another.
class CombinedSource : public IDataSource {
public:
    using Ptr = std::shared_ptr<CombinedSource>;
    [[nodiscard]] static Ptr create();

    void add(std::filesystem::path directory);
    void add(IDataSource::Ptr source);
    void add_subdirectories(const std::filesystem::path& directory);

    [[nodiscard]] bool has(const Identifier& identifier) const override;
    [[nodiscard]] std::optional<Data> get(const Identifier& identifier) const override;
    void put(const Identifier& identifier, const Data& body) const override;
    [[nodiscard]] bool remove(const Identifier& identifier) const override;
    [[nodiscard]] std::uintmax_t size() const override;
    // Each identifier once, with the bytes it takes in every source together.
    [[nodiscard]] std::vector<Held> held() const override;
    // Each identifier once, though more than one source holds it.
    [[nodiscard]] Identifiers starting_with(const HashPrefix& prefix) const override;

    CombinedSource() = default;
    ~CombinedSource() override = default;

    CombinedSource(const CombinedSource&) = delete;
    CombinedSource& operator=(const CombinedSource&) = delete;
    CombinedSource(CombinedSource&&) = delete;
    CombinedSource& operator=(CombinedSource&&) = delete;

private:
    std::vector<IDataSource::Ptr> m_sources;
};

} // namespace storage
