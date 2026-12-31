#include <gtest/gtest.h>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "app/Handler.hpp"
#include "app/Registry.hpp"
#include "app/Shipped.hpp"
#include "bundle/Builder.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/Reader.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "io/FileReader.hpp"
#include "io/tests/Fixtures.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "net/Address.hpp"
#include "storage/Arrivals.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using app::Handler;
using app::Registry;
using app::Shipped;
using bundle::Builder;
using bundle::Reader;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using http::Request;
using http::Response;
using msg::Channel;
using net::Address;
using std::make_shared;
using std::map;
using std::optional;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using storage::Arrivals;
using storage::DataNotFound;
using storage::IDataSource;
using storage::Identifier;
using storage::MemorySource;
using testing::Test;
using types::Converter;
using types::Json;
using types::Megabyte;
using web::ConnectionInfo;
using namespace std::chrono_literals;

// The tests only look for these, which are posted from another file, so
// nothing here would make their messages' virtual to_string().
template class msg::Message<DataNotFound>;

namespace {

constexpr int found = 302;
constexpr string_view problems = "https://libranet.org/problems/";

Identifier id_of(string_view text) {
    return Identifier::of(Converter::bytes_of(text));
}

// What was answered: its head, and the body it sends, whichever way.
class Answer {
public:
    Answer(Response response, string body, size_t length)
        : m_response(std::move(response))
        , m_body(std::move(body))
        , m_length(length) {}

    [[nodiscard]] int status() const {
        return m_response.status_code();
    }

    // The header name, or "" when there is none.
    [[nodiscard]] string header(string_view name) const {
        return string(m_response.headers().get(name, ""));
    }

    [[nodiscard]] const string& body() const noexcept {
        return m_body;
    }

    // How long it says a body sent as it is read is.
    [[nodiscard]] size_t length() const noexcept {
        return m_length;
    }

    [[nodiscard]] string problem() const {
        return Json::parse(m_body).at("type").string();
    }

    [[nodiscard]] string detail() const {
        return Json::parse(m_body).at("detail").string();
    }

private:
    Response m_response;
    string m_body;
    size_t m_length;
};

Request request_of(const string& method, const string& uri) {
    Request request;

    request.set_method(method);
    request.set_uri(uri);
    return request;
}

// What handler answers request with.
Answer answer_from(Handler& handler, const Request& request) {
    constexpr Address::Port port = 8'080;
    ConnectionInfo connection(Address("192.0.2.1", port), Address("198.51.100.1", port));
    Response response;

    handler(request, response, connection);

    const auto sent = connection.take_body();

    if (!sent) {
        return {response, string(response.body()), 0};
    }

    // The server reads no body for a HEAD.
    auto body = "HEAD" == request.method()
                    ? ""
                    : Converter::text_of(sent->reader->read_exact(sent->length));

    return {response, std::move(body), sent->length};
}

// A store that cannot be read.
class FailingSource : public MemorySource {
public:
    [[nodiscard]] optional<Data> get(const Identifier& /*identifier*/) const override {
        throw runtime_error("The store failed");
    }
};

// As an untrusted application is served (HttpApi §13.5).
void expect_sandboxed(const Answer& answer) {
    EXPECT_EQ(answer.header("Content-Security-Policy"),
              "sandbox allow-scripts allow-forms allow-popups allow-modals allow-downloads");
    EXPECT_EQ(answer.header("X-Content-Type-Options"), "nosniff");
}

void expect_not_sandboxed(const Answer& answer) {
    EXPECT_EQ(answer.header("Content-Security-Policy"), "");
    EXPECT_EQ(answer.header("X-Content-Type-Options"), "");
}

// Each test has a store of its own, and waits for nothing it lacks.
class HandlerTest : public Test {
protected:
    [[nodiscard]] Identifier put(string_view text) const {
        const auto identifier = id_of(text);

        m_store->put(identifier, Converter::bytes_of(text));
        return identifier;
    }

    // A bundle of files, each a path and its text.
    [[nodiscard]] Identifier put_files(const map<string, string>& files) const {
        Builder builder(m_store, Megabyte);

        for (const auto& [path, text] : files) {
            builder.add(path, Converter::bytes_of(text));
        }

        return builder.store_bundle();
    }

