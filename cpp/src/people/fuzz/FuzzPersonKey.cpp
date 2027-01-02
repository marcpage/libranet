// libFuzzer calls this with inputs it makes up. PersonKey::parse() turns down
// what is no identity with PersonKey::Unusable; anything else it does with an
// input, such as crash, hang, or throw something else, is a fault. So is
// reading an identity that names neither a fallback nor what it is one for, or
// giving another time than the one it read.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>

#include "crypto/IMultiKey.hpp"
#include "people/PersonKey.hpp"
#include "types/Json.hpp"

using crypto::IMultiKey;
using people::PersonKey;
using std::abort;
using std::cerr;
using std::copy_n;
using std::size_t;
using std::string;
using std::uint8_t;
using types::Json;

namespace {

constexpr auto some_id =
    "sha256/0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

Json identity() {
    constexpr size_t key_bits = 2'048;
    static const auto private_pem = IMultiKey::Rsa(key_bits)->private_pem();

    return Json(Json::Object{
        {"private_key", private_pem},
        {"created", "2026-10-10T14:03:22Z"},
        {"fallback", some_id},
    });
}

void check(const string& text) {
    try {
        const auto person = PersonKey::parse(text);

        if (!person.fallback() && !person.fallback_for()) {
            cerr << "PersonKey read an identity with no fallback\n";
            abort();
        }

        if (Json::parse(text).at("created").string() != person.created()) {
            cerr << "PersonKey gave another time than it read: " << person.created() << '\n';
            abort();
        }
    } catch (const PersonKey::Unusable&) {
        // No identity, as nearly no input is.
        return;
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());

    // The input is tried as what a block opens to, and as each member of one
    // that is otherwise an identity, since it seldom makes up all of them.
    check(input);

    for (const auto* const member : {"private_key", "created", "fallback", "fallback_for"}) {
        auto block = identity();

        block[member] = input;
        check(block.to_string());
    }

    return 0;
}
