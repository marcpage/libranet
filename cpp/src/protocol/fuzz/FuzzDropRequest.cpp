// libFuzzer calls this with inputs it makes up. DropRequest::parse() turns
// down text that asks for no usable drop with std::invalid_argument; anything
// else it does with an input, such as crash, hang, or throw something else, is
// a fault. What it reads, written as JSON with its content in base64, it must
// read back as the same request, within its limits, and its password must
// change nothing in its text for the log.
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>

#include "crypto/Base64.hpp"
#include "protocol/Credentials.hpp"
#include "protocol/DropRequest.hpp"
#include "storage/Identifier.hpp"
#include "types/Json.hpp"

using crypto::Base64;
using protocol::Credentials;
using protocol::DropRequest;
using std::abort;
using std::cerr;
using std::copy_n;
using std::get_if;
using std::int64_t;
using std::invalid_argument;
using std::optional;
using std::size_t;
using std::string;
using std::uint8_t;
using std::chrono::duration;
using storage::Identifier;
using types::Json;

namespace {

using Seconds = duration<double>;

Json encrypt_of(const DropRequest& request) {
    if (const auto* const person = get_if<Identifier>(&request.encryption())) {
        return Json::Object{{"for", Json(person->to_string())}};
    }

    if (const auto* const credentials = get_if<Credentials>(&request.encryption())) {
        return Json::Object{
            {"username", Json(credentials->username())},
            {"password", Json(credentials->password())},
        };
    }

    return {};
}

string written(const DropRequest& request) {
    const Json json(Json::Object{
        {"target", Json(request.target())},
        {"base64", Json(Base64::encode(request.content()))},
        {"seconds", Json(Seconds(request.search_ms()).count())},
        {"minimum_bits", Json(static_cast<int64_t>(request.minimum_bits()))},
        {"encrypt", encrypt_of(request)},
    });

    return json.to_string();
}

void check_log_text(const DropRequest& request) {
    const auto* const credentials = get_if<Credentials>(&request.encryption());

    if (nullptr == credentials) {
        return;
    }

    const DropRequest other(request.target(), request.content(), request.search_ms(),
                            request.minimum_bits(),
                            Credentials(credentials->username(), credentials->password() + "x"));

    if (string(request) != string(other)) {
        cerr << "DropRequest gave its password away: " << string(request) << '\n';
        abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());
    optional<DropRequest> request;

    try {
        request = DropRequest::parse(input);
    } catch (const invalid_argument&) {
        return 0;
    }

    const auto text = written(*request);

    if (written(DropRequest::parse(text)) != text) {
        cerr << "DropRequest did not read back what it read: " << text << '\n';
        abort();
    }

    if (request->target().empty() || request->search_ms() < DropRequest::Milliseconds::zero()
        || request->search_ms() > DropRequest::max_search_ms
        || request->minimum_bits() > DropRequest::max_minimum_bits) {
        cerr << "DropRequest took what is out of its limits: " << text << '\n';
        abort();
    }

    check_log_text(*request);
    return 0;
}
