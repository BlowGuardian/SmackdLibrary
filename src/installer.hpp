// src/installer.hpp
// C++17 / PS4 BGFT & AppInstUtil wrapper, 0x80990033 local-download fallback, launch, and uninstall / PS4 + Host / SmackdLibrary target
#pragma once

#include "errors.hpp"
#include <cstdint>
#include <string>

namespace smkd {

constexpr int kBgftNotSupportedExtension = static_cast<int>(0x80990033u);

struct InstallPollInfo {
    bool active = false;
    bool completed = false;
    int percent = 0;
    int errorCode = 0;
    uint64_t transferred = 0;
    uint64_t length = 0;
};

struct InstallRegisterResult {
    bool ok = false;
    bool needsLocalDownload = false; // true ONLY when BGFT returns 0x80990033
    int taskId = -1;
    int rawCode = 0;
    ErrorCategory errorCat = ErrorCategory::None;
    std::string message;
};

// Startup check: resolves libSceBgft.sprx + libSceAppInstUtil.sprx and verifies GoldHEN/BGFT availability.
bool InstallerInit();
void InstallerShutdown();
bool InstallerIsAvailable();
std::string InstallerDisableReason();

bool IsValidPkgMagic(const std::string& path);
std::string ReadPkgContentId(const std::string& path);

// Free space via sceAppInstUtilGetFreeSize (falls back to platform _fstatfs / statvfs).
uint64_t InstallerGetFreeSize(const std::string& path);
uint64_t InstallerGetAppSize(const std::string& titleId);

// Primary path: sceBgftServiceIntDebugDownloadRegisterPkg (remote URL or local path).
// Only returns needsLocalDownload=true on 0x80990033 ("Not supported extension").
InstallRegisterResult InstallerRegisterRemote(const std::string& url,
                                              const std::string& name,
                                              const std::string& titleId,
                                              const std::string& iconPath);

InstallRegisterResult InstallerRegisterLocal(const std::string& localPkgPath,
                                             const std::string& name,
                                             const std::string& iconPath);

InstallPollInfo InstallerPollTask(int taskId);
bool InstallerLaunchTitle(const std::string& titleId, std::string& outError);
bool InstallerUninstallTitle(const std::string& titleId, std::string& outError);

} // namespace smkd
