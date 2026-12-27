#include <gtest/gtest.h>
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <future>
#include <iterator>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "config/Credential.hpp"
#include "io/tests/Fixtures.hpp"
#include "logger/ILogOutput.hpp"
#include "logger/Logger.hpp"
#include "types/Constants.hpp"

using config::Credential;
using fixtures::names_in;
using fixtures::read_file;
using fixtures::write_file;
using logger::ILogOutput;
using logger::Logger;
using std::any_of;
using std::async;
using std::back_inserter;
using std::count;
using std::distance;
using std::error_code;
using std::find;
using std::future;
using std::launch;
using std::make_shared;
using std::make_unique;
using std::promise;
using std::ptrdiff_t;
using std::random_device;
using std::runtime_error;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::transform;
using std::vector;
using std::filesystem::create_directories;
using std::filesystem::exists;
using std::filesystem::path;
using std::filesystem::perms;
using std::filesystem::remove_all;
using std::filesystem::status;
using std::filesystem::temp_directory_path;
using testing::Test;
using testing::UnitTest;
using types::Kilobyte;

namespace {

constexpr auto admin = "admin:secret";

// A hash Python's cryptography package made of admin, with
// Argon2id(salt=b"libranet-salt-16", length=32, iterations=1, lanes=1,
// memory_cost=8).derive_phc_encoded(), at costs far below the ones a
// credential is captured at.
constexpr auto python_hash = "$argon2id$v=19$m=8,t=1,p=1$bGlicmFuZXQtc2FsdC0xNg"
                             "$j1lm18Hvt9faS3JaxL2KIrTxqXhHa43cIRmsKhvgB3w";

// How many requests race to capture a credential.
constexpr size_t racers = 6;

// What only its owner may do with the credential's file.
constexpr auto owner_only = perms::owner_read | perms::owner_write;

// Whether credential takes each of given, each asked from a thread of its
// own, all at once.
vector<bool> race(const Credential& credential, const vector<string>& given) {
    promise<void> start;
    const auto started = start.get_future().share();
    vector<future<bool>> results;
    vector<bool> taken;

    transform(given.begin(), given.end(), back_inserter(results),
              [&credential, started](const string& credentials) {
        return async(launch::async, [&credential, &credentials, started] {
            started.wait();
            return credential.authenticate(credentials);
        });
    });
    start.set_value();
    transform(results.begin(), results.end(), back_inserter(taken),
              [](future<bool>& result) { return result.get(); });
    return taken;
}

// A directory of the running test's own, made under the system's directory
// for temporary files, and removed with all it holds when this is destroyed.
// Its name holds the test's and a random number, so that two runs of the
// tests at once do not share one.
class ScratchDirectory {
public:
    ScratchDirectory();
    ~ScratchDirectory();

    [[nodiscard]] const path& directory() const noexcept;

    ScratchDirectory(const ScratchDirectory&) = delete;
    ScratchDirectory& operator=(const ScratchDirectory&) = delete;
    ScratchDirectory(ScratchDirectory&&) = delete;
    ScratchDirectory& operator=(ScratchDirectory&&) = delete;

private:
    path m_path;
};

ScratchDirectory::ScratchDirectory() {
    const auto* const test = UnitTest::GetInstance()->current_test_info();
    random_device random;

    m_path = temp_directory_path()
             / (string("libranet-") + test->test_suite_name() + "-" + test->name() + "-"
                + to_string(random()));
    create_directories(m_path);
}

ScratchDirectory::~ScratchDirectory() {
    error_code error;

    remove_all(m_path, error);
}

const path& ScratchDirectory::directory() const noexcept {
    return m_path;
}

// Keeps each line it is given, where a test can read them while the Logger
// owns it.
class KeepingOutput : public ILogOutput {
public:
    explicit KeepingOutput(shared_ptr<vector<string>> lines)
        : m_lines(std::move(lines)) {}

    void log(string_view line) override {
        m_lines->emplace_back(line);
    }

private:
    shared_ptr<vector<string>> m_lines;
};

// Each test has a data directory for the credential, and keeps what is
// logged.
class CredentialTest : public Test {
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
        return m_directory.directory();
    }

    [[nodiscard]] path file() const {
        return directory() / "config-credential";
    }

    [[nodiscard]] const Credential& credential() const noexcept {
        return m_credential;
    }

    // Whether a line logged holds text.
    [[nodiscard]] bool logged(string_view text) const {
        return any_of(m_lines->begin(), m_lines->end(), [text](const string& line) {
            return string::npos != line.find(text);
        });
    }

private:
    ScratchDirectory m_directory;
    Credential m_credential{m_directory.directory()};
    shared_ptr<vector<string>> m_lines = make_shared<vector<string>>();
};

} // namespace

TEST_F(CredentialTest, IsKeptInTheDataDirectory) {
    EXPECT_EQ(credential().file(), file());
}