    // The root application, and the movie application.
    [[nodiscard]] Shipped::BundlesByName two_applications() const {
        const map<string, string> root{
            {"index.html", "the root's index"},
            {"page.html", "the root's page"},
            {"docs/index.html", "the root's docs"},
        };
        const map<string, string> movie{
            {"index.html", "the movies' index"},
            {"docs/index.html", "the movies' docs"},
            {"docs/a page.html", "a page"},
            {"style.css", "a style"},
        };

        return {{"/", put_files(root)}, {"movie", put_files(movie)}};
    }

    [[nodiscard]] static Answer
    answer_to(const Shipped::BundlesByName& bundles, const IDataSource::Ptr& store,
              const Request& request, Handler::Serves serves = Handler::Serves::Applications) {
        return answer_with(Registry("/nosuch", bundles), store, request, serves);
    }

    [[nodiscard]] static Answer answer_with(const Registry& registry, const IDataSource::Ptr& store,
                                            const Request& request, Handler::Serves serves) {
        Arrivals arrivals;
        bundle::FileReader::Settings parts;

        parts.part_wait_ms = 0ms;

        Handler handler(registry, store, arrivals, Reader::Limits{}, parts, serves);

        return answer_from(handler, request);
    }

    [[nodiscard]] Answer answer_to(const Shipped::BundlesByName& bundles,
                                   const Request& request) const {
        return answer_to(bundles, m_store, request);
    }

    // What answers a GET of path when both applications are served.
    [[nodiscard]] Answer get(const string& path) const {
        return answer_to(two_applications(), request_of("GET", path));
    }

    // What answers a GET of path when bundle is served at /wiki.
    [[nodiscard]] Answer get_from(const Identifier& bundle, const string& path) const {
        return answer_to({{"wiki", bundle}}, request_of("GET", path));
    }

    // What answers a GET of path on /config's port, when bundle is the /config
    // application's and others are served too.
    [[nodiscard]] Answer get_from_config(const Identifier& bundle, const string& path) const {
        auto bundles = two_applications();

        bundles.emplace("config", bundle);
        return answer_to(bundles, m_store, request_of("GET", path), Handler::Serves::Config);
    }

    // What answers request when bundle is served at /wiki, untrusted.
    [[nodiscard]] Answer answer_untrusted(const Identifier& bundle,
                                          const Request& request) const {
        return answer_untrusted(bundle, m_store, request);
    }

    [[nodiscard]] static Answer answer_untrusted(const Identifier& bundle,
                                                 const IDataSource::Ptr& store,
                                                 const Request& request) {
        const ScratchDirectory directory;
        Registry registry(directory.path(), {});

        registry.add("wiki", bundle);
        return answer_with(registry, store, request, Handler::Serves::Applications);
    }

    // What answers a GET of path from registry.
    [[nodiscard]] Answer
    get_with(const Registry& registry, const string& path,
             Handler::Serves serves = Handler::Serves::Applications) const {
        return answer_with(registry, m_store, request_of("GET", path), serves);
    }

    // Where a GET of path is redirected to when bundle is served at name, or
    // its status when it is not.
    [[nodiscard]] string redirect(const string& name, const Identifier& bundle,
                                  const string& path) const {
        const auto answer = answer_to({{name, bundle}}, request_of("GET", path));

        return found == answer.status() ? answer.header("Location")
                                        : to_string(answer.status());
    }

private:
    IDataSource::Ptr m_store = make_shared<MemorySource>();
};

// A directory, a file in it, and links to each.
constexpr string_view linked = R"({"contents": {
    "docs/index.html": {"contents": []},
    "docs/a page.html": {"contents": []},
    "latest": {"contents": "docs"},
    "page.html": {"contents": "latest/a page.html"},
    "top": {"contents": "."},
    "outside": {"contents": "../wiki"}
}})";

} // namespace

// MARK: Paths

