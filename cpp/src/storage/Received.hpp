#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "IDataSource.hpp"
#include "Identifier.hpp"

namespace storage {

// What became of a body received as an identifier's content.
enum class Received : std::uint8_t {
    Stored,
    AlreadyHeld,
    WrongContent,
};

// Puts body in store, as it came, and posts it as data.stored, from node,
// once it is shown to be identifier's content, as it is or decompressed to no
// more than limit bytes, unless store holds that already, which it posts as
// data.already_held instead. node is nothing for a client whose connection
// carries no verified signature. Throws what store throws.
[[nodiscard]] Received store_received(const IDataSource& store, const Identifier& identifier,
                                      const IDataSource::Data& body, std::size_t limit,
                                      const std::optional<Identifier>& node);

} // namespace storage
