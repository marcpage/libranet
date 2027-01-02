// libFuzzer calls this with inputs it makes up. Store turns down a file that
// does not hold an application's store with std::runtime_error, and a value or
// a name that could not be read back with std::invalid_argument; anything else
// it does with an input, such as crash, hang, or throw something else, is a
// fault. What it reads, and what is put in it, it must keep.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "app/Store.hpp"
#include "io/fuzz/Fixtures.hpp"
#include "io/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Json.hpp"

using app::Store;
using fixtures::FuzzDirectory;
using fixtures::write_file;
using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::size_t;
using std::string;
using std::uint8_t;
using std::filesystem::remove;
using types::Json;
using types::Megabyte;

namespace {

constexpr auto application = "movie";

// Far more than the fuzzer's inputs, of a few KiB, take up.
constexpr size_t max_store_size = 1 * Megabyte;

optional<Store::Values> values_in(const Store& store) {
    try {
        return store.values(application);
    } catch (const runtime_error&) {
        return nullopt;
    }
}

// Puts value at place, in a store that holds kept there.
void check_put(Store& store, const Store::Place& place, const Json& value, Store::Values kept) {
    try {
        (void)store.put(place, value);
    } catch (const invalid_argument&) {
        return;
    }

    kept.insert_or_assign(place.key, value);

    if (store.values(place.application) != kept) {
        cerr << "Store did not keep what was put in it at " << place.key << '\n';
        abort();
    }

    (void)store.remove(place);
    kept.erase(place.key);

    if (store.values(place.application) != kept) {
        cerr << "Store did not keep the rest when " << place.key << " was removed\n";
        abort();
    }
}

void check_file(Store& store, const string& text) {
    write_file(store.file(application), text);

    const auto values = values_in(store);

    if (values) {
        check_put(store, {application, "added"}, Json(true), *values);
    }

    (void)remove(store.file(application));
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const FuzzDirectory directory("store-fuzzer");
    Store store(directory.path(), max_store_size);
    string input(size, '\0');
    copy_n(data, size, input.begin());

    // The input is tried as the whole file, as the values in it, as a value
    // put in it, and as the application and key one is put at.
    check_file(store, input);
    check_file(store, R"({"application":"movie","values":{)" + input + "}}");

    if (const auto value = Json::try_parse(input)) {
        check_put(store, {application, "key"}, *value, {});
    }

    check_put(store, {input, input}, Json(true), {});
    return 0;
}