TEST_F(HandlerTest, FileIsServedFromTheApplicationItsPathNames) {
    const map<string, string> bodies{
        {"/index.html", "the root's index"},
        {"/page.html", "the root's page"},
        {"/movie/index.html", "the movies' index"},
        {"/MOVIE/index.html", "the movies' index"},
        {"/movie/index.html?q=1", "the movies' index"},
        {"/movie/docs/a%20page.html", "a page"},
    };

    for (const auto& [path, body] : bodies) {
        const auto answer = get(path);

        EXPECT_EQ(answer.status(), 200) << path;
        EXPECT_EQ(answer.body(), body) << path;
        EXPECT_EQ(answer.header("Content-Type"), "text/html") << path;
    }

    EXPECT_EQ(get("/movie/style.css").header("Content-Type"), "text/css");
}

TEST_F(HandlerTest, PathThatEndsInASlashIsTheIndexThere) {
    EXPECT_EQ(get("/").body(), "the root's index");
    EXPECT_EQ(get("/docs/").body(), "the root's docs");
    EXPECT_EQ(get("/movie/").body(), "the movies' index");
    EXPECT_EQ(get("/movie/docs/").body(), "the movies' docs");
}

TEST_F(HandlerTest, EncodedSlashIsLikeAnyOther) {
    EXPECT_EQ(get("/movie%2Fdocs%2Findex.html").body(), "the movies' docs");
    EXPECT_EQ(get("/%6Dovie/docs%2F").body(), "the movies' docs");
}

TEST_F(HandlerTest, WhatNoApplicationHoldsIsNotFound) {
    Channel not_found(DataNotFound::name);

    for (const string path : {
             "/nosuch/",
             "/movie/page.html",
             "/movie/docs/nothing",
             "/movie/style.css/",
             "/movie/style.css/more",
             "/movie//index.html",
             "/movie/../index.html",
             "/movie/%00",
             "/movie/%FF",
             "//movie/index.html",
             "/%2F/index.html",
             "//example.com",
         }) {
        const auto answer = get(path);

        EXPECT_EQ(answer.status(), 404) << path;
        EXPECT_EQ(answer.problem(), "about:blank") << path;
    }

    EXPECT_TRUE(not_found.empty());
}

TEST_F(HandlerTest, ReservedNameIsNoApplicationsHoweverSpelled) {
    const string page = "a page";
    const auto root = put_files({{"data/nosuch", page}, {"config/index.html", page}});
    const auto config = put_files({{"index.html", page}});

    for (const string path : {
             "/data/nosuch",
             "/DATA/nosuch",
             "/%64ata/nosuch",
             "/data%2Fnosuch",
             "/config",
             "/config/",
             "/Config/index.html",
             "/web/",
             "/chaos/",
         }) {
        const auto answer = answer_to({{"/", root}, {"config", config}}, request_of("GET", path));

        EXPECT_EQ(answer.status(), 404) << path;
    }
}

TEST_F(HandlerTest, WithNoRootApplicationOnlyNamedPathsAreServed) {
    const auto bundle = put_files({{"index.html", "the wiki"}});

    EXPECT_EQ(get_from(bundle, "/wiki/").status(), 200);
    EXPECT_EQ(get_from(bundle, "/").status(), 404);
    EXPECT_EQ(get_from(bundle, "/index.html").status(), 404);
}

// MARK: /config

TEST_F(HandlerTest, ConfigIsServedOnItsOwnPort) {
    const auto config = put_files({
        {"index.html", "the /config page"},
        {"docs/api/page.html", "a page"},
    });
    const auto moved = get_from_config(config, "/config");

    EXPECT_EQ(get_from_config(config, "/config/").body(), "the /config page");
    EXPECT_EQ(get_from_config(config, "/config/index.html").body(), "the /config page");
    EXPECT_EQ(get_from_config(config, "/config/docs/api/page.html").body(), "a page");
    EXPECT_EQ(get_from_config(config, "/config/nosuch").status(), 404);
    EXPECT_EQ(moved.status(), found);
    EXPECT_EQ(moved.header("Location"), "/config/");
}

TEST_F(HandlerTest, NoOtherApplicationIsServedOnConfigsPort) {
    const auto config = put_files({{"index.html", "the /config page"}});

    for (const string path : {"/", "/index.html", "/movie/", "/configuration", "/data/nosuch"}) {
        EXPECT_EQ(get_from_config(config, path).status(), 404) << path;
    }
}

