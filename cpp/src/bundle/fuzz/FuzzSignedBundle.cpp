// libFuzzer calls this with inputs it makes up. SignedBundle::parse() turns
// down what is not a signed bundle with std::invalid_argument, and contents()
// one that does not check, or whose signer is no key that may sign, with
// SignedBundle::Unverified; anything else they do with an input, such as
// crash, hang, or throw something else, is a fault. So is giving the contents
// of one, since no input can sign.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

#include "bundle/SignedBundle.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using bundle::SignedBundle;
using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::uint8_t;
using storage::IDataSource;
using storage::Identifier;
using storage::MemorySource;
using types::Converter;
using types::Json;

namespace {

void check_contents(const SignedBundle& bundle, const IDataSource& store) {
    try {
        if (!bundle.contents(store)) {
            return;
        }
    } catch (const SignedBundle::Unverified&) {
        return;
    }

    cerr << "SignedBundle gave contents that no one signed\n";
    abort();
}

void check_parse(const string& input) {
    try {
        check_contents(SignedBundle::parse(input), MemorySource());
    } catch (const invalid_argument&) {
        // Not a signed bundle, as nearly no input is.
        return;
    }
}

// A bundle that is right but for its signature, whose signer's key is input.
void check_key(const string& input) {
    const string contents = "{}";
    const auto key = Converter::bytes_of(input);
    const auto signer = Identifier::of(key);
    const MemorySource store;
    const Json bundle(Json::Object{
        {"algorithm", "sha256"},
        {"contents", contents},
        {"hash", Identifier::of(Converter::bytes_of(contents)).hash()},
        {"signature", "AAAA"},
        {"signer", signer.to_string()},
    });

    store.put(signer, key);
    check_contents(SignedBundle::parse(bundle.to_string()), store);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());

    // The input is tried as a whole bundle, and as the key of one, since it
    // seldom makes up a signer whose key a store holds.
    check_parse(input);
    check_key(input);
    return 0;
}
