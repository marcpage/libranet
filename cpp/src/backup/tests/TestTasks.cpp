#include <gtest/gtest.h>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "backup/Restore.hpp"
#include "backup/Tasks.hpp"
#include "bundle/AttributeTransfer.hpp"
#include "identity/BackupSecret.hpp"
#include "io/tests/Fixtures.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "protocol/BuildRequest.hpp"
#include "protocol/ExportRequest.hpp"
#include "protocol/LocalPath.hpp"
#include "protocol/OnConflict.hpp"
#include "protocol/RestoreRequest.hpp"
#include "protocol/TasksState.hpp"
#include "storage/AnnouncingStore.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataStored.hpp"
#include "storage/Identifier.hpp"
#include "storage/StorageFull.hpp"
#include "storage/StorageGate.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using backup::Restore;
using backup::Tasks;
using bundle::AttributeTransfer;
using fixtures::hello;
using fixtures::is_logged_by;
using fixtures::MemorySource;
using fixtures::read_file;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using identity::BackupSecret;
using msg::Channel;
using protocol::BuildRequest;
using protocol::ExportRequest;
using protocol::LocalPath;
using protocol::OnConflict;
using protocol::RestoreRequest;
using protocol::TasksState;
using std::async;
using std::call_once;
using std::future_status;
using std::invalid_argument;
using std::launch;
using std::make_shared;
using std::make_unique;
using std::nullopt;
using std::once_flag;
using std::optional;
using std::promise;
using std::runtime_error;
using std::shared_future;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::unique_ptr;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::minutes;
using std::chrono::seconds;
using std::chrono::steady_clock;
using std::filesystem::create_directory;
using std::filesystem::exists;
using std::filesystem::path;
using std::this_thread::sleep_for;
using storage::AnnouncingStore;
using storage::DataNotFound;
using storage::DataStored;
using storage::Identifier;
using storage::StorageFull;
using storage::StorageGate;
using testing::Test;
using types::Converter;
using types::Json;

// The tests take these, which the tasks post from another file, so nothing
// here would make their messages' virtual to_string(), which next<>() casts
// to.
template class msg::Message<DataNotFound>;
template class msg::Message<TasksState>;

namespace {

constexpr size_t max_object_bytes = 1024;
constexpr size_t max_bundle_bytes = 2048;

// How long a test waits for the tasks to get somewhere. Only a failing test
// waits this long; it is generous for a sanitizer build on a slow machine.
constexpr milliseconds patience = seconds(10);

// How long a test watches for a report that should not come.
constexpr milliseconds quiet_time(20);

constexpr milliseconds poll_time(1);

// How many reports there are from the start until each of two tasks is
// done: one of none, and then three for each.
constexpr size_t both_done = 7;

// One that keeps the first object it is put, or asked for, waiting until it is
// let go, or only the one it is given.
class GatedSource final : public MemorySource {
public:
    explicit GatedSource(optional<Identifier> kept = nullopt)
        : m_kept(std::move(kept)) {}

    void put(const Identifier& identifier, const Data& body) const override {
        _wait_once(identifier);
        MemorySource::put(identifier, body);
    }

    [[nodiscard]] optional<Data> get(const Identifier& identifier) const override {
        _wait_once(identifier);
        return MemorySource::get(identifier);
    }

    // Whether an object came to be put, or asked for, in time.
    [[nodiscard]] bool is_reached() {
        return m_reached.get_future().wait_for(patience) == future_status::ready;
    }

    void let_go() {
        m_gate.set_value();
    }

private:
    optional<Identifier> m_kept;
    mutable once_flag m_once;
    mutable promise<void> m_reached;
    promise<void> m_gate;
    shared_future<void> m_let_go = m_gate.get_future().share();

