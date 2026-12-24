// src/system.hpp
// C++17 / PS4 sandbox escape, FW version, storage, and asset helpers / PS4 + Host / SmackdLibrary target
#pragma once

#include <cstdint>
#include <string>

namespace smkd {

struct SystemAssets {
    std::string fontData;
    std::string splashPng;
    std::string placeholderCoverPng;
    std::string caBundlePem;
};

bool PreloadAppAssets(const std::string& appRoot, SystemAssets& outAssets);
bool EnsureDirectoryTree(const std::string& path);
bool FileExists(const std::string& path);
bool ReadWholeFile(const std::string& path, std::string& out);
bool WriteWholeFile(const std::string& path, const std::string& data);

bool EscapeSandbox();
void RestoreSandbox();
bool IsSandboxEscaped();

std::string GetFirmwareString();
double GetFirmwareNumber();
uint64_t GetFreeSpaceBytes(const std::string& path);
uint64_t GetTotalSpaceBytes(const std::string& path);

void SendSystemNotification(const std::string& message);
[[noreturn]] void ExitApplication(int code);

} // namespace smkd
