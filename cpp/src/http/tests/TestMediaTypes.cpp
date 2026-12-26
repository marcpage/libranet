#include <gtest/gtest.h>

#include "http/MediaTypes.hpp"

using http::MediaTypes;

// The first eight are the Python node's own tests of content_type_for().
TEST(MediaTypesTest, ExtensionGivesTheType) {
    EXPECT_EQ(MediaTypes::for_file("index.html"), "text/html");
    EXPECT_EQ(MediaTypes::for_file("docs/style.css"), "text/css");
    EXPECT_EQ(MediaTypes::for_file("images/Logo.PNG"), "image/png");
    EXPECT_EQ(MediaTypes::for_file("data.json"), "application/json");
    EXPECT_EQ(MediaTypes::for_file("Film (2001)/film.mp4"), "video/mp4");
    EXPECT_EQ(MediaTypes::for_file("archive.tar.gz"), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file("README"), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file("notes.unknown-extension"), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file("app.js"), "text/javascript");
    EXPECT_EQ(MediaTypes::for_file("app.min.js"), "text/javascript");
}

// Python has two tables, and the standard one comes before the common one.
TEST(MediaTypesTest, StandardTypeComesBeforeCommonType) {
    EXPECT_EQ(MediaTypes::for_file("photo.jpg"), "image/jpeg");
    EXPECT_EQ(MediaTypes::for_file("letter.rtf"), "text/rtf");
    EXPECT_EQ(MediaTypes::for_file("tune.midi"), "audio/midi");
}

TEST(MediaTypesTest, FirstAndLastInTheTable) {
    EXPECT_EQ(MediaTypes::for_file("clip.3g2"), "audio/3gpp2");
    EXPECT_EQ(MediaTypes::for_file("files.zip"), "application/zip");
}

TEST(MediaTypesTest, CompressedIsBytes) {
    EXPECT_EQ(MediaTypes::for_file("page.html.gz"), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file("page.html.GZ"), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file("page.html.Z"), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file("page.html.br"), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file("page.html.bz2"), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file("page.html.xz"), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file("archive.tgz"), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file("drawing.svgz"), "application/octet-stream");
}

TEST(MediaTypesTest, OnlyTheFilesOwnNameIsRead) {
    EXPECT_EQ(MediaTypes::for_file("site.html/README"), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file("site.html/"), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file(""), "application/octet-stream");
}

TEST(MediaTypesTest, DotsThatStartANameAreNoExtension) {
    EXPECT_EQ(MediaTypes::for_file(".html"), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file("docs/..html"), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file("..."), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file("page."), "application/octet-stream");
    EXPECT_EQ(MediaTypes::for_file(".hidden.html"), "text/html");
}

TEST(MediaTypesTest, BundleContentTypeComesFirst) {
    EXPECT_EQ(MediaTypes::for_file("song.mp4", "audio/mp4"), "audio/mp4");
    EXPECT_EQ(MediaTypes::for_file("archive.tar.gz", "application/gzip"), "application/gzip");
    EXPECT_EQ(MediaTypes::for_file("README", "text/plain"), "text/plain");
}

TEST(MediaTypesTest, TypeMayHaveParameters) {
    EXPECT_TRUE(MediaTypes::is_media_type("audio/flac"));
    EXPECT_TRUE(MediaTypes::is_media_type("image/svg+xml"));
    EXPECT_TRUE(MediaTypes::is_media_type("text/html; charset=utf-8"));
    EXPECT_TRUE(MediaTypes::is_media_type("text/html;a=b ;c=d;"));
    EXPECT_TRUE(MediaTypes::is_media_type(R"(a/b; c="d \" ;e")"));
    EXPECT_TRUE(MediaTypes::is_media_type(R"(a/b; c="")"));
}

TEST(MediaTypesTest, OtherTextIsNoMediaType) {
    EXPECT_FALSE(MediaTypes::is_media_type(""));
    EXPECT_FALSE(MediaTypes::is_media_type("audio"));
    EXPECT_FALSE(MediaTypes::is_media_type("audio/"));
    EXPECT_FALSE(MediaTypes::is_media_type("/flac"));
    EXPECT_FALSE(MediaTypes::is_media_type("audio/flac "));
    EXPECT_FALSE(MediaTypes::is_media_type("audio/flac x"));
    EXPECT_FALSE(MediaTypes::is_media_type("audio/fl\u00e4c"));
    EXPECT_FALSE(MediaTypes::is_media_type("audio/flac\r\nX: y"));
    EXPECT_FALSE(MediaTypes::is_media_type("a/b; c"));
    EXPECT_FALSE(MediaTypes::is_media_type("a/b; c="));
    EXPECT_FALSE(MediaTypes::is_media_type(R"(a/b; c=")"));
    EXPECT_FALSE(MediaTypes::is_media_type(R"(a/b; c="d)"));
    EXPECT_FALSE(MediaTypes::is_media_type(R"(a/b; c="d\)"));
    EXPECT_FALSE(MediaTypes::is_media_type("a/b; c=\"d\n\""));
}
