#pragma once

#include <cstddef>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>

namespace identity {

// The password of every backup the node makes (BackupSpecification §4.2),
// kept in a file in the data directory, as the Python node keeps its own.
// Without it, none of them can be read. Safe to use from any thread.
class BackupSecret {
public:
    static constexpr std::size_t size = 32;

    // Neither reads the file nor makes it.
    explicit BackupSecret(const std::filesystem::path& data_dir);
    // Wipes the secret from memory.
    ~BackupSecret();

    [[nodiscard]] const std::filesystem::path& file() const noexcept;

    // Any bytes, not text, there for as long as this is. Read when first asked
    // for, or made, readable only by its owner, when there is no file. Throws
    // std::invalid_argument for a file of any other size, which is left as it
    // is, and std::runtime_error when it cannot be read or written; the next
    // call then tries again.
    [[nodiscard]] std::string_view bytes();

    BackupSecret(const BackupSecret&) = delete;
    BackupSecret& operator=(const BackupSecret&) = delete;
    BackupSecret(BackupSecret&&) = delete;
    BackupSecret& operator=(BackupSecret&&) = delete;

private:
    std::filesystem::path m_file;
    std::mutex m_mutex;
    std::string m_bytes; // Empty until asked for; guarded by m_mutex
};

} // namespace identity
