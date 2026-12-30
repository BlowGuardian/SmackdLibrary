// thememanager/main.cpp
// C++17 / #GetSmackd Xbox 360 & NiNJA Stealth Studio (SMKD00005 v01.05) / PS4
#include "theme_config.hpp"
#include "update.hpp"
#include "canvas.hpp"
#include "ime.hpp"
#include "installer.hpp"
#include "log.hpp"
#include "platform.hpp"
#include "sha256.hpp"
#include "system.hpp"
#include "theme.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <functional>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>

#ifdef __ORBIS__
#include <orbis/SystemService.h>
#include <orbis/libkernel.h>
#endif

namespace {

using namespace smkd;
using namespace smkd::tm;

// ─── Crash Signal Handler ────────────────────────────────────────────────────

volatile const char* g_appStage  = "boot";
volatile const char* g_appAction = "init";

#ifdef __ORBIS__
volatile int         g_inCrash   = 0;
typedef void (*AppSigHandlerFn)(int, void*, void*);
typedef int  (*AppSigActionFn)(int, const void*, void*);
typedef void (*AppSignalFn)(int, void*);
typedef int  (*AppRaiseFn)(int);

AppSigActionFn g_appSigaction = nullptr;
AppSignalFn    g_appSignal    = nullptr;
AppRaiseFn     g_appRaise     = nullptr;

struct AppRawSigAction {
    union {
        void (*sa_handler)(int);
        AppSigHandlerFn sa_sigaction;
    };
    int sa_flags;
    uint64_t sa_mask[2];
};

void AppCrashHandler(int sig, void* info, void* uctx) {
    (void)info;
    (void)uctx;
    if (__atomic_exchange_n(&g_inCrash, 1, __ATOMIC_ACQ_REL) == 0) {
        int fd = ::open(SMKD_APP_CRASH_LOG, O_WRONLY | O_CREAT | O_APPEND, 0666);
        if (fd >= 0) {
            char buf[512];
            int p = 0;
            auto app = [&](const char* s) {
                if (!s) s = "(null)";
                while (*s && p < static_cast<int>(sizeof(buf)) - 2) buf[p++] = *s++;
            };
            app("=== SmackdThemes App CRASH ===\nsig=");
            if      (sig == 11) app("SIGSEGV");
            else if (sig == 10) app("SIGBUS");
            else if (sig == 4)  app("SIGILL");
            else if (sig == 6)  app("SIGABRT");
            else if (sig == 8)  app("SIGFPE");
            else                app("SIG?");
            app(" stage=");
            app(const_cast<const char*>(g_appStage));
            app(" action=");
            app(const_cast<const char*>(g_appAction));
            app("\n==============================\n");
            ::write(fd, buf, static_cast<size_t>(p));
            ::close(fd);
        }
    }
    if (g_appSignal) g_appSignal(sig, nullptr);
    if (g_appRaise)  g_appRaise(sig);
}
#endif

void InstallAppCrashHandlers() {
#ifdef __ORBIS__
    void* saSym = nullptr;
    void* sigSym = nullptr;
    void* raiseSym = nullptr;
    if (sceKernelDlsym(0x2001, "sigaction", &saSym) == 0 && saSym) g_appSigaction = reinterpret_cast<AppSigActionFn>(saSym);
    if (sceKernelDlsym(0x2001, "signal", &sigSym) == 0 && sigSym) g_appSignal = reinterpret_cast<AppSignalFn>(sigSym);
    if (sceKernelDlsym(0x2001, "raise", &raiseSym) == 0 && raiseSym) g_appRaise = reinterpret_cast<AppRaiseFn>(raiseSym);
    if (!g_appSigaction) return;
    AppRawSigAction sa{};
    sa.sa_sigaction = AppCrashHandler;
    sa.sa_flags = 0x0044;
    g_appSigaction(11, &sa, nullptr);
    g_appSigaction(10, &sa, nullptr);
    g_appSigaction(4,  &sa, nullptr);
    g_appSigaction(6,  &sa, nullptr);
    g_appSigaction(8,  &sa, nullptr);
#endif
}

// ─── High-Contrast Obsidian / Emerald / NiNJA Palette ────────────────────────

namespace ui {
constexpr uint32_t kVoid       = 0x0B0E14u;
constexpr uint32_t kPanel      = 0x121822u;
constexpr uint32_t kPanelDeep  = 0x090D14u;
constexpr uint32_t kRowFocus   = 0x1C2536u;
constexpr uint32_t kLine       = 0x2C384Eu;
constexpr uint32_t kWhite      = 0xFFFFFFu;
constexpr uint32_t kSilver     = 0xCBD5E1u;
constexpr uint32_t kOk         = 0x4ADE80u;
constexpr uint32_t kRetailHi   = 0x86EFACu;
constexpr uint32_t kNinjaHi    = 0x67E8F9u;
constexpr uint32_t kWarn       = 0xFBBF24u;
constexpr uint32_t kErr        = 0xFB7185u;
} // namespace ui

enum class TabId {
    Xbox360 = 0,
    Logs    = 1,
    Count   = 2
};

enum ActionId {
    ACT_STYLE_CYCLE = 1,
    ACT_STEALTH_TOGGLE,
    ACT_ACCOUNT_CYCLE,
    ACT_APPLY_LIVE,
    ACT_TEST_TOAST,
    ACT_TOGGLE_HOOK,
    ACT_TOGGLE_GUIDE,
    ACT_TOGGLE_AUTO_UPD,
    ACT_CHECK_UPDATE,
    ACT_EXPORT_LOGS,
    ACT_CLEAR_LOGS,
    ACT_REFRESH,
};

struct RowItem {
    std::string label;
    std::string hint;
    std::string valueText;
    ActionId    act = ACT_APPLY_LIVE;
    bool        isHero = false;
};

struct AppState {
    ThemePaths  paths;
    ThemeConfig cfg;
    TabId       tab = TabId::Xbox360;
    int         sel[2] = {};

    ShellStatus shell;
    bool        hookEnabled = false;
    bool        hasCrash    = false;
    std::string crashBanner;
    std::vector<InstalledGameEntry> games;
    std::vector<Ps4AccountStats>    accounts;
    int                             accountIdx = 0;
    std::vector<std::string>        logLines;
    int         logScroll = 0;

    std::string statusBanner = "[Left/Right] Select Mode, NiNJA Stealth, or PS4 Account   |   [Cross] Apply 1:1 to PS4 Home";
    uint32_t    statusColor  = ui::kOk;

    bool        previewToastActive  = true;
    uint64_t    previewToastStartUs = 0;
    std::string previewToastTitle;
    std::string previewToastBody;

    bool        editingGamertag = false;
    uint64_t    nowUs = 0;
    uint64_t    lastShellPollUs = 0;

