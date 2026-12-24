#pragma once

#include <cstddef>
#include <filesystem>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

#include "types/Json.hpp"

namespace app {

// The JSON values each application keeps on this node (HTTP API §13.3), in a
// file for each application. An application's name is taken whatever its case.
// cppcheck-suppress noConstructor
class Store {
public:
    // The value held is not one the change was to be made to.
    class Changed : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    // The application's store would be larger than one may be.
    class TooLarge : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    // By key.
    using Values = types::Json::Object;

    // As If-Match lists them (RFC 9110 §13.1.1): the value held must have one
    // of these, or be any value at all for any_etag.
    using ETags = std::set<std::string>;

    struct Place {
        std::string application;
        std::string key;
    };

    static constexpr std::string_view any_etag = "*";

    // The same for the same value, however it was written.
    [[nodiscard]] static std::string etag(const types::Json& value);

    // max_store_size is of an application's file, which is compact JSON.
    Store(const std::filesystem::path& data_dir, std::size_t max_store_size);
    ~Store() = default;

    [[nodiscard]] std::filesystem::path file(std::string_view application) const;

    // Each throws std::runtime_error when the application's file cannot be
    // read, or does not hold its store, and leaves the file as it is.

    [[nodiscard]] Values values(std::string_view application) const;

    // Whether place held a value before. Throws Changed, TooLarge, or
    // std::invalid_argument for a value that could not be read back, as one
    // nested too deep.
    bool put(const Place& place, const types::Json& value,
             const std::optional<ETags>& if_match = std::nullopt);

    // Whether place held a value. Throws Changed.
    bool remove(const Place& place, const std::optional<ETags>& if_match = std::nullopt);

    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;
    Store(Store&&) = delete;
    Store& operator=(Store&&) = delete;

private:
    std::filesystem::path m_directory;
    // Mistaken: cppcheck loses the constructor in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_max_store_size;
    // Held from reading a file to replacing it, so that no change is lost.
    mutable std::mutex m_mutex;
};

} // namespace app
