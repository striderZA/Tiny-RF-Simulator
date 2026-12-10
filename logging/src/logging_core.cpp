#include "logging_core.h"
#include <cstdarg>
#include <cstdio>

thread_local ScopedLogCapture *ScopedLogCapture::s_current = nullptr;

ScopedLogCapture::ScopedLogCapture() : m_previous(s_current) { s_current = this; }

ScopedLogCapture::~ScopedLogCapture() { s_current = m_previous; }

LoggerCore &LoggerCore::instance() {
    static LoggerCore inst;
    return inst;
}

std::string LoggerCore::getTimestamp() const {
    auto now = std::chrono::system_clock::now();
    std::time_t now_time = std::chrono::system_clock::to_time_t(now);
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", std::localtime(&now_time));
    return buffer;
}

void LoggerCore::add(Level level, const std::string &msg) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_entries.push_back({getTimestamp(), level, msg});
    for (ScopedLogCapture *capture = ScopedLogCapture::s_current; capture;
         capture = capture->m_previous) {
        if (level == Level::Error && !capture->m_has_primary_error) {
            capture->m_primary_error = msg;
            capture->m_has_primary_error = true;
        } else if (level == Level::Warn) {
            capture->m_last_warning = msg;
        }
    }
}

void LoggerCore::addFormatted(Level level, const char *fmt, ...) {
    char buffer[1024];

    va_list args;
    va_start(args, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);

    add(level, std::string(buffer));
}

void LoggerCore::clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_entries.clear();
}
