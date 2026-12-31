#include "BackupSecret.hpp"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>

#include <openssl/crypto.h>
#include <openssl/rand.h>

#include "crypto/OpenSsl.hpp"
#include "io/FileReader.hpp"
#include "io/SafeWriteFile.hpp"
#include "logger/Logger.hpp"

using crypto::OpenSslBytes;
using crypto::OpenSslError;
using identity::BackupSecret;
using io::FileReader;
using io::SafeWriteFile;
using std::invalid_argument;
using std::scoped_lock;
using std::string;
using std::string_view;
using std::to_string;
using std::uintmax_t;
using std::filesystem::exists;
using std::filesystem::file_size;
using std::filesystem::path;
using std::filesystem::perms;
using std::filesystem::status;

namespace {

// As the Python node names it, so that either node can use the other's.
constexpr string_view file_name = "backup_secret";

string random_secret() {
    string secret(BackupSecret::size, '\0');

    if (RAND_bytes(OpenSslBytes::of(secret), static_cast<int>(secret.size())) != 1) {
        throw OpenSslError("Failed to make a backup secret");
    }

    return secret;
}

// Throws std::invalid_argument unless size, what file holds, is a secret's.
void check_size(const path& file, uintmax_t size) {
    if (BackupSecret::size != size) {
        throw invalid_argument("The backup secret's file holds " + to_string(size) + " bytes, not "
                               + to_string(BackupSecret::size) + ": " + file.string());
    }
}

// Makes file readable and writable only by its owner, when others may read or
// write it, and warns of it, as others may have read the secret already.
void restrict_to_owner(const path& file) {
    constexpr auto others = perms::group_all | perms::others_all;

    if (perms::none == (status(file).permissions() & others)) {
        return;
    }

    lWarn << "Others could read the backup secret, which only its owner now may:"
          << file.string();
    std::filesystem::permissions(file, perms::owner_read | perms::owner_write);
}

// The size is checked before the file is read, so that a large one is not read
// into memory, and after, in case the file changed between the two.
string read_secret(const path& file) {
    check_size(file, file_size(file));

    auto secret = FileReader(file).read_all();

    check_size(file, secret.size());
    restrict_to_owner(file);
    return secret;
}

// The secret in file, or, when there is no file, a new one written there. One
// that another process writes first is not replaced, but read.
string load_or_make(const path& file) {
    if (exists(file)) {
        return read_secret(file);
    }

    auto secret = random_secret();

    if (!SafeWriteFile(file, SafeWriteFile::Access::Owner).write_if_absent(secret)) {
        return read_secret(file);
    }

    lInfo << "Made the backup secret:" << file.string();
    return secret;
}

} // namespace

namespace identity {

BackupSecret::BackupSecret(const path& data_dir)
    : m_file(data_dir / file_name) {}

BackupSecret::~BackupSecret() {
    OPENSSL_cleanse(m_bytes.data(), m_bytes.size());
}

const path& BackupSecret::file() const noexcept {
    return m_file;
}

string_view BackupSecret::bytes() {
    const scoped_lock lock(m_mutex);

    if (m_bytes.empty()) {
        m_bytes = load_or_make(m_file);
    }

    return m_bytes;
}

} // namespace identity
