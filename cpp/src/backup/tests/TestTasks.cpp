#include <gtest/gtest.h>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "backup/Build.hpp"
#include "backup/Tasks.hpp"
#include "bundle/AttributeRecorder.hpp"
#include "io/tests/Fixtures.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "protocol/BuildRequest.hpp"
#include "protocol/LocalPath.hpp"
#include "protocol/TasksState.hpp"
#include "storage/AnnouncingStore.hpp"
#include "storage/Identifier.hpp"
#include "storage/Room.hpp"
#include "storage/StorageFull.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Constants.hpp"

using backup::Build;
using backup::Tasks;
using bundle::AttributeRecorder;
using fixtures::hello;
using fixtures::is_logged_by;
using fixtures::MemorySource;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using msg::Channel;
using protocol::BuildRequest;
using protocol::LocalPath;
using protocol::TasksState;
using std::async;
using std::call_once;
using std::future_status;
using std::invalid_argument;
using std::launch;
using std::make_shared;
using std::make_unique;
using std::once_flag;
using std::promise;
using std::runtime_error;
using std::shared_future;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::unique_ptr;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::seconds;
using std::chrono::steady_clock;
using std::filesystem::path;
using std::this_thread::sleep_for;
using storage::AnnouncingStore;
using storage::Identifier;
using storage::Room;
using storage::StorageFull;
using testing::Test;

// The tests take this, which the tasks post from another file, so nothing
// here would make its message's virtual to_string(), which next<>() casts to.
template class msg::Message<TasksState>;

namespace {

constexpr size_t max_object_bytes = 1024;

// How long a test waits for the tasks to get somewhere. Only a failing test
// waits this long; it is generous for a sanitizer build on a slow machine.
constexpr milliseconds patience = seconds(10);

// How long a test watches for a report that should not come.
constexpr milliseconds quiet_time(20);

constexpr milliseconds poll_time(1);

// How many reports there are from the start until each of two folders is
// built: one of none, and then three for each.
constexpr size_t both_built = 7;

// One that keeps the first object it is put waiting until it is let go.
class GatedSource final : public MemorySource {
public:
    void put(const Identifier& identifier, const Data& body) const override {
        call_once(m_once, [this] {
            m_reached.set_value();
            m_let_go.wait();
        });
        MemorySource::put(identifier, body);
    }

    // Whether an object came to be put in time.
    [[nodiscard]] bool is_reached() {
        return m_reached.get_future().wait_for(patience) == future_status::ready;
    }

    void let_go() {
        m_gate.set_value();
    }

private:
    mutable once_flag m_once;
    mutable promise<void> m_reached;
    promise<void> m_gate;
    shared_future<void> m_let_go = m_gate.get_future().share();
};

// Each test has folders to build, and hears what the tasks report.
class TasksTest : public Test {
protected:
    void SetUp() override {
        Channel::post(StorageFull{false});

        for (const auto* const name : {"first", "second", "third"}) {
            write_file(folder(name) / "index.html", hello);
        }
    }

    [[nodiscard]] path folder(const string& name) const {
        return m_directory.path() / name;
    }

    [[nodiscard]] static Build::Settings settings() {
        constexpr size_t max_layers = 2;

        return {
            max_object_bytes,
            max_layers,
            types::max_decompressed_content_size,
            AttributeRecorder({"*"}),
            {},
        };
    }

    void start(const shared_ptr<MemorySource>& store = make_shared<MemorySource>()) {
        m_store = make_shared<AnnouncingStore>(
            store, Identifier::parse(string("sha256/") + fixtures::hello_hash), m_room);
        m_tasks = make_unique<Tasks>(m_store, settings());
    }

    // Starts on a store that keeps the build of "first" under way.
    [[nodiscard]] shared_ptr<GatedSource> start_first() {
        auto store = make_shared<GatedSource>();

        start(store);
        ask_for("first");
        EXPECT_TRUE(store->is_reached());
        EXPECT_EQ(next_reports(3), (vector<string>{"", "first waiting", "first running"}));
        return store;
    }

    void stop() {
        m_tasks.reset();
    }

    [[nodiscard]] bool is_stopping() const {
        try {
            (void)m_store->has(Identifier::parse(string("sha256/") + fixtures::hello_hash));
        } catch (const runtime_error&) {
            return true;
        }

        return false;
    }

    void ask_for(const string& name) const {
        Channel::post(BuildRequest(LocalPath::parse(folder(name).string())));
    }

    // An error, which the tasks never report, when there is none in time.
    [[nodiscard]] TasksState next_state() {
        return m_reports.next<TasksState>(patience).value_or(TasksState{{}, "no report"});
    }

    [[nodiscard]] bool is_quiet() {
        return !m_reports.next<TasksState>(quiet_time).has_value();
    }

