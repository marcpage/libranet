// libFuzzer calls this with inputs it makes up. Registry turns down a file
// that holds no registry with Registry::Unreadable, and a name no application
// may have with std::invalid_argument; anything else it does with an input,
// such as crash, hang, or throw something else, is a fault. It must serve each
// application it reads at its name, and read back what it saves.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "app/Registry.hpp"
#include "io/fuzz/Fixtures.hpp"
#include "io/tests/Fixtures.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"

using app::Registry;
using fixtures::FuzzDirectory;
using fixtures::write_file;
using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::uint8_t;
using std::filesystem::path;
using storage::Identifier;
using types::Converter;

namespace {

void check(bool holds, const string& fault) {
    if (!holds) {
        cerr << fault << '\n';
        abort();
    }
}

// What the file in directory holds, read afresh.
optional<Registry::Applications> applications_in(const path& directory) {
    try {
        return Registry(directory, {}).applications();
    } catch (const Registry::Unreadable&) {
        return nullopt;
    }
}

void check_places(const Registry& registry, const Registry::Applications& applications) {
    for (const auto& [name, application] : applications) {
        if (Registry::root_name == name) {
            continue;
        }

        const auto is_config = Registry::config_name == name;
        const auto place = is_config ? registry.config_place_of("/" + name)
                                     : registry.place_of("/" + name);

        check(place && place->name == name && place->application.bundle == application.bundle
                  && place->application.is_trusted == application.is_trusted,
              "Registry did not serve an application at its name: " + name);
    }
}

// Adds an application named name to what the file in directory holds.
void check_add(const path& directory, const string& name) {
    const auto bundle = Identifier::of(Converter::bytes_of(name));
    Registry registry(directory, {});
    auto expected = registry.applications();

    try {
        registry.add(name, bundle);
    } catch (const invalid_argument&) {
        return;
    }

    auto& added = expected[Converter::lower_case(name)];

    if (bundle != added.bundle) {
        added = {bundle, false};
    }

    const auto saved = applications_in(directory);

    check(saved && Registry::to_json(*saved) == Registry::to_json(expected),
          "Registry did not read back what it saved, with " + name);
}

void check_file(const path& directory, const string& text) {
    const Registry registry(directory, {});

    write_file(registry.file(), text);

    const auto applications = applications_in(directory);

    if (!applications) {
        return;
    }

    check_places(registry, *applications);
    check_add(directory, "added");
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const FuzzDirectory directory("registry-fuzzer");
    string input(size, '\0');
    copy_n(data, size, input.begin());

    // The input is tried as the whole file, as what follows an application in
    // it, and as the name of one added, since it seldom makes up a bundle.
    const auto movie = R"({"applications":{"movie":")"
                       + Identifier::of(Converter::bytes_of("movie")).to_string() + '"';

    check_file(directory.path(), input);
    check_file(directory.path(), movie + input);
    check_file(directory.path(), movie + R"(},"trusted":["movie"]})");
    check_add(directory.path(), input);
    return 0;
}
