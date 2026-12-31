// libFuzzer calls this with inputs it makes up. BuildRequest::parse() turns
// down text that is not a request for a build with std::invalid_argument;
// anything else it does with an input, such as crash, hang, or throw something
// else, is a fault. What it reads, written as JSON, it must read back as the
// same request, of a directory that is not the root, and with no password
// that is empty.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "protocol/BuildRequest.hpp"
#include "types/Json.hpp"

using protocol::BuildRequest;
using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::optional;
using std::size_t;
using std::string;
using std::uint8_t;
using types::Json;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());
    optional<BuildRequest> request;

    try {
        request = BuildRequest::parse(input);
    } catch (const invalid_argument&) {
        return 0;
    }

    const auto& directory = request->directory().to_string();
    const auto& password = request->password();
    const Json written(Json::Object{
        {"directory", Json(directory)},
        {"password", password ? Json(*password) : Json()},
    });
    const auto again = BuildRequest::parse(written.to_string());

    if (again.directory().to_string() != directory || again.password() != password
        || again.build_id() != request->build_id()) {
        cerr << "BuildRequest did not read back what it read: " << written.to_string() << '\n';
        abort();
    }

    if ("/" == directory || (password && password->empty())) {
        cerr << "BuildRequest took what it must not: " << written.to_string() << '\n';
        abort();
    }

    return 0;
}