    bool        updAvailable   = false;
    bool        updDownloading = false;
    bool        updFailed      = false;
    bool        updDismissed   = false;
    int         updPercent     = 0;
    std::string updVersion;
    std::string updStatus;
};

// ─── Image Asset Cache ───────────────────────────────────────────────────────

std::unordered_map<std::string, ImageBuffer> g_imgCache;

const ImageBuffer* GetCachedImage(const std::string& key) {
    auto it = g_imgCache.find(key);
    if (it != g_imgCache.end() && it->second.width > 0) return &it->second;
    return nullptr;
}

void PreloadAndDecodeX360Assets(const ThemePaths& paths) {
    static const char* kAssetFiles[] = {
        "x360_orb.png",
        "x360_trophy.png",
        "bg_nxe.png",
        "bg_blades.png",
        "bg_ninja.png",
        "crest_ninja.png",
        "orb_ninja.png",
        nullptr
    };
    std::vector<NamedAssetBytes> staged;
    for (int i = 0; kAssetFiles[i]; ++i) {
        std::string bytes;
        if (!ReadWholeFile(paths.appRoot + "/assets/x360/" + kAssetFiles[i], bytes)) {
            ReadWholeFile(std::string("assets/x360/") + kAssetFiles[i], bytes);
        }
        if (!bytes.empty()) {
            ImageBuffer buf;
            if (DecodePngOrJpg(bytes.data(), bytes.size(), buf)) {
                g_imgCache[kAssetFiles[i]] = std::move(buf);
            }
            staged.push_back({kAssetFiles[i], std::move(bytes)});
        }
    }
    SetBundledAssets(staged);
}

void DecodeInstalledGameIcons(const std::vector<InstalledGameEntry>& games) {
    for (size_t i = 0; i < games.size() && i < 8; ++i) {
        if (games[i].iconPath.empty()) continue;
        if (g_imgCache.count(games[i].titleId)) continue;
        std::string bytes;
        if (ReadWholeFile(games[i].iconPath, bytes)) {
            ImageBuffer buf;
            if (DecodePngOrJpg(bytes.data(), bytes.size(), buf)) {
                g_imgCache[games[i].titleId] = std::move(buf);
            }
        }
    }
}

// ─── Background Auto-Updater ─────────────────────────────────────────────────

struct UpdateShared {
    bool available       = false;
    bool downloading     = false;
    bool failed          = false;
    bool closeForPayload = false;
    int  percent         = 0;
    std::string version;
    std::string pkgName;
    std::string sha256;
    std::string url;
    std::string status;
};

std::mutex   g_updMutex;
UpdateShared g_upd;
std::string  g_shellPrxBytes;
std::string  g_hookPrxBytes;
std::string  g_updaterElfBytes;

void SpawnLargeStackTask(std::function<void()> task) {
    auto* holder = new std::function<void()>(std::move(task));
    auto entry = +[](void* arg) -> void* {
        std::unique_ptr<std::function<void()>> fn(static_cast<std::function<void()>*>(arg));
        (*fn)();
        return nullptr;
    };
    pthread_attr_t attr{};
    pthread_t th{};
    if (pthread_attr_init(&attr) == 0) {
        pthread_attr_setstacksize(&attr, 1024u * 1024u);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&th, &attr, entry, holder) == 0) {
            pthread_attr_destroy(&attr);
            return;
        }
        pthread_attr_destroy(&attr);
    }
    if (pthread_create(&th, nullptr, entry, holder) == 0) {
        pthread_detach(th);
        return;
    }
    delete holder;
}

[[noreturn]] void CloseForUpdate() {
    LogMessage(LogLevel::Info, "Closing SmackdThemes for PayLoader auto-update");
    LogFlush();
    LogClose();
#ifdef __ORBIS__
    sceSystemServiceLoadExec("exit", nullptr);
    for (;;) sceKernelUsleep(1000000);
#else
    std::exit(0);
#endif
}

void StartUpdateInstallAsync() {
    {
        std::lock_guard<std::mutex> lock(g_updMutex);
        if (g_upd.downloading || !g_upd.available) return;
        g_upd.downloading = true;
        g_upd.failed = false;
        g_upd.percent = 0;
        g_upd.status = "Downloading SmackdThemes v" + g_upd.version + " ...";
    }
    SpawnLargeStackTask([]() {
        std::string url, pkgName, wantSha, ver;
        {
            std::lock_guard<std::mutex> lock(g_updMutex);
            url = g_upd.url;
            pkgName = g_upd.pkgName;
            wantSha = g_upd.sha256;
            ver = g_upd.version;
        }
        const std::string pkgDir = "/user/data/pkg";
        EnsureDirectoryTree(pkgDir);
        const std::string partPath  = pkgDir + "/" + pkgName + ".part";
        const std::string finalPath = pkgDir + "/" + pkgName;

        std::atomic<int> pct{0};
        bool dlDone = false;
        std::thread progWatcher([&]() {
            while (!dlDone) {
                {
                    std::lock_guard<std::mutex> lock(g_updMutex);
                    g_upd.percent = pct.load();
                }
#ifdef __ORBIS__
                sceKernelUsleep(120000);
#else
                std::this_thread::sleep_for(std::chrono::milliseconds(120));
#endif
            }
        });
        bool dlOk = DownloadThemeUpdatePkg(url, partPath, pct);
        dlDone = true;
        if (progWatcher.joinable()) progWatcher.join();

        std::string errMsg;
        if (!dlOk) {
            errMsg = "Download failed. Check network and retry.";
        } else {
            {
                std::lock_guard<std::mutex> lock(g_updMutex);
                g_upd.percent = 100;
                g_upd.status = "Verifying SHA-256 ...";
            }
            std::string data;
            if (!ReadWholeFile(partPath, data) || Sha256HexString(data) != wantSha) {
                dlOk = false;
                errMsg = "SHA-256 verification failed.";
            }
        }
        if (dlOk) {
            std::remove(finalPath.c_str());
            if (std::rename(partPath.c_str(), finalPath.c_str()) != 0) {
                std::string data;
                if (ReadWholeFile(partPath, data) && WriteWholeFile(finalPath, data)) {
                    std::remove(partPath.c_str());
                } else {
                    dlOk = false;
                    errMsg = "Failed to save PKG";
                }
            }
        }
        if (!dlOk) {
            std::remove(partPath.c_str());
            std::lock_guard<std::mutex> lock(g_updMutex);
            g_upd.downloading = false;
            g_upd.failed = true;
            g_upd.status = errMsg;
            return;
        }

        EnsureDirectoryTree(SMKD_THEME_DIR);
        const uint32_t uid = ResolveForegroundUserId();
        WriteUpdateRequestFile(kUpdateReqPath, static_cast<int>(getpid()), uid,
                               kThemeTitleId, finalPath, 1000);
        std::string payErr;
        if (DispatchUpdaterPayload(g_updaterElfBytes, kUpdateAckPath, payErr)) {
            std::lock_guard<std::mutex> lock(g_updMutex);
            g_upd.downloading = false;
            g_upd.closeForPayload = true;
            g_upd.status = "Closing -> 1s delay -> installing v" + ver + " & reopening!";
            return;
        }
        std::string overMsg, launchErr;
        if (InstallerInit() && InstallerOverwriteLocal(finalPath, kThemeTitleId, overMsg) &&
            InstallerLaunchTitle(kThemeTitleId, launchErr)) {
            std::lock_guard<std::mutex> lock(g_updMutex);
            g_upd.downloading = false;
            g_upd.closeForPayload = true;
            return;
        }
        std::lock_guard<std::mutex> lock(g_updMutex);
        g_upd.downloading = false;
        g_upd.failed = true;
        g_upd.status = "Saved to " + finalPath + " (" + payErr + ")";
    });
}

void StartUpdateCheck(bool autoInstall) {
    SpawnLargeStackTask([autoInstall]() {
        ThemeUpdateInfo info = FetchThemeUpdateInfo();
        if (!info.ok || !IsNewerThemeVersion(info.version, kThemeAppVersion)) return;
        {
            std::lock_guard<std::mutex> lock(g_updMutex);
            g_upd.available = true;
            g_upd.version   = info.version;
            g_upd.pkgName   = info.pkgName;
            g_upd.sha256    = info.sha256;
            g_upd.url       = info.url;
            g_upd.status    = "Update v" + info.version + " ready!";
        }
        if (autoInstall) StartUpdateInstallAsync();
    });
}

// ─── Helpers & State Control ─────────────────────────────────────────────────

uint32_t StripAlpha(uint32_t argb) { return argb & 0x00FFFFFFu; }