// However the path is spelled (HttpApi §2.3).
TEST_F(HandlerTest, WhatConfigHoldsBeneathItsApiIsNeverServed) {
    const auto config = put_files({{"api/index.html", "a page"}, {"api/node", "a file"}});

    for (const string path : {
             "/config/api",
             "/config/api/",
             "/config/api/node",
             "/config/%61pi/node",
             "/config/api%2Fnode",
             "/config%2Fapi/node",
             "/config/%2561pi/node",
             "/config//api/node",
             "/config/./api/node",
             "/config/docs/../api/node",
         }) {
        EXPECT_EQ(get_from_config(config, path).status(), 404) << path;
    }
}

// Which is sent to where the link leads, and so to the API.
TEST_F(HandlerTest, LinkBeneathConfigsApiServesNoneOfIt) {
    const auto config = put(R"({"contents": {
        "api/node": {"contents": []},
        "link": {"contents": "api/node"},
        "directory": {"contents": "api"}
    }})");

    EXPECT_EQ(get_from_config(config, "/config/link").header("Location"), "/config/api/node");
    EXPECT_EQ(get_from_config(config, "/config/directory/node").header("Location"),
              "/config/api/node");
}

// MARK: The registry

// Any client may ask on the main port, so only /config's names the file.
TEST_F(HandlerTest, RegistryItCannotReadIsNamedOnlyOnConfigsPort) {
    const ScratchDirectory directory;
    const Registry registry(directory.path(), two_applications());
    const auto store = make_shared<MemorySource>();

    write_file(registry.file(), "not a registry");

    const auto main = answer_with(registry, store, request_of("GET", "/movie/"),
                                  Handler::Serves::Applications);
    const auto config =
        answer_with(registry, store, request_of("GET", "/config/"), Handler::Serves::Config);

    EXPECT_EQ(main.status(), 500);
    EXPECT_EQ(main.detail(), "The application registry cannot be read.");
    EXPECT_EQ(config.status(), 500);
    EXPECT_NE(config.detail().find(registry.file().string()), string::npos) << config.detail();
}

TEST_F(HandlerTest, ReservedPathIsAnsweredWithoutTheRegistry) {
    const ScratchDirectory directory;
    const Registry registry(directory.path(), two_applications());
    const auto store = make_shared<MemorySource>();

    write_file(registry.file(), "not a registry");

    EXPECT_EQ(answer_with(registry, store, request_of("GET", "/data/nosuch"),
                          Handler::Serves::Applications)
                  .status(),
              404);
    EXPECT_EQ(answer_with(registry, store, request_of("GET", "/config/api/nosuch"),
                          Handler::Serves::Config)
                  .status(),
              404);
}

// MARK: Trust

TEST_F(HandlerTest, UntrustedApplicationIsSandboxedWhateverTheStatus) {
    const auto bundle = put(linked);
    const map<string, int> statuses{
        {"/wiki", found},
        {"/WIKI/docs/", 200},
        {"/wiki/docs", found},
        {"/wiki/page.html", found},
        {"/wiki/nosuch", 404},
        {"/wiki//docs", 404},
    };

    for (const auto& [path, status] : statuses) {
        const auto answer = answer_untrusted(bundle, request_of("GET", path));

        SCOPED_TRACE(path);
        EXPECT_EQ(answer.status(), status);
        expect_sandboxed(answer);
    }
}

TEST_F(HandlerTest, UntrustedApplicationsRangesAreSandboxed) {
    const auto bundle = put_files({{"index.html", "the wiki"}});
    auto request = request_of("GET", "/wiki/");

    for (const auto& [range, status] :
         map<string, int>{{"bytes=4-7", 206}, {"bytes=8-", 416}}) {
        request.headers().set("Range", range);

        const auto answer = answer_untrusted(bundle, request);

        SCOPED_TRACE(range);
        EXPECT_EQ(answer.status(), status);
        expect_sandboxed(answer);
    }
}

TEST_F(HandlerTest, UntrustedApplicationIsSandboxedWhateverTheMethod) {
    const auto bundle = put_files({{"index.html", "the wiki"}});
    const auto head = answer_untrusted(bundle, request_of("HEAD", "/wiki/"));
    const auto put_there = answer_untrusted(bundle, request_of("PUT", "/wiki/"));

    EXPECT_EQ(head.status(), 200);
    expect_sandboxed(head);
    EXPECT_EQ(put_there.status(), 405);
    expect_sandboxed(put_there);
}

