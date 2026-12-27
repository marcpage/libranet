#pragma once

#include <cstddef>
#include <optional>

#include "IReader.hpp"
#include "net/ISocket.hpp"

namespace io {

// Reads from a socket it does not own, which must outlive it.
class SocketReader final : public IReader {
public:
    explicit SocketReader(net::ISocket& socket) noexcept;

    [[nodiscard]] std::optional<std::size_t> read_some(std::byte* data, std::size_t size) override;

private:
    net::ISocket* m_socket;
};

} // namespace io
