// src/installer.cpp
// C++17 / PS4 BGFT & AppInstUtil wrapper, 0x80990033 local-download fallback, launch, and uninstall / PS4 + Host / SmackdLibrary target
#include "installer.hpp"
#include "log.hpp"
#include "system.hpp"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <sys/stat.h>

#ifdef __ORBIS__
#include <orbis/Sysmodule.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>
extern "C" int32_t sceLncUtilInitialize(void);
#endif

namespace smkd {
namespace {

#ifdef __ORBIS__
// Explicit 64-bit package_size BGFT ABI matching PS4 libSceBgft.sprx
struct BgftDownloadParam {
    int32_t userId;
    int32_t entitlementType;
    const char* id;
    const char* contentUrl;
    const char* contentExUrl;
    const char* contentName;
    const char* iconPath;
    const char* skuId;
    uint32_t option;
    const char* playgoScenarioId;
    const char* releaseDate;
    const char* packageType;
    const char* packageSubType;
    uint64_t packageSize;
};
static_assert(sizeof(BgftDownloadParam) == 104, "PS4 BGFT download param ABI");

struct BgftDownloadParamEx {
    BgftDownloadParam param;
    uint32_t slot;
};
static_assert(sizeof(BgftDownloadParamEx) == 112, "PS4 BGFT storage param ABI");

struct BgftInitParams {
    void* heap;
    size_t heapSize;
};

struct BgftTaskProgress {
    uint32_t bits;
    int32_t errorResult;
    uint64_t length;
    uint64_t transferred;
    uint64_t lengthTotal;
    uint64_t transferredTotal;
    uint32_t numIndex;
    uint32_t numTotal;
    uint32_t restSec;
    uint32_t restSecTotal;
    int32_t preparingPercent;
    int32_t localCopyPercent;
};
static_assert(sizeof(BgftTaskProgress) == 64, "PS4 BGFT task progress ABI");

constexpr uint32_t kBgftOptionDisableCdnQuery = 0x10000u;
constexpr size_t kBgftHeapBytes = 1024u * 1024u;

using FnVoid = int (*)(void);
using FnBgftInit = int (*)(BgftInitParams*);
using FnBgftTaskId = int (*)(int);
using FnBgftProgress = int (*)(int, BgftTaskProgress*);
using FnBgftReg = int (*)(BgftDownloadParam*, int*);
using FnBgftRegEx = int (*)(BgftDownloadParamEx*, int*);
using FnAppFreeSize = int (*)(const char*, uint64_t*);
using FnAppUninstall = int (*)(const char*);
using FnAppTitleFromPkg = int (*)(const char*, char*, int*);
using FnAppInstallPkg = int (*)(const char*, void*);
using FnAppPrepareOverwrite = int (*)(const char*);

FnBgftInit g_bgftInit = nullptr;
FnVoid g_bgftTerm = nullptr;
FnBgftReg g_bgftDebugReg = nullptr;
FnBgftReg g_bgftReg = nullptr;
FnBgftRegEx g_bgftRegEx = nullptr;
FnBgftTaskId g_bgftStart = nullptr;
FnBgftProgress g_bgftProgress = nullptr;

FnVoid g_appInit = nullptr;
FnVoid g_appTerm = nullptr;
FnAppFreeSize g_appFreeSize = nullptr;
FnAppFreeSize g_appGetSize = nullptr;
FnAppUninstall g_appUninstall = nullptr;
FnAppTitleFromPkg g_appTitleFromPkg = nullptr;
FnAppInstallPkg g_appInstallPkg = nullptr;
FnAppPrepareOverwrite g_appPrepareOverwrite = nullptr;

BgftInitParams g_bgftParams{};
bool g_bgftReady = false;
bool g_appInstReady = false;
std::string g_disableReason = "Installer not initialized";
std::mutex g_instMutex;

template <typename T>
void ResolveSym(int mod, const char* name, T& out) {
    void* addr = nullptr;
    if (mod >= 0 && sceKernelDlsym(mod, name, &addr) == 0) {
        out = reinterpret_cast<T>(addr);
    }
}
#else
bool g_hostBgftReady = true;
std::string g_hostDisableReason;
#endif

} // namespace

bool InstallerInit() {
#ifdef __ORBIS__
    std::lock_guard<std::mutex> lock(g_instMutex);
    if (g_bgftReady) return true;

    int appMod = static_cast<int>(sceKernelLoadStartModule("/system/common/lib/libSceAppInstUtil.sprx", 0, nullptr, 0, nullptr, nullptr));
    int bgftMod = static_cast<int>(sceKernelLoadStartModule("/system/common/lib/libSceBgft.sprx", 0, nullptr, 0, nullptr, nullptr));

    if (appMod >= 0) {
        ResolveSym(appMod, "sceAppInstUtilInitialize", g_appInit);
        ResolveSym(appMod, "sceAppInstUtilTerminate", g_appTerm);
        ResolveSym(appMod, "sceAppInstUtilGetFreeSize", g_appFreeSize);
        ResolveSym(appMod, "sceAppInstUtilAppGetSize", g_appGetSize);
        ResolveSym(appMod, "sceAppInstUtilAppUnInstall", g_appUninstall);
        ResolveSym(appMod, "sceAppInstUtilGetTitleIdFromPkg", g_appTitleFromPkg);
        ResolveSym(appMod, "sceAppInstUtilAppInstallPkg", g_appInstallPkg);
        ResolveSym(appMod, "sceAppInstUtilAppPrepareOverwritePkg", g_appPrepareOverwrite);
        if (g_appInit) {
            int rc = g_appInit();
            g_appInstReady = (rc == 0);
            LogMessage(g_appInstReady ? LogLevel::Info : LogLevel::Warn,
                       "sceAppInstUtilInitialize: %s", FormatHexCode(rc).c_str());
        }
    }

    if (bgftMod < 0) {
        g_disableReason = "GoldHEN / BGFT module unavailable (" + FormatHexCode(bgftMod) + ")";
        LogMessage(LogLevel::Warn, "%s", g_disableReason.c_str());
        return false;
    }

    ResolveSym(bgftMod, "sceBgftServiceInit", g_bgftInit);
    ResolveSym(bgftMod, "sceBgftServiceTerm", g_bgftTerm);
    ResolveSym(bgftMod, "sceBgftServiceIntDebugDownloadRegisterPkg", g_bgftDebugReg);
    ResolveSym(bgftMod, "sceBgftServiceDownloadRegisterPkg", g_bgftReg);
    ResolveSym(bgftMod, "sceBgftServiceIntDownloadRegisterTaskByStorageEx", g_bgftRegEx);
    ResolveSym(bgftMod, "sceBgftServiceDownloadStartTask", g_bgftStart);
    ResolveSym(bgftMod, "sceBgftServiceDownloadGetProgress", g_bgftProgress);

    if (!g_bgftInit || !g_bgftStart || !g_bgftProgress || (!g_bgftDebugReg && !g_bgftReg)) {
        g_disableReason = "GoldHEN / BGFT symbols missing; Install disabled";
        LogMessage(LogLevel::Warn, "%s", g_disableReason.c_str());
        return false;
    }

    g_bgftParams.heapSize = kBgftHeapBytes;
    g_bgftParams.heap = std::calloc(1, kBgftHeapBytes);
    if (!g_bgftParams.heap) {
        g_disableReason = "Out of memory for BGFT heap";
        return false;
    }
    int rc = g_bgftInit(&g_bgftParams);
    if (rc != 0) {
        std::free(g_bgftParams.heap);
        g_bgftParams.heap = nullptr;
        g_disableReason = "GoldHEN / BGFT unavailable (" + FormatHexCode(rc) + "); Install disabled";
        LogMessage(LogLevel::Warn, "%s", g_disableReason.c_str());
        return false;
    }
    g_bgftReady = true;
    g_disableReason.clear();
    LogMessage(LogLevel::Info, "BGFT & AppInstUtil ready");
    return true;
#else
    g_hostBgftReady = true;
    g_hostDisableReason.clear();
    return true;
#endif
}

void InstallerShutdown() {
#ifdef __ORBIS__
    std::lock_guard<std::mutex> lock(g_instMutex);
    if (g_bgftReady) {
        if (g_bgftTerm) g_bgftTerm();
        std::free(g_bgftParams.heap);
        g_bgftParams.heap = nullptr;
        g_bgftReady = false;
    }
    if (g_appInstReady) {
        if (g_appTerm) g_appTerm();
        g_appInstReady = false;
    }
#endif
}

bool InstallerIsAvailable() {
#ifdef __ORBIS__
    return g_bgftReady;
#else
    return g_hostBgftReady;
#endif
}

std::string InstallerDisableReason() {
#ifdef __ORBIS__
    return g_disableReason;
#else
    return g_hostDisableReason;
#endif
}

bool IsValidPkgMagic(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t magic[4]{};
    const size_t n = std::fread(magic, 1, 4, f);
    std::fclose(f);
    return n == 4 && magic[0] == 0x7Fu && magic[1] == 'C' && magic[2] == 'N' && magic[3] == 'T';
}

std::string ReadPkgContentId(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return "";
    char hdr[0x40 + 0x24 + 1]{};
    const size_t n = std::fread(hdr, 1, 0x40 + 0x24, f);
    std::fclose(f);
    if (n < 0x40 + 0x24 || std::memcmp(hdr, "\x7F" "CNT", 4) != 0) return "";
    return std::string(hdr + 0x40, 0x24);
}

uint64_t InstallerGetFreeSize(const std::string& path) {
#ifdef __ORBIS__
    if (g_appFreeSize) {
        uint64_t freeBytes = 0;
        if (g_appFreeSize(path.c_str(), &freeBytes) == 0 && freeBytes > 0) {
            return freeBytes;
        }
    }
#endif
    return GetFreeSpaceBytes(path);
}

InstallRegisterResult InstallerRegisterRemote(const std::string& url,
                                              const std::string& name,
                                              const std::string& titleId,
                                              const std::string& iconPath) {
    InstallRegisterResult res;
#ifdef __ORBIS__
    std::lock_guard<std::mutex> lock(g_instMutex);
    if (!g_bgftReady) {
        res.errorCat = ErrorCategory::BgftCode;
        res.message = g_disableReason;
        return res;
    }

    BgftDownloadParam params{};
    params.userId = 0;
    params.entitlementType = 5;
    params.id = "";
    params.contentUrl = url.c_str();
    params.contentExUrl = "";
    params.contentName = name.c_str();
    params.iconPath = iconPath.c_str();
    params.skuId = "";
    params.option = kBgftOptionDisableCdnQuery;
    params.playgoScenarioId = "0";
    params.releaseDate = "";
    params.packageType = "";
    params.packageSubType = "";
    params.packageSize = 0;

    int taskId = -1;
    FnBgftReg regFn = g_bgftDebugReg ? g_bgftDebugReg : g_bgftReg;
    int rc = regFn(&params, &taskId);
    LogMessage(rc == 0 ? LogLevel::Info : LogLevel::Warn,
               "BGFT remote register [%s] %s -> %s taskId=%d",
               titleId.c_str(), url.c_str(), FormatHexCode(rc).c_str(), taskId);

    res.rawCode = rc;
    if (rc == kBgftNotSupportedExtension) {
        // Only 0x80990033 triggers automatic local-download fallback.
        res.needsLocalDownload = true;
        res.errorCat = ErrorCategory::BgftCode;
        res.message = "BGFT 0x80990033 (Not supported extension); switching to direct download";
        return res;
    }
    if (rc != 0) {
        res.errorCat = ErrorCategory::BgftCode;
        res.message = "BGFT register failed (" + FormatHexCode(rc) + ")";
        return res;
    }

    int startRc = g_bgftStart(taskId);
    LogMessage(startRc == 0 ? LogLevel::Info : LogLevel::Error,
               "sceBgftServiceDownloadStartTask(%d) -> %s", taskId, FormatHexCode(startRc).c_str());
    if (startRc != 0) {
        res.rawCode = startRc;
        res.errorCat = ErrorCategory::BgftCode;
        res.message = "BGFT start failed (" + FormatHexCode(startRc) + ")";
        return res;
    }

    res.ok = true;
    res.taskId = taskId;
    res.message = "Installing via BGFT";
    return res;
#else
    (void)url; (void)name; (void)titleId; (void)iconPath;
    res.ok = true;
    res.taskId = 1;
    res.message = "Host simulated remote BGFT install";
    return res;
#endif
}

InstallRegisterResult InstallerRegisterLocal(const std::string& localPkgPath,
                                             const std::string& name,
                                             const std::string& iconPath) {
    InstallRegisterResult res;
    struct stat st{};
    if (stat(localPkgPath.c_str(), &st) != 0 || st.st_size <= 0) {
        res.errorCat = ErrorCategory::Disk;
        res.message = "Local package not found: " + localPkgPath;
        return res;
    }
    if (!IsValidPkgMagic(localPkgPath)) {
        res.errorCat = ErrorCategory::Hash;
        res.message = "Invalid package header (expected \\x7FCNT)";
        return res;
    }

#ifdef __ORBIS__
    std::lock_guard<std::mutex> lock(g_instMutex);
    if (!g_bgftReady) {
        res.errorCat = ErrorCategory::BgftCode;
        res.message = g_disableReason;
        return res;
    }

    BgftDownloadParamEx ex{};
    ex.param.userId = 0;
    ex.param.entitlementType = 5;
    ex.param.id = "";
    ex.param.contentUrl = localPkgPath.c_str();
    ex.param.contentExUrl = "";
    ex.param.contentName = name.c_str();
    ex.param.iconPath = iconPath.c_str();
    ex.param.skuId = "";
    ex.param.option = kBgftOptionDisableCdnQuery;
    ex.param.playgoScenarioId = "0";
    ex.param.releaseDate = "";
    ex.param.packageType = "";
    ex.param.packageSubType = "";
    ex.param.packageSize = static_cast<uint64_t>(st.st_size);
    ex.slot = 0;

    int taskId = -1;
    // Primary path on local file: sceBgftServiceIntDebugDownloadRegisterPkg (with StorageEx fallback).
    int rc = g_bgftDebugReg ? g_bgftDebugReg(&ex.param, &taskId) : -1;
    if (rc != 0 && g_bgftRegEx) {
        rc = g_bgftRegEx(&ex, &taskId);
    }
    LogMessage(rc == 0 ? LogLevel::Info : LogLevel::Error,
               "BGFT local register %s (%lld bytes) -> %s taskId=%d",
               localPkgPath.c_str(), static_cast<long long>(st.st_size), FormatHexCode(rc).c_str(), taskId);

    res.rawCode = rc;
    if (rc != 0) {
        res.errorCat = ErrorCategory::BgftCode;
        res.message = "BGFT local register failed (" + FormatHexCode(rc) + ")";
        return res;
    }

    int startRc = g_bgftStart(taskId);
    LogMessage(startRc == 0 ? LogLevel::Info : LogLevel::Error,
               "sceBgftServiceDownloadStartTask(%d) -> %s", taskId, FormatHexCode(startRc).c_str());
    if (startRc != 0) {
        res.rawCode = startRc;
        res.errorCat = ErrorCategory::BgftCode;
        res.message = "BGFT start failed (" + FormatHexCode(startRc) + ")";
        return res;
    }

    res.ok = true;
    res.taskId = taskId;
    res.message = "Installing local PKG";
    return res;
#else
    (void)name; (void)iconPath;
    res.ok = true;
    res.taskId = 2;
    res.message = "Host simulated local BGFT install";
    return res;
#endif
}

InstallPollInfo InstallerPollTask(int taskId) {
    InstallPollInfo out;
#ifdef __ORBIS__
    if (!g_bgftReady || !g_bgftProgress || taskId < 0) return out;
    BgftTaskProgress p{};
    int rc = g_bgftProgress(taskId, &p);
    if (rc != 0) {
        return out;
    }
    out.active = true;
    out.errorCode = p.errorResult;
    out.length = p.lengthTotal ? p.lengthTotal : p.length;
    out.transferred = p.lengthTotal ? p.transferredTotal : p.transferred;
    if (out.length > 0) {
        out.percent = static_cast<int>((out.transferred * 100ull) / out.length);
        if (out.percent > 100) out.percent = 100;
    }
    out.completed = (p.errorResult == 0 && out.length > 0 && out.transferred >= out.length &&
                     p.preparingPercent >= 100 && p.localCopyPercent >= 100);
#else
    (void)taskId;
    out.active = true;
    out.completed = true;
    out.percent = 100;
#endif
    return out;
}

bool InstallerLaunchTitle(const std::string& titleId, std::string& outError) {
#ifdef __ORBIS__
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE);
    const int32_t initRc = sceLncUtilInitialize();
    if (initRc < 0 && static_cast<uint32_t>(initRc) != 0x80940018u) {
        LogMessage(LogLevel::Warn, "sceLncUtilInitialize -> %s", FormatHexCode(initRc).c_str());
    }
    int32_t userId = -1;
    if (sceUserServiceGetForegroundUser(&userId) < 0 || userId < 0) {
        if (sceUserServiceGetInitialUser(&userId) < 0 || userId < 0) {
            outError = "No active PS4 user signed in";
            return false;
        }
    }
    LncAppParam param{};
    param.size = sizeof(LncAppParam);
    param.user_id = static_cast<uint32_t>(userId);
    param.app_opt = 0;
    param.crash_report = 0;
    param.LaunchAppCheck_flag = LaunchApp_SkipSystemUpdate;