    // The next count reports, each as the folders in it and how each stands.
    [[nodiscard]] vector<string> next_reports(size_t count) {
        vector<string> reports;

        while (reports.size() < count) {
            const auto state = next_state();

            if (state.error) {
                reports.push_back(*state.error);
                break;
            }

            string text;

            for (const auto& build : state.builds) {
                text += (text.empty() ? "" : ", ")
                        + path(build.at("directory").string()).filename().string() + " "
                        + build.at("status").string();
            }

            reports.push_back(text);
        }

        return reports;
    }

private:
    ScratchDirectory m_directory;
    Room m_room;
    Channel m_reports{TasksState::name};
    shared_ptr<AnnouncingStore> m_store;
    unique_ptr<Tasks> m_tasks;
};

} // namespace

TEST_F(TasksTest, ReportsThatThereAreNoneAsItStarts) {
    start();

    const auto state = next_state();

    EXPECT_TRUE(state.builds.empty());
    EXPECT_FALSE(state.error.has_value());
}

TEST_F(TasksTest, ReportsABuildAsItChanges) {
    const auto store = make_shared<MemorySource>();

    start(store);
    ask_for("first");

    EXPECT_EQ(next_reports(3), (vector<string>{"", "first waiting", "first running"}));

    const auto state = next_state();

    ASSERT_FALSE(state.error.has_value());
    ASSERT_EQ(state.builds.size(), 1U);

    const auto& build = state.builds.front();

    EXPECT_EQ(build.at("status").string(), "done");
    EXPECT_TRUE(store->has(Identifier::parse(build.at("bundle").string())));
    EXPECT_TRUE(is_quiet());
}

TEST_F(TasksTest, BuildsInTheOrderAskedFor) {
    const auto store = start_first();

    ask_for("third");
    ask_for("second");
    EXPECT_EQ(next_reports(2), (vector<string>{
                                   "first running, third waiting",
                                   "first running, third waiting, second waiting",
                               }));
    store->let_go();

    EXPECT_EQ(next_reports(5), (vector<string>{
                                   "first done, third waiting, second waiting",
                                   "first done, third running, second waiting",
                                   "first done, third done, second waiting",
                                   "first done, third done, second running",
                                   "first done, third done, second done",
                               }));
}

TEST_F(TasksTest, AskedForAgainOnceDoneStartsOver) {
    start();
    ask_for("first");
    ask_for("second");
    EXPECT_EQ(next_reports(both_built).back(), "first done, second done");
    write_file(folder("first") / "index.html", "changed");
    ask_for("first");

    EXPECT_EQ(next_reports(3), (vector<string>{
                                   "second done, first waiting",
                                   "second done, first running",
                                   "second done, first done",
                               }));
}

TEST_F(TasksTest, AskedForAgainWhileWaitingIsBuiltOnceAndLast) {
    const auto store = start_first();

    ask_for("second");
    ask_for("third");
    ask_for("second");
    (void)next_reports(3);
    store->let_go();

    EXPECT_EQ(next_reports(5), (vector<string>{
                                   "first done, third waiting, second waiting",
                                   "first done, third running, second waiting",
                                   "first done, third done, second waiting",
                                   "first done, third done, second running",
                                   "first done, third done, second done",
                               }));
    EXPECT_TRUE(is_quiet());
}

// The folder may have changed since the build under way looked at it.
TEST_F(TasksTest, AskedForAgainWhileRunningIsBuiltAgainAfterIt) {
    const auto store = start_first();

    ask_for("first");
    EXPECT_EQ(next_reports(1), (vector<string>{"first waiting"}));
    store->let_go();

    // The first of these is as the build under way ends.
    EXPECT_EQ(next_reports(3),
              (vector<string>{"first waiting", "first running", "first done"}));
}

TEST_F(TasksTest, GoesOnAfterABuildThatFails) {
    start();
    ask_for("missing");
    ask_for("second");

    const auto reports = next_reports(both_built);

    EXPECT_EQ(reports.back(), "missing failed, second done");
}

TEST_F(TasksTest, StoppedEndsTheBuildUnderWayAndStartsNoMore) {
    const auto store = start_first();

    ask_for("second");
    (void)next_reports(1);

    const auto stopping = async(launch::async, [this] { stop(); });
    const auto deadline = steady_clock::now() + patience;

    while (!is_stopping() && steady_clock::now() < deadline) {
        sleep_for(poll_time);
    }

    EXPECT_TRUE(is_stopping());
    store->let_go();
    ASSERT_EQ(stopping.wait_for(patience), future_status::ready);

    EXPECT_EQ(next_reports(1), (vector<string>{"first failed, second waiting"}));
    EXPECT_TRUE(is_quiet());
}

TEST_F(TasksTest, LogsWhatIsAskedFor) {
    const auto build_first = [this] {
        start();
        ask_for("first");
        (void)next_reports(4);
        stop();
    };

    EXPECT_TRUE(is_logged_by(build_first, "Building " + folder("first").string()));
}

TEST_F(TasksTest, NeedsAStore) {
    EXPECT_THROW(const Tasks tasks(nullptr, settings()), invalid_argument);
}