uint32_t BlendColor(uint32_t a, uint32_t b, float t) {
    if (t <= 0.0f) return StripAlpha(a);
    if (t >= 1.0f) return StripAlpha(b);
    int ar = (a >> 16) & 0xFF, ag = (a >> 8) & 0xFF, ab = a & 0xFF;
    int br = (b >> 16) & 0xFF, bg = (b >> 8) & 0xFF, bb = b & 0xFF;
    int rr = static_cast<int>(ar + (br - ar) * t);
    int rg = static_cast<int>(ag + (bg - ag) * t);
    int rb = static_cast<int>(ab + (bb - ab) * t);
    return (static_cast<uint32_t>(rr) << 16) | (static_cast<uint32_t>(rg) << 8) | static_cast<uint32_t>(rb);
}

void SetStatus(AppState& st, const std::string& msg, uint32_t col = ui::kOk) {
    st.statusBanner = msg;
    st.statusColor  = col;
}

void TriggerPreviewToast(AppState& st, const std::string& title, const std::string& body) {
    st.previewToastActive  = true;
    st.previewToastStartUs = st.nowUs;
    st.previewToastTitle   = title;
    st.previewToastBody    = body;
}

void ApplySelectedAccountToConfig(AppState& st) {
    if (st.accounts.empty()) return;
    if (st.accountIdx < 0 || st.accountIdx >= static_cast<int>(st.accounts.size())) {
        st.accountIdx = 0;
    }
    const Ps4AccountStats& acc = st.accounts[static_cast<size_t>(st.accountIdx)];
    st.cfg.activeUserId   = acc.userId;
    st.cfg.gamertag       = acc.userName;
    st.cfg.gamerscore     = acc.gamerscore;
    st.cfg.trophyPlatinum = acc.platinum;
    st.cfg.trophyGold     = acc.gold;
    st.cfg.trophySilver   = acc.silver;
    st.cfg.trophyBronze   = acc.bronze;
    st.cfg.trophyGames    = acc.trophyGames;
}

void SyncDerivedThemeFields(AppState& st) {
    uint32_t rev   = st.cfg.revision;
    bool autoUpd   = st.cfg.autoUpdate;
    int notifPos   = st.cfg.notifPos;
    bool supp      = st.cfg.notifSuppress;
    uint32_t uid   = st.cfg.activeUserId;
    int plat       = st.cfg.trophyPlatinum;
    int gold       = st.cfg.trophyGold;
    int silver     = st.cfg.trophySilver;
    int bronze     = st.cfg.trophyBronze;
    int tGames     = st.cfg.trophyGames;

    st.cfg = MakeXbox360Config(st.cfg.x360Style, st.cfg.stealthServer, st.cfg.gamertag, st.cfg.gamerscore);
    st.cfg.revision       = rev;
    st.cfg.autoUpdate     = autoUpd;
    st.cfg.notifPos       = notifPos;
    st.cfg.notifSuppress  = supp;
    st.cfg.activeUserId   = uid;
    st.cfg.trophyPlatinum = plat;
    st.cfg.trophyGold     = gold;
    st.cfg.trophySilver   = silver;
    st.cfg.trophyBronze   = bronze;
    st.cfg.trophyGames    = tGames;
}

void RefreshSystemState(AppState& st) {
    st.shell       = ReadShellStatus(st.paths);
    st.hookEnabled = IsDefaultHookEnabled(st.paths);
    st.hasCrash    = HasAnyCrashLogs(st.paths, st.crashBanner);
    st.logLines    = ReadCombinedLogTail(st.paths, 120);
}

std::vector<RowItem> BuildRows(const AppState& st) {
    std::vector<RowItem> rows;
    if (st.tab == TabId::Xbox360) {
        const bool isNinja = (st.cfg.stealthServer == SMKD_STEALTH_NINJA);
        std::string accVal = st.cfg.gamertag + " (" + std::to_string(st.cfg.gamerscore) + "G)";
        if (st.accounts.size() > 1) {
            accVal += " [" + std::to_string(st.accountIdx + 1) + "/" + std::to_string(st.accounts.size()) + "]";
        }
        rows.push_back({"Xbox 360 Style",       "Left/Right: NXE 2008 or Classic Blades",      X360StyleName(st.cfg.x360Style),     ACT_STYLE_CYCLE,    false});
        rows.push_back({"NiNJA Stealth Server", "Toggle Stock Retail vs NiNJA XBLS",           isNinja ? "NiNJA STEALTH" : "STOCK RETAIL", ACT_STEALTH_TOGGLE, false});
        rows.push_back({"PS4 Account",          "Left/Right: Switch user  |  [X] Edit Tag",    accVal,                              ACT_ACCOUNT_CYCLE,  false});
        rows.push_back({"Apply 1:1 to PS4 Home","Stage PNGs, Games & Activate SceShellUI",     "PRESS [X]",                         ACT_APPLY_LIVE,     true});
        rows.push_back({"Test Notification",    "Send live Xbox 360 / NiNJA XNotify popup",    "PRESS [Square]",                    ACT_TEST_TOAST,     false});
    } else {
        rows.push_back({"Auto-Boot on PS4",     "Enable SmackdThemeHook in [default]",          st.hookEnabled ? "ENABLED" : "DISABLED", ACT_TOGGLE_HOOK,   false});
        rows.push_back({"Toggle Guide Blade",   "Open/close 360 Guide inside SceShellUI",      "L1+R1+Options",                        ACT_TOGGLE_GUIDE,  false});
        rows.push_back({"Auto-Install Updates", "1s PayLoader update + auto-reopen",           st.cfg.autoUpdate ? "ON" : "OFF",         ACT_TOGGLE_AUTO_UPD, false});
        rows.push_back({"Check for App Update", "Query GitHub manifest & updater",             st.updAvailable ? ("v" + st.updVersion) : "Check", ACT_CHECK_UPDATE, false});
        rows.push_back({"Export Logs to USB0",  "Save all logs to /mnt/usb0",                  "Export",                               ACT_EXPORT_LOGS,   false});
        rows.push_back({"Clear All Logs",       "Wipe boot & crash logs",                      "Wipe",                                 ACT_CLEAR_LOGS,    false});
        rows.push_back({"Refresh Telemetry",    "Re-sync PS4 accounts, games & shell status",  "Sync",                                 ACT_REFRESH,       false});
    }
    return rows;
}

void ApplyLiveToPs4(AppState& st) {
    g_appAction = "apply_live";
    StageX360Assets(st.paths);
    st.games = ScanInstalledGames(st.paths, true);
    DecodeInstalledGameIcons(st.games);
    st.accounts = ScanLocalPs4Accounts(st.paths, true);
    ApplySelectedAccountToConfig(st);
    SyncDerivedThemeFields(st);

    std::string err;
    if (!SaveThemeConfig(st.paths, st.cfg, err)) {
        SetStatus(st, err, ui::kErr);
        return;
    }
    std::string msg, actErr;
    if (!InstallAndActivateShellPlugin(st.paths, msg, actErr)) {
        SetStatus(st, "Saved theme — " + actErr, ui::kWarn);
        return;
    }

#ifdef __ORBIS__
    // Wait briefly so SmackdThemeShell finishes its 700ms worker startup and writes shell_alive.txt
    for (int i = 0; i < 10; ++i) {
        st.shell = ReadShellStatus(st.paths);
        if (st.shell.recentlyActive) break;
        sceKernelUsleep(120000);
    }
#endif
    RefreshSystemState(st);
    SetStatus(st, "ACTIVE ON PS4 HOME: " + std::string(X360StyleName(st.cfg.x360Style)) + " + " + StealthServerName(st.cfg.stealthServer), ui::kOk);
}

