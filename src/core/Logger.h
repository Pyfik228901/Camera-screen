#pragma once

#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace camscreen {

enum class LogLevel : uint8_t {
    Debug = 0,
    Info  = 1,
    Warn  = 2,
    Error = 3
};

struct LogEntry {
    LogLevel    level;
    std::string timestamp;
    std::string message;
};

class Logger {
public:
    static Logger& Instance();

    void Initialize(const std::filesystem::path& logFilePath);
    void Shutdown();

    void Log(LogLevel level, std::string_view message);
    void Logf(LogLevel level, const char* fmt, ...);

    std::vector<LogEntry> GetRecentEntries(size_t maxCount = 100) const;

private:
    Logger() = default;
    ~Logger();

    mutable std::mutex m_mutex;
    std::ofstream m_file;
    std::deque<LogEntry> m_recent;
    static constexpr size_t kMaxRecent = 512;
};

#define CSLOG_DEBUG(...) ::camscreen::Logger::Instance().Logf(::camscreen::LogLevel::Debug, __VA_ARGS__)
#define CSLOG_INFO(...)  ::camscreen::Logger::Instance().Logf(::camscreen::LogLevel::Info,  __VA_ARGS__)
#define CSLOG_WARN(...)  ::camscreen::Logger::Instance().Logf(::camscreen::LogLevel::Warn,  __VA_ARGS__)
#define CSLOG_ERROR(...) ::camscreen::Logger::Instance().Logf(::camscreen::LogLevel::Error, __VA_ARGS__)

} // namespace camscreen
