// thememanager/update.hpp
// C++17 / Auto-update check, PKG download, PayLoader ELF dispatch & request writer / PS4 + Host
#pragma once

#include <atomic>
#include <string>

namespace smkd::tm {

struct ThemeUpdateInfo {
    bool ok = false;
    std::string version;
    std::string pkgName;
    std::string sha256;
    std::string url;
    std::string error;
};

constexpr const char* kThemeAppVersion       = "01.04";
constexpr const char* kThemeTitleId          = "SMKD00005";
constexpr const char* kGithubThemeVerUrl     = "https://raw.githubusercontent.com/BlowGuardian/SmackdLibrary/main/themes_version.txt";
constexpr const char* kFallbackThemeVerUrl   = "https://1405.smackd.xyz/themes_version.txt";
constexpr const char* kUpdateReqPath         = "/data/SmackdThemes/update_req.txt";
constexpr const char* kUpdateAckPath         = "/data/SmackdThemes/update_ack.txt";

bool ParseThemeUpdateFile(const std::string& text, ThemeUpdateInfo& out);
bool IsNewerThemeVersion(const std::string& remote, const std::string& current);
bool WriteUpdateRequestFile(const std::string& reqPath, int pid, uint32_t userId,
                            const std::string& titleId, const std::string& pkgPath, int delayMs);

void EnsureUpdateNetInit();
ThemeUpdateInfo FetchThemeUpdateInfo();
bool DownloadThemeUpdatePkg(const std::string& url, const std::string& partPath, std::atomic<int>& percentOut);

// Sends preloaded updater.elf to GoldHEN PayLoader (127.0.0.1:9090) and waits up to 2.5s for update_ack.txt (ok=1).
bool DispatchUpdaterPayload(const std::string& updaterElfBytes, const std::string& ackPath, std::string& outErr);
uint32_t ResolveForegroundUserId();

} // namespace smkd::tm
