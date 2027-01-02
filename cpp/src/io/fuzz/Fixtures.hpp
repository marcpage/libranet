#pragma once

#include <filesystem>
#include <random>
#include <string>
#include <system_error>

// What the fuzzers of more than one library use of files. Unlike the tests'
// fixtures, it needs no GoogleTest, which the fuzzers build without.
namespace fixtures {

// A directory of one fuzzer's own, made under the system's directory for
// temporary files, and removed with all it holds when this is destroyed. Its
// name holds a random number, so that two runs at once do not share one.
class FuzzDirectory {
public:
    explicit FuzzDirectory(const std::string& fuzzer);
    ~FuzzDirectory();

    [[nodiscard]] const std::filesystem::path& path() const noexcept;

    FuzzDirectory(const FuzzDirectory&) = delete;
    FuzzDirectory& operator=(const FuzzDirectory&) = delete;
    FuzzDirectory(FuzzDirectory&&) = delete;
    FuzzDirectory& operator=(FuzzDirectory&&) = delete;

private:
    std::filesystem::path m_path;
};

inline FuzzDirectory::FuzzDirectory(const std::string& fuzzer)
    : m_path(std::filesystem::temp_directory_path()
             / ("libranet-" + fuzzer + "-" + std::to_string(std::random_device()()))) {
    std::filesystem::create_directories(m_path);
}

inline FuzzDirectory::~FuzzDirectory() {
    std::error_code error;

    std::filesystem::remove_all(m_path, error);
}

inline const std::filesystem::path& FuzzDirectory::path() const noexcept {
    return m_path;
}

} // namespace fixtures
