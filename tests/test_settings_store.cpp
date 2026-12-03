#include "settings_store.h"

#include "test_temp_paths.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

fs::path tempIni(const std::string &name) {
    return test_temp_paths::kProcessTempRoot.root() / "settings_store" / name;
}

void writeFile(const fs::path &path, const std::string &content) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << content;
}

std::string readFile(const fs::path &path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

} // namespace

TEST_CASE("SettingsStore round-trips a value", "[settings_store]") {
    const fs::path path = tempIni("roundtrip.ini");
    writeFile(path, "[Library]\nTeamRoot=\n");

    SettingsStore store(path);
    REQUIRE(store.load("Library", "TeamRoot", "") == "");

    store.save("Library", "TeamRoot", R"(C:\team\library)");
    REQUIRE(store.load("Library", "TeamRoot", "") == R"(C:\team\library)");
    // Same file content minus nothing: the untouched key line stays.
    REQUIRE(readFile(path).find("TeamRoot=") != std::string::npos);
}

TEST_CASE("SettingsStore defaults on missing file and unknown keys", "[settings_store]") {
    const fs::path path = tempIni("missing.ini");
    std::error_code ec;
    fs::remove(path, ec);

    SettingsStore store(path);
    CHECK(store.load("A", "b", "fallback") == "fallback");
    CHECK(store.loadBool("A", "b", true));
    CHECK_FALSE(store.loadBool("A", "b", false));
    CHECK(store.load("A", "b", "") == "");
}

TEST_CASE("SettingsStore preserves unknown sections, keys, comments, and blanks",
          "[settings_store]") {
    const fs::path path = tempIni("preserve.ini");
    writeFile(path, "; leading comment\n"
                    "[Other]\n"
                    "kept=yes\n"
                    "\n"
                    "[Window]\n"
                    "# hash comment\n"
                    "size=42\n"
                    "  padded  =  spaced  \n");

    SettingsStore store(path);
    store.save("Window", "new_key", "v");
    store.save("Later", "k", "1");

    const std::string text = readFile(path);
    CHECK(text.find("; leading comment") != std::string::npos);
    CHECK(text.find("# hash comment") != std::string::npos);
    CHECK(text.find("[Other]") != std::string::npos);
    CHECK(text.find("kept=yes") != std::string::npos);
    CHECK(text.find("size=42") != std::string::npos);
    CHECK(store.load("Other", "kept", "") == "yes");
    CHECK(store.load("Window", "padded", "") == "spaced");
    CHECK(store.load("Window", "new_key", "") == "v");
    CHECK(store.load("Later", "k", "") == "1");
}

TEST_CASE("SettingsStore appends a new section after existing content", "[settings_store]") {
    const fs::path path = tempIni("append.ini");
    writeFile(path, "[A]\nx=1\n");

    SettingsStore store(path);
    store.save("B", "y", "2");
    CHECK(store.load("A", "x", "") == "1");
    CHECK(store.load("B", "y", "") == "2");
    CHECK(readFile(path) == "[A]\nx=1\n[B]\ny=2\n");
}

TEST_CASE("SettingsStore updates a key in place inside its section", "[settings_store]") {
    const fs::path path = tempIni("inplace.ini");
    writeFile(path, "[A]\nold=before\n[B]\nz=9\n");

    SettingsStore store(path);
    store.save("A", "old", "after");
    CHECK(store.load("A", "old", "") == "after");
    CHECK(store.load("B", "z", "") == "9");
    const std::string text = readFile(path);
    CHECK(text.find("old=after") < text.find("[B]"));
    CHECK(text.find("before") == std::string::npos);
}

TEST_CASE("SettingsStore round-trips UTF-8 section, key, and value", "[settings_store]") {
    const fs::path path = tempIni("utf8.ini");

    SettingsStore store(path);
    store.save("\xC3\xA9"
               "ction",
               "cl\xC3\xA9", "caf\xC3\xA9");
    CHECK(store.load("\xC3\xA9"
                     "ction",
                     "cl\xC3\xA9", "") == "caf\xC3\xA9");
}

TEST_CASE("SettingsStore recovers from a corrupt file", "[settings_store]") {
    const fs::path path = tempIni("corrupt.ini");
    writeFile(path, "\xFF\xFE not utf8 at all ][[ = = \n"
                    "[S\nbroken\n");

    SettingsStore store(path);
    CHECK(store.load("S", "broken", "default") == "default");
    // A save over the corrupt file produces a parseable file again.
    store.save("S", "fixed", "yes");
    CHECK(store.load("S", "fixed", "") == "yes");
}

TEST_CASE("SettingsStore save writes atomically and leaves no temp file", "[settings_store]") {
    const fs::path path = tempIni("atomic.ini");
    writeFile(path, "[A]\nx=1\n");

    SettingsStore store(path);
    store.save("A", "x", "2");
    REQUIRE(store.load("A", "x", "") == "2");
    CHECK_FALSE(fs::exists(fs::path(path.string() + ".tmp")));
    // The file is the published one, not a temp leftover with another name.
    CHECK(readFile(path).find("x=2") != std::string::npos);
}

TEST_CASE("SettingsStore defaultPath resolves per platform environment", "[settings_store]") {
#ifdef _WIN32
    const char *appdata = std::getenv("APPDATA");
    if (appdata && *appdata) {
        CHECK(SettingsStore::defaultPath() == fs::path(appdata) / "rf-sim" / "settings.ini");
    }
    _putenv("APPDATA=");
    CHECK(SettingsStore::defaultPath() == fs::path("settings.ini"));
    _putenv("APPDATA=C:\\Users\\u086578\\AppData\\Roaming");
#else
    const char *xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) {
        CHECK(SettingsStore::defaultPath() == fs::path(xdg) / "rf-sim" / "settings.ini");
    }
    unsetenv("XDG_CONFIG_HOME");
    const char *home = std::getenv("HOME");
    if (home && *home) {
        CHECK(SettingsStore::defaultPath() ==
              fs::path(home) / ".config" / "rf-sim" / "settings.ini");
    }
#endif
}
