#include "ens/log.hpp"

#include <cstdio>
#include <mutex>

namespace ens {

namespace {

LogSink g_sink;
std::mutex g_mutex;

const char* LevelName(LogLevel level) {
    switch (level) {
        case LogLevel::Info:
            return "[INFO] ";
        case LogLevel::Warning:
            return "[WARN] ";
        case LogLevel::Error:
            return "[ERROR] ";
    }
    return "";
}

}  // namespace

void SetLogSink(LogSink sink) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_sink = std::move(sink);
}

void Log(LogLevel level, const std::string& message) {
    LogSink sink;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        sink = g_sink;
    }
    if (sink) {
        sink(level, message);
        return;
    }
    std::fprintf(stderr, "%s%s\n", LevelName(level), message.c_str());
    std::fflush(stderr);
}

void LogInfo(const std::string& message) { Log(LogLevel::Info, message); }
void LogWarning(const std::string& message) { Log(LogLevel::Warning, message); }
void LogError(const std::string& message) { Log(LogLevel::Error, message); }

void LogCaught(const std::exception& e) { Log(LogLevel::Error, std::string("[caught] ") + e.what()); }

}  // namespace ens
