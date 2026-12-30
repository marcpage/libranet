#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

#include "HashPrefix.hpp"
#include "IDataSource.hpp"
#include "Identifier.hpp"

namespace storage {

// Each body is kept as it was put, in a file named by its hash, in directories
// named by the algorithm and the hash's first digits. No reader sees a body
// half written.
class DataDir : public IDataSource {
public:
    using Data = std::vector<std::byte>;

    [[nodiscard]] static IDataSource::Ptr create(std::filesystem::path path);
    explicit DataDir(std::filesystem::path path);

    [[nodiscard]] bool has(const Identifier& identifier) const override;
    [[nodiscard]] std::optional<Data> get(const Identifier& identifier) const override;
    // Throws std::runtime_error when the body cannot be written into place,
    // once that is posted as data.not_stored.
    void put(const Identifier& identifier, const Data& body) const override;
    // Throws std::runtime_error when the body is there but cannot be removed.
    [[nodiscard]] bool remove(const Identifier& identifier) const override;
    [[nodiscard]] std::uintmax_t size() const override;
    [[nodiscard]] std::vector<Held> held() const override;
    [[nodiscard]] Identifiers starting_with(const HashPrefix& prefix) const override;

    ~DataDir() override = default;

    DataDir(const DataDir&) = delete;
    DataDir& operator=(const DataDir&) = delete;
    DataDir(DataDir&&) = delete;
    DataDir& operator=(DataDir&&) = delete;

private:
    std::filesystem::path m_directory;
};

} // namespace storage