    void _wait_once(const Identifier& identifier) const {
        if (m_kept && identifier != *m_kept) {
            return;
        }

        call_once(m_once, [this] {
            m_reached.set_value();
            m_let_go.wait();
        });
    }
};

// A bundle of a file, whose one part is "hello".
string bundle_text() {
    return string(R"({"contents": ["sha256/)") + fixtures::hello_hash + R"("]})";
}

// A bundle of a folder of two files, the one part of each "hello".
string folder_bundle_text() {
    const auto file = string(R"({"contents": ["sha256/)") + fixtures::hello_hash + R"("]})";

    return R"({"contents": {"a.txt": )" + file + R"(, "b.txt": )" + file + "}}";
}

// content, once it holds all that an export or a restore of text needs.
template<typename Source>
shared_ptr<Source> holding(shared_ptr<Source> content, const string& text = bundle_text()) {
    for (const auto& body : {Converter::bytes_of(text), Converter::bytes_of(hello)}) {
        content->MemorySource::put(Identifier::of(body), body);
    }

    return content;
}

// Whether store refuses what it is asked, as it was stopped.
bool is_stopped(const AnnouncingStore& store) {
    try {
        (void)store.has(Identifier::parse(string("sha256/") + fixtures::hello_hash));
    } catch (const runtime_error&) {
        return true;
    }

    return false;
}

// What each of tasks is for, by the name of the file or folder that member
// gives, and how it stands.
string text_of(const Json::Array& tasks, const string& member) {
    string text;

    for (const auto& task : tasks) {
        text += (text.empty() ? "" : ", ") + path(task.at(member).string()).filename().string()
                + " " + task.at("status").string();
    }

    return text;
}

// Each test has folders to build, and a bundle to export, and hears what the
// tasks report.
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

    // The node's own directory is "own".
    [[nodiscard]] Tasks::Settings settings() const {
        constexpr size_t max_layers = 2;

        return {
            {
                max_object_bytes,
                max_layers,
                max_bundle_bytes,
                AttributeTransfer({"*"}),
                {folder("own")},
            },
            m_pace,
        };
    }

    void set_pace(Restore::Pace pace) {
        m_pace = pace;
    }

    [[nodiscard]] shared_ptr<BackupSecret> secret() const {
        return m_secret;
    }

    [[nodiscard]] shared_ptr<AnnouncingStore> announcing(shared_ptr<MemorySource> store) {
        return make_shared<AnnouncingStore>(
            std::move(store), Identifier::parse(string("sha256/") + fixtures::hello_hash),
            m_storage_gate);
    }

    void start(const shared_ptr<MemorySource>& store = make_shared<MemorySource>(),
               const shared_ptr<MemorySource>& content = holding(make_shared<MemorySource>())) {
        m_store = announcing(store);
        m_content = announcing(content);
        m_tasks = make_unique<Tasks>(m_store, m_content, m_secret, settings());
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
        return is_stopped(*m_store) && is_stopped(*m_content);
    }

    // Stops on another thread, and lets store go once that is under way.
    void stop_while_held(GatedSource& store) {
        const auto stopping = async(launch::async, [this] { stop(); });
        const auto deadline = steady_clock::now() + patience;

        while (!is_stopping() && steady_clock::now() < deadline) {
            sleep_for(poll_time);
        }

        EXPECT_TRUE(is_stopping());
        store.let_go();
        ASSERT_EQ(stopping.wait_for(patience), future_status::ready);
    }

    void ask_for(const string& name) const {
        Channel::post(BuildRequest(LocalPath::parse(folder(name).string())));
    }

    // Of the bundle whose text is given, over what is already at name.
    void ask_to_export(const string& name, const string& text = bundle_text()) const {
        Channel::post(ExportRequest(Identifier::of(Converter::bytes_of(text)),
                                    LocalPath::parse(folder(name).string()),
                                    OnConflict::Behavior::Overwrite));
    }

    // Of the bundle whose text is given, over what is already at name.
    void ask_to_restore(const string& name, const string& text = folder_bundle_text()) const {
        Channel::post(RestoreRequest(Identifier::of(Converter::bytes_of(text)),
                                     LocalPath::parse(folder(name).string()),
                                     OnConflict::Behavior::Overwrite));
    }

    // Starts on content that lacks the part of every file, and has "restored"
    // wait for it.
    [[nodiscard]] shared_ptr<MemorySource> start_waiting() {
        auto content = holding(make_shared<MemorySource>(), folder_bundle_text());

        EXPECT_TRUE(content->remove(hello_part()));
        start(make_shared<MemorySource>(), content);
        ask_to_restore("restored");
        EXPECT_EQ(next_reports(4), (vector<string>{
                                       "",
                                       "restored waiting",
                                       "restored running",
                                       "restored waiting",
                                   }));
        return content;
    }

    [[nodiscard]] static Identifier hello_part() {
        return Identifier::of(Converter::bytes_of(hello));
    }

    // Whether the part of every file is the next asked for of the peers.
    [[nodiscard]] bool is_asked_for() {
        const auto asked = m_not_found.next<DataNotFound>(patience);

        return asked && asked->identifier == hello_part();
    }

    // An error, which the tasks never report, when there is none in time.
    [[nodiscard]] TasksState next_state() {
        return m_reports.next<TasksState>(patience).value_or(TasksState{{}, {}, {}, "no report"});
    }

    [[nodiscard]] bool is_quiet() {
        return !m_reports.next<TasksState>(quiet_time).has_value();
    }

    // The next count reports, each as the folders built in it, then the
    // archives, then the folders restored, and how each stands.
    [[nodiscard]] vector<string> next_reports(size_t count) {
        vector<string> reports;

        while (reports.size() < count) {
            const auto state = next_state();

            if (state.error) {
                reports.push_back(*state.error);
                break;
            }

            string text;

            for (const auto& tasks : {
                     text_of(state.builds, "directory"),
                     text_of(state.exports, "archive"),
                     text_of(state.restores, "directory"),
                 }) {
                text += text.empty() || tasks.empty() ? "" : ", ";
                text += tasks;
            }

            reports.push_back(text);
        }

        return reports;
    }

private:
    ScratchDirectory m_directory;
    StorageGate m_storage_gate;
    Restore::Pace m_pace{minutes(30)};
    shared_ptr<BackupSecret> m_secret = make_shared<BackupSecret>(m_directory.path() / "data");
    Channel m_reports{TasksState::name};
    Channel m_not_found{DataNotFound::name};
    shared_ptr<AnnouncingStore> m_store;
    shared_ptr<AnnouncingStore> m_content;
    unique_ptr<Tasks> m_tasks;
};

} // namespace

TEST_F(TasksTest, ReportsThatThereAreNoneAsItStarts) {
    start();

    const auto state = next_state();

    EXPECT_TRUE(state.builds.empty());
    EXPECT_TRUE(state.exports.empty());
    EXPECT_TRUE(state.restores.empty());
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
    EXPECT_EQ(next_reports(both_done).back(), "first done, second done");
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

    const auto reports = next_reports(both_done);

    EXPECT_EQ(reports.back(), "missing failed, second done");
}

TEST_F(TasksTest, StoppedEndsTheBuildUnderWayAndStartsNoMore) {
    const auto store = start_first();

    ask_for("second");
    (void)next_reports(1);

    stop_while_held(*store);

    EXPECT_EQ(next_reports(1), (vector<string>{"first failed, second waiting"}));
    EXPECT_TRUE(is_quiet());
}

// What it needs is held only where exports are read from, and not where
// builds are stored.
TEST_F(TasksTest, ReportsAnExportAsItChanges) {
    start();
    ask_to_export("site.zip");

    EXPECT_EQ(next_reports(4), (vector<string>{
                                   "",
                                   "site.zip waiting",
                                   "site.zip running",
                                   "site.zip done",
                               }));
    EXPECT_TRUE(exists(folder("site.zip")));
    EXPECT_TRUE(is_quiet());
}

TEST_F(TasksTest, DoesBuildsAndExportsInTheOrderAskedFor) {
    const auto store = start_first();

    ask_to_export("site.zip");
    ask_for("second");
    EXPECT_EQ(next_reports(2), (vector<string>{
                                   "first running, site.zip waiting",
                                   "first running, second waiting, site.zip waiting",
                               }));
    store->let_go();

    EXPECT_EQ(next_reports(5), (vector<string>{
                                   "first done, second waiting, site.zip waiting",
                                   "first done, second waiting, site.zip running",
                                   "first done, second waiting, site.zip done",
                                   "first done, second running, site.zip done",
                                   "first done, second done, site.zip done",
                               }));
}

TEST_F(TasksTest, ExportAskedForAgainStartsOver) {
    start();
    ask_to_export("site.zip");
    ask_to_export("other.zip");
    EXPECT_EQ(next_reports(both_done).back(), "site.zip done, other.zip done");
    ask_to_export("site.zip");

    EXPECT_EQ(next_reports(3), (vector<string>{
                                   "other.zip done, site.zip waiting",
                                   "other.zip done, site.zip running",
                                   "other.zip done, site.zip done",
                               }));
}

TEST_F(TasksTest, ExportsNothingIntoWhatBuildsLeaveOut) {
    create_directory(folder("own"));
    start();
    ask_to_export("own/site.zip");

    EXPECT_EQ(next_reports(4).back(), "site.zip failed");
    EXPECT_FALSE(exists(folder("own/site.zip")));
}

TEST_F(TasksTest, ExportsNoBundleLargerThanItsSetting) {
    const auto large = bundle_text() + string(max_bundle_bytes, ' ');

    start(make_shared<MemorySource>(), holding(make_shared<MemorySource>(), large));
    ask_to_export("site.zip", large);

    EXPECT_EQ(next_reports(4).back(), "site.zip failed");
}

TEST_F(TasksTest, StoppedEndsTheExportUnderWay) {
    const auto content = holding(make_shared<GatedSource>());

    start(make_shared<MemorySource>(), content);
    ask_to_export("site.zip");
    ASSERT_TRUE(content->is_reached());
    (void)next_reports(3);

    stop_while_held(*content);

    EXPECT_EQ(next_reports(1), (vector<string>{"site.zip failed"}));
    EXPECT_FALSE(exists(folder("site.zip")));
}

// What it needs is held only where restores are read from, and not where
// builds are stored.
TEST_F(TasksTest, ReportsARestoreAsItChanges) {
    start(make_shared<MemorySource>(), holding(make_shared<MemorySource>(), folder_bundle_text()));
    ask_to_restore("restored");

    EXPECT_EQ(next_reports(4), (vector<string>{
                                   "",
                                   "restored waiting",
                                   "restored running",
                                   "restored done",
                               }));
    EXPECT_EQ(read_file(folder("restored") / "a.txt"), hello);
    EXPECT_EQ(read_file(folder("restored") / "b.txt"), hello);
    EXPECT_TRUE(is_quiet());
}

TEST_F(TasksTest, RestoresAheadOfWhatWasAskedForBefore) {
    const auto store = make_shared<GatedSource>();

    start(store, holding(make_shared<MemorySource>(), folder_bundle_text()));
    ask_for("first");
    ASSERT_TRUE(store->is_reached());
    ask_for("second");
    ask_to_restore("restored");
    EXPECT_EQ(next_reports(5).back(), "first running, second waiting, restored waiting");
    store->let_go();

    EXPECT_EQ(next_reports(5), (vector<string>{
                                   "first done, second waiting, restored waiting",
                                   "first done, second waiting, restored running",
                                   "first done, second waiting, restored done",
                                   "first done, second running, restored done",
                                   "first done, second done, restored done",
                               }));
}

TEST_F(TasksTest, ARestoreGoesOnOnceAllItLacksArrives) {
    const auto content = start_waiting();

    EXPECT_TRUE(is_asked_for());

    content->put(hello_part(), Converter::bytes_of(hello));
    Channel::post(DataStored{hello_part(), nullopt, string(hello).size()});

    EXPECT_EQ(next_reports(3), (vector<string>{
                                   "restored waiting",
                                   "restored running",
                                   "restored done",
                               }));
    EXPECT_EQ(read_file(folder("restored") / "a.txt"), hello);
}

TEST_F(TasksTest, ContentThatNoRestoreLacksIsNotReported) {
    (void)start_waiting();
    Channel::post(DataStored{Identifier::of(Converter::bytes_of("another")), nullopt, 1});

    EXPECT_TRUE(is_quiet());
}

TEST_F(TasksTest, ARestoreAsksAgainInItsTimeForWhatItLacks) {
    constexpr milliseconds ask_interval(20);

    set_pace({ask_interval});
    (void)start_waiting();

    EXPECT_TRUE(is_asked_for());
    EXPECT_TRUE(is_asked_for());
    EXPECT_EQ(next_reports(2), (vector<string>{"restored running", "restored waiting"}));
}

TEST_F(TasksTest, BuildsWhileARestoreWaits) {
    (void)start_waiting();
    // So that the build does not store what the restore waits for.
    write_file(folder("first") / "index.html", "another");
    ask_for("first");

    EXPECT_EQ(next_reports(3).back(), "first done, restored waiting");
}

// It keeps its place, as it is not started over.
TEST_F(TasksTest, ARestoreAskedForAgainWhileItWaitsIsCarriedOnAtOnce) {
    (void)start_waiting();
    ask_to_restore("another");
    EXPECT_EQ(next_reports(3).back(), "restored waiting, another waiting");
    EXPECT_TRUE(is_asked_for());
    EXPECT_TRUE(is_asked_for());
    ask_to_restore("restored");

    EXPECT_EQ(next_reports(3), (vector<string>{
                                   "restored waiting, another waiting",
                                   "restored running, another waiting",
                                   "restored waiting, another waiting",
                               }));
    EXPECT_TRUE(is_asked_for());
}

TEST_F(TasksTest, ARestoreAskedForAgainOnceDoneStartsOver) {
    start(make_shared<MemorySource>(), holding(make_shared<MemorySource>(), folder_bundle_text()));
    ask_to_restore("restored");
    ask_to_restore("another");
    EXPECT_EQ(next_reports(both_done).back(), "restored done, another done");
    write_file(folder("restored") / "a.txt", "changed");
    ask_to_restore("restored");

    EXPECT_EQ(next_reports(3), (vector<string>{
                                   "another done, restored waiting",
                                   "another done, restored running",
                                   "another done, restored done",
                               }));
    EXPECT_EQ(read_file(folder("restored") / "a.txt"), hello);
}

TEST_F(TasksTest, RestoresNothingIntoWhatBuildsLeaveOut) {
    create_directory(folder("own"));
    start(make_shared<MemorySource>(), holding(make_shared<MemorySource>(), folder_bundle_text()));
    ask_to_restore("own/restored");

    EXPECT_EQ(next_reports(4).back(), "restored failed");
    EXPECT_FALSE(exists(folder("own/restored")));
}

TEST_F(TasksTest, RestoresNoBundleLargerThanItsSetting) {
    const auto large = folder_bundle_text() + string(max_bundle_bytes, ' ');

    start(make_shared<MemorySource>(), holding(make_shared<MemorySource>(), large));
    ask_to_restore("restored", large);

    EXPECT_EQ(next_reports(4).back(), "restored failed");
}

// The second file is not taken for one that cannot be restored.
TEST_F(TasksTest, StoppedEndsTheRestoreUnderWay) {
    const auto content = holding(make_shared<GatedSource>(hello_part()), folder_bundle_text());

    start(make_shared<MemorySource>(), content);
    ask_to_restore("restored");
    ASSERT_TRUE(content->is_reached());
    (void)next_reports(3);

    stop_while_held(*content);

    const auto state = next_state();

    ASSERT_EQ(state.restores.size(), 1U);
    EXPECT_EQ(state.restores.front().at("status").string(), "failed");
    EXPECT_EQ(state.restores.front().at("skipped"), Json(0));
    EXPECT_FALSE(exists(folder("restored") / "b.txt"));
}

TEST_F(TasksTest, LogsWhatIsAskedFor) {
    const auto bundle = Identifier::of(Converter::bytes_of(bundle_text())).to_string();
    const auto archive = folder("site.zip").string();
    const auto build_first = [this] {
        start();
        ask_for("first");
        (void)next_reports(4);
        stop();
    };

    const auto export_bundle = [this] {
        start();
        ask_to_export("site.zip");
        (void)next_reports(4);
        stop();
    };

    EXPECT_TRUE(is_logged_by(build_first, "Building " + folder("first").string()));
    EXPECT_TRUE(is_logged_by(export_bundle, "Exporting " + bundle + " to " + archive));
}

TEST_F(TasksTest, LogsTheRestoresAskedFor) {
    const auto restored = Identifier::of(Converter::bytes_of(folder_bundle_text())).to_string()
                          + " into " + folder("restored").string();

    EXPECT_TRUE(is_logged_by([this] {
        start();
        ask_to_restore("restored");
        (void)next_reports(4);
        stop();
    }, "] Restoring " + restored + "\n"));
    EXPECT_TRUE(is_logged_by([this] {
        start();
        ask_to_restore("restored");
        (void)next_reports(4);
        ask_to_restore("restored");
        (void)next_reports(1);
        stop();
    }, "Carrying on restoring " + restored));
}

TEST_F(TasksTest, NeedsAStoreContentAndASecret) {
    const auto store = announcing(make_shared<MemorySource>());

    EXPECT_THROW(const Tasks tasks(nullptr, store, secret(), settings()), invalid_argument);
    EXPECT_THROW(const Tasks tasks(store, nullptr, secret(), settings()), invalid_argument);
    EXPECT_THROW(const Tasks tasks(store, store, nullptr, settings()), invalid_argument);
}
