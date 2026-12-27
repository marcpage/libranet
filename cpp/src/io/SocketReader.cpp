#include "SocketReader.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

#include "net/ISocket.hpp"

using net::ISocket;
using std::byte;
using std::copy_n;
using std::min;
using std::nullopt;
using std::optional;
using std::size_t;
using std::vector;

namespace io {

SocketReader::SocketReader(ISocket& socket) noexcept
    : m_socket(&socket) {}

optional<size_t> SocketReader::read_some(byte* data, size_t size) {
    if (0 == size) {
        return size_t{0};
    }

    vector<byte> chunk(size);

    if (!m_socket->receive(chunk)) {
        return nullopt;
    }

    // No more than data holds, whatever size receive() left chunk.
    const auto received = min(chunk.size(), size);

    copy_n(chunk.begin(), received, data);
    return received;
}

} // namespace io
