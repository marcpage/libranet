// libFuzzer calls this with inputs it makes up. RestoreRequest::parse() turns
// down text that is not a request for a restore with std::invalid_argument;
// anything else it does with an input, such as crash, hang, or throw something
// else, is a fault. A request for the bundle and the directory it read must be
// known by the same id.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "protocol/RestoreRequest.hpp"
#include "types/Json.hpp"

using protocol::RestoreRequest;
using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::uint8_t;
using types::Json;

namespace {

optional<RestoreRequest> request_in(const string& text) {
    try {
        return RestoreRequest::parse(text);
    } catch (const invalid_argument&) {
        return nullopt;
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());
    const auto request = request_in(input);

    if (!request) {
        return 0;
    }

    const Json written(Json::Object{
        {"bundle", request->bundle().to_string()},
        {"directory", request->directory().to_string()},
    });
    const auto again = request_in(written.to_string());

    if (!again || again->restore_id() != request->restore_id()) {
        cerr << "RestoreRequest did not read back " << string(*request) << '\n';
        abort();
    }

    return 0;
}