void AdjustRow(AppState& st, ActionId act, int delta) {
    bool dirtyTheme = false;
    switch (act) {
        case ACT_STYLE_CYCLE:
            st.cfg.x360Style = (st.cfg.x360Style + delta + 3) % 3;
            SyncDerivedThemeFields(st);
            dirtyTheme = true;
            break;
        case ACT_STEALTH_TOGGLE:
            st.cfg.stealthServer = (st.cfg.stealthServer == SMKD_STEALTH_NINJA) ? SMKD_STEALTH_RETAIL : SMKD_STEALTH_NINJA;
            SyncDerivedThemeFields(st);
            dirtyTheme = true;
            break;
        case ACT_ACCOUNT_CYCLE:
            if (!st.accounts.empty()) {
                int n = static_cast<int>(st.accounts.size());
                st.accountIdx = (st.accountIdx + delta % n + n) % n;
                ApplySelectedAccountToConfig(st);
                SyncDerivedThemeFields(st);
                dirtyTheme = true;
            }
            break;
        case ACT_TOGGLE_HOOK: {
            std::string err;
            bool next = !st.hookEnabled;
            if (SetDefaultHookEnabled(st.paths, next, err)) {
                RefreshSystemState(st);
                SetStatus(st, std::string("Xbox 360 Auto-Boot ") + (next ? "ENABLED in [default]" : "DISABLED"), ui::kOk);
            } else {
                SetStatus(st, err, ui::kErr);
            }
            break;
        }
        default: break;
    }
    if (dirtyTheme) {
        const StealthServerMeta& sm = GetStealthServerMeta(st.cfg.stealthServer);
        TriggerPreviewToast(st, st.cfg.notifPrefix, st.cfg.gamertag + " (" + std::to_string(st.cfg.gamerscore) + "G) - " + sm.shortTag);
    }
}

void TriggerRowCross(AppState& st, ActionId act) {
    switch (act) {
        case ACT_STYLE_CYCLE:
        case ACT_STEALTH_TOGGLE:
        case ACT_TOGGLE_HOOK:
            AdjustRow(st, act, +1);
            break;
        case ACT_ACCOUNT_CYCLE:
            if (ImeDialogBegin("Xbox 360 Gamertag", st.cfg.gamertag, 20)) {
                st.editingGamertag = true;
            } else {
                AdjustRow(st, ACT_ACCOUNT_CYCLE, +1);
            }
            break;
        case ACT_APPLY_LIVE:
            ApplyLiveToPs4(st);
            break;
        case ACT_TEST_TOAST: {
            std::string err;
            SaveThemeConfig(st.paths, st.cfg, err);
            const std::string body = st.cfg.gamertag + " - " + std::to_string(st.cfg.gamerscore) + "G (" + std::to_string(st.cfg.trophyPlatinum + st.cfg.trophyGold + st.cfg.trophySilver + st.cfg.trophyBronze) + " Trophies)";
            TriggerPreviewToast(st, st.cfg.notifPrefix, body);
            if (PushCustomNotification(st.paths, st.cfg.notifPrefix, body, st.cfg.notifBadge, err)) {
                SetStatus(st, "Fired live notification to PS4 SceShellUI!", ui::kOk);
            } else {
                SetStatus(st, "Previewed (" + err + ")", ui::kWarn);
            }
            break;
        }
        case ACT_TOGGLE_GUIDE:
            TriggerGuideToggle(st.paths);
            SetStatus(st, "Toggled Guide Blade inside SceShellUI", ui::kOk);
            break;
        case ACT_TOGGLE_AUTO_UPD: {
            st.cfg.autoUpdate = !st.cfg.autoUpdate;
            std::string err;
            SaveThemeConfig(st.paths, st.cfg, err);
            SetStatus(st, std::string("Auto-Update ") + (st.cfg.autoUpdate ? "ON" : "OFF"), ui::kOk);
            break;
        }
        case ACT_CHECK_UPDATE:
            st.updDismissed = false;
            if (st.updAvailable && !st.updDownloading) StartUpdateInstallAsync();
            else StartUpdateCheck(true);
            SetStatus(st, "Checking GitHub for updates...", ui::kOk);
            break;
        case ACT_EXPORT_LOGS: {
            std::string outPath, err;
            if (ExportDebugBundle(st.paths, outPath, err)) SetStatus(st, "Exported -> " + outPath, ui::kOk);
            else SetStatus(st, err, ui::kErr);
            break;
        }
        case ACT_CLEAR_LOGS:
            ClearAllLogs(st.paths);
            RefreshSystemState(st);
            SetStatus(st, "Cleared diagnostic logs", ui::kOk);
            break;
        case ACT_REFRESH:
            st.games = ScanInstalledGames(st.paths, true);
            DecodeInstalledGameIcons(st.games);
            st.accounts = ScanLocalPs4Accounts(st.paths, true);
            ApplySelectedAccountToConfig(st);
            SyncDerivedThemeFields(st);
            RefreshSystemState(st);
            SetStatus(st, "Synced PS4 accounts, trophies & shell telemetry", ui::kOk);
            break;
    }
}

// ─── Render 1:1 Xbox 360 + NiNJA Live TV Preview ────────────────────────────

