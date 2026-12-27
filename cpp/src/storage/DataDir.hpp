#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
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
    // Throws std::runtime_error when the body cannot be written into place.
    void put(const Identifier& identifier, const Data& body) const override;
    // Throws std::runtime_error when the body is there but cannot be removed.
    [[nodiscard]] bool remove(const Identifier& identifier) const override;
    [[nodiscard]] std::uintmax_t size() const override;
    [[nodiscard]] Identifiers starting_with(const HashPrefix& prefix) const override;

    ~DataDir() override = default;

    DataDir(const DataDir&) = delete;
    DataDir& operator=(const DataDir&) = delete;
    DataDir(DataDir&&) = delete;
    DataDir& operator=(DataDir&&) = delete;

private:
    struct Held {
        Identifier identifier;
        std::uintmax_t size = 0;
    };

    // How many of a hash's digits name the directory it is kept in.
    static constexpr std::size_t directory_digits = 3;

    std::filesystem::path m_directory;

    [[nodiscard]] std::filesystem::path _path(const Identifier& identifier) const;
    [[nodiscard]] std::vector<Held> _held(std::string_view digits) const;
    void _add_held(const std::filesystem::path& directory, const std::string& algorithm,
                   std::string_view digits, std::vector<Held>& held) const;
    [[nodiscard]] std::optional<Held> _held_at(const std::string& algorithm,
                                               const std::filesystem::directory_entry& entry) const;
    [[nodiscard]] static std::vector<std::filesystem::path>
    _subdirectories(const std::filesystem::path& directory);
};

} // namespace storage