TEST_F(HandlerTest, UntrustedApplicationThatCannotBeServedIsSandboxed) {
    const auto unusable = answer_untrusted(put("not a bundle"), request_of("GET", "/wiki/"));
    const auto lacked = answer_untrusted(id_of("a bundle"), request_of("GET", "/wiki/"));

    EXPECT_EQ(unusable.status(), 500);
    expect_sandboxed(unusable);
    EXPECT_EQ(lacked.status(), 503);
    expect_sandboxed(lacked);
}

TEST_F(HandlerTest, UntrustedApplicationIsSandboxedWhenTheStoreFails) {
    const auto answer = answer_untrusted(id_of("a bundle"), make_shared<FailingSource>(),
                                         request_of("GET", "/wiki/"));

    EXPECT_EQ(answer.status(), 500);
    EXPECT_EQ(answer.detail(), "The request could not be answered.");
    expect_sandboxed(answer);
}

TEST_F(HandlerTest, TrustedApplicationIsNotSandboxed) {
    for (const string path : {"/", "/movie", "/movie/", "/movie/nosuch"}) {
        SCOPED_TRACE(path);
        expect_not_sandboxed(get(path));
    }
}

TEST_F(HandlerTest, ApplicationIsSandboxedOnlyUntilItIsTrusted) {
    const ScratchDirectory directory;
    Registry registry(directory.path(), {});

    registry.add("wiki", put_files({{"index.html", "the wiki"}}));
    expect_sandboxed(get_with(registry, "/wiki/"));

    ASSERT_TRUE(registry.set_trusted("wiki", true));
    expect_not_sandboxed(get_with(registry, "/wiki/"));

    registry.add("wiki", put_files({{"index.html", "another wiki"}}));
    expect_sandboxed(get_with(registry, "/wiki/"));
}

// It has each path that names no other application.
TEST_F(HandlerTest, UntrustedRootApplicationSandboxesOnlyItsOwnPaths) {
    const ScratchDirectory directory;
    Registry registry(directory.path(), two_applications());

    ASSERT_TRUE(registry.set_trusted("/", false));

    expect_sandboxed(get_with(registry, "/"));
    expect_sandboxed(get_with(registry, "/nosuch/"));
    expect_not_sandboxed(get_with(registry, "/movie/"));
    expect_not_sandboxed(get_with(registry, "/data/nosuch"));
}

TEST_F(HandlerTest, ConfigIsNeverSandboxed) {
    const ScratchDirectory directory;
    Registry registry(directory.path(), two_applications());

    registry.add("config", put_files({{"index.html", "the /config page"}}));

    const auto page = get_with(registry, "/config/", Handler::Serves::Config);

    EXPECT_EQ(page.status(), 200);
    expect_not_sandboxed(page);
    expect_not_sandboxed(get_with(registry, "/config/nosuch", Handler::Serves::Config));
}

// MARK: Redirects

TEST_F(HandlerTest, NameWithoutItsSlashIsRedirectedToIt) {
    const auto bundle = put("not looked at");

    EXPECT_EQ(redirect("wiki", bundle, "/wiki"), "/wiki/");
    EXPECT_EQ(redirect("wiki", bundle, "/Wiki"), "/Wiki/");
    EXPECT_EQ(redirect("my wiki", bundle, "/my%20wiki?q=1"), "/my%20wiki/");
}

TEST_F(HandlerTest, DirectoryIsRedirectedToItsSlash) {
    EXPECT_EQ(redirect("wiki", put(linked), "/wiki/docs"), "/wiki/docs/");
    EXPECT_EQ(redirect("/", put(linked), "/docs"), "/docs/");
}

