#include <gtest/gtest.h>
#include <algorithm>
#include <filesystem>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <sys/stat.h>

#include "identity/BackupSecret.hpp"
#include "io/tests/Fixtures.hpp"
#include "logger/Logger.hpp"
#include "storage/tests/Fixtures.hpp"

using fixtures::KeepingOutput;
using fixtures::names_in;
using fixtures::read_file;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using identity::BackupSecret;
using logger::Logger;
using std::any_of;
using std::async;
using std::future;
using std::invalid_argument;
using std::launch;
using std::make_shared;
using std::make_unique;
using std::runtime_error;
using std::shared_ptr;
using std::string;
using std::string_view;
using std::vector;
using std::filesystem::create_directories;
using std::filesystem::exists;
using std::filesystem::path;
using std::filesystem::permissions;
using std::filesystem::perms;
using std::filesystem::remove;
using std::filesystem::status;
using testing::Test;

namespace {

// 32 bytes such as a node may make: not text, with a NUL and a line's end
// among them, and one more than 0x7F.
constexpr string_view known_secret("\0\r\n\xFF"
                                   "0123456789abcdefghijklmnopqr",
                                   32);

// What only its owner may do with the file.
constexpr auto owner_only = perms::owner_read | perms::owner_write;

// The usual umask, which lets everyone read a file made with no mode of its
// own.
constexpr mode_t usual_umask = 022;

// The umask, set to mask until this is destroyed.
class ScopedUmask {
public:
    explicit ScopedUmask(mode_t mask) noexcept;
    ~ScopedUmask();

    ScopedUmask(const ScopedUmask&) = delete;
    ScopedUmask& operator=(const ScopedUmask&) = delete;
    ScopedUmask(ScopedUmask&&) = delete;
    ScopedUmask& operator=(ScopedUmask&&) = delete;

private:
    mode_t m_saved;
};

ScopedUmask::ScopedUmask(mode_t mask) noexcept
    : m_saved(::umask(mask)) {}

ScopedUmask::~ScopedUmask() {
    (void)::umask(m_saved);
}

// Each test has a data directory, and keeps what is logged.
class BackupSecretTest : public Test {
protected:
    void SetUp() override {
        Logger::remove_all_outputs();
        Logger::add_output(make_unique<KeepingOutput>(m_lines));
        Logger::reset_levels(Logger::Level::Info);
    }

    void TearDown() override {
        Logger::remove_all_outputs();
    }

    [[nodiscard]] const path& directory() const noexcept {
        return m_directory.path();
    }

    [[nodiscard]] path file() const {
        return directory() / "backup_secret";
    }

    // Writes contents to the file, which only its owner may then read.
    void write_secret(string_view contents) const {
        write_file(file(), contents);
        permissions(file(), owner_only);
    }

    // Whether a file holding contents is turned down as no secret, and left as
    // it was.
    [[nodiscard]] bool refused(const string& contents) const {
        write_secret(contents);

        try {
            (void)BackupSecret(directory()).bytes();
        } catch (const invalid_argument&) {
            return read_file(file()) == contents;
        }

        return false;
    }

