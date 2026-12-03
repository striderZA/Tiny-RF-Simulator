#pragma once

#include <filesystem>
#include <map>
#include <string>

// Cross-platform INI settings store: the UTF-8 counterpart of SessionState,
// which stays a Windows-only wrapper around the profile API. SettingsStore
// reads and writes a small self-contained INI file (no new dependency) on
// every platform: sections `[name]`, `key=value`, `;` and `#` comments, and
// blank lines. A write rewrites the file atomically (temp file + rename),
// preserving every section, key, comment, and blank line it did not touch;
// keys set by save() are updated in place inside their section, and new keys
// are appended to the end of that section (creating it after the last
// existing section when absent).
//
// The file location is user-writable application configuration, not the
// exe-relative `app.ini` SessionState uses: %APPDATA%\rf-sim\settings.ini on
// Windows (falling back to `settings.ini` beside the executable when APPDATA
// is unset, matching SessionState's exe-relative default), and
// ${XDG_CONFIG_HOME:-$HOME/.config}/rf-sim/settings.ini on Linux,
// ~/Library/Application Support/rf-sim/settings.ini on macOS.
//
// A missing file reads as all defaults. A file that cannot be read or parsed
// yields defaults for the keys that cannot be read, with one logged warning.
// Values, sections, and keys are UTF-8 text; values may contain any byte
// except a line break, including `;` and `#` (only a leading character on a
// line starts a comment).
class SettingsStore {
  public:
    SettingsStore() : m_path(defaultPath()) {}
    explicit SettingsStore(std::filesystem::path path) : m_path(std::move(path)) {}

    void save(const char *section, const char *key, const char *value);
    std::string load(const char *section, const char *key, const char *default_val) const;
    bool loadBool(const char *section, const char *key, bool default_val) const {
        auto s = load(section, key, default_val ? "1" : "0");
        return s == "1";
    }
    void saveBool(const char *section, const char *key, bool val) {
        save(section, key, val ? "1" : "0");
    }

    static std::filesystem::path defaultPath();

  private:
    // Reads the file into (section, key) -> value, trimming whitespace around
    // the section name, key, and value. Returns false when the file cannot be
    // read (missing files are not an error and return true with no entries).
    bool readAll(std::map<std::pair<std::string, std::string>, std::string> &values) const;

    std::filesystem::path m_path;
};