void RenderXbox360Stage(Canvas& c, const AppState& st, int sx, int sy, int sw, int sh) {
    const ThemeConfig& t = st.cfg;
    const StealthServerMeta& srv = GetStealthServerMeta(t.stealthServer);
    const bool isNinja  = (t.stealthServer == SMKD_STEALTH_NINJA);
    const bool isBlades = (t.x360Style == SMKD_X360_BLADES);
    const uint32_t acc = StripAlpha(srv.primaryAccent);
    const uint32_t hiText = isNinja ? ui::kNinjaHi : ui::kRetailHi;
    const float fx = static_cast<float>(sw) / 1920.0f;
    const float fy = static_cast<float>(sh) / 1080.0f;
    auto X = [&](float v) { return sx + static_cast<int>(v * fx + 0.5f); };
    auto Y = [&](float v) { return sy + static_cast<int>(v * fy + 0.5f); };
    auto W = [&](float v) { return std::max(1, static_cast<int>(v * fx + 0.5f)); };
    auto H = [&](float v) { return std::max(1, static_cast<int>(v * fy + 0.5f)); };

    const float animSec = static_cast<float>(st.nowUs % 12000000ull) / 1000000.0f;
    const int bob = static_cast<int>(std::sin(animSec * 2.2f) * 3.0f);

    // Outer metallic frame & deep base
    c.FillRect(sx - 2, sy - 2, sw + 4, sh + 4, acc, 255);
    c.FillRect(sx, sy, sw, sh, ui::kPanelDeep, 255);

    const std::string bgKey = isBlades ? "bg_blades.png" : (isNinja ? "bg_ninja.png" : "bg_nxe.png");
    if (const ImageBuffer* bgImg = GetCachedImage(bgKey)) {
        c.BlitImage(*bgImg, sx, sy, sw, sh);
    }
    // High-contrast scrim over lower floor so every card/label pops cleanly
    c.FillRect(sx, Y(615), sw, sh - H(615), 0x090D14u, 130);

    // 1. Top-Left Header Pill with Real Chrome Orb + Mode/Server
    c.FillRoundedRect(X(36), Y(36), W(820), H(118), 10, 0x0B0F17u, 240);
    c.StrokeRoundedRect(X(36), Y(36), W(820), H(118), 10, 2, acc, 255);
    const ImageBuffer* orbImg = GetCachedImage(srv.orbAsset);
    if (!orbImg) orbImg = GetCachedImage("x360_orb.png");
    if (orbImg) {
        c.BlitImage(*orbImg, X(52), Y(48), W(92), W(92));
    }
    const std::string modeLbl = isBlades ? "XBOX 360 BLADES (2005)" :
                                (t.x360Style == SMKD_X360_OVERLAY_ONLY) ? "PS4 HOME + XBOX OVERLAY" : "XBOX 360 NXE (2008)";
    c.DrawText(modeLbl + "  //  " + srv.name, X(164), Y(88), 20, ui::kWhite, W(672));
    c.DrawText(srv.kvText, X(164), Y(126), 14, hiText, W(672));

    // 2. Top-Right High-Contrast Gamercard + Real PS4 Trophy/Gamerscore + Crest
    int gcx = X(1260), gcy = Y(36), gcw = W(624), gch = H(118);
    c.FillRoundedRect(gcx, gcy, gcw, gch, 10, 0x0B0F17u, 246);
    c.StrokeRoundedRect(gcx, gcy, gcw, gch, 10, 2, acc, 255);
    if (const ImageBuffer* crImg = GetCachedImage(srv.crestAsset)) {
        c.BlitImage(*crImg, gcx + W(16), gcy + H(15), W(88), W(88));
    }
    c.DrawText(t.gamertag + "   |   " + std::to_string(t.gamerscore) + " G", gcx + W(122), gcy + H(54), 20, ui::kWhite, gcw - W(138));
    std::string trophySum = "P:" + std::to_string(t.trophyPlatinum) +
                            "  G:" + std::to_string(t.trophyGold) +
                            "  S:" + std::to_string(t.trophySilver) +
                            "  B:" + std::to_string(t.trophyBronze);
    c.DrawText(trophySum, gcx + W(122), gcy + H(92), 15, hiText, gcw - W(138));

    // 3. Layout: Blades vs NXE Channels
    if (isBlades) {
        static const char* kBlades[5] = { "XBOX LIVE", "GAMES", "STEALTH", "MEDIA", "SYSTEM" };
        static const uint32_t kBCols[5] = { 0xF26522u, 0x28B828u, 0x9D4EDDu, 0x38BDF8u, 0x64748Bu };
        for (int b = 0; b < 5; ++b) {
            bool act = (b == 1);
            int bx = X(116 + b * 340);
            int by = Y(190);
            int bw = W(324);
            int bh = H(62);
            uint32_t col = (b == 2 && isNinja) ? 0x9D4EDDu : kBCols[b];
            c.FillRoundedRect(bx, by, bw, bh, 6, act ? acc : 0x0E141Eu, 248);
            c.StrokeRoundedRect(bx, by, bw, bh, 6, act ? 2 : 1, act ? hiText : col, 255);
            c.FillRect(bx + 2, by + 2, bw - 4, H(6), col, 255);
            c.DrawText(kBlades[b], bx + W(20), by + H(42), 16, ui::kWhite, bw - W(32));
        }
    } else {
        static const char* kChans[4] = { "My Xbox", "Game Library", "Stealth Live", "System" };
        for (int ch = 0; ch < 4; ++ch) {
            bool act = (ch == 1);
            int cx = X(56);
            int cy = Y(246 + ch * 92);
            c.FillRoundedRect(cx, cy, W(306), H(74), 8, act ? acc : 0x0E141Eu, 248);
            c.StrokeRoundedRect(cx, cy, W(306), H(74), 8, act ? 2 : 1, act ? hiText : ui::kLine, 255);
            c.FillRect(cx + 2, cy + 8, W(7), H(58), act ? ui::kWhite : hiText, 255);
            c.DrawText(kChans[ch], cx + W(24), cy + H(46), 19, ui::kWhite, W(266));
        }
    }

    // 4. Horizontal Game Carousel (dark high-contrast cards with real param.sfo titles + icon0.png)
    const int startX = isBlades ? X(124) : X(406);
    for (int i = 0; i < 4; ++i) {
        bool foc = (i == 0);
        int cw = W(foc ? 350 : 240);
        int ch = H(foc ? 430 : 310);
        int cx = startX + i * W(270) + (i > 0 ? W(100) : 0);
        if (cx + cw > sx + sw - W(30)) break;
        int cy = Y(foc ? 286 : 346) + (foc ? bob : 0);

        c.FillRoundedRect(cx, cy, cw, ch, 8, foc ? 0x131B29u : 0x0D131Du, 248);
        c.StrokeRoundedRect(cx, cy, cw, ch, 8, foc ? 2 : 1, foc ? hiText : ui::kLine, 255);
        c.FillRect(cx + 2, cy + 2, cw - 4, H(foc ? 8 : 5), foc ? hiText : acc, 255);

        std::string gTitle = "Installed Game";
        std::string gSub   = "Press [X] Launch";
        if (i < static_cast<int>(st.games.size())) {
            gTitle = st.games[static_cast<size_t>(i)].title;
            gSub   = foc ? "A  Play Game" : st.games[static_cast<size_t>(i)].titleId;
            if (const ImageBuffer* gIcon = GetCachedImage(st.games[static_cast<size_t>(i)].titleId)) {
                c.BlitImage(*gIcon, cx + W(18), cy + H(22), cw - W(36), cw - W(36));
            } else {
                c.FillRoundedRect(cx + W(18), cy + H(22), cw - W(36), cw - W(36), 6, 0x172131u, 255);
                c.DrawText(st.games[static_cast<size_t>(i)].titleId, cx + W(28), cy + H(110), 15, hiText, cw - W(40));
            }
        }
        c.FillRect(cx + 4, cy + ch - H(78), cw - 8, H(74), 0x0A0E16u, 245);
        c.DrawText(gTitle, cx + W(18), cy + ch - H(44), foc ? 17 : 14, ui::kWhite, cw - W(30));
        c.DrawText(gSub,   cx + W(18), cy + ch - H(16), 13, foc ? hiText : ui::kSilver, cw - W(30));
    }

    // 5. High-Contrast Xbox 360 / NiNJA XNotify Stadium Pill
    {
        int nw = W(640), nh = H(96);
        int nx = sx + (sw - nw) / 2, ny = sy + sh - nh - H(34);
        switch (t.notifPos) {
            case SMKD_POS_TOP_LEFT:      nx = sx + W(48); ny = sy + H(168); break;
            case SMKD_POS_TOP_CENTER:    nx = sx + (sw - nw) / 2; ny = sy + H(168); break;
            case SMKD_POS_TOP_RIGHT:     nx = sx + sw - nw - W(48); ny = sy + H(168); break;
            case SMKD_POS_BOTTOM_LEFT:   nx = sx + W(48); break;
            case SMKD_POS_BOTTOM_CENTER: nx = sx + (sw - nw) / 2; break;
            case SMKD_POS_BOTTOM_RIGHT:  nx = sx + sw - nw - W(48); break;
        }
        c.FillRoundedRect(nx, ny, nw, nh, nh / 2, 0x0E131Bu, 250);
        c.StrokeRoundedRect(nx, ny, nw, nh, nh / 2, 2, hiText, 255);
        if (const ImageBuffer* trImg = GetCachedImage(srv.crestAsset)) {
            c.BlitImage(*trImg, nx + W(16), ny + H(11), H(74), H(74));
        }
        std::string tt = st.previewToastActive ? st.previewToastTitle : t.notifPrefix;
        std::string tb = st.previewToastActive ? st.previewToastBody  : (t.gamertag + " - " + std::to_string(t.gamerscore) + "G");
        c.DrawText(tt, nx + H(106), ny + H(42), 18, ui::kWhite, nw - H(130));
        c.DrawText(tb, nx + H(106), ny + H(72), 14, hiText, nw - H(130));
    }
}

// ─── Render Screen ───────────────────────────────────────────────────────────

