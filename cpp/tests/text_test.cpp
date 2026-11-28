#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "text.hpp"

namespace {

using peerbus::detail::is_valid_name;
using peerbus::detail::is_valid_utf8;
using peerbus::detail::to_valid_utf8;

TEST(Text, AcceptsNames) {
    for (const char* name : {"a", "0", "-", "echo-server", "quote.get", "a.b.c"}) {
        EXPECT_TRUE(is_valid_name(name)) << name;
    }
}

TEST(Text, RejectsOtherNames) {
    for (const char* name : {"", ".", ".a", "a.", "a..b", "Upper", "under_score", "with space",
                             "name\n", "caf\xc3\xa9"}) {
        EXPECT_FALSE(is_valid_name(name)) << name;
    }
    EXPECT_FALSE(is_valid_name(std::string("a\0b", 3)));
}

TEST(Text, KeepsValidUtf8) {
    const std::vector<std::string> texts = {
        "",
        "plain",
        std::string("a\0b", 3),
        "\xc3\xa9",          // U+00E9
        "\xe2\x82\xac",      // U+20AC
        "\xed\x9f\xbf",      // U+D7FF, just below the surrogates
        "\xf0\x9f\x98\x80",  // U+1F600
        "\xf4\x8f\xbf\xbf",  // U+10FFFF, the largest
    };
    for (const std::string& text : texts) {
        EXPECT_TRUE(is_valid_utf8(text)) << text;
        EXPECT_EQ(to_valid_utf8(text), text);
    }
}

TEST(Text, ReplacesBytesThatAreNotUtf8) {
    const std::vector<std::pair<std::string, std::string>> cases = {
        {"\xff", "?"},
        {"a\x80z", "a?z"},                  // A continuation byte on its own
        {"\xc3", "?"},                      // Cut short
        {"\xe2\x82z", "??z"},               // Cut short
        {"\xc0\xaf", "??"},                 // Overlong
        {"\xe0\x80\x80", "???"},            // Overlong
        {"\xed\xa0\x80", "???"},            // A surrogate
        {"\xf4\x90\x80\x80", "????"},       // Above U+10FFFF
        {"caf\xe9 \xc3\xa9", "caf? \xc3\xa9"},  // Latin-1 next to UTF-8
    };
    for (const auto& [text, expected] : cases) {
        EXPECT_FALSE(is_valid_utf8(text)) << expected;
        EXPECT_EQ(to_valid_utf8(text), expected);
    }
}

}  // namespace
