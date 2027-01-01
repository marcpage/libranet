#pragma once

#include <string>
#include <vector>

#include "SettingsReader.hpp"
#include "peer/Connections.hpp"

namespace node {

// Reads the seeds, the nodes to connect to first, that the command line and
// the settings name.
class SeedReader {
public:
    using Seed = peer::Connections::Seed;

    // The option of the command line that names one.
    static constexpr auto option = "--seed";

    // Those given, each as --seed gives it, URL[=ID], then those of the file
    // peers.seed_file names, if it is set, which is laid out as a node list
    // is. Throws std::invalid_argument, naming the option or the setting, for
    // a seed or a file it cannot use.
    [[nodiscard]] static std::vector<Seed> read(SettingsReader& settings,
                                                const std::vector<std::string>& given);

    SeedReader() = delete;
    ~SeedReader() = delete;
    SeedReader(const SeedReader&) = delete;
    SeedReader& operator=(const SeedReader&) = delete;
    SeedReader(SeedReader&&) = delete;
    SeedReader& operator=(SeedReader&&) = delete;
};

} // namespace node
