#include "core/Logger.h"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <iostream>

namespace camscreen {

Logger& Logger::Instance() {
    static Logger inst;
    return inst;
}

Logger::~Logger() {
    Shutdown();
}

void Logger::Initialize(const std::filesystem::path& logFilePath) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_file.is_open()) {
        m_file.close();
    }
    try {
        if (logFilePath.has_parent_path()) {
            std::filesystem::create_directories(logFilePath.parent_path());
        }
        m_file.open(logFilePath, std::ios::out | std::ios::trunc);
    } catch (...) {
    }
}

void Logger::Shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_file.is_open()) {
        m_file.flush();
        m_file.close();
    }
}

static const char* LevelTag(LogLevel level) {
    switch (level) {
        case LogLevel::Debug: return "DBG";
        case LogLevel::Info:  return "INF";
        case LogLevel::Warn:  return "WRN";
        case LogLevel::Error: return "ERR";
    }
    return "INF";
}

void Logger::Log(LogLevel level, std::string_view message) {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto ms  = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;
    const std::time_t tt = system_clock::to_time_t(now);
    std::tm tmBuf{};
#ifdef _WIN32
    localtime_s(&tmBuf, &tt);
#else
    localtime_r(&tt, &tmBuf);
#endif

    char tsBuf[32];
    std::snprintf(tsBuf, sizeof(tsBuf), "%02d:%02d:%02d.%03lld",
                  tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec,
                  static_cast<long long>(ms.count()));

    std::string line;
    line.reserve(message.size() + 32);
    line.append("[");
    line.append(tsBuf);
    line.append("] [");
    line.append(LevelTag(level));
    line.append("] ");
    line.append(message);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_file.is_open()) {
            m_file << line << '\n';
            m_file.flush();
        }
        m_recent.push_back(LogEntry{level, tsBuf, std::string(message)});
        if (m_recent.size() > kMaxRecent) {
            m_recent.pop_front();
        }
    }

#ifndef _WIN32
    if (level >= LogLevel::Warn) {
        std::cerr << line << '\n';
    }
#endif
}

void Logger::Logf(LogLevel level, const char* fmt, ...) {
    char stackBuf[1024];
    va_list args;
    va_start(args, fmt);
    va_list argsCopy;
    va_copy(argsCopy, args);
    int len = std::vsnprintf(stackBuf, sizeof(stackBuf), fmt, args);
    va_end(args);

    if (len < 0) {
        va_end(argsCopy);
        return;
    }
    if (static_cast<size_t>(len) < sizeof(stackBuf)) {
        va_end(argsCopy);
        Log(level, std::string_view(stackBuf, static_cast<size_t>(len)));
    } else {
        std::string heapBuf(static_cast<size_t>(len) + 1, '\0');
        std::vsnprintf(heapBuf.data(), heapBuf.size(), fmt, argsCopy);
        va_end(argsCopy);
        Log(level, std::string_view(heapBuf.data(), static_cast<size_t>(len)));
    }
}

std::vector<LogEntry> Logger::GetRecentEntries(size_t maxCount) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    size_t count = std::min(maxCount, m_recent.size());
    std::vector<LogEntry> out;
    out.reserve(count);
    auto it = m_recent.end() - static_cast<ptrdiff_t>(count);
    for (; it != m_recent.end(); ++it) {
        out.push_back(*it);
    }
    return out;
}

} // namespace camscreen
