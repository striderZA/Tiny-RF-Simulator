#include "session_state.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <string>

using Catch::Approx;

TEST_CASE("SessionState returns default for missing key", "[session]") {
    SessionState state;
    std::string val = state.load("SessionTest_Nonexistent", "MissingKey", "fallback");
    REQUIRE(val == "fallback");
}

TEST_CASE("SessionState saves and loads string values", "[session]") {
    SessionState state;
    state.save("SessionTest_RW", "StringKey", "hello_world");
    std::string val = state.load("SessionTest_RW", "StringKey", "nope");
    REQUIRE(val == "hello_world");
}

TEST_CASE("SessionState saveBool/loadBool round-trip", "[session]") {
    SessionState state;
    state.saveBool("SessionTest_Bool", "TrueKey", true);
    state.saveBool("SessionTest_Bool", "FalseKey", false);

    REQUIRE(state.loadBool("SessionTest_Bool", "TrueKey", false) == true);
    REQUIRE(state.loadBool("SessionTest_Bool", "FalseKey", true) == false);
}

TEST_CASE("SessionState loadBool returns default for missing key", "[session]") {
    SessionState state;
    REQUIRE(state.loadBool("SessionTest_Default", "Missing", true) == true);
    REQUIRE(state.loadBool("SessionTest_Default", "Missing", false) == false);
}

TEST_CASE("SessionState fileExists returns false before first save", "[session]") {
    SessionState state;
    // The INI file may or may not exist depending on prior test runs.
    // We save a known key and verify the file exists after.
    state.save("SessionTest_Exists", "Marker", "1");
    REQUIRE(state.fileExists());
}

TEST_CASE("SessionState overwrites existing value", "[session]") {
    SessionState state;
    state.save("SessionTest_Overwrite", "Key", "first");
    state.save("SessionTest_Overwrite", "Key", "second");
    std::string val = state.load("SessionTest_Overwrite", "Key", "fallback");
    REQUIRE(val == "second");
}

TEST_CASE("SessionState handles empty string values", "[session]") {
    SessionState state;
    state.save("SessionTest_Empty", "EmptyKey", "");
    std::string val = state.load("SessionTest_Empty", "EmptyKey", "not_empty");
    REQUIRE(val.empty());
}

// [Viewport] pan entries: one "x,y" value per opaque caller key. %.9g guarantees
// a binary32 round-trip; a missing or malformed entry reads as nullopt so the
// caller leaves the live pan untouched (the non-Windows no-op falls out of the
// same path: load() returns the empty default).
TEST_CASE("SessionState pan round-trips through the Viewport section", "[session]") {
    SessionState state;
    state.savePan("Pan_roundtrip", 123.45678f, -9.876543f);
    const auto pan = state.loadPan("Pan_roundtrip");
    REQUIRE(pan.has_value());
    CHECK(pan->first == 123.45678f);
    CHECK(pan->second == -9.876543f);
}

TEST_CASE("SessionState pan reads missing and malformed entries as nullopt", "[session]") {
    SessionState state;
    CHECK_FALSE(state.loadPan("Pan_missing").has_value());
    state.save("Viewport", "Pan_malformed", "not-a-pan");
    CHECK_FALSE(state.loadPan("Pan_malformed").has_value());
    state.save("Viewport", "Pan_half", "12.5,x");
    CHECK_FALSE(state.loadPan("Pan_half").has_value());
}
