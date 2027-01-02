// libFuzzer calls this with inputs it makes up. IdentityRequest::parse() and
// parse_takeover() turn down text that is not an identity to make, or a
// fallback to take over, with std::invalid_argument; anything else they do
// with an input, such as crash, hang, or throw something else, is a fault.
// What parse() reads, written as JSON, both must read back as the same, but
// for the key's size, which a fallback has none of.
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "protocol/IdentityRequest.hpp"
#include "types/Json.hpp"

using protocol::IdentityRequest;
using std::abort;
using std::cerr;
using std::copy_n;
using std::int64_t;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using std::uint8_t;
using std::chrono::duration;
using types::Json;

namespace {

optional<IdentityRequest> read_by(IdentityRequest (*parse)(string_view), const string& text) {
    try {
        return parse(text);
    } catch (const invalid_argument&) {
        return nullopt;
    }
}

string written(const IdentityRequest& request) {
    Json::Object members{
        {"username", Json(request.username())},
        {"password", Json(request.password())},
        {"fallback_password", Json(request.fallback_password())},
        {"seconds", Json(duration<double>(request.search_ms()).count())},
        {"minimum_bits", Json(static_cast<int64_t>(request.minimum_bits()))},
    };

    if (request.key_bits()) {
        members["key_bits"] = Json(static_cast<int64_t>(*request.key_bits()));
    }

    return Json(members).to_string();
}

void check_read_back(const string& text, const string& again) {
    if (again != text) {
        cerr << "IdentityRequest did not read back what it read: " << text << '\n';
        abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());

    const auto identity = read_by(&IdentityRequest::parse, input);
    const auto takeover = read_by(&IdentityRequest::parse_takeover, input);

    if (identity) {
        const auto text = written(*identity);

        check_read_back(text, written(IdentityRequest::parse(text)));

        if (!takeover) {
            cerr << "IdentityRequest took an identity, but not its fallback: " << text << '\n';
            abort();
        }
    }

    if (takeover) {
        const auto text = written(*takeover);

        check_read_back(text, written(IdentityRequest::parse_takeover(text)));
    }

    return 0;
}
