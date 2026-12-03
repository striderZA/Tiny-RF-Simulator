#include "settings_store.h"

#include "logging_core.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

// True for a line whose first non-space character opens a comment.
bool isCommentLine(const std::string &line) {
    const auto first = line.find_first_not_of(" \t");
    return first != std::string::npos && (line[first] == ';' || line[first] == '#');
}

bool isBlankLine(const std::string &line) {
    return line.find_first_not_of(" \t\r") == std::string::npos;
}

std::string trim(const std::string &s) {
    const auto first = s.find_first_not_of(" \t\r");
    if (first == std::string::npos)
        return {};
    const auto last = s.find_last_not_of(" \t\r");
    return s.substr(first, last - first + 1);
}

// Strips one trailing CR so Windows files round-trip through POSIX readers.
std::string stripCr(const std::string &s) {
    if (!s.empty() && s.back() == '\r')
        return s.substr(0, s.size() - 1);
    return s;
}

} // namespace

bool SettingsStore::readAll(
    std::map<std::pair<std::string, std::string>, std::string> &values) const {
    std::error_code ec;
    if (!std::filesystem::exists(m_path, ec)) {
        if (ec)
            LOG_WARN("SettingsStore: cannot stat %s (%s).", m_path.string().c_str(),
                     ec.message().c_str());
        return true; // missing file = defaults, not an error
    }

    std::ifstream file(m_path, std::ios::binary);
    if (!file) {
        LOG_WARN("SettingsStore: cannot open %s; using defaults.", m_path.string().c_str());
        return false;
    }

    std::string section;
    std::string line;
    while (std::getline(file, line)) {
        line = stripCr(line);
        if (isBlankLine(line) || isCommentLine(line))
            continue;
        if (line.front() == '[') {
            const auto end = line.find(']');
            if (end != std::string::npos)
                section = trim(line.substr(1, end - 1));
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos)
            continue; // tolerated: ignored, no warning per line
        const std::string key = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));
        if (!key.empty())
            values[{section, key}] = value;
    }
    return true;
}

void SettingsStore::save(const char *section, const char *key, const char *value) {
    if (section == nullptr || key == nullptr || value == nullptr)
        return;

    // Rewrite unconditionally (WritePrivateProfileString semantics): update
    // known entries in place, append new keys to their section, and preserve
    // comments, blank lines, and unparseable lines verbatim. Unknown sections
    // and keys are kept because every line is re-emitted except the one key
    // being written.
    // The read must be closed before the rename: the publish replaces the
    // very file `in` holds open, and Windows fails that with a sharing
    // violation. The rewrite below therefore runs in a block that ends
    // before the publish; the serialized text is hoisted out through `text`.
    std::string text;
    {
        std::ifstream in(m_path, std::ios::binary);
        std::ostringstream out;
        bool wrote_key = false;
        std::string current_section;
        bool have_section = false;
        std::string line;
        if (in) {
            while (std::getline(in, line)) {
                const bool had_cr = !line.empty() && line.back() == '\r';
                const std::string content = stripCr(line);
                const std::string trimmed = trim(content);
                const auto close = trimmed.find(']');
                if (content.size() >= 2 && content.front() == '[' && close != std::string::npos) {
                    // Close the target section before opening a later one.
                    if (have_section && current_section == section && !wrote_key) {
                        out << key << "=" << value << "\n";
                        wrote_key = true;
                    }
                    have_section = true;
                    current_section = trim(trimmed.substr(1, close - 1));
                    out << content << (had_cr ? "\r\n" : "\n");
                    continue;
                }
                const auto eq = content.find('=');
                if (!have_section || eq == std::string::npos || current_section != section ||
                    wrote_key || trim(content.substr(0, eq)) != key) {
                    out << content << (had_cr ? "\r\n" : "\n");
                    continue;
                }
                out << key << "=" << value << (had_cr ? "\r\n" : "\n");
                wrote_key = true;
            }
        }

        // Append when the section never closed before EOF (last section, or the
        // only section) or is new.
        if (!wrote_key) {
            if (have_section && current_section == section) {
                out << key << "=" << value << "\n";
            } else {
                out << "[" << section << "]\n" << key << "=" << value << "\n";
            }
        }
        text = out.str();
    }

    // Atomic publish: write a sibling temp file, then rename over the target.
    std::filesystem::path temp = m_path;
    temp += ".tmp";
    {
        std::error_code ec;
        std::filesystem::create_directories(m_path.parent_path(), ec);
        if (ec)
            LOG_WARN("SettingsStore: cannot create directory for %s (%s).", m_path.string().c_str(),
                     ec.message().c_str());
    }
#ifdef _WIN32
    {
        HANDLE handle = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            LOG_WARN("SettingsStore: cannot create temp file for %s.", m_path.string().c_str());
            return;
        }
        DWORD written = 0;
        BOOL ok =
            WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
        CloseHandle(handle);
        if (!ok || written != text.size()) {
            LOG_WARN("SettingsStore: cannot write temp file for %s.", m_path.string().c_str());
            std::error_code ec;
            std::filesystem::remove(temp, ec);
            return;
        }
    }
#else
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        if (!file) {
            LOG_WARN("SettingsStore: cannot create temp file for %s.", m_path.string().c_str());
            return;
        }
        file << text;
        file.close();
        if (!file) {
            LOG_WARN("SettingsStore: cannot write temp file for %s.", m_path.string().c_str());
            std::error_code ec;
            std::filesystem::remove(temp, ec);
            return;
        }
    }
#endif

    std::error_code ec;
#ifdef _WIN32
    // std::filesystem::rename does not replace an existing file on Windows.
    if (!MoveFileExW(temp.c_str(), m_path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        LOG_WARN("SettingsStore: cannot publish %s (error %lu).", m_path.string().c_str(),
                 GetLastError());
        std::filesystem::remove(temp, ec);
        return;
    }
#else
    std::filesystem::rename(temp, m_path, ec);
    if (ec) {
        LOG_WARN("SettingsStore: cannot publish %s (%s).", m_path.string().c_str(),
                 ec.message().c_str());
        std::filesystem::remove(temp, ec);
    }
#endif
}

std::string SettingsStore::load(const char *section, const char *key,
                                const char *default_val) const {
    if (section == nullptr || key == nullptr)
        return default_val == nullptr ? std::string{} : std::string(default_val);

    std::map<std::pair<std::string, std::string>, std::string> values;
    readAll(values);
    const auto it = values.find({section, key});
    if (it != values.end())
        return it->second;
    return default_val == nullptr ? std::string{} : std::string(default_val);
}

std::filesystem::path SettingsStore::defaultPath() {
#ifdef _WIN32
    const char *appdata = std::getenv("APPDATA");
    if (appdata && *appdata)
        return std::filesystem::path(appdata) / "rf-sim" / "settings.ini";
    return std::filesystem::path("settings.ini");
#elif defined(__APPLE__)
    const char *home = std::getenv("HOME");
    if (home && *home)
        return std::filesystem::path(home) / "Library" / "Application Support" / "rf-sim" /
               "settings.ini";
    return std::filesystem::path("settings.ini");
#else
    const char *xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg)
        return std::filesystem::path(xdg) / "rf-sim" / "settings.ini";
    const char *home = std::getenv("HOME");
    if (home && *home)
        return std::filesystem::path(home) / ".config" / "rf-sim" / "settings.ini";
    return std::filesystem::path("settings.ini");
#endif
}
