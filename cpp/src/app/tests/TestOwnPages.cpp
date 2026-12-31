#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "app/OwnPages.hpp"
#include "app/Registry.hpp"
#include "http/Request.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"

using app::OwnPages;
using app::Registry;
using http::Request;
using std::invalid_argument;
using std::map;
using std::string;
using std::string_view;
using storage::Identifier;
using types::Converter;

namespace {

// The host and port the node is reached at.
constexpr string_view node_host = "127.0.0.1:8080";

// Where no registry is kept, so that one there holds what it is made with.
constexpr auto no_data_dir = "/nosuch";

// A root application, /config's, and two more.
const Registry& registry() {
    static const auto bundle = Identifier::of(Converter::bytes_of("a bundle"));
    static const Registry applications(
        no_data_dir,
        {{"/", bundle}, {"config", bundle}, {"movie", bundle}, {"tv", bundle}});

    return applications;
}

// A request to the node carrying referer, unless it is empty.
Request request_with(const string& referer) {
    Request request;

    request.headers().set("Host", node_host);

    if (!referer.empty()) {
        request.headers().set("Referer", referer);
    }

    return request;
}

// A request from the node's page at path, given percent-encoded.
Request request_from(const string& path) {
    return request_with("http://" + string(node_host) + path);
}

// The application whose page is at path, or why it is none's.
string application_at(const string& path) {
    try {
        return OwnPages(registry()).page_of(request_from(path)).application;
    } catch (const invalid_argument& error) {
        return error.what();
    }
}

// Why the node refuses request what any of its pages may ask, or "" if it does
// not.
string refusal_of(const Request& request) {
    return OwnPages(registry()).refusal(request).value_or("");
}

// The same, of what only application's pages may ask.
string application_refusal_of(const Request& request, string_view application) {
    return OwnPages(registry()).application_refusal(request, application).value_or("");
}

// The same, of what only a trusted application's pages may ask.
string trusted_refusal_of(const Request& request) {
    return OwnPages(registry()).trusted_refusal(request).value_or("");
}

} // namespace

TEST(OwnPagesTest, APageIsTheApplicationsItsPathIsServedFrom) {
    const map<string, string> pages{
        {"/movie/", "movie"},
        {"/movie", "movie"},
        {"/MOVIE/index.html?q=1", "movie"},
        {"/%6Dovie/", "movie"},
        {"/tv/chaos/", "tv"},
        {"", "/"},
        {"/", "/"},
        {"/films/", "/"},
    };

    for (const auto& [path, application] : pages) {
        EXPECT_EQ(application_at(path), application) << path;
    }
}

TEST(OwnPagesTest, APathNoApplicationIsServedAtIsNoPage) {
    for (const auto* const path :
         {"/config", "/config/", "/Config/api", "/data/sha256/x/page.html", "/web/", "/%FF/"}) {
        EXPECT_EQ(application_at(path), "The Referer names no application's page on this port")
            << path;
    }
}

TEST(OwnPagesTest, APageBeneathChaosIsTheChaosPagesAndCountsAsTrusted) {
    for (const auto* const path :
         {"/chaos", "/chaos/", "/chaos?", "/Chaos/a%20b/c.html", "/%63haos/recipes/"}) {
        const auto request = request_from(path);

        EXPECT_EQ(application_at(path), OwnPages::chaos_name) << path;
        EXPECT_EQ(refusal_of(request), "") << path;
        EXPECT_EQ(trusted_refusal_of(request), "") << path;
    }
}

TEST(OwnPagesTest, APathOnlyBeginningWithChaosIsNotTheChaosPages) {
    for (const auto* const path : {"/chaosx/", "/x/chaos/", "//chaos/"}) {
        EXPECT_EQ(application_at(path), "/") << path;
    }
}

TEST(OwnPagesTest, APageOfAShippedApplicationIsTrusted) {
    const OwnPages pages(registry());

    EXPECT_TRUE(pages.page_of(request_from("/movie/")).is_trusted);
    EXPECT_TRUE(pages.page_of(request_from("/")).is_trusted);
    EXPECT_TRUE(pages.page_of(request_from("/chaos/")).is_trusted);
}

TEST(OwnPagesTest, AnyPageMayAskWhatAnyPageMay) {
    for (const auto* const path : {"/movie/", "/tv/", "/"}) {
        EXPECT_EQ(refusal_of(request_from(path)), "") << path;
        EXPECT_EQ(trusted_refusal_of(request_from(path)), "") << path;
    }
}

TEST(OwnPagesTest, ARequestFromNoPageOfTheNodesIsRefused) {
    const string refused = "This is served only to this node's own pages: ";
    const map<string, string> reasons{
        {"", "The request carries no Referer."},
        {"/movie/", "The Referer is not an address of a page served over HTTP."},
        {
            "http://attacker.example/movie/",
            "The Referer names a page at attacker.example:80, and the Host header names "
            "'127.0.0.1:8080'.",
        },
        {
            "http://127.0.0.1:8080/config/",
            "The Referer names no application's page on this port.",
        },
    };

    for (const auto& [referer, reason] : reasons) {
        const auto request = request_with(referer);

        EXPECT_EQ(refusal_of(request), refused + reason);
        EXPECT_EQ(application_refusal_of(request, "movie"), refused + reason);
        EXPECT_EQ(trusted_refusal_of(request), refused + reason);
    }
}

TEST(OwnPagesTest, WhatIsOneApplicationsIsRefusedToAnothersPages) {
    EXPECT_EQ(application_refusal_of(request_from("/tv/"), "movie"),
              "This is served only to the pages of the application 'movie'; the Referer names a "
              "page of 'tv'.");
    EXPECT_EQ(application_refusal_of(request_from("/"), "movie"),
              "This is served only to the pages of the application 'movie'; the Referer names a "
              "page of '/'.");
    EXPECT_EQ(application_refusal_of(request_from("/chaos/"), "movie"),
              "This is served only to the pages of the application 'movie'; the Referer names a "
              "page of 'chaos'.");
}

TEST(OwnPagesTest, WhatIsOneApplicationsIsServedToItsPagesWhateverTheNamesCase) {
    EXPECT_EQ(application_refusal_of(request_from("/movie/"), "movie"), "");
    EXPECT_EQ(application_refusal_of(request_from("/Movie/"), "MOVIE"), "");
    EXPECT_EQ(application_refusal_of(request_from("/films/"), "/"), "");
}

// The path could be that of a page read into an encrypted bundle, key and all.
TEST(OwnPagesTest, ARefusalNamesNoPath) {
    for (const auto* const referer :
         {
             "http://attacker.example/secret-path",
             "http://127.0.0.1:8080/data/secret-path",
             "http://127.0.0.1:8080/tv/secret-path",
             "http://127.0.0.1:8080/secret-path",
         }) {
        const auto refusal = application_refusal_of(request_with(referer), "movie");

        EXPECT_NE(refusal, "") << referer;
        EXPECT_EQ(refusal.find("secret-path"), string::npos) << referer;
    }
}
