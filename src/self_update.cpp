// src/self_update.cpp
// C++17 / Startup GitHub self-update check, verified PKG download, and BGFT registration / PS4 + Host / SmackdLibrary target
#include "self_update.hpp"
#include "downloader.hpp"
#include "http.hpp"
#include "installer.hpp"
#include "log.hpp"
#include "sources.hpp"
#include "system.hpp"
#include "theme.hpp"

#include <cctype>
#include <cstdio>
#include <vector>

namespace smkd {
namespace {

std::string TrimCopy(const std::string& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string LowerHexCopy(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

bool IsValidSha256Hex(const std::string& s) {
    if (s.size() != 64) return false;
    for (char ch : s) {
        if (!std::isxdigit(static_cast<unsigned char>(ch))) return false;
    }
    return true;
}

bool IsSafePkgFileName(const std::string& s) {
    if (s.size() < 5 || s.find('/') != std::string::npos || s.find('\\') != std::string::npos ||
        s.find("..") != std::string::npos) {
        return false;
    }
    const std::string tail = LowerHexCopy(s.substr(s.size() - 4));
    return tail == ".pkg";
}

std::vector<int> ParseVersionParts(const std::string& v) {
    std::vector<int> parts;
    size_t i = 0;
    while (i < v.size() && !std::isdigit(static_cast<unsigned char>(v[i]))) ++i;
    while (i < v.size()) {
        int val = 0;
        bool any = false;
        while (i < v.size() && std::isdigit(static_cast<unsigned char>(v[i]))) {
            val = val * 10 + (v[i] - '0');
            any = true;
            ++i;
        }
        if (any) parts.push_back(val);
        while (i < v.size() && !std::isdigit(static_cast<unsigned char>(v[i]))) ++i;
    }
    return parts;
}

} // namespace

bool ParseLibraryUpdateManifest(const std::string& text,
                                const std::string& defaultBaseUrl,
                                LibraryUpdateInfo& out) {
    out = LibraryUpdateInfo{};
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos <= text.size()) {
        const size_t nl = text.find('\n', pos);
        std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        line = TrimCopy(line);
        if (!line.empty()) lines.push_back(std::move(line));
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }

    if (lines.size() < 3) {
        out.error = "Invalid version manifest (expected version, pkg, sha256)";
        return false;
    }
    if (ParseVersionParts(lines[0]).empty()) {
        out.error = "Invalid version string";
        return false;
    }
    if (!IsSafePkgFileName(lines[1])) {
        out.error = "Invalid package filename";
        return false;
    }
    const std::string sha = LowerHexCopy(lines[2]);
    if (!IsValidSha256Hex(sha)) {
        out.error = "Invalid sha256 in manifest";
        return false;
    }

    out.version = lines[0];
    out.pkgName = lines[1];
    out.sha256 = sha;
    if (lines.size() >= 4 &&
        (lines[3].rfind("https://", 0) == 0 || lines[3].rfind("http://", 0) == 0)) {
        out.url = lines[3];
    } else {
        out.url = defaultBaseUrl + out.pkgName;
    }
    out.ok = true;
    return true;
}

bool IsLibraryVersionNewer(const std::string& remote, const std::string& current) {
    const auto a = ParseVersionParts(remote);
    const auto b = ParseVersionParts(current);
    const size_t n = std::max(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        const int av = (i < a.size()) ? a[i] : 0;
        const int bv = (i < b.size()) ? b[i] : 0;
        if (av != bv) return av > bv;
    }
    return false;
}

SelfUpdateManager::~SelfUpdateManager() {
    cancelFlag_.store(true);
    if (worker_.joinable()) {
        worker_.join();
    }
}

void SelfUpdateManager::SetToast(const std::string& msg, uint32_t color) {
    std::lock_guard<std::mutex> lock(mutex_);
    pendingMsg_ = msg;
    pendingColor_ = color;
    hasPending_ = true;
}

bool SelfUpdateManager::PollToast(std::string& outMsg, uint32_t& outColor) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!hasPending_) return false;
    outMsg = std::move(pendingMsg_);
    outColor = pendingColor_;
    pendingMsg_.clear();
    hasPending_ = false;
    return true;
}

