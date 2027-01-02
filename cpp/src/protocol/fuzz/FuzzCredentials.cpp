// libFuzzer calls this with inputs it makes up. Credentials::parse() turns
// down text that is not a username and password with std::invalid_argument;
// anything else it does with an input, such as crash, hang, or throw something
// else, is a fault. What it reads, written as JSON, it must read back as the
// same credentials, with a password that is not empty, and that changes
// nothing in their text for the log.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "protocol/Credentials.hpp"
#include "types/Json.hpp"

using protocol::Credentials;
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
    optional<Credentials> credentials;

    try {
        credentials = Credentials::parse(input);
    } catch (const invalid_argument&) {
        return 0;
    }

    const auto& username = credentials->username();
    const auto& password = credentials->password();
    const Json written(Json::Object{
        {"username", Json(username)},
        {"password", Json(password)},
    });
    const auto again = Credentials::parse(written.to_string());

    if (again.username() != username || again.password() != password) {
        cerr << "Credentials did not read back what it read: " << written.to_string() << '\n';
        abort();
    }

    if (password.empty()) {
        cerr << "Credentials took an empty password: " << written.to_string() << '\n';
        abort();
    }

    if (string(*credentials) != string(Credentials(username, password + "x"))) {
        cerr << "Credentials gave its password away: " << written.to_string() << '\n';
        abort();
    }

    return 0;
}
