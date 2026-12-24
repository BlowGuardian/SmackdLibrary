// src/log.hpp
// C++17 / Buffered & file diagnostics logger / PS4 + Host runtime / SmackdLibrary target
#pragma once

#include <string>

namespace smkd {

enum class LogLevel {
    Info,
    Warn,
    Error
};

void LogInit();
void LogEnableFile(const std::string& path);
void LogMessage(LogLevel level, const char* fmt, ...);
void LogFlush();
void LogClose();
std::string LogLastError();

} // namespace smkd
