#include "SeedReader.hpp"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "SettingsReader.hpp"
#include "http/Url.hpp"
#include "io/FileReader.hpp"
#include "logger/Logger.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using http::Url;
using io::FileReader;
using node::SeedReader;
using std::back_inserter;
using std::invalid_argument;
using std::runtime_error;
using std::string;
using std::transform;
using std::vector;
using std::filesystem::path;
using storage::Identifier;
using types::Converter;
using types::Json;

namespace {

using Seed = SeedReader::Seed;

// The option of the command line that names seeds.
constexpr auto seed_option = "--seed";

// The setting that names a file of them.
constexpr auto seed_file_setting = "peers.seed_file";

// Throws invalid_argument, naming source, unless endpoint is an http URL
// naming a host, as the node dials only http (HttpApi §3.1).
void check_endpoint(const string& endpoint, const string& source) {
    const auto url = Url::try_parse(endpoint);

    if (!url || !url->effective_port() || Url::http_scheme != Converter::lower_case(url->scheme())
        || url->host().empty()) {
        throw invalid_argument(source + ": '" + endpoint + "' is not an http endpoint");
    }
}

// The node id named, as "{algorithm}/{hash}". Throws invalid_argument,
// naming source, for what names none.
Identifier node_id_of(const string& named, const string& source) {
    auto node_id = Identifier::try_parse(named);

    if (!node_id) {
        throw invalid_argument(source + ": '" + named + "' is not a node id");
    }

    return *node_id;
}

// The seed the command line names as URL[=ID].
Seed seed_of(const string& given) {
    const auto equals = given.rfind('=');
    Seed seed{given.substr(0, equals)};

    check_endpoint(seed.endpoint, seed_option);

    if (string::npos != equals) {
        seed.node_id = node_id_of(given.substr(equals + 1), seed_option);
    }

    return seed;
}

// The JSON the seed list at file holds. Throws invalid_argument when it cannot
// be read, or is not JSON.
Json seed_list_at(const path& file) {
    string contents;

    try {
        contents = FileReader(file).read_all();
    } catch (const runtime_error& error) {
        lDebug << "Could not read the seed list:" << error.what();
        throw invalid_argument(string(seed_file_setting) + ": cannot read " + file.string());
    }

    try {
        return Json::parse(contents);
    } catch (const invalid_argument& error) {
        throw invalid_argument(string(seed_file_setting) + ": " + file.string()
                               + " is not JSON: " + error.what());
    }
}

// The seed a seed list names, with null for a node id that is not known.
Seed listed_seed(const string& endpoint, const Json& node_id) {
    Seed seed{endpoint};

    check_endpoint(endpoint, seed_file_setting);

    if (node_id.is_null()) {
        return seed;
    }

    if (!node_id.is_string()) {
        throw invalid_argument(string(seed_file_setting) + ": the node id of '" + endpoint
                               + "' is neither text nor null");
    }

    seed.node_id = node_id_of(node_id.string(), seed_file_setting);
    return seed;
}

// The seeds the seed list at file names, laid out as the node list is.
vector<Seed> seeds_in(const path& file) {
    const auto document = seed_list_at(file);
    const auto* const nodes = document.find("nodes");

    if (nullptr == nodes || !nodes->is_object()) {
        throw invalid_argument(string(seed_file_setting) + ": " + file.string()
                               + " does not name its nodes as a node list does");
    }

    vector<Seed> seeds;

    for (const auto& [endpoint, node_id] : nodes->object()) {
        seeds.push_back(listed_seed(endpoint, node_id));
    }

    return seeds;
}

} // namespace

namespace node {

vector<SeedReader::Seed> SeedReader::read(SettingsReader& settings, const vector<string>& given) {
    vector<Seed> seeds;

    transform(given.begin(), given.end(), back_inserter(seeds), &seed_of);

    if (settings.has(seed_file_setting)) {
        const auto file = settings.text(seed_file_setting, "");

        if (file.empty()) {
            throw invalid_argument(string(seed_file_setting) + ": must not be empty");
        }

        const auto listed = seeds_in(file);

        seeds.insert(seeds.end(), listed.begin(), listed.end());
    }

    return seeds;
}

} // namespace node