void RenderFrame(Canvas& c, const AppState& st, const std::vector<RowItem>& rows) {
    const StealthServerMeta& srv = GetStealthServerMeta(st.cfg.stealthServer);
    const bool isNinja = (st.cfg.stealthServer == SMKD_STEALTH_NINJA);
    const uint32_t acc = StripAlpha(srv.primaryAccent);
    const uint32_t sec = StripAlpha(srv.secondaryAccent);
    const uint32_t hiText = isNinja ? ui::kNinjaHi : ui::kRetailHi;

    c.Clear(ui::kVoid);
    c.FillRectGradH(0, 0, Canvas::Width, 108, BlendColor(ui::kVoid, acc, 0.25f), BlendColor(ui::kVoid, sec, 0.10f), 255);
    c.FillRectGradH(0, 108, Canvas::Width, 3, acc, sec, 255);

    // Header Branding + Real Orb
    if (const ImageBuffer* orb = GetCachedImage(srv.orbAsset)) {
        c.BlitImage(*orb, 52, 22, 64, 64);
    } else {
        c.FillRoundedRect(52, 22, 64, 64, 32, acc, 255);
    }
    c.DrawText("XBOX 360 + NiNJA STUDIO", 132, 54, 28, ui::kWhite, 520);
    c.DrawText("PS4 1:1 Overhaul v" + std::string(kThemeAppVersion) + "  (" + kThemeTitleId + ")", 132, 84, 16, hiText, 520);

    // Minimal 2-Tab Bar (XBOX 360 main + compact LOGS via L1/R1)
    static const char* kTabs[2] = { "XBOX 360", "LOGS" };
    int tx = 720;
    for (int i = 0; i < 2; ++i) {
        bool act = (static_cast<int>(st.tab) == i);
        int tw = c.MeasureText(kTabs[i], 20) + 48;
        c.FillRoundedRect(tx, 30, tw, 52, 6, act ? acc : ui::kPanel, 255);
        c.StrokeRoundedRect(tx, 30, tw, 52, 6, act ? 2 : 1, act ? hiText : ui::kLine, 255);
        c.DrawText(kTabs[i], tx + 24, 63, 20, act ? ui::kWhite : ui::kSilver, tw);
        tx += tw + 16;
    }
    c.DrawText("[L1 / R1] Logs", tx + 10, 62, 16, ui::kSilver, 180);

    // Shell Status Badge
    const bool live = st.shell.recentlyActive;
    c.FillRoundedRect(1560, 28, 304, 56, 6, ui::kPanel, 255);
    c.StrokeRoundedRect(1560, 28, 304, 56, 6, 2, live ? ui::kOk : ui::kWarn, 255);
    c.DrawText(live ? "SHELL: ONLINE" : "SHELL: STANDBY", 1584, 54, 17, live ? ui::kOk : ui::kWarn, 260);
    c.DrawText(st.hookEnabled ? "AUTO-BOOT: ON" : "AUTO-BOOT: OFF", 1584, 76, 14, ui::kSilver, 260);

    const int tIdx = static_cast<int>(st.tab);
    const int sel  = st.sel[tIdx];

    if (st.tab == TabId::Xbox360) {
        // Left Focused Essential Controls (5 clean rows, zero clutter, zero text overlap)
        constexpr int lx = 56, ly = 132, lw = 636, rowH = 92, gap = 14;
        for (size_t i = 0; i < rows.size(); ++i) {
            bool foc = (static_cast<int>(i) == sel);
            int ry = ly + static_cast<int>(i) * (rowH + gap);
            uint32_t bg = rows[i].isHero ? (foc ? acc : BlendColor(ui::kPanel, acc, 0.48f))
                                         : (foc ? ui::kRowFocus : ui::kPanel);
            c.FillRoundedRect(lx, ry, lw, rowH, 8, bg, 255);
            c.StrokeRoundedRect(lx, ry, lw, rowH, 8, foc ? 2 : 1, foc ? hiText : ui::kLine, 255);
            c.FillRect(lx + 2, ry + 10, 6, rowH - 20, foc ? hiText : acc, 255);

            constexpr int valBoxW = 228;
            const int leftMaxW = lw - valBoxW - 44;
            c.DrawText(rows[i].label, lx + 20, ry + 38, 21, ui::kWhite, leftMaxW);
            c.DrawText(rows[i].hint,  lx + 20, ry + 68, 15, (rows[i].isHero && foc) ? 0xF1F5F9u : ui::kSilver, leftMaxW);

            // Dedicated dark value pill guarantees unmistakable contrast
            int vx = lx + lw - valBoxW - 14;
            int vy = ry + 20;
            int vh = rowH - 40;
            c.FillRoundedRect(vx, vy, valBoxW, vh, 6, ui::kPanelDeep, 255);
            c.StrokeRoundedRect(vx, vy, valBoxW, vh, 6, 1, foc ? hiText : ui::kLine, 255);
            int vw = c.MeasureText(rows[i].valueText, 17);
            int textX = vx + std::max(10, (valBoxW - std::min(valBoxW - 16, vw)) / 2);
            c.DrawText(rows[i].valueText, textX, vy + 33, 17, foc ? hiText : ui::kWhite, valBoxW - 16);
        }

        // Left Bottom Real PS4 Identity, Trophy->Gamerscore & Installed Games Card
        constexpr int cy = 670, ch = 290;
        c.FillRoundedRect(lx, cy, lw, ch, 8, ui::kPanel, 255);
        c.StrokeRoundedRect(lx, cy, lw, ch, 8, 2, acc, 255);
        if (const ImageBuffer* crest = GetCachedImage(srv.crestAsset)) {
            c.BlitImage(*crest, lx + 20, cy + 20, 82, 82);
        }
        c.DrawText("PS4 ACCOUNT & TROPHY MIRROR", lx + 120, cy + 44, 19, ui::kWhite, lw - 140);
        c.DrawText(st.cfg.gamertag + "   |   " + std::to_string(st.cfg.gamerscore) + " G", lx + 120, cy + 74, 18, hiText, lw - 140);
        std::string uidStr = "UID: 0x" + ([&]() {
            char b[16];
            std::snprintf(b, sizeof(b), "%08x", static_cast<unsigned>(st.cfg.activeUserId));
            return std::string(b);
        })() + "   |   Games Indexed: " + std::to_string(st.games.size());
        c.DrawText(uidStr, lx + 120, cy + 102, 14, ui::kSilver, lw - 140);

        c.FillRect(lx + 20, cy + 118, lw - 40, 2, ui::kLine, 255);
        c.FillRoundedRect(lx + 20, cy + 132, lw - 40, 58, 6, ui::kPanelDeep, 255);
        std::string trLine = "Platinum: " + std::to_string(st.cfg.trophyPlatinum) +
                             "   Gold: " + std::to_string(st.cfg.trophyGold) +
                             "   Silver: " + std::to_string(st.cfg.trophySilver) +
                             "   Bronze: " + std::to_string(st.cfg.trophyBronze);
        c.DrawText(trLine, lx + 34, cy + 167, 16, ui::kWhite, lw - 68);

        std::string gamesLine = "Games: ";
        for (size_t gi = 0; gi < st.games.size() && gi < 3; ++gi) {
            if (gi > 0) gamesLine += "  |  ";
            gamesLine += st.games[gi].title;
        }
        if (st.games.empty()) gamesLine += "Scanning /user/appmeta...";
        c.DrawText(gamesLine, lx + 20, cy + 224, 15, ui::kSilver, lw - 40);
        c.DrawText("Shortcuts: [L1+R1+Options] 360 Guide   |   [L1+R1+Square] Toggle PS4/360",
                   lx + 20, cy + 260, 14, hiText, lw - 40);

        // Right Live Animated 1:1 Xbox 360 TV Preview
        RenderXbox360Stage(c, st, 720, 132, 1144, 644);

        // Right Bottom NiNJA / Retail Telemetry Card
        constexpr int dx = 720, dy = 796, dw = 1144, dh = 164;
        c.FillRoundedRect(dx, dy, dw, dh, 8, ui::kPanel, 255);
        c.StrokeRoundedRect(dx, dy, dw, dh, 8, 2, acc, 255);
        if (const ImageBuffer* tr = GetCachedImage(srv.crestAsset)) {
            c.BlitImage(*tr, dx + 22, dy + 22, 120, 120);
        }
        c.DrawText("ACTIVE PERSONA: " + std::string(srv.name), dx + 166, dy + 52, 23, ui::kWhite, 940);
        c.DrawText(srv.kvText, dx + 166, dy + 90, 17, hiText, 940);
        c.DrawText(st.hasCrash ? ("WARNING: " + st.crashBanner) : "Contrast-verified dark obsidian/emerald/royal surfaces active.",
                   dx + 166, dy + 128, 15, st.hasCrash ? ui::kErr : ui::kSilver, 940);
    } else {
        // Compact Logs & System View
        constexpr int lx = 56, ly = 132, lw = 636, rowH = 88, gap = 14;
        for (size_t i = 0; i < rows.size(); ++i) {
            bool foc = (static_cast<int>(i) == sel);
            int ry = ly + static_cast<int>(i) * (rowH + gap);
            c.FillRoundedRect(lx, ry, lw, rowH, 8, foc ? ui::kRowFocus : ui::kPanel, 255);
            c.StrokeRoundedRect(lx, ry, lw, rowH, 8, foc ? 2 : 1, foc ? hiText : ui::kLine, 255);
            c.DrawText(rows[i].label, lx + 20, ry + 36, 20, ui::kWhite, 380);
            c.DrawText(rows[i].hint,  lx + 20, ry + 64, 15, ui::kSilver, 380);
            c.FillRoundedRect(lx + lw - 190, ry + 20, 174, 48, 6, ui::kPanelDeep, 255);
            int vw = c.MeasureText(rows[i].valueText, 16);
            c.DrawText(rows[i].valueText, lx + lw - 190 + std::max(8, (174 - vw) / 2), ry + 50, 16, foc ? hiText : ui::kOk, 160);
        }

        constexpr int cx = 720, cy = 132, cw = 1144, ch = 828;
        c.FillRoundedRect(cx, cy, cw, ch, 8, ui::kPanel, 255);
        c.StrokeRoundedRect(cx, cy, cw, ch, 8, 1, ui::kLine, 255);
        c.DrawText("LIVE DIAGNOSTIC LOGS (/user/data/SmackdThemes/logs/)   |   [L2 / R2] Scroll",
                   cx + 24, cy + 40, 19, ui::kWhite, cw - 48);
        c.FillRect(cx + 24, cy + 56, cw - 48, 2, acc, 255);

        int maxVis = 20;
        int total  = static_cast<int>(st.logLines.size());
        int endIdx = std::max(0, total - st.logScroll);
        int startI = std::max(0, endIdx - maxVis);
        for (int li = startI; li < endIdx; ++li) {
            const std::string& ln = st.logLines[static_cast<size_t>(li)];
            uint32_t lc = ui::kSilver;
            if (ln.find("CRASH") != std::string::npos || ln.find("ERR") != std::string::npos) lc = ui::kErr;
            else if (ln.find("BOOT") != std::string::npos || ln.find("OK") != std::string::npos) lc = ui::kOk;
            else if (ln.find("WARN") != std::string::npos) lc = ui::kWarn;
            c.DrawText(ln, cx + 24, cy + 94 + (li - startI) * 35, 16, lc, cw - 48);
        }
    }

    // Bottom Status Bar
    c.FillRect(0, 988, Canvas::Width, 92, ui::kPanelDeep, 240);
    c.FillRect(0, 988, Canvas::Width, 2, ui::kLine, 255);
    c.DrawText(st.statusBanner, 56, 1026, 19, StripAlpha(st.statusColor), 1200);
    c.DrawText("[D-Pad] Adjust   [X] Apply/Select   [Square] Test Toast   [O] Exit",
               1260, 1054, 16, ui::kWhite, 604);

    // Auto-Updater Overlay
    if (!st.updDismissed && (st.updAvailable || st.updDownloading || st.updFailed)) {
        c.FillRect(0, 0, Canvas::Width, Canvas::Height, 0x040508u, 220);
        constexpr int mx = 460, my = 320, mw = 1000, mh = 360;
        c.FillRoundedRect(mx, my, mw, mh, 8, ui::kPanel, 255);
        c.StrokeRoundedRect(mx, my, mw, mh, 8, 2, st.updFailed ? ui::kErr : acc, 255);
        c.DrawText("SMACKDTHEMES AUTO-UPDATER", mx + 36, my + 56, 28, ui::kWhite, mw - 72);
        c.DrawText("New Release: v" + st.updVersion + "  (Installed: v" + kThemeAppVersion + ")", mx + 36, my + 98, 19, hiText, mw - 72);
        c.DrawText(st.updStatus, mx + 36, my + 148, 20, st.updFailed ? ui::kErr : ui::kOk, mw - 72);
        c.FillRoundedRect(mx + 36, my + 190, mw - 72, 22, 6, ui::kVoid, 255);
        int fw = std::max(12, ((mw - 72) * std::max(0, std::min(100, st.updPercent))) / 100);
        c.FillRoundedRectGradH(mx + 36, my + 190, fw, 22, 6, acc, sec, 255);
        c.DrawText(st.updDownloading ? "Closing -> 1s delay -> PayLoader installing..." : "[Cross] Install Now   [Circle] Dismiss",
                   mx + 36, my + 306, 18, ui::kWhite, mw - 72);
    }
}

} // namespace

