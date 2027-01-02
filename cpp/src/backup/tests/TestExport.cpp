#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "backup/Export.hpp"
#include "crypto/IEncryptKey.hpp"
#include "crypto/IHasher.hpp"
#include "io/FileReader.hpp"
#include "io/SafeWriteFile.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "protocol/ExportRequest.hpp"
#include "protocol/LocalPath.hpp"
#include "protocol/OnConflict.hpp"
#include "storage/ArchiveSource.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/Zlib.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using backup::Export;
using crypto::IEncryptKey;
using crypto::IHasher;
using fixtures::is_logged_by;
using fixtures::MemorySource;
using fixtures::ScratchDirectory;
using io::FileReader;
using io::SafeWriteFile;
using msg::Channel;
using protocol::ExportRequest;
using protocol::LocalPath;
using protocol::OnConflict;
using std::inserter;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::set;
using std::shared_ptr;
using std::string;
using std::string_view;
using std::transform;
using std::vector;
using std::chrono::duration;
using std::chrono::duration_cast;
using std::chrono::system_clock;
using std::filesystem::create_directory;
using std::filesystem::create_symlink;
using std::filesystem::exists;
using std::filesystem::file_size;
using std::filesystem::is_empty;
using std::filesystem::is_symlink;
using std::filesystem::path;
using storage::ArchiveSource;
using storage::DataNotFound;
using storage::IDataSource;
using storage::Identifier;
using storage::Zlib;
using types::Converter;
using types::Json;
using types::max_decompressed_content_size;
using namespace std::chrono_literals;

// The tests only look for this, which is posted from another file, so nothing
// here would make its message's virtual to_string().
template class msg::Message<DataNotFound>;

namespace {

using Behavior = OnConflict::Behavior;
using Names = set<string>;

constexpr double requested_at = 1'789'000'000.5;
constexpr auto password = "correct horse battery staple";

Export::Time time_at(double unix_time) {
    return Export::Time(duration_cast<Export::Time::duration>(duration<double>(unix_time)));
}

// Now, in seconds since 1970.
double unix_now() {
    return duration<double>(system_clock::now().time_since_epoch()).count();
}

// What text would be stored under.
string name_of(string_view text) {
    return Identifier::of(Converter::bytes_of(text)).to_string();
}

// Stores text, and names it.
string put(const IDataSource& store, string_view text) {
    const auto body = Converter::bytes_of(text);
    const auto identifier = Identifier::of(body);

    store.put(identifier, body);
    return identifier.to_string();
}

string file_json(const string& part) {
    return R"({"contents": [")" + part + R"("]})";
}

// text protected by password alone (BundleSpecification §6.1).
string protected_by_password(const string& text) {
    const auto key = IHasher::Sha256()->digest(Converter::bytes_of(password));
    const auto cipher =
        IEncryptKey::Aes(key, IEncryptKey::AesMode::Cbc, IEncryptKey::AesPadding::Pkcs7);

    return Converter::text_of(cipher->encrypt(text, {})) + '\0' + "PW-SHA256-AES256-CBC";
}

string text_in(const path& file) {
    return Converter::text_of(FileReader(file).read_exact(file_size(file)));
}

// Each object the archive at file holds.
Names held_in(const path& file) {
    const auto held = ArchiveSource(file).held();
    Names names;

    transform(held.begin(), held.end(), inserter(names, names.end()),
              [](const auto& object) { return object.identifier.to_string(); });
    return names;
}

// Each data.not_found posted to channel so far.
Names lacked_on(Channel& channel) {
    Names names;

    while (const auto lacked = channel.next<DataNotFound>(0ms)) {
        names.insert(lacked->identifier.to_string());
    }

    return names;
}

// Says it holds everything, though it may not.
class ForgetfulSource final : public MemorySource {
public:
    [[nodiscard]] bool has(const Identifier& /*identifier*/) const override { return true; }
};

class ExportTest : public testing::Test {
protected:
    [[nodiscard]] const MemorySource& store() const { return *m_store; }
    [[nodiscard]] const path& directory() const { return m_directory.path(); }
    [[nodiscard]] path archive() const { return directory() / "shipped" / "site.zip"; }

    // An export asked for of bundle to the archive.
    [[nodiscard]] Export asked(const string& bundle, Behavior on_conflict = Behavior::Refuse,
                               const optional<string>& opened_with = nullopt) const {
        return Export(ExportRequest(Identifier::parse(bundle),
                                    LocalPath::parse(archive().string()), on_conflict,
                                    opened_with),
                      time_at(requested_at));
    }

