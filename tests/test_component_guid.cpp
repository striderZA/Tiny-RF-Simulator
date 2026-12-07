// TRS-69: stable per-component GUIDs. Tests the shared helper in
// common/component_guid.h: generation shape/uniqueness, the sanitation gate,
// and the deterministic live-circuit fallback.
#include "component_guid.h"

#include <catch2/catch_test_macros.hpp>
#include <set>
#include <string>

TEST_CASE("generate() emits distinct canonical 8-4-4-4-12 lowercase hex GUIDs",
          "[component_guid]") {
    std::set<std::string> seen;
    for (int i = 0; i < 1000; ++i) {
        const std::string guid = simulator::component_guid::generate();
        REQUIRE(guid.size() == 36);
        // Shape: hex groups separated by dashes at 8, 13, 18, 23.
        static const std::string hex = "0123456789abcdef";
        for (std::size_t pos = 0; pos < guid.size(); ++pos) {
            if (pos == 8 || pos == 13 || pos == 18 || pos == 23)
                REQUIRE(guid[pos] == '-');
            else
                REQUIRE(hex.find(guid[pos]) != std::string::npos);
        }
        REQUIRE(seen.insert(guid).second); // all distinct
    }
}

TEST_CASE("isStable() rejects empty, whitespace, control, and brace characters",
          "[component_guid]") {
    CHECK(simulator::component_guid::isStable(simulator::component_guid::generate()));
    CHECK(simulator::component_guid::isStable("3f2b1a90-1234-4a5b-8c6d-0e1f2a3b4c5d"));
    CHECK(simulator::component_guid::isStable("component-100-node-10001"));
    CHECK_FALSE(simulator::component_guid::isStable(""));
    CHECK_FALSE(simulator::component_guid::isStable("\tguid"));
    CHECK_FALSE(simulator::component_guid::isStable("guid\n"));
    CHECK_FALSE(simulator::component_guid::isStable("{some-guid}"));
    CHECK_FALSE(simulator::component_guid::isStable("has space inside"));
}

TEST_CASE("fallbackFor() derives a distinct stable string from the ids", "[component_guid]") {
    CHECK(simulator::component_guid::fallbackFor(100, 10001) == "component-100-node-10001");
    CHECK(simulator::component_guid::fallbackFor(100, 10001) ==
          simulator::component_guid::fallbackFor(100, 10001));
    CHECK(simulator::component_guid::fallbackFor(100, 10001) !=
          simulator::component_guid::fallbackFor(101, 10001));
    CHECK(simulator::component_guid::fallbackFor(100, 10001) !=
          simulator::component_guid::fallbackFor(100, 10002));
}