TEST_F(HandlerTest, SymlinkIsRedirectedToWhereItLeads) {
    const auto bundle = put(linked);

    EXPECT_EQ(redirect("wiki", bundle, "/Wiki/page.html"), "/Wiki/docs/a%20page.html");
    EXPECT_EQ(redirect("wiki", bundle, "/wiki/latest"), "/wiki/docs/");
    EXPECT_EQ(redirect("wiki", bundle, "/wiki/latest/"), "/wiki/docs/index.html");
    EXPECT_EQ(redirect("wiki", bundle, "/wiki/top"), "/wiki/");
    EXPECT_EQ(redirect("/", bundle, "/page.html"), "/docs/a%20page.html");
    EXPECT_EQ(redirect("/", bundle, "/top"), "/");
    EXPECT_EQ(redirect("wiki", bundle, "/wiki/outside"), "404");
}

// MARK: Files

TEST_F(HandlerTest, FileIsSentWithItsTagAndRanges) {
    const string text = "the movies' index";
    auto request = request_of("GET", "/movie/");

    const auto whole = answer_to(two_applications(), request);

    EXPECT_EQ(whole.header("Accept-Ranges"), "bytes");
    EXPECT_EQ(whole.header("ETag"), "\"sha256-" + id_of(text).hash() + "\"");

    request.headers().set("Range", "bytes=4-9");

    const auto part = answer_to(two_applications(), request);

    EXPECT_EQ(part.status(), 206);
    EXPECT_EQ(part.body(), "movies");
    EXPECT_EQ(part.header("Content-Range"), "bytes 4-9/17");

    request.headers().set("Range", "bytes=17-");

    EXPECT_EQ(answer_to(two_applications(), request).status(), 416);
}

TEST_F(HandlerTest, HeadIsAnsweredAsAGetWithoutItsBody) {
    const auto answer = answer_to(two_applications(), request_of("HEAD", "/movie/"));

    EXPECT_EQ(answer.status(), 200);
    EXPECT_EQ(answer.length(), 17U);
    EXPECT_EQ(answer.header("Content-Type"), "text/html");
}

TEST_F(HandlerTest, OtherMethodsAreNotAllowed) {
    const auto answer = answer_to(two_applications(), request_of("PUT", "/movie/"));

    EXPECT_EQ(answer.status(), 405);
    EXPECT_EQ(answer.header("Allow"), "GET, HEAD");
}

// MARK: Bundles

TEST_F(HandlerTest, BundleTheNodeCannotReadIsUnusable) {
    using namespace std::string_view_literals;
    const auto wrong_part = R"({"contents": {"index.html": {"contents": [")"
                            + put("a part").to_string() + R"("], "sizes": [1]}}})";

    for (const auto& bundle :
         {put("not a bundle"), put("\xFF\0PW-SHA256-AES256-CBC"sv), put(wrong_part)}) {
        const auto answer = get_from(bundle, "/wiki/");

        EXPECT_EQ(answer.status(), 500);
        EXPECT_EQ(answer.problem(), string(problems) + "unusable-bundle");
    }
}

// Its one file has no path.
TEST_F(HandlerTest, FileBundleHoldsNoPath) {
    EXPECT_EQ(get_from(put(R"({"contents": []})"), "/wiki/").status(), 404);
}

TEST_F(HandlerTest, WhatTheStoreLacksIsUnavailable) {
    const auto lacks_part = R"({"contents": {"index.html": {"contents": [")"
                            + id_of("a part").to_string() + R"("], "sizes": [6]}}})";

    for (const auto& bundle : {id_of("a bundle"), put(lacks_part)}) {
        const auto answer = get_from(bundle, "/wiki/");

        EXPECT_EQ(answer.status(), 503);
        EXPECT_EQ(answer.problem(), string(problems) + "content-unavailable");
        EXPECT_EQ(answer.header("Retry-After"), "5");
    }
}

TEST_F(HandlerTest, ShippedApplicationsAreServed) {
    const Shipped shipped;
    const map<string, string> pages{{"/", "root"}, {"/movie/", "movie"}, {"/tv/", "tv"}};

    for (const auto& [path, folder] : pages) {
        const auto file = string(LIBRANET_APPLICATIONS) + "/" + folder + "/index.html";
        const auto answer =
            answer_to(shipped.bundles(), shipped.source(), request_of("GET", path));

        EXPECT_EQ(answer.status(), 200) << path;
        // Not EXPECT_EQ, which would print both pages.
        EXPECT_TRUE(io::FileReader(file).read_all() == answer.body()) << path;
    }
}
