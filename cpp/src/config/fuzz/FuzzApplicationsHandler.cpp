// libFuzzer calls this with inputs it makes up. ApplicationsHandler answers a
// body it cannot use with 400, and a name that is not registered with 404;
// anything else it does with an input, such as crash, hang, throw, or answer
// that the node failed, is a fault. What it says it changed must be so when
// the registry is read afresh, and it must change nothing it turns down.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>

#include "app/Registry.hpp"
#include "app/Shipped.hpp"
#include "config/ApplicationsHandler.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "http/Url.hpp"
#include "io/fuzz/Fixtures.hpp"
#include "net/Address.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using app::Registry;
using app::Shipped;
using config::ApplicationsHandler;
using fixtures::FuzzDirectory;
using http::delete_method;
using http::json_content_type;
using http::patch_method;
using http::post_method;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::Url;
using net::Address;
using std::abort;
using std::cerr;
using std::copy_n;
using std::size_t;
using std::string;
using std::string_view;
using std::uint8_t;
using std::filesystem::exists;
using std::filesystem::path;
using std::filesystem::remove;
using storage::Identifier;
using types::Converter;
using types::Json;
using web::ConnectionInfo;

namespace {

using Status = ResponseCode::Status;

Identifier bundle_of(string_view content) {
    return Identifier::of(Converter::bytes_of(content));
}

const Shipped::BundlesByName& initial() {
    static const Shipped::BundlesByName bundles{
        {"/", bundle_of("/")},
        {"config", bundle_of("config")},
        {"movie", bundle_of("movie")},
    };

    return bundles;
}

void check(bool holds, string_view method, const string& target, const Response& response) {
    if (!holds) {
        cerr << "ApplicationsHandler answered " << method << " of " << target << " wrongly, with "
             << response.status_code() << ": " << response.body() << '\n';
        abort();
    }
}

bool is(const Response& response, Status status) {
    return static_cast<int>(status) == static_cast<int>(response.status_code());
}

// Whether the applications in directory, read afresh, have what answered, a
// POST's answer, says was registered.
bool is_registered(const path& directory, const Json& answered) {
    const auto applications = Registry(directory, initial()).applications();
    const auto named = applications.find(answered.at("name").string());

    return applications.end() != named
           && named->second.bundle.to_string() == answered.at("bundle").string();
}

// Has a registry of initial(), kept in directory, answer a request.
void check_answer(const path& directory, string_view method, const string& target, string body) {
    constexpr Address::Port client_port = 50'000;
    constexpr Address::Port config_port = 8'180;
    const ConnectionInfo connection(Address("127.0.0.1", client_port),
                                    Address("127.0.0.1", config_port));
    Registry registry(directory, initial());
    const ApplicationsHandler handler(registry);
    Response response;

    (void)remove(registry.file());
    handler(Request::make(method, target, std::move(body), json_content_type), response,
            connection);

    if (is(response, Status::Ok)) {
        check(is_registered(directory, Json::parse(response.body())), method, target, response);
    } else if (is(response, Status::NoContent)) {
        // Throws if what was saved cannot be read.
        (void)Registry(directory, initial()).applications();
        check(exists(registry.file()), method, target, response);
    } else {
        check((is(response, Status::BadRequest) || is(response, Status::NotFound))
                  && !exists(registry.file()),
              method, target, response);
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const FuzzDirectory directory("applications-handler-fuzzer");
    string input(size, '\0');
    copy_n(data, size, input.begin());

    // The input is tried as each body, as the members of one beside a bundle,
    // which it seldom makes up, and as an application's name in a path.
    const string all(ApplicationsHandler::path);
    const auto named = all + "/" + Url::encode(input, Url::EncodeContext::UriComponent);
    const auto bundle = R"({"bundle":")" + bundle_of("added").to_string() + R"(",)";

    check_answer(directory.path(), post_method, all, input);
    check_answer(directory.path(), post_method, all, bundle + input + '}');
    check_answer(directory.path(), patch_method, all + "/movie", input);
    check_answer(directory.path(), patch_method, named, R"({"trusted":false})");
    check_answer(directory.path(), delete_method, named, "");
    return 0;
}