    // What an export asked for as above reports once it has run.
    [[nodiscard]] Json run(const string& bundle, Behavior on_conflict = Behavior::Refuse,
                           const optional<string>& opened_with = nullopt,
                           const vector<path>& ignored = {}) const {
        auto task = asked(bundle, on_conflict, opened_with);

        return run_from(m_store, task, ignored);
    }

    [[nodiscard]] static Json run_from(const IDataSource::Ptr& store, Export& task,
                                       const vector<path>& ignored = {}) {
        task.mark_running();
        task.run(store, {max_decompressed_content_size, ignored});
        return task.report();
    }

    // Whether report is of a failure whose reason holds why, with nothing
    // written.
    [[nodiscard]] static bool is_failure(const Json& report, string_view why) {
        return Json("failed") == report.at("status") && Json(0) == report.at("objects")
               && string::npos != report.at("error").string().find(why);
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<MemorySource> m_store = make_shared<MemorySource>();
};

} // namespace

TEST_F(ExportTest, WaitsUntilItBegins) {
    const auto bundle = name_of("bundle");
    const auto request = ExportRequest(Identifier::parse(bundle),
                                       LocalPath::parse(archive().string()), Behavior::Refuse);
    auto task = asked(bundle);
    Json expected(Json::Object{
        {"export_id", request.export_id()},
        {"bundle", bundle},
        {"archive", archive().string()},
        {"on_conflict", "refuse"},
        {"status", "waiting"},
        {"error", nullptr},
        {"requested_at", requested_at},
        {"finished_at", nullptr},
        {"objects", 0},
    });

    EXPECT_EQ(task.report(), expected);

    task.mark_running();
    expected["status"] = "running";
    EXPECT_EQ(task.report(), expected);
}

TEST_F(ExportTest, ArchiveHoldsWhatTheBundleNeedsAndNothingElse) {
    const auto part = put(store(), "a part");
    const auto bundle = put(store(), file_json(part));

    (void)put(store(), "something else");

    const auto before = unix_now();
    const auto report = run(bundle);

    EXPECT_EQ(held_in(archive()), (Names{bundle, part}));
    EXPECT_GE(report.at("finished_at").real(), before);
    EXPECT_LE(report.at("finished_at").real(), unix_now());
    EXPECT_EQ(report.at("status"), Json("done"));
    EXPECT_EQ(report.at("objects"), Json(2));
    EXPECT_TRUE(report.at("error").is_null());
}

TEST_F(ExportTest, ObjectsAreWrittenAsTheyAreHeld) {
    const auto content = Converter::bytes_of(string(1000, 'a'));
    const auto part = Identifier::of(content);
    const auto compressed = Zlib::compress(content, Zlib::max_level);
    const auto bundle = put(store(), file_json(part.to_string()));

    store().put(part, compressed);

    EXPECT_EQ(run(bundle).at("status"), Json("done"));
    EXPECT_EQ(ArchiveSource(archive()).get(part), compressed);
}

TEST_F(ExportTest, SameBundleMakesTheSameArchive) {
    const auto bundle = put(store(), file_json(put(store(), "a part")));

    ASSERT_EQ(run(bundle).at("status"), Json("done"));

    const auto first = text_in(archive());

    ASSERT_EQ(run(bundle, Behavior::Overwrite).at("status"), Json("done"));
    EXPECT_TRUE(text_in(archive()) == first);
}

TEST_F(ExportTest, ProtectedBundleIsReadWithThePasswordAndWrittenProtected) {
    const auto part = put(store(), "a part");
    const auto stored = protected_by_password(file_json(part));
    const auto bundle = put(store(), stored);
    const auto report = run(bundle, Behavior::Refuse, password);

    EXPECT_EQ(held_in(archive()), (Names{bundle, part}));
    EXPECT_EQ(ArchiveSource(archive()).get(Identifier::parse(bundle)),
              Converter::bytes_of(stored));
    EXPECT_EQ(report.to_string().find(password), string::npos);
}

TEST_F(ExportTest, ProtectedBundleIsNotExportedWithoutThePassword) {
    const auto bundle = put(store(), protected_by_password(file_json(put(store(), "a part"))));

    EXPECT_TRUE(is_failure(run(bundle), "password"));
    EXPECT_FALSE(exists(archive()));
}

TEST_F(ExportTest, FileAlreadyThereIsKeptUnlessItMayBeOverwritten) {
    const auto bundle = put(store(), file_json(put(store(), "a part")));

    SafeWriteFile(archive()).write("something else");

    EXPECT_TRUE(is_failure(run(bundle), archive().string()));
    EXPECT_EQ(text_in(archive()), "something else");

    const auto report = run(bundle, Behavior::Overwrite);

    EXPECT_EQ(report.at("status"), Json("done"));
    EXPECT_EQ(report.at("on_conflict"), Json("overwrite"));
    EXPECT_EQ(held_in(archive()).count(bundle), 1U);
}

TEST_F(ExportTest, SymlinkThatLeadsNowhereIsKeptToo) {
    const auto bundle = put(store(), file_json(put(store(), "a part")));

    create_directory(archive().parent_path());
    create_symlink(directory() / "nowhere", archive());

    EXPECT_TRUE(is_failure(run(bundle), archive().string()));
    EXPECT_TRUE(is_symlink(archive()));
}

TEST_F(ExportTest, WhatIsLackedIsPostedAndNothingIsWritten) {
    Channel not_found(DataNotFound::name);
    const auto part = name_of("a part");
    const auto tag = name_of("a tag");
    const auto bundle = put(store(), R"({"contents": [")" + part
                                         + R"("], "metadata": {"xattrs": {"user.tag": [")" + tag
                                         + R"("]}}})");
    const auto report = run(bundle);

    EXPECT_TRUE(is_failure(report, "Lacks 2 of the objects it needs"));
    EXPECT_TRUE(report.at("finished_at").is_real());
    EXPECT_EQ(lacked_on(not_found), (Names{part, tag}));
    EXPECT_FALSE(exists(archive().parent_path()));
}