    // Whether a line logged holds text.
    [[nodiscard]] bool logged(string_view text) const {
        return any_of(m_lines->begin(), m_lines->end(), [text](const string& line) {
            return string::npos != line.find(text);
        });
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<vector<string>> m_lines = make_shared<vector<string>>();
};

} // namespace

TEST_F(BackupSecretTest, NothingIsMadeUntilItIsAskedFor) {
    const BackupSecret secret(directory());

    EXPECT_EQ(secret.file(), file());
    EXPECT_FALSE(exists(file()));
}

TEST_F(BackupSecretTest, MakesOneWhenThereIsNone) {
    BackupSecret secret(directory());
    const auto bytes = string(secret.bytes());

    EXPECT_EQ(bytes.size(), 32U);
    EXPECT_EQ(read_file(file()), bytes);
    EXPECT_EQ(names_in(directory()), vector<string>{"backup_secret"});
    EXPECT_TRUE(logged("Made the backup secret: " + file().string()));
    EXPECT_FALSE(logged(bytes));
}

TEST_F(BackupSecretTest, EachOneMadeIsItsOwn) {
    BackupSecret first(directory() / "first");
    BackupSecret second(directory() / "second");

    EXPECT_NE(first.bytes(), second.bytes());
}

TEST_F(BackupSecretTest, OnlyItsOwnerMayReadTheOneItMakes) {
    const ScopedUmask mask(usual_umask);

    (void)BackupSecret(directory()).bytes();

    EXPECT_EQ(status(file()).permissions(), owner_only);
}

TEST_F(BackupSecretTest, ReadsTheOneThereByteForByte) {
    write_secret(known_secret);

    BackupSecret secret(directory());

    EXPECT_EQ(secret.bytes(), known_secret);
    EXPECT_EQ(read_file(file()), known_secret);
    EXPECT_FALSE(logged("Made the backup secret"));
    EXPECT_FALSE(logged("Others could read"));
}

TEST_F(BackupSecretTest, KeepsTheOneItReadWhateverBecomesOfTheFile) {
    write_secret(known_secret);

    BackupSecret secret(directory());

    (void)secret.bytes();
    remove(file());

    EXPECT_EQ(secret.bytes(), known_secret);
    EXPECT_FALSE(exists(file()));
}

// As one copied from another node may be.
TEST_F(BackupSecretTest, AFileOthersMayReadIsMadeReadableOnlyByItsOwner) {
    write_secret(known_secret);
    permissions(file(), owner_only | perms::group_read | perms::others_read);

    BackupSecret secret(directory());

    EXPECT_EQ(secret.bytes(), known_secret);
    EXPECT_EQ(status(file()).permissions(), owner_only);
    EXPECT_TRUE(logged("Others could read the backup secret, which only its owner now may: "
                       + file().string()));
}

TEST_F(BackupSecretTest, AFileOfAnyOtherSizeIsRefusedAndNeverReplaced) {
    const string bytes(known_secret);

    EXPECT_TRUE(refused(""));
    EXPECT_TRUE(refused(bytes.substr(1)));
    EXPECT_TRUE(refused(bytes + "\n"));
    EXPECT_FALSE(refused(bytes));
}

TEST_F(BackupSecretTest, IsReadOnceTheFileIsPutRight) {
    write_secret("");

    BackupSecret secret(directory());

    EXPECT_THROW((void)secret.bytes(), invalid_argument);
    write_secret(known_secret);
    EXPECT_EQ(secret.bytes(), known_secret);
}

TEST_F(BackupSecretTest, ADirectoryInItsPlaceIsRefused) {
    create_directories(file());

    BackupSecret secret(directory());

    EXPECT_THROW((void)secret.bytes(), runtime_error);
}

// Each has a BackupSecret of its own, as two nodes started at once do, so that
// only the file can make them agree.
TEST_F(BackupSecretTest, ThoseMadeAtOnceAreOne) {
    constexpr auto count = 8;
    vector<future<string>> made;

    made.reserve(count);

    for (auto index = 0; index < count; ++index) {
        made.push_back(async(launch::async, [this] {
            return string(BackupSecret(directory()).bytes());
        }));
    }

    // Waited for before the file is read, which may not be there until then.
    for (auto& bytes : made) {
        const auto given = bytes.get();

        EXPECT_EQ(given, read_file(file()));
    }
}

TEST_F(BackupSecretTest, ManyThreadsMayAskOne) {
    constexpr auto count = 8;
    BackupSecret secret(directory());
    vector<future<string_view>> asked;

    asked.reserve(count);

    for (auto index = 0; index < count; ++index) {
        asked.push_back(async(launch::async, [&secret] { return secret.bytes(); }));
    }

    // Waited for before the file is read, which may not be there until then.
    for (auto& bytes : asked) {
        const auto given = bytes.get();

        EXPECT_EQ(given, read_file(file()));
    }
}
