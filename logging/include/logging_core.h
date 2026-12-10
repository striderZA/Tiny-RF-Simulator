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

// Captures warning/error messages on the current thread without removing them from the log.
// The first error is primary; when no error occurs, lastDiagnostic() returns the latest warning.
class ScopedLogCapture {
  public:
    ScopedLogCapture();
    ~ScopedLogCapture();
    ScopedLogCapture(const ScopedLogCapture &) = delete;
    ScopedLogCapture &operator=(const ScopedLogCapture &) = delete;

    const std::string &lastDiagnostic() const {
        return m_has_primary_error ? m_primary_error : m_last_warning;
    }

  private:
    friend class LoggerCore;
    static thread_local ScopedLogCapture *s_current;
    ScopedLogCapture *m_previous = nullptr;
    bool m_has_primary_error = false;
    std::string m_primary_error;
    std::string m_last_warning;
};

// Convenience macros

#define LOG_INFO(fmt, ...) LoggerCore::instance().addFormatted(Level::Info, fmt, ##__VA_ARGS__)
#define LOG_WARN(fmt, ...) LoggerCore::instance().addFormatted(Level::Warn, fmt, ##__VA_ARGS__)
#define LOG_ERROR(fmt, ...) LoggerCore::instance().addFormatted(Level::Error, fmt, ##__VA_ARGS__)