TEST_F(ExportTest, WhatIsGoneOnceItIsReadIsPostedToo) {
    Channel not_found(DataNotFound::name);
    const auto part = name_of("a part");
    const auto store = make_shared<ForgetfulSource>();
    auto task = asked(put(*store, file_json(part)));

    EXPECT_TRUE(is_failure(run_from(store, task), "Lacks 1 of the objects it needs"));
    EXPECT_EQ(lacked_on(not_found), Names{part});
    EXPECT_TRUE(is_empty(archive().parent_path()));
}

TEST_F(ExportTest, AskedForAgainOnceContentArrivesItSucceeds) {
    const auto bundle = put(store(), file_json(name_of("a part")));

    ASSERT_TRUE(is_failure(run(bundle), "Lacks 1"));
    (void)put(store(), "a part");
    EXPECT_EQ(run(bundle).at("status"), Json("done"));
}

TEST_F(ExportTest, WhatDoesNotMatchItsIdFailsTheExport) {
    const auto part = Identifier::parse(put(store(), "a part"));
    const auto bundle = put(store(), file_json(part.to_string()));

    store().put(part, Converter::bytes_of("tampered with"));

    EXPECT_TRUE(is_failure(run(bundle), part.to_string()));
    EXPECT_TRUE(is_empty(archive().parent_path()));
}

TEST_F(ExportTest, NothingIsWrittenWithinAnIgnoredPath) {
    const auto bundle = put(store(), file_json(put(store(), "a part")));

    create_directory(archive().parent_path());

    EXPECT_TRUE(is_failure(run(bundle, Behavior::Overwrite, nullopt, {archive().parent_path()}),
                           archive().string()));
    EXPECT_TRUE(is_empty(archive().parent_path()));
}

// As the node's own directories could then be written within.
TEST_F(ExportTest, FailsWhenAnIgnoredPathCannotBeLookedAt) {
    const auto bundle = put(store(), file_json(put(store(), "a part")));
    const auto loop = directory() / "loop";

    create_symlink(loop, loop);

    EXPECT_TRUE(is_failure(run(bundle, Behavior::Refuse, nullopt, {loop}), loop.string()));
    EXPECT_FALSE(exists(archive()));
}

TEST_F(ExportTest, HowItWentIsLogged) {
    const auto bundle = put(store(), file_json(put(store(), "a part")));

    EXPECT_TRUE(is_logged_by([&] { (void)run(bundle); }, "Exported " + bundle));
    EXPECT_TRUE(is_logged_by([&] { (void)run(bundle); }, "Could not export " + bundle));
}
