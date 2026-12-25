// src/self_update.hpp
// C++17 / Startup GitHub self-update check, verified PKG download, and BGFT registration / PS4 + Host / SmackdLibrary target
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace smkd {

constexpr const char* kLibraryVersion = "01.00";
constexpr const char* kLibraryGithubVersionUrl =
    "https://raw.githubusercontent.com/BlowGuardian/SmackdLibrary/main/library_version.txt";
constexpr const char* kLibraryMirrorVersionUrl =
    "https://1405.smackd.xyz/library_version.txt";
constexpr const char* kLibraryGithubBaseUrl =
    "https://raw.githubusercontent.com/BlowGuardian/SmackdLibrary/main/";
constexpr const char* kLibraryMirrorBaseUrl =
    "https://1405.smackd.xyz/";

struct LibraryUpdateInfo {
    bool ok = false;
    std::string version;
    std::string pkgName;
    std::string sha256;
    std::string url;
    std::string error;
};

bool ParseLibraryUpdateManifest(const std::string& text,
                                const std::string& defaultBaseUrl,
                                LibraryUpdateInfo& out);

bool IsLibraryVersionNewer(const std::string& remote, const std::string& current);

class SelfUpdateManager {
public:
    SelfUpdateManager() = default;
    ~SelfUpdateManager();

    SelfUpdateManager(const SelfUpdateManager&) = delete;
    SelfUpdateManager& operator=(const SelfUpdateManager&) = delete;

    void StartCheck(const std::string& currentVersion,
                    const std::string& cacheDir,
                    const std::string& downloadDir,
                    const std::string& caFile,
                    bool bgftAvailable);

    bool PollToast(std::string& outMsg, uint32_t& outColor);

private:
    void SetToast(const std::string& msg, uint32_t color);

    std::atomic<bool> pauseFlag_{false};
    std::atomic<bool> cancelFlag_{false};
    std::mutex mutex_;
    std::string pendingMsg_;
    uint32_t pendingColor_ = 0;
    bool hasPending_ = false;
    std::thread worker_;
};

} // namespace smkd