#include "stats.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using hammer::json_escape;

TEST_CASE("plain text passes through json escaping unchanged") {
  REQUIRE(json_escape("") == "");
  REQUIRE(json_escape("http://localhost:8080/api") == "http://localhost:8080/api");
  REQUIRE(json_escape("Accept: */*") == "Accept: */*");
}

TEST_CASE("quotes and backslashes are escaped") {
  REQUIRE(json_escape("he said \"hi\"") == "he said \\\"hi\\\"");
  REQUIRE(json_escape("back\\slash") == "back\\\\slash");
  REQUIRE(json_escape("\\") == "\\\\");
  REQUIRE(json_escape("\"") == "\\\"");
}

TEST_CASE("the named control characters use their short escapes") {
  REQUIRE(json_escape("\n") == "\\n");
  REQUIRE(json_escape("\r") == "\\r");
  REQUIRE(json_escape("\t") == "\\t");
  REQUIRE(json_escape("\b") == "\\b");
  REQUIRE(json_escape("\f") == "\\f");
  REQUIRE(json_escape("a\r\nb") == "a\\r\\nb");
}

TEST_CASE("other control characters become unicode escapes") {
  REQUIRE(json_escape(std::string(1, '\0')) == "\\u0000");
  REQUIRE(json_escape("\x01") == "\\u0001");
  REQUIRE(json_escape("\x1f") == "\\u001f");
  REQUIRE(json_escape("\x7f") == "\x7f");
}

TEST_CASE("utf-8 bytes are left alone") {
  const std::string snowman = "\xE2\x98\x83";
  REQUIRE(json_escape(snowman) == snowman);
}

TEST_CASE("a header carrying every awkward character survives") {
  const std::string header = "X-Weird: \"a\\b\"\tc\nd";
  REQUIRE(json_escape(header) == "X-Weird: \\\"a\\\\b\\\"\\tc\\nd");
}