int main() {
    InstallAppCrashHandlers();

    ThemePaths paths;

    // Step 1: Preload font, PRXs, updater ELF, and all 7 real-derived PNGs BEFORE EscapeSandbox().
    LogInit();
    g_appStage = "preload_app0";
    std::string fontBytes;
    if (!ReadWholeFile(paths.appRoot + "/assets/fonts/NotoSans-Regular.ttf", fontBytes)) {
        ReadWholeFile("assets/fonts/NotoSans-Regular.ttf", fontBytes);
    }
    if (!ReadWholeFile(paths.appRoot + "/assets/" + SMKD_SHELL_PRX_NAME, g_shellPrxBytes)) {
        ReadWholeFile("smackdthemeshell/build/" + std::string(SMKD_SHELL_PRX_NAME), g_shellPrxBytes);
    }
    if (!ReadWholeFile(paths.appRoot + "/assets/" + SMKD_HOOK_PRX_NAME, g_hookPrxBytes)) {
        ReadWholeFile("smackdthemehook/build/" + std::string(SMKD_HOOK_PRX_NAME), g_hookPrxBytes);
    }
    if (!ReadWholeFile(paths.appRoot + "/assets/updater.elf", g_updaterElfBytes)) {
        ReadWholeFile("thememanager/updater/updater.elf", g_updaterElfBytes);
    }
    SetBundledPluginBytes(g_shellPrxBytes, g_hookPrxBytes);
    PreloadAndDecodeX360Assets(paths);

    // Step 2: Escape sandbox.
    g_appStage = "escape_sandbox";
    if (!EscapeSandbox()) {
        LogMessage(LogLevel::Warn, "EscapeSandbox failed (continuing)");
    }

    // Step 3: Initialize logs, stage PNG assets, index installed games & local PS4 accounts/trophies.
    EnsureDirectoryTree(paths.themeDir);
    EnsureDirectoryTree(paths.logsDir);
    EnsureDirectoryTree(paths.profilesDir);
    LogEnableFile(SMKD_APP_LOG);
    LogMessage(LogLevel::Info, "=== SmackdThemes v%s (%s) starting ===", kThemeAppVersion, kThemeTitleId);
    StageX360Assets(paths);

    // Step 4: Initialize Display + Font.
    PlatformDisplay display;
    if (!display.Init()) {
        RestoreSandbox();
        LogClose();
        return 1;
    }

    Canvas canvas;
    canvas.InitFont(fontBytes);

    AppState st;
    st.paths = paths;
    st.cfg   = MakeXbox360Config(SMKD_X360_NXE, SMKD_STEALTH_RETAIL);
    LoadThemeConfig(st.paths, st.cfg);
    st.games = ScanInstalledGames(st.paths, true);
    DecodeInstalledGameIcons(st.games);
    st.accounts = ScanLocalPs4Accounts(st.paths, true);

    // Match saved activeUserId if present, otherwise use foreground PS4 user
    st.accountIdx = 0;
    if (st.cfg.activeUserId != 0) {
        for (size_t i = 0; i < st.accounts.size(); ++i) {
            if (st.accounts[i].userId == st.cfg.activeUserId) {
                st.accountIdx = static_cast<int>(i);
                break;
            }
        }
    }
    ApplySelectedAccountToConfig(st);
    SyncDerivedThemeFields(st);
    RefreshSystemState(st);
    TriggerPreviewToast(st, st.cfg.notifPrefix, st.cfg.gamertag + " - " + std::to_string(st.cfg.gamerscore) + "G");

#ifdef __ORBIS__
    sceSystemServiceHideSplashScreen();
#endif

    EnsureUpdateNetInit();
    StartUpdateCheck(st.cfg.autoUpdate);

    g_appStage = "main_loop";
    bool quit = false;
    uint32_t prevButtons = 0;
    uint64_t nextRepeatUs = 0;

    while (!quit) {
        st.nowUs = display.NowMicros();

        // Poll SceShellUI live status every 500ms so SHELL: ONLINE updates automatically
        if (st.nowUs - st.lastShellPollUs >= 500000ull) {
            st.lastShellPollUs = st.nowUs;
            st.shell = ReadShellStatus(st.paths);
        }

        bool shouldCloseForUpdate = false;
        {
            std::lock_guard<std::mutex> lock(g_updMutex);
            st.updAvailable   = g_upd.available;
            st.updDownloading = g_upd.downloading;
            st.updFailed      = g_upd.failed;
            st.updPercent     = g_upd.percent;
            st.updVersion     = g_upd.version;
            if (!g_upd.status.empty()) st.updStatus = g_upd.status;
            shouldCloseForUpdate = g_upd.closeForPayload;
        }
        if (shouldCloseForUpdate) {
            RenderFrame(canvas, st, BuildRows(st));
            display.PresentPixels(canvas.Pixels());
            CloseForUpdate();
        }

        if (st.editingGamertag && ImeDialogIsNativeActive()) {
            std::string entered;
            ImePollStatus ps = ImeDialogPoll(entered);
            if (ps == ImePollStatus::Confirmed) {
                st.cfg.gamertag = entered;
                SyncDerivedThemeFields(st);
                st.editingGamertag = false;
            } else if (ps == ImePollStatus::Cancelled) {
                st.editingGamertag = false;
            }
        }

        RawPadState raw{};
        display.ReadRawPad(raw);
        uint32_t cur = raw.buttons;
        if (raw.leftY < -50) cur |= static_cast<uint32_t>(PadButton::Up);
        if (raw.leftY > 50)  cur |= static_cast<uint32_t>(PadButton::Down);
        if (raw.leftX < -50) cur |= static_cast<uint32_t>(PadButton::Left);
        if (raw.leftX > 50)  cur |= static_cast<uint32_t>(PadButton::Right);

        uint32_t edge = cur & ~prevButtons;
        constexpr uint32_t kRepeatMask =
            static_cast<uint32_t>(PadButton::Up) | static_cast<uint32_t>(PadButton::Down) |
            static_cast<uint32_t>(PadButton::Left) | static_cast<uint32_t>(PadButton::Right);
        if ((edge & kRepeatMask) != 0) nextRepeatUs = st.nowUs + 260000ull;
        else if ((cur & kRepeatMask) != 0 && st.nowUs >= nextRepeatUs) {
            edge |= (cur & kRepeatMask);
            nextRepeatUs = st.nowUs + 90000ull;
        }
        prevButtons = cur;
        auto pressed = [&](PadButton b) -> bool { return (edge & static_cast<uint32_t>(b)) != 0; };

        std::vector<RowItem> rows = BuildRows(st);
        const int tIdx = static_cast<int>(st.tab);
        if (rows.empty()) st.sel[tIdx] = 0;
        else if (st.sel[tIdx] >= static_cast<int>(rows.size())) st.sel[tIdx] = static_cast<int>(rows.size()) - 1;

        if (!st.editingGamertag && !st.updDismissed && (st.updAvailable || st.updDownloading || st.updFailed)) {
            if (!st.updDownloading) {
                if (pressed(PadButton::Cross)) StartUpdateInstallAsync();
                else if (pressed(PadButton::Circle)) st.updDismissed = true;
            }
        } else if (!st.editingGamertag) {
            if (pressed(PadButton::Circle)) {
                quit = true;
            } else if (pressed(PadButton::L1) || pressed(PadButton::R1)) {
                st.tab = (st.tab == TabId::Xbox360) ? TabId::Logs : TabId::Xbox360;
                if (st.tab == TabId::Logs) RefreshSystemState(st);
            } else if (pressed(PadButton::Up) && !rows.empty()) {
                st.sel[tIdx] = (st.sel[tIdx] - 1 + static_cast<int>(rows.size())) % static_cast<int>(rows.size());
            } else if (pressed(PadButton::Down) && !rows.empty()) {
                st.sel[tIdx] = (st.sel[tIdx] + 1) % static_cast<int>(rows.size());
            } else if (pressed(PadButton::Left) && !rows.empty()) {
                AdjustRow(st, rows[static_cast<size_t>(st.sel[tIdx])].act, -1);
            } else if (pressed(PadButton::Right) && !rows.empty()) {
                AdjustRow(st, rows[static_cast<size_t>(st.sel[tIdx])].act, +1);
            } else if (pressed(PadButton::Cross) && !rows.empty()) {
                TriggerRowCross(st, rows[static_cast<size_t>(st.sel[tIdx])].act);
            } else if (pressed(PadButton::Square)) {
                TriggerRowCross(st, ACT_TEST_TOAST);
            } else if (pressed(PadButton::Triangle)) {
                ApplyLiveToPs4(st);
            } else if (pressed(PadButton::L2) && st.tab == TabId::Logs) {
                int maxOff = std::max(0, static_cast<int>(st.logLines.size()) - 20);
                st.logScroll = std::min(maxOff, st.logScroll + 5);
            } else if (pressed(PadButton::R2) && st.tab == TabId::Logs) {
                st.logScroll = std::max(0, st.logScroll - 5);
            }
        }

        if (st.previewToastActive &&
            st.nowUs - st.previewToastStartUs > static_cast<uint64_t>(st.cfg.notifDurMs) * 1000ull) {
            st.previewToastActive = false;
        }

        rows = BuildRows(st);
        RenderFrame(canvas, st, rows);
        display.PresentPixels(canvas.Pixels());
    }

    display.Shutdown();
    LogMessage(LogLevel::Info, "SmackdThemes exited cleanly");
    ExitApplication(0);
}