TEST_F(CredentialTest, CapturesTheFirstCredentialGiven) {
    EXPECT_TRUE(credential().authenticate(admin));

    EXPECT_TRUE(exists(file()));
    EXPECT_TRUE(logged("Captured the /config credential: " + file().string()));
}

TEST_F(CredentialTest, ChecksLaterCredentialsAgainstTheOneCaptured) {
    ASSERT_TRUE(credential().authenticate(admin));

    EXPECT_TRUE(credential().authenticate(admin));
    EXPECT_FALSE(credential().authenticate("admin:other"));
    EXPECT_FALSE(credential().authenticate("other:secret"));
    EXPECT_FALSE(credential().authenticate(""));
}

// The username is hashed with the password, so that the file names nobody.
TEST_F(CredentialTest, KeepsOnlyAnArgon2idHash) {
    ASSERT_TRUE(credential().authenticate(admin));

    const auto kept = read_file(file());

    EXPECT_EQ(kept.rfind("$argon2id$v=19$m=19456,t=2,p=1$", 0), 0U);
    EXPECT_EQ(kept.find("admin"), string::npos);
    EXPECT_EQ(kept.find("secret"), string::npos);
}

TEST_F(CredentialTest, HashesUnderAFreshSaltEachTime) {
    ASSERT_TRUE(credential().authenticate(admin));
    const auto first = read_file(file());

    (void)std::filesystem::remove(file());
    ASSERT_TRUE(credential().authenticate(admin));

    EXPECT_NE(read_file(file()), first);
}

TEST_F(CredentialTest, OnlyItsOwnerMayReadIt) {
    ASSERT_TRUE(credential().authenticate(admin));

    EXPECT_EQ(status(file()).permissions(), owner_only);
}

// The hash is written to a file of its own first, which is gone once it is
// linked into place.
TEST_F(CredentialTest, LeavesNothingBesideItsFile) {
    ASSERT_TRUE(credential().authenticate(admin));

    EXPECT_EQ(names_in(directory()), vector<string>{"config-credential"});
}

TEST_F(CredentialTest, MakesTheDataDirectory) {
    const Credential nested(directory() / "data" / "libranet");

    EXPECT_TRUE(nested.authenticate(admin));

    EXPECT_TRUE(exists(directory() / "data" / "libranet" / "config-credential"));
}

// It is read on every check, so removing it takes effect at once.
TEST_F(CredentialTest, RemovingItLetsTheNextOneGivenBeCaptured) {
    ASSERT_TRUE(credential().authenticate(admin));
    (void)std::filesystem::remove(file());

    EXPECT_TRUE(credential().authenticate("admin:other"));
    EXPECT_FALSE(credential().authenticate(admin));
    EXPECT_TRUE(credential().authenticate("admin:other"));
}

// A hash is checked at the costs it names, so that they can be raised
// without stranding a credential captured under the old ones.
TEST_F(CredentialTest, ChecksAHashAtTheCostsItNames) {
    write_file(file(), python_hash);

    EXPECT_TRUE(credential().authenticate(admin));
    EXPECT_FALSE(credential().authenticate("admin:other"));
    EXPECT_EQ(read_file(file()), python_hash);
}

TEST_F(CredentialTest, AFileHoldingNoHashMatchesNothing) {
    write_file(file(), "admin:secret");

    EXPECT_FALSE(credential().authenticate(admin));
    EXPECT_EQ(read_file(file()), "admin:secret");
}

TEST_F(CredentialTest, AFileFarLargerThanAHashIsRefused) {
    constexpr size_t large = 64 * Kilobyte;

    write_file(file(), string(large, '$'));

    EXPECT_THROW((void)credential().authenticate(admin), runtime_error);
}

// Of two requests capturing at once, whichever makes the file first wins,
// and the others are checked against it (HttpApi §2.3.1).
TEST_F(CredentialTest, OfRequestsRacingToCaptureOneWins) {
    vector<string> given;

    given.reserve(racers);

    for (size_t index = 0; index < racers; ++index) {
        given.push_back("user" + to_string(index) + ":password");
    }

    const auto taken = race(credential(), given);
    const auto winner = find(taken.begin(), taken.end(), true);

    EXPECT_EQ(count(taken.begin(), taken.end(), true), 1);
    ASSERT_NE(winner, taken.end());
    EXPECT_TRUE(credential().authenticate(given.at(
        static_cast<size_t>(distance(taken.begin(), winner)))));
    EXPECT_EQ(names_in(directory()), vector<string>{"config-credential"});
}

TEST_F(CredentialTest, RacingRequestsGivingOneCredentialAreAllTaken) {
    const vector<string> given(racers, admin);

    const auto taken = race(credential(), given);

    EXPECT_EQ(count(taken.begin(), taken.end(), true), static_cast<ptrdiff_t>(racers));
    EXPECT_EQ(names_in(directory()), vector<string>{"config-credential"});
}
