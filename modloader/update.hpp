// modloader/update.hpp
// C++17 / App update check + PKG download helpers / PS4 + Host
#pragma once

#include <atomic>
#include <string>

namespace smkd::ml {

struct UpdateInfo {
    bool ok = false;
    std::string version;  // "01.23"
    std::string pkgName;  // "SmackdModLoader_v01.23.pkg"
    std::string sha256;   // 64 hex chars
    std::string url;      // full PKG URL
    std::string error;
};

constexpr const char* kUpdateBaseUrl = "https://1405.smackd.xyz/";
constexpr const char* kUpdateVersionUrl = "https://1405.smackd.xyz/modloader_version.txt";

// Version file format (3 lines):
//   01.23
//   SmackdModLoader_v01.23.pkg
//   <sha256>
bool ParseUpdateFile(const std::string& text, UpdateInfo& out);
bool IsNewerVersion(const std::string& remote, const std::string& current);

// Network helpers (PS4 build only, uses libcurl in update.cpp).
UpdateInfo FetchUpdateInfo();
bool DownloadUpdatePkg(const std::string& url, const std::string& partPath, std::atomic<int>& percentOut);

} // namespace smkd::ml
