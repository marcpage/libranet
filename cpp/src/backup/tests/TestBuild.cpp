#include <gtest/gtest.h>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>

#include "backup/Build.hpp"
#include "bundle/AttributeRecorder.hpp"
#include "io/tests/Fixtures.hpp"
#include "protocol/BuildRequest.hpp"
#include "protocol/LocalPath.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Json.hpp"

using backup::Build;
using bundle::AttributeRecorder;
using fixtures::hello;
using fixtures::is_logged_by;
using fixtures::MemorySource;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using protocol::BuildRequest;
using protocol::LocalPath;
using std::async;
using std::function;
using std::launch;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::vector;
using std::chrono::milliseconds;
using std::filesystem::create_directories;
using std::filesystem::create_symlink;
using std::filesystem::path;
using std::filesystem::permissions;
using std::filesystem::perms;
using std::filesystem::remove;
using storage::Identifier;
using testing::Test;
using types::Json;

namespace {

constexpr size_t max_object_bytes = 1024;
constexpr Build::Clock::time_point requested_at(milliseconds(1'791'892'800'250));
constexpr double requested_at_seconds = 1'791'892'800.25;

// One that calls a function before each object it is put.
class WatchedSource final : public MemorySource {
public:
    explicit WatchedSource(function<void()> before_put)
        : m_before_put(std::move(before_put)) {}

    void put(const Identifier& identifier, const Data& body) const override {
        m_before_put();
        MemorySource::put(identifier, body);
    }

private:
    function<void()> m_before_put;
};

// Says when target was last changed.
void set_modified(const path& target) {
    constexpr auto when = 1'700'000'000;
    const vector<timespec> times{{when, 0}, {when, 0}};

    ASSERT_EQ(::utimensat(AT_FDCWD, target.c_str(), times.data(), 0), 0);
}

// Each test has a folder to build, and a store.
class BuildTest : public Test {
protected:
    void SetUp() override {
        create_directories(folder());
    }

    [[nodiscard]] path folder() const {
        return m_directory.path() / "site";
    }

    [[nodiscard]] const shared_ptr<MemorySource>& store() const {
        return m_store;
    }

    [[nodiscard]] BuildRequest request(const optional<string>& password = nullopt) const {
        return BuildRequest(LocalPath::parse(folder().string()), password);
    }

    // What the system may add to any file of its own accord is left out.
    [[nodiscard]] static Build::Settings settings(vector<path> ignored = {}) {
        return {
            max_object_bytes,
            AttributeRecorder({"com.apple.*", "security.*", "system.*"}),
            std::move(ignored),
        };
    }

