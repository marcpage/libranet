#pragma once

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "http/Request.hpp"
#include "identity/KnownKeys.hpp"
#include "identity/MessageVerifier.hpp"
#include "io/IReader.hpp"
#include "io/SocketReader.hpp"
#include "net/ISocket.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"

// What more than one of the peer tests uses: a way for a node a test stands
// in for to read the requests it is sent, the text of identifiers, and a
// verifier of signatures.
namespace fixtures {

// The header that gives a body's length, as a line of a message's head.
inline constexpr std::string_view length_line = "Content-Length: ";

// The next request on socket, as sent: its line and headers, each ended
// with a CRLF, and its body, as long as its Content-Length gives. Nothing
// once the connection has closed.
inline std::optional<std::string> read_request(net::ISocket& socket) {
    io::SocketReader reader(socket);
    std::string text;
    std::size_t length = 0;

    while (true) {
        const auto line = reader.read_line(io::IReader::EolAction::MustHaveEol);

        if (!line || line->empty()) {
            break;
        }

        text += *line + "\r\n";

        if (0 == line->rfind(length_line, 0)) {
            length = std::stoul(line->substr(length_line.size()));
        }
    }

    if (text.empty()) {
        return std::nullopt;
    }

    return text + "\r\n" + types::Converter::text_of(reader.read_exact(length));
}

// The request text holds, as sent.
inline http::Request parsed(const std::string& text) {
    std::istringstream stream(text);
    http::Request request;

    stream >> request;
    return request;
}

// The text of each of identifiers, in order.
inline std::vector<std::string> texts_of(const std::vector<storage::Identifier>& identifiers) {
    std::vector<std::string> texts;

    std::transform(identifiers.begin(), identifiers.end(), std::back_inserter(texts),
                   [](const storage::Identifier& identifier) { return identifier.to_string(); });
    return texts;
}

// A verifier of the keys store holds.
inline identity::MessageVerifier verifier_of(const storage::IDataSource::Ptr& store) {
    return {std::make_shared<identity::KnownKeys>(store), {}};
}

} // namespace fixtures