    const int32_t lncRc = sceLncUtilLaunchApp(titleId.c_str(), nullptr, &param);
    if (lncRc >= 0) return true;
    LogMessage(LogLevel::Warn, "sceLncUtilLaunchApp(%s) -> %s", titleId.c_str(), FormatHexCode(lncRc).c_str());

    using FnSysLaunch = int32_t (*)(const char*, const char**, LncAppParam*);
    auto sysLaunch = reinterpret_cast<FnSysLaunch>(&sceSystemServiceLaunchApp);
    const int32_t sysRc = sysLaunch(titleId.c_str(), nullptr, &param);
    if (sysRc >= 0) return true;
    outError = "Launch failed (" + FormatHexCode(lncRc) + ")";
    return false;
#else
    (void)titleId;
    outError.clear();
    return true;
#endif
}

bool InstallerOverwriteLocal(const std::string& localPkgPath, const std::string& expectedTitleId, std::string& outMessage) {
    outMessage.clear();
    struct stat st{};
    if (stat(localPkgPath.c_str(), &st) != 0 || st.st_size <= 0) {
        outMessage = "Local package not found: " + localPkgPath;
        return false;
    }
    if (!IsValidPkgMagic(localPkgPath)) {
        outMessage = "Invalid package header (expected \\x7FCNT)";
        return false;
    }
#ifdef __ORBIS__
    std::lock_guard<std::mutex> lock(g_instMutex);
    if (!g_appInstReady || !g_appInstallPkg || !g_appPrepareOverwrite) {
        outMessage = "AppInstUtil overwrite install is unavailable";
        return false;
    }
    if (!expectedTitleId.empty() && g_appTitleFromPkg) {
        char title[32]{};
        int isApp = 0;
        const int trc = g_appTitleFromPkg(localPkgPath.c_str(), title, &isApp);
        if (trc != 0 || expectedTitleId != title) {
            LogMessage(LogLevel::Warn, "Overwrite install: title mismatch rc=%s tid=%s",
                       FormatHexCode(trc).c_str(), title);
            outMessage = std::string("Package title id does not match (") + title + ")";
            return false;
        }
    }
    int rc = g_appPrepareOverwrite(localPkgPath.c_str());
    LogMessage(rc == 0 ? LogLevel::Info : LogLevel::Warn,
               "sceAppInstUtilAppPrepareOverwritePkg(%s) -> %s", localPkgPath.c_str(), FormatHexCode(rc).c_str());
    if (rc != 0) {
        outMessage = "Prepare overwrite failed (" + FormatHexCode(rc) + ")";
        return false;
    }
    rc = g_appInstallPkg(localPkgPath.c_str(), nullptr);
    LogMessage(rc == 0 ? LogLevel::Info : LogLevel::Warn,
               "sceAppInstUtilAppInstallPkg(%s) -> %s", localPkgPath.c_str(), FormatHexCode(rc).c_str());
    if (rc != 0) {
        outMessage = "Install package failed (" + FormatHexCode(rc) + ")";
        return false;
    }
    outMessage = "Installed over the current app (no reinstall)";
    return true;
#else
    (void)expectedTitleId;
    outMessage = "Host simulated overwrite install";
    return true;
#endif
}

bool InstallerUninstallTitle(const std::string& titleId, std::string& outError) {
#ifdef __ORBIS__
    if (!g_appUninstall) {
        outError = "sceAppInstUtilAppUnInstall unavailable";
        return false;
    }
    int rc = g_appUninstall(titleId.c_str());
    if (rc != 0) {
        outError = "Uninstall failed (" + FormatHexCode(rc) + ")";
        return false;
    }
    return true;
#else
    (void)titleId;
    outError.clear();
    return true;
#endif
}

uint64_t InstallerGetAppSize(const std::string& titleId) {
#ifdef __ORBIS__
    uint64_t bytes = 0;
    if (g_appGetSize && !titleId.empty() && g_appGetSize(titleId.c_str(), &bytes) == 0) {
        return bytes;
    }
    return 0;
#else
    (void)titleId;
    return 0;
#endif
}

} // namespace smkd
