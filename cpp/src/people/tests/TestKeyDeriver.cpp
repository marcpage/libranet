#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <stdexcept>
#include <string_view>

#include "bundle/Protection.hpp"
#include "logger/ILogOutput.hpp"
#include "logger/Logger.hpp"
#include "people/KeyDeriver.hpp"
#include "people/Username.hpp"

using bundle::Protection;
using logger::ILogOutput;
using logger::Logger;
using people::KeyDeriver;
using people::Username;
using std::async;
using std::atomic_int;
using std::function;
using std::future_status;
using std::invalid_argument;
using std::launch;
using std::make_unique;
using std::promise;
using std::shared_future;
using std::string_view;
using std::chrono::seconds;
using namespace std::chrono_literals;

namespace {

// Far longer than anything here takes.
constexpr auto patience = 30s;

// More keys than a caller derives before another asks for one too.
constexpr int many_keys = 20;

// More than callers wait by chance, when neither waits for the other's key.
constexpr int many_waits = 8;

constexpr string_view password = "correct horse battery staple";
constexpr string_view content = "{}";

// Tells once callers are logged as waiting for a turn many times.
class WaitingOutput : public ILogOutput {
public:
    explicit WaitingOutput(promise<void>& waiting)
        : m_waiting(&waiting) {}

    void log(string_view line) override {
        if (string_view::npos != line.find("Waiting for a turn") && many_waits == ++m_waits) {
            m_waiting->set_value();
        }
    }

private:
    promise<void>* m_waiting;
    atomic_int m_waits = 0;
};

class WaitingKeyDeriverTest : public testing::Test {
protected:
    void SetUp() override {
        Logger::remove_all_outputs();
        Logger::add_output(make_unique<WaitingOutput>(m_told));
        Logger::reset_levels(Logger::Level::Debug);
    }

    void TearDown() override {
        Logger::remove_all_outputs();
        Logger::reset_levels(Logger::Level::Info);
    }

    [[nodiscard]] bool is_told_within(seconds time) const {
        return future_status::ready == m_waiting.wait_for(time);
    }

private:
    promise<void> m_told;
    shared_future<void> m_waiting = m_told.get_future().share();
};

// Derives one key after another, many at most, until is_done says so of whether
// the last was derived.
bool derive_until(KeyDeriver& deriver, const function<bool(bool)>& is_done) {
    const auto username = Username::parse("alice");

    for (int count = 0; count < many_keys; ++count) {
        if (is_done(deriver.derive(username, password).has_value())) {
            return true;
        }
    }

    return false;
}

} // namespace

TEST(KeyDeriverTest, KeyIsOfTheNormalizedUsernameAndThePassword) {
    KeyDeriver deriver;
    const Protection::Key expected(Protection::Derivation::Argon2id, {"alice", password});
    const auto key = deriver.derive(Username::parse(" Alice "), password);

    EXPECT_EQ(key ? key->protect(content) : "", expected.protect(content));
}

TEST(KeyDeriverTest, PasswordThatIsNotUtf8IsRefusedAndEndsItsTurn) {
    KeyDeriver deriver;
    const auto username = Username::parse("alice");

    EXPECT_THROW((void)deriver.derive(username, "\xff"), invalid_argument);
    EXPECT_TRUE(deriver.derive(username, password).has_value());
}

TEST(KeyDeriverTest, OnceStoppedNoKeyIsDerived) {
    KeyDeriver deriver;

    deriver.stop();

    EXPECT_FALSE(deriver.derive(Username::parse("alice"), password).has_value());
}

TEST_F(WaitingKeyDeriverTest, ACallerWaitsWhileAnotherKeyIsDerived) {
    KeyDeriver deriver;
    const auto derive = [this, &deriver] {
        return derive_until(deriver, [this](bool) { return is_told_within(0s); });
    };
    auto first = async(launch::async, derive);
    auto second = async(launch::async, derive);

    EXPECT_TRUE(first.get());
    EXPECT_TRUE(second.get());
}

TEST_F(WaitingKeyDeriverTest, StoppingLetsCallersGoWithoutAKey) {
    KeyDeriver deriver;
    const auto derive = [&deriver] {
        return derive_until(deriver, [](bool was_derived) { return !was_derived; });
    };
    auto first = async(launch::async, derive);
    auto second = async(launch::async, derive);

    EXPECT_TRUE(is_told_within(patience));
    deriver.stop();

    EXPECT_TRUE(first.get());
    EXPECT_TRUE(second.get());
}
