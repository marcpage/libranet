#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/OwnPages.hpp"
#include "app/PageChecks.hpp"
#include "app/Registry.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "io/tests/Fixtures.hpp"
#include "net/Address.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"
#include "web/ConnectionInfo.hpp"

using app::OwnPages;
using app::PageChecks;
using app::Registry;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using http::Problem;
using http::Request;
using net::Address;
using std::map;
using std::optional;
using std::string;
using std::string_view;
using std::vector;
using storage::Identifier;
using testing::Test;
using types::Converter;
using web::ConnectionInfo;

namespace {

using Fields = map<string, string>;

constexpr Address::Port client_port = 50'000;
constexpr Address::Port node_port = 8'080;

constexpr string_view elsewhere_refused =
    "403 Making a test is served only to clients on this machine.";
constexpr string_view not_json_refused =
    "415 A request body's Content-Type must be application/json.";

// What a browser says of a request another site's page makes.
const vector<Fields>& from_other_sites() {
    static const vector<Fields> fields{
        {{"Sec-Fetch-Site", "cross-site"}},
        {{"Sec-Fetch-Site", "same-site"}},
        {{"Origin", "http://attacker.example"}},
        {{"Origin", "null"}},
    };

    return fields;
}

Identifier bundle() {
    return Identifier::of(Converter::bytes_of("a bundle"));
}

// On the node's machine.
ConnectionInfo local_connection() {
    return {Address("127.0.0.1", client_port), Address("127.0.0.1", node_port)};
}

ConnectionInfo remote_connection() {
    return {Address("192.0.2.1", client_port), Address("198.51.100.1", node_port)};
}

// A request from movie's page, with body. fields are added, in place of any of
// its own, and one given empty is left out.
Request request_with(const Fields& fields, string_view body = "") {
    Request request;
    Fields sent{{"Host", "localhost:8080"}, {"Referer", "http://localhost:8080/movie/"}};

    for (const auto& [name, text] : fields) {
        sent[name] = text;
    }

    for (const auto& [name, text] : sent) {
        if (!text.empty()) {
            request.headers().set(name, text);
        }
    }

    request.set_method("POST");
    request.set_uri("/data/test");
    request.set_body(string(body));
    return request;
}

Request request_from(const string& path) {
    return request_with({{"Referer", "http://localhost:8080" + path}});
}

// A refusal's status and detail, or "" for none.
string text_of(const optional<Problem>& refusal) {
    return refusal ? std::to_string(static_cast<int>(refusal->status())) + " " + refusal->detail()
                   : "";
}

// Each test has a root application and movie, which are trusted, and wiki,
// which is not, on a node served as localhost.
class PageChecksTest : public Test {
protected:
    PageChecksTest() {
        m_registry.add("wiki", bundle());
    }

    [[nodiscard]] string any_client(const Request& request,
                                    const ConnectionInfo& connection = local_connection()) const {
        return text_of(m_checks.any_client_refusal(request, connection));
    }

    [[nodiscard]] string trusted(const Request& request,
                                 const ConnectionInfo& connection = local_connection()) const {
        return text_of(m_checks.trusted_refusal(request, connection));
    }

    [[nodiscard]] string local(const Request& request,
                               const ConnectionInfo& connection = local_connection()) const {
        return text_of(m_checks.local_refusal(request, connection));
    }

    [[nodiscard]] string application(const Request& request, string_view name) const {
        return text_of(m_checks.application_refusal(request, remote_connection(), name));
    }

    void damage_registry() const {
        write_file(m_registry.file(), "not a registry");
    }

private:
    ScratchDirectory m_directory;
    Registry m_registry{m_directory.path(), {{"/", bundle()}, {"movie", bundle()}}};
    PageChecks m_checks{OwnPages(m_registry), {"localhost"}, "Making a test"};
};

} // namespace

TEST_F(PageChecksTest, AnyPageOfTheNodesMayAskWhatAnyClientMay) {
    for (const auto* const path : {"/", "/movie/", "/wiki/", "/chaos/"}) {
        EXPECT_EQ(any_client(request_from(path)), "") << path;
        EXPECT_EQ(any_client(request_from(path), remote_connection()), "") << path;
    }
}