void SelfUpdateManager::StartCheck(const std::string& currentVersion,
                                   const std::string& cacheDir,
                                   const std::string& downloadDir,
                                   const std::string& caFile,
                                   bool bgftAvailable) {
    if (worker_.joinable()) {
        cancelFlag_.store(true);
        worker_.join();
    }
    cancelFlag_.store(false);
    pauseFlag_.store(false);

    worker_ = std::thread([this, currentVersion, cacheDir, downloadDir, caFile, bgftAvailable]() {
        CatalogSource ghSrc;
        ghSrc.id = "self-update-gh";
        ghSrc.url = kLibraryGithubVersionUrl;
        ClearSourceCache(cacheDir, ghSrc);

        LibraryUpdateInfo info;
        HttpFetchResult res = FetchSourceWithCache(ghSrc, cacheDir, caFile);
        if (cancelFlag_.load()) return;

        bool parsed = res.ok && ParseLibraryUpdateManifest(res.body, kLibraryGithubBaseUrl, info);
        if (!parsed) {
            CatalogSource mirSrc;
            mirSrc.id = "self-update-mirror";
            mirSrc.url = kLibraryMirrorVersionUrl;
            ClearSourceCache(cacheDir, mirSrc);
            HttpFetchResult res2 = FetchSourceWithCache(mirSrc, cacheDir, caFile);
            if (cancelFlag_.load()) return;
            parsed = res2.ok && ParseLibraryUpdateManifest(res2.body, kLibraryMirrorBaseUrl, info);
        }

        if (!parsed) {
            LogMessage(LogLevel::Info, "SelfUpdate: manifest unavailable (%s)",
                       info.error.empty() ? res.error.c_str() : info.error.c_str());
            return;
        }

        if (!IsLibraryVersionNewer(info.version, currentVersion)) {
            LogMessage(LogLevel::Info, "SelfUpdate: SmackdLibrary v%s is up to date", currentVersion.c_str());
            return;
        }

        LogMessage(LogLevel::Info, "SelfUpdate: newer v%s found (%s)", info.version.c_str(), info.url.c_str());
        if (!bgftAvailable) {
            SetToast("SmackdLibrary v" + info.version + " available on GitHub (BGFT offline)",
                     theme::kStatusWarn);
            return;
        }

        SetToast("Updating SmackdLibrary to v" + info.version + "...", theme::kAccentSoft);

        std::string pkgDir = "/user/data/pkg";
#ifndef __ORBIS__
        pkgDir = downloadDir.empty() ? (cacheDir + "/pkg") : downloadDir;
#endif
        EnsureDirectoryTree(pkgDir);
        const std::string dstPath = pkgDir + "/" + info.pkgName;

        DownloadProgressInfo prog{};
        DownloadResult dl = DownloadFileWithResume(
            info.url, dstPath, info.sha256, caFile, 4, pauseFlag_, cancelFlag_, prog);
        if (cancelFlag_.load()) return;

        if (!dl.ok || !IsValidPkgMagic(dstPath)) {
            LogMessage(LogLevel::Warn, "SelfUpdate download/verify failed: %s", dl.errorMessage.c_str());
            SetToast("SmackdLibrary update download failed", theme::kStatusError);
            return;
        }

        const InstallRegisterResult reg = InstallerRegisterLocal(
            dstPath, "SmackdLibrary v" + info.version, "/app0/sce_sys/icon0.png");
        if (reg.ok) {
            LogMessage(LogLevel::Info, "SelfUpdate: queued v%s in PS4 Notifications (taskId=%d)",
                       info.version.c_str(), reg.taskId);
            SetToast("SmackdLibrary v" + info.version + " installing (check PS4 Notifications)",
                     theme::kStatusOk);
        } else {
            LogMessage(LogLevel::Warn, "SelfUpdate BGFT register failed: %s", reg.message.c_str());
            SetToast("Update saved to " + dstPath + " (" + reg.message + ")", theme::kStatusWarn);
        }
    });
}

} // namespace smkd