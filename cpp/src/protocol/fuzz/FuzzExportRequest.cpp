// libFuzzer calls this with inputs it makes up. ExportRequest::parse() turns
// down text that is not a request for an export with std::invalid_argument;
// anything else it does with an input, such as crash, hang, or throw something
// else, is a fault. What it reads must be a request the node can act on, and
// be read the same again from its parts.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "protocol/ExportRequest.hpp"
#include "protocol/OnConflict.hpp"
#include "types/Json.hpp"

using protocol::ExportRequest;
using protocol::OnConflict;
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

// The request text asks for, or nothing when it is turned down.
optional<ExportRequest> request_in(const string& text) {
    try {
        return ExportRequest::parse(text);
    } catch (const invalid_argument&) {
        return nullopt;
    }
}

// request as JSON.
string json_of(const ExportRequest& request) {
    const auto overwrite = OnConflict::Behavior::Overwrite == request.on_conflict();
    Json json(Json::Object{
        {"bundle", request.bundle().to_string()},
        {"archive", request.archive().to_string()},
        {"on_conflict", overwrite ? "overwrite" : "refuse"},
    });

    if (request.password()) {
        json["password"] = *request.password();
    }

    return json.to_string();
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());
    const auto request = request_in(input);

    if (!request) {
        return 0;
    }

    if ("/" == request->archive().to_string() || "" == request->password()) {
        cerr << "ExportRequest took what it must refuse: " << string(*request) << '\n';
        abort();
    }

    const auto again = request_in(json_of(*request));

    if (!again || json_of(*again) != json_of(*request)
        || again->export_id() != request->export_id()) {
        cerr << "ExportRequest did not read back as it was: " << string(*request) << '\n';
        abort();
    }

    return 0;
}
