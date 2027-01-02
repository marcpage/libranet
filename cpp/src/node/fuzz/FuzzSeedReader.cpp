// libFuzzer calls this with inputs it makes up. SeedReader::read() turns down
// a seed list, or a seed the command line names, that it cannot use with
// std::invalid_argument; anything else it does with an input, such as crash,
// hang, or throw something else, is a fault. Each seed it reads must be one
// the node can dial, and one with a node id must read the same when the
// command line names it.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "http/Url.hpp"
#include "io/fuzz/Fixtures.hpp"
#include "io/tests/Fixtures.hpp"
#include "node/SeedReader.hpp"
#include "node/SettingsFile.hpp"
#include "node/SettingsReader.hpp"

using fixtures::FuzzDirectory;
using fixtures::write_file;
using http::Url;
using node::SeedReader;
using node::SettingsFile;
using node::SettingsReader;
using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::uint8_t;
using std::vector;

namespace {

vector<SeedReader::Seed> seeds_in(const SettingsFile& settings, const vector<string>& given) {
    SettingsReader reader(settings);

    try {
        return SeedReader::read(reader, given);
    } catch (const invalid_argument&) {
        return {};
    }
}

// Whether the command line can name seed. One without a node id it may not,
// since what follows an "=" in its endpoint is then taken for one.
bool is_read_back(const SeedReader::Seed& seed) {
    if (!seed.node_id) {
        return true;
    }

    const auto again =
        seeds_in(SettingsFile(), {seed.endpoint + "=" + seed.node_id->to_string()});

    return 1 == again.size() && again.front().endpoint == seed.endpoint
           && again.front().node_id == seed.node_id;
}

void check(const vector<SeedReader::Seed>& seeds) {
    for (const auto& seed : seeds) {
        const auto url = Url::try_parse(seed.endpoint);

        if (!url || !url->is_dialable() || !is_read_back(seed)) {
            cerr << "SeedReader misread a seed: " << seed.endpoint << '\n';
            abort();
        }
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const FuzzDirectory directory("seed-reader-fuzzer");
    static const auto file = directory.path() / "seeds.json";
    static const auto settings =
        SettingsFile::parse("peers:\n  seed_file: '" + file.string() + "'\n");
    string input(size, '\0');
    copy_n(data, size, input.begin());

    // The input is tried as the whole list, as the nodes in it, and as what
    // the command line gives.
    write_file(file, input);
    check(seeds_in(settings, {}));
    write_file(file, R"({"nodes":{)" + input + "}}");
    check(seeds_in(settings, {}));
    check(seeds_in(SettingsFile(), {input}));
    return 0;
}
