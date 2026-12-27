#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace io {

class IReader {
public:
    using Ptr = std::unique_ptr<IReader>;

    enum class EolAction : std::uint8_t {
        MustHaveEol,
        MayHaveEol,
    };

    // Leaves out the \n and a \r before it. With MustHaveEol, returns nothing
    // if the input ends before the \n.
    [[nodiscard]] virtual std::optional<std::string> read_line(EolAction eol_action);
    // Or fewer where the input ends first.
    [[nodiscard]] virtual std::vector<std::byte> read_exact(std::size_t size);
    // Including the delimiter, or to the end of the input.
    [[nodiscard]] virtual std::string read_until(char delimiter);

    // How many were read, or nothing at the end of the input.
    [[nodiscard]] virtual std::optional<std::size_t> read_some(std::byte* data,
                                                               std::size_t size) = 0;

    virtual ~IReader() = default;
    IReader(IReader&&) noexcept = default;
    IReader& operator=(IReader&&) noexcept = default;

    IReader(const IReader&) = delete;
    IReader& operator=(const IReader&) = delete;

protected:
    IReader() = default;
};

} // namespace io
