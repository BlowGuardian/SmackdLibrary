// src/log.cpp
// C++17 / Buffered & file diagnostics logger / PS4 + Host runtime / SmackdLibrary target
#include "log.hpp"

#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <vector>

#ifdef __ORBIS__
#include <orbis/libkernel.h>
#endif

namespace smkd {
namespace {

std::mutex g_logMutex;
FILE* g_logFile = nullptr;
std::string g_logPath;
std::vector<std::string> g_pendingLines;
std::string g_lastError;

const char* LevelTag(LogLevel level) {
    switch (level) {
        case LogLevel::Info: return "INFO";
        case LogLevel::Warn: return "WARN";
        case LogLevel::Error: return "ERR ";
    }
    return "INFO";
}

void WriteLineLocked(const std::string& line) {
    std::fprintf(stderr, "%s\n", line.c_str());
#ifdef __ORBIS__
    sceKernelDebugOutText(0, (line + "\n").c_str());
#endif
    if (g_logFile) {
        std::fwrite(line.data(), 1, line.size(), g_logFile);
        std::fputc('\n', g_logFile);
        std::fflush(g_logFile);
    } else if (g_pendingLines.size() < 256) {
        g_pendingLines.push_back(line);
    }
}

} // namespace

void LogInit() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_pendingLines.clear();
    g_lastError.clear();
}

void LogEnableFile(const std::string& path) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile) {
        std::fclose(g_logFile);
        g_logFile = nullptr;
    }
    g_logPath = path;
    g_logFile = std::fopen(path.c_str(), "a");
    if (!g_logFile) {
        return;
    }
    for (const auto& line : g_pendingLines) {
        std::fwrite(line.data(), 1, line.size(), g_logFile);
        std::fputc('\n', g_logFile);
    }
    g_pendingLines.clear();
    std::fflush(g_logFile);
}

void LogMessage(LogLevel level, const char* fmt, ...) {
    char msg[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    std::time_t now = std::time(nullptr);
    std::tm tmNow{};
#ifdef _WIN32
    localtime_s(&tmNow, &now);
#else
    localtime_r(&now, &tmNow);
#endif
    char stamp[32];
    std::snprintf(stamp, sizeof(stamp), "%02d:%02d:%02d", tmNow.tm_hour, tmNow.tm_min, tmNow.tm_sec);

    std::string line = std::string("[") + stamp + "][" + LevelTag(level) + "] " + msg;

    std::lock_guard<std::mutex> lock(g_logMutex);
    if (level == LogLevel::Error) {
        g_lastError = msg;
    }
    WriteLineLocked(line);
}

void LogFlush() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile) {
        std::fflush(g_logFile);
    }
}

void LogClose() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile) {
        std::fflush(g_logFile);
        std::fclose(g_logFile);
        g_logFile = nullptr;
    }
}

std::string LogLastError() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    return g_lastError;
}

} // namespace smkd
