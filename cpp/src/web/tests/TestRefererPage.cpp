#include <gtest/gtest.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "http/Request.hpp"
#include "web/RefererPage.hpp"

using http::Request;
using std::invalid_argument;
using std::string;
using std::string_view;
using std::vector;
using web::RefererPage;

namespace {

// The host and port the node is reached at.
constexpr string_view node_host = "127.0.0.1:8080";

// A Host and a Referer header's values, and the path of the page they name.
struct Named {
    string_view host;
    string_view referer;
    string_view path;
};

// A request carrying host and referer, each left out when it is empty.
Request request_with(string_view host, string_view referer) {
    Request request;

    if (!host.empty()) {
        request.headers().set("Host", host);
    }

    if (!referer.empty()) {
        request.headers().set("Referer", referer);
    }

    return request;
}

// Why a request carrying host and referer names no page, or "" if it names
// one.
string refusal_of(string_view host, string_view referer) {
    try {
        (void)RefererPage::of(request_with(host, referer));
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

} // namespace

TEST(RefererPageTest, NamesThePathOfThePage) {
    const vector<Named> pages{
        {node_host, "http://127.0.0.1:8080/movie/", "/movie/"},
        {node_host, "http://127.0.0.1:8080/", "/"},
        {node_host, "http://127.0.0.1:8080", "/"},
        {node_host, " http://127.0.0.1:8080/movie/x?y=1#z ", "/movie/x"},
        {node_host, "http://127.0.0.1:8080/%6Dovie/a%20b", "/movie/a b"},
        {" 127.0.0.1:8080 ", "http://127.0.0.1:8080/tv/", "/tv/"},
    };

    for (const auto& [host, referer, path] : pages) {
        EXPECT_EQ(RefererPage::of(request_with(host, referer)).path(), path) << referer;
    }
}

TEST(RefererPageTest, ComparesTheHostAndPortWhateverTheScheme) {
    const vector<Named> pages{
        {node_host, "https://127.0.0.1:8080/", "/"},
        {"localhost:8080", "HTTP://LocalHost:8080/", "/"},
        {"localhost", "http://localhost/", "/"},
        {"localhost:80", "http://localhost/", "/"},
        {"localhost", "http://localhost:80/", "/"},
        {"localhost", "https://localhost:443/", "/"},
        {"[::1]:8080", "http://[::1]:8080/", "/"},
    };

    for (const auto& [host, referer, path] : pages) {
        EXPECT_EQ(RefererPage::of(request_with(host, referer)).path(), path)
            << host << " " << referer;
    }
}

TEST(RefererPageTest, NoRefererIsRefused) {
    EXPECT_EQ(refusal_of(node_host, ""), "The request carries no Referer");
}

TEST(RefererPageTest, WhatIsNoPageServedOverHttpIsRefused) {
    for (const auto* const referer :
         {
             "/movie/",
             "127.0.0.1:8080/movie/",
             "ftp://127.0.0.1:8080/movie/",
             "http:///movie/",
             "about:blank",
         }) {
        EXPECT_EQ(refusal_of(node_host, referer),
                  "The Referer is not an address of a page served over HTTP")
            << referer;
    }
}

TEST(RefererPageTest, APageElsewhereIsRefused) {
    const vector<Named> pages{
        {node_host, "http://attacker.example/", "attacker.example:80"},
        {node_host, "http://127.0.0.1:8180/", "127.0.0.1:8180"},
        {node_host, "http://localhost:8080/", "localhost:8080"},
        {node_host, "http://[::1]:8080/", "[::1]:8080"},
        {"localhost", "https://localhost:8080/", "localhost:8080"},
        {"http://127.0.0.1:8080", "http://127.0.0.1:8080/", "127.0.0.1:8080"},
        {"", "http://127.0.0.1:8080/", "127.0.0.1:8080"},
    };

    for (const auto& [host, referer, named] : pages) {
        EXPECT_EQ(refusal_of(host, referer), "The Referer names a page at " + string(named)
                                                 + ", and the Host header names '" + string(host)
                                                 + "'");
    }
}

// The path could be that of a page the operator would not have repeated.
TEST(RefererPageTest, ARefusalNamesNoPath) {
    for (const auto* const referer :
         {"http://127.0.0.1:8180/secret-path", "ftp://127.0.0.1:8080/secret-path"}) {
        const auto refusal = refusal_of(node_host, referer);

        EXPECT_FALSE(refusal.empty()) << referer;
        EXPECT_EQ(refusal.find("secret-path"), string::npos) << referer;
    }
}