    // What is reported once the folder is built.
    [[nodiscard]] Json built(vector<path> ignored = {}) const {
        Build build(request(), requested_at);

        build.run(m_store, settings(std::move(ignored)));
        return build.report();
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<MemorySource> m_store = make_shared<MemorySource>();
};

} // namespace

TEST_F(BuildTest, WaitsUntilItBegins) {
    Build build(request(), requested_at);
    const Json waiting(Json::Object{
        {"build_id", request().build_id()},
        {"directory", folder().string()},
        {"protected", false},
        {"status", "waiting"},
        {"error", nullptr},
        {"requested_at", requested_at_seconds},
        {"finished_at", nullptr},
        {"bundle", nullptr},
        {"previous", nullptr},
        {"skipped", 0},
    });

    EXPECT_EQ(build.report(), waiting);

    build.begin();

    EXPECT_EQ(build.report().at("status").string(), "running");
}

TEST_F(BuildTest, BuiltFolderIsReportedAsDone) {
    write_file(folder() / "index.html", hello);
    create_symlink("/elsewhere", folder() / "absolute");

    const auto before = Build::Clock::now();
    const auto report = built();
    const auto after = Build::Clock::now();
    const std::chrono::duration<double> finished_at(report.at("finished_at").real());

    EXPECT_EQ(report.at("status").string(), "done");
    EXPECT_TRUE(report.at("error").is_null());
    EXPECT_TRUE(report.at("previous").is_null());
    EXPECT_EQ(report.at("skipped").integer(), 1);
    EXPECT_TRUE(store()->has(Identifier::parse(report.at("bundle").string())));
    // A double holds a time of today's to less than a microsecond.
    EXPECT_GE(finished_at + milliseconds(1), before.time_since_epoch());
    EXPECT_LE(finished_at - milliseconds(1), after.time_since_epoch());
}

TEST_F(BuildTest, BuildsWhatThePythonNodeDoes) {
    write_file(folder() / "index.html", hello);
    write_file(folder() / "images" / "logo.png", "\x89PNG");
    create_directories(folder() / "empty");
    create_symlink("index.html", folder() / "home");
    permissions(folder() / "index.html", perms::owner_read | perms::owner_write);
    permissions(folder() / "images" / "logo.png", perms::owner_read | perms::owner_write);
    permissions(folder() / "empty", perms::owner_all);
    set_modified(folder() / "index.html");
    set_modified(folder() / "images" / "logo.png");
    set_modified(folder() / "empty");

    const auto report = built();

    EXPECT_EQ(report.at("status").string(), "done");
    EXPECT_EQ(report.at("skipped").integer(), 0);

#if !__APPLE__
    // What the Python node's Build makes of the same folder, with parts of
    // max_object_bytes. On macOS, it records when each file was created, so no
    // one bundle can be expected there.
    EXPECT_EQ(report.at("bundle").string(),
              "sha256/e7fad7be39d32ccb5826e7bca4d22d9cc160e004bc9ec80a6214aefbfeb11182");
#endif
}

TEST_F(BuildTest, WhatIsLeftOutIsLogged) {
    create_symlink("/elsewhere", folder() / "absolute");

    EXPECT_TRUE(is_logged_by([this] { (void)built(); },
                             "Left absolute out of the build of " + folder().string()));
}

TEST_F(BuildTest, IgnoredPathsAreNotThere) {
    write_file(folder() / "index.html", hello);

    const auto without = built();

    write_file(folder() / "node" / "config.yaml", hello);

    const auto ignoring = built({folder() / "node"});

    EXPECT_EQ(ignoring.at("bundle"), without.at("bundle"));
    EXPECT_EQ(ignoring.at("skipped").integer(), 0);
}

TEST_F(BuildTest, MissingFolderFails) {
    remove(folder());

    const auto report = built();

    EXPECT_EQ(report.at("status").string(), "failed");
    EXPECT_FALSE(report.at("error").string().empty());
    EXPECT_TRUE(report.at("finished_at").is_real());
    EXPECT_TRUE(report.at("bundle").is_null());
    EXPECT_TRUE(is_logged_by([this] { (void)built(); }, "Could not build " + folder().string()));
}

TEST_F(BuildTest, StoreThatFailsFailsTheBuild) {
    const auto full =
        make_shared<WatchedSource>([] { throw runtime_error("Storage stayed full"); });
    Build build(request(), requested_at);

    write_file(folder() / "index.html", hello);
    build.run(full, settings());

    EXPECT_EQ(build.report().at("status").string(), "failed");
    EXPECT_EQ(build.report().at("error").string(), "Storage stayed full");
}

TEST_F(BuildTest, PasswordIsNotOfferedYet) {
    constexpr auto password = "correct horse";
    Build build(request(password), requested_at);

    write_file(folder() / "index.html", hello);

    EXPECT_FALSE(is_logged_by([&] { build.run(store(), settings()); }, password));

    const auto report = build.report();

    EXPECT_TRUE(report.at("protected").boolean());
    EXPECT_EQ(report.at("status").string(), "failed");
    EXPECT_EQ(report.at("error").string(), "Building with a password is not offered yet");
    EXPECT_EQ(report.to_string().find(password), string::npos);
    EXPECT_TRUE(store()->held().empty());
}

TEST_F(BuildTest, AnotherThreadMayAskWhileItRuns) {
    Build build(request(), requested_at);
    vector<string> statuses;
    const auto watched = make_shared<WatchedSource>([&] {
        statuses.push_back(async(launch::async, [&build] {
            return build.report().at("status").string();
        }).get());
    });

    write_file(folder() / "index.html", hello);
    build.begin();
    build.run(watched, settings());

    // One for the file's part, and one for the bundle.
    EXPECT_EQ(statuses, (vector<string>{"running", "running"}));
    EXPECT_EQ(build.report().at("status").string(), "done");
}
