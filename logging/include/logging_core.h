#pragma once

#include <chrono>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

class ScopedLogCapture;

enum class Level { Info, Warn, Error };

struct LogEntry {
    std::string timestamp;
    Level level;
    std::string message;
};

class LoggerCore {
  public:
    void add(Level level, const std::string &msg);
    void addFormatted(Level level, const char *fmt, ...);
    void clear();
    const std::vector<LogEntry> &entries() const { return m_entries; }

    static LoggerCore &instance(); // global singleton
    friend class ScopedLogCapture;

  private:
    LoggerCore() = default;

    std::vector<LogEntry> m_entries;
    mutable std::mutex m_mutex;

    std::string getTimestamp() const;
};

// Captures warning/error messages emitted on the current thread without removing
// them from the shared log. Nested captures receive the same diagnostics.
class ScopedLogCapture {
  public:
    ScopedLogCapture();
    ~ScopedLogCapture();
    ScopedLogCapture(const ScopedLogCapture &) = delete;
    ScopedLogCapture &operator=(const ScopedLogCapture &) = delete;

    const std::string &lastDiagnostic() const { return m_last_diagnostic; }

  private:
    friend class LoggerCore;
    static thread_local ScopedLogCapture *s_current;
    ScopedLogCapture *m_previous = nullptr;
    std::string m_last_diagnostic;
};

// Convenience macros

#define LOG_INFO(fmt, ...) LoggerCore::instance().addFormatted(Level::Info, fmt, ##__VA_ARGS__)
#define LOG_WARN(fmt, ...) LoggerCore::instance().addFormatted(Level::Warn, fmt, ##__VA_ARGS__)
#define LOG_ERROR(fmt, ...) LoggerCore::instance().addFormatted(Level::Error, fmt, ##__VA_ARGS__)
