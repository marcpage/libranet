#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// What the tests of more than one library use of files. It needs only the
// standard library, so that the tests of any library may include it.
namespace fixtures {

// The file at path, with text in it, and the directories it is in.
inline void write_file(const std::filesystem::path& path, std::string_view text) {
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path());
    }

    std::ofstream file(path, std::ios::binary | std::ios::trunc);

    file << text;
}

// What the file at path holds. Throws std::runtime_error when it cannot be
// read, so that a file that is missing is not taken for an empty one.
inline std::string read_file(const std::filesystem::path& path) {
    const std::ifstream file(path, std::ios::binary);
    std::ostringstream text;

    if (!file) {
        throw std::runtime_error("Cannot read " + path.string());
    }

    text << file.rdbuf();
    return text.str();
}

// The names of what is in directory, in order.
inline std::vector<std::string> names_in(const std::filesystem::path& directory) {
    std::vector<std::string> names;

    std::transform(std::filesystem::directory_iterator(directory),
                   std::filesystem::directory_iterator(), std::back_inserter(names),
                   [](const std::filesystem::directory_entry& entry) {
        return entry.path().filename().string();
    });
    std::sort(names.begin(), names.end());
    return names;
}

} // namespace fixtures