TEST_F(PageChecksTest, AClientElsewhereMayNameTheNodeAsItLikes) {
    const auto request = request_with(
        {{"Host", "den.example:8080"}, {"Referer", "http://den.example:8080/movie/"}});

    EXPECT_EQ(any_client(request, remote_connection()), "");
    EXPECT_EQ(local(request).substr(0, 3), "403");
    EXPECT_EQ(trusted(request).substr(0, 3), "403");
}

TEST_F(PageChecksTest, OnlyATrustedApplicationsPagesMayAskWhatTheyMay) {
    for (const auto* const path : {"/", "/movie/", "/chaos/"}) {
        EXPECT_EQ(trusted(request_from(path)), "") << path;
    }

    EXPECT_EQ(trusted(request_from("/wiki/")),
              "403 This is served only to the pages of applications the operator trusts; the "
              "Referer names a page of 'wiki', which is not trusted.");
}

TEST_F(PageChecksTest, ARequestFromNoPageOfTheNodesIsRefused) {
    const auto request = request_with({{"Referer", ""}});
    const string refused =
        "403 This is served only to this node's own pages: The request carries no Referer.";

    EXPECT_EQ(any_client(request), refused);
    EXPECT_EQ(trusted(request), refused);
    EXPECT_EQ(application(request, "movie"), refused);
    EXPECT_EQ(local(request), "");
}

TEST_F(PageChecksTest, AClientElsewhereIsRefusedWhatOnlyALocalOneMayAsk) {
    const auto request = request_from("/movie/");

    EXPECT_EQ(trusted(request, remote_connection()), elsewhere_refused);
    EXPECT_EQ(local(request, remote_connection()), elsewhere_refused);
    EXPECT_EQ(local(request), "");
}

TEST_F(PageChecksTest, AnotherSitesPageIsRefused) {
    for (const auto& fields : from_other_sites()) {
        const auto request = request_with(fields);
        const auto& sent = fields.begin()->second;

        EXPECT_EQ(any_client(request, remote_connection()).substr(0, 3), "403") << sent;
        EXPECT_EQ(trusted(request).substr(0, 3), "403") << sent;
        EXPECT_EQ(local(request).substr(0, 3), "403") << sent;
    }
}

TEST_F(PageChecksTest, ABodyNotSaidToBeJsonIsRefused) {
    for (const auto* const type : {"", "text/plain", "application/jsonx"}) {
        const auto request = request_with({{"Content-Type", type}}, "{}");

        EXPECT_EQ(any_client(request), not_json_refused) << type;
        EXPECT_EQ(trusted(request), not_json_refused) << type;
        EXPECT_EQ(local(request), not_json_refused) << type;
    }
}

TEST_F(PageChecksTest, ABodySaidToBeJsonIsServed) {
    const auto request =
        request_with({{"Content-Type", "application/json; charset=utf-8"}}, "{}");

    EXPECT_EQ(any_client(request), "");
    EXPECT_EQ(trusted(request), "");
    EXPECT_EQ(local(request), "");
}

TEST_F(PageChecksTest, WhatIsOneApplicationsIsServedOnlyToItsPages) {
    EXPECT_EQ(application(request_from("/movie/"), "Movie"), "");
    EXPECT_EQ(application(request_from("/wiki/"), "wiki"), "");
    EXPECT_EQ(application(request_from("/wiki/"), "movie"),
              "403 This is served only to the pages of the application 'movie'; the Referer names "
              "a page of 'wiki'.");
}

TEST_F(PageChecksTest, ThrowsWhenTheRegistryCannotBeRead) {
    const auto request = request_from("/movie/");

    damage_registry();

    EXPECT_THROW((void)any_client(request), Registry::Unreadable);
    EXPECT_THROW((void)trusted(request), Registry::Unreadable);
    EXPECT_THROW((void)application(request, "movie"), Registry::Unreadable);
    EXPECT_EQ(local(request), "");
}
