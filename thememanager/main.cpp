// thememanager/main.cpp
// C++17 / #GetSmackd Themes Studio (SMKD00004): Xbox 360, Stealth & custom PS4 HUD/notification customizer / PS4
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
    sa.sa_flags = 0x0044; // SA_SIGINFO | SA_RESETHAND
    g_appSigaction(11, &sa, nullptr);
    g_appSigaction(10, &sa, nullptr);
    g_appSigaction(4,  &sa, nullptr);
    g_appSigaction(6,  &sa, nullptr);
    g_appSigaction(8,  &sa, nullptr);
#endif
}

// ─── Studio Palette & Layout Constants ───────────────────────────────────────

namespace pal {
constexpr uint32_t kBg0      = 0x070A18u;
constexpr uint32_t kBg1      = 0x0E132Cu;
constexpr uint32_t kCard     = 0x131A3Au;
constexpr uint32_t kCardSel  = 0x1C2654u;
constexpr uint32_t kBorder   = 0x2B376Au;
constexpr uint32_t kPink     = 0xFFFF3DA6u;
constexpr uint32_t kBlue     = 0xFF38A8FFu;
constexpr uint32_t kGreen    = 0xFF3BE0B0u;
constexpr uint32_t kWarn     = 0xFFFFC857u;
constexpr uint32_t kErr      = 0xFFFF5C7Au;
constexpr uint32_t kText     = 0xFFF5F7FFu;
constexpr uint32_t kSub      = 0xFFAAB6DAu;
constexpr uint32_t kMuted    = 0xFF6E7AA8u;
} // namespace pal

enum class Tab {
    Presets = 0,
    Notifications,
    LayoutHud,
    Profiles,
    SystemLogs,
    Count
};

const char* TabName(Tab t) {
    switch (t) {
        case Tab::Presets:       return "1. Presets";
        case Tab::Notifications: return "2. Notifications";
        case Tab::LayoutHud:     return "3. Layout & HUD";
        case Tab::Profiles:      return "4. Profiles";
        case Tab::SystemLogs:    return "5. System & Logs";
        default:                 return "";
    }
}

enum class ItemKind {
    Action,
    CycleInt,
    SliderInt,
    SliderFloat,
    ToggleBool,
    ColorSwatch,
    TextEdit,
    ProfileEntry
};

struct EditorItem {
    std::string label;
    std::string hint;
    ItemKind    kind = ItemKind::Action;
    std::string valueText;
    uint32_t    swatchColor = 0;
    float       progress01  = -1.0f; // >=0 draws slider bar
    int         actionId    = 0;
    std::string profileName;
};

enum ActionId {
    ACT_APPLY_PRESET_BASE = 100,
    ACT_TEST_TOAST        = 200,
    ACT_SAVE_PROFILE_NEW  = 300,
    ACT_INSTALL_SHELL     = 400,
    ACT_TOGGLE_HOOK       = 401,
    ACT_TOGGLE_GUIDE      = 402,
    ACT_EXPORT_LOGS       = 403,
    ACT_CLEAR_LOGS        = 404,
    ACT_REFRESH_STATUS    = 405,
    ACT_CHECK_UPDATE      = 406,
    ACT_TOGGLE_AUTO_UPD   = 407,
};

enum TextFieldId {
    TXT_NONE = 0,
    TXT_NOTIF_BADGE,
    TXT_NOTIF_PREFIX,
    TXT_BAR_LEFT,
    TXT_BAR_RIGHT,
    TXT_GUIDE_TITLE,
    TXT_GUIDE_SUBTITLE,
    TXT_NEW_PROFILE,
};

struct AppState {
    ThemePaths paths;
    ThemeConfig cfg;
    ShellStatus shell;
    bool hookEnabled = false;
    bool hasCrash    = false;
    std::string crashBanner;

    Tab tab = Tab::Presets;
    int sel[5] = {0, 0, 0, 0, 0};
    int scroll[5] = {0, 0, 0, 0, 0};

    std::vector<std::string> profiles;
    std::vector<std::string> logLines;
    int logScroll = 0;

    std::string statusBanner = "Ready. Pick a preset or customize anything, then press Triangle to Apply Live.";
    uint32_t    statusColor  = pal::kGreen;

    // Live animated preview toast
    bool     previewToastActive = true;
    uint64_t previewToastStartUs = 0;
    std::string previewToastTitle;
    std::string previewToastBody;

    // Pending OSK text edit
    TextFieldId pendingText = TXT_NONE;
    uint64_t    nowUs = 0;

    // Auto-updater UI mirror
    bool updAvailable   = false;
    bool updDownloading = false;
    bool updFailed      = false;
    bool updDismissed   = false;
    int  updPercent     = 0;
    std::string updVersion;
    std::string updStatus;
};

// ─── Background Auto-Updater State ───────────────────────────────────────────

struct UpdateShared {
    bool available   = false;
    bool downloading = false;
    bool failed      = false;
    bool closeForPayload = false;
    int  percent     = 0;
    std::string version;
    std::string pkgName;
    std::string sha256;
    std::string url;
    std::string status;
};

std::mutex   g_updMutex;
UpdateShared g_upd;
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
    LogMessage(LogLevel::Info, "Closing SmackdThemes so updater payload can install and reopen");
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
        // Poll progress into g_upd.percent while downloading
        bool dlDone = false;
        bool dlOk = false;
        std::thread progWatcher([&]() {
            while (!dlDone) {
                {
                    std::lock_guard<std::mutex> lock(g_updMutex);
                    g_upd.percent = pct.load();
                }
                usleep(120000);
            }
        });
        dlOk = DownloadThemeUpdatePkg(url, partPath, pct);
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
            if (!ReadWholeFile(partPath, data)) {
                dlOk = false;
                errMsg = "Could not read downloaded PKG.";
            } else {
                const std::string gotSha = Sha256HexString(data);
                data.clear();
                data.shrink_to_fit();
                if (gotSha != wantSha) {
                    dlOk = false;
                    errMsg = "SHA-256 mismatch on update PKG.";
                    LogMessage(LogLevel::Warn, "Update SHA mismatch want=%s got=%s", wantSha.c_str(), gotSha.c_str());
                }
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
                    errMsg = "Failed to move PKG to " + finalPath;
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

        // Write request for updater.elf: delay 1000ms after closing, install new PKG, and auto-reopen.
        {
            std::lock_guard<std::mutex> lock(g_updMutex);
            g_upd.status = "Sending updater payload (1s delay -> install -> reopen)...";
        }
        EnsureDirectoryTree(SMKD_THEME_DIR);
        const uint32_t uid = ResolveForegroundUserId();
        WriteUpdateRequestFile(kUpdateReqPath, static_cast<int>(getpid()), uid,
                               kThemeTitleId, finalPath, 1000);

        std::string payErr;
        if (DispatchUpdaterPayload(g_updaterElfBytes, kUpdateAckPath, payErr)) {
            LogMessage(LogLevel::Info, "Updater payload ACK OK; closing app for install + reopen");
            std::lock_guard<std::mutex> lock(g_updMutex);
            g_upd.downloading = false;
            g_upd.closeForPayload = true;
            g_upd.status = "Closing app now — payload installs v" + ver + " after 1s & reopens!";
            return;
        }

        // Fallback if GoldHEN BinLoader (port 9090) is off: overwrite-install directly in app.
        LogMessage(LogLevel::Warn, "PayLoader unavailable (%s); trying in-app overwrite install", payErr.c_str());
        std::string overMsg;
        if (InstallerInit() && InstallerOverwriteLocal(finalPath, kThemeTitleId, overMsg)) {
            std::string launchErr;
            if (InstallerLaunchTitle(kThemeTitleId, launchErr)) {
                std::lock_guard<std::mutex> lock(g_updMutex);
                g_upd.downloading = false;
                g_upd.closeForPayload = true;
                g_upd.status = "Installed v" + ver + "! Reopening app...";
                return;
            }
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
        if (!info.ok) {
            LogMessage(LogLevel::Info, "Update check skipped: %s", info.error.c_str());
            return;
        }
        const bool newer = IsNewerThemeVersion(info.version, kThemeAppVersion);
        LogMessage(LogLevel::Info, "Update check: current=%s remote=%s newer=%d",
                   kThemeAppVersion, info.version.c_str(), newer ? 1 : 0);
        if (!newer) {
            std::lock_guard<std::mutex> lock(g_updMutex);
            g_upd.status = "Up to date (v" + std::string(kThemeAppVersion) + ")";
            return;
        }
        {
            std::lock_guard<std::mutex> lock(g_updMutex);
            g_upd.available = true;
            g_upd.version   = info.version;
            g_upd.pkgName   = info.pkgName;
            g_upd.sha256    = info.sha256;
            g_upd.url       = info.url;
            g_upd.status    = "Update v" + info.version + " ready!";
        }
        if (autoInstall) {
            StartUpdateInstallAsync();
        }
    });
}

void SetStatus(AppState& st, const std::string& msg, uint32_t col = pal::kGreen) {
    st.statusBanner = msg;
    st.statusColor  = col;
}

void TriggerPreviewToast(AppState& st, const std::string& title, const std::string& body) {
    st.previewToastActive  = true;
    st.previewToastStartUs = st.nowUs;
    st.previewToastTitle   = title;
    st.previewToastBody    = body;
}

uint32_t StripAlpha(uint32_t argb) { return argb & 0x00FFFFFFu; }

std::string SwatchName(uint32_t argb) {
    const auto& sw = GetColorSwatches();
    for (const auto& s : sw) {
        if ((s.argb & 0x00FFFFFFu) == (argb & 0x00FFFFFFu)) return s.name;
    }
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%06X", argb & 0x00FFFFFFu);
    return buf;
}

void RefreshSystemState(AppState& st) {
    st.shell       = ReadShellStatus(st.paths);
    st.hookEnabled = IsDefaultHookEnabled(st.paths);
    st.profiles    = ListProfiles(st.paths);
    st.hasCrash    = HasAnyCrashLogs(st.paths, st.crashBanner);
    st.logLines    = ReadCombinedLogTail(st.paths, 120);
}

// ─── Build Items for Active Tab ──────────────────────────────────────────────

std::vector<EditorItem> BuildItems(const AppState& st) {
    std::vector<EditorItem> items;
    const ThemeConfig& c = st.cfg;

    if (st.tab == Tab::Presets) {
        const auto& presets = GetBuiltInPresets();
        for (size_t i = 0; i < presets.size(); ++i) {
            EditorItem it;
            it.label = presets[i].name;
            it.hint  = presets[i].subtitle;
            it.kind  = ItemKind::Action;
            it.swatchColor = presets[i].previewAccent;
            it.valueText = (c.presetName == presets[i].name) ? "ACTIVE" : "Apply";
            it.actionId  = ACT_APPLY_PRESET_BASE + static_cast<int>(i);
            items.push_back(std::move(it));
        }
    } else if (st.tab == Tab::Notifications) {
        auto addColor = [&](const char* lbl, const char* hint, uint32_t col) {
            EditorItem it;
            it.label = lbl; it.hint = hint; it.kind = ItemKind::ColorSwatch;
            it.swatchColor = col; it.valueText = SwatchName(col);
            items.push_back(std::move(it));
        };
        {
            EditorItem it;
            it.label = "Notification Style";
            it.hint  = "Choose Xbox 360 Pill, Stealth Neon Bar, PS4 Glass, or Minimal";
            it.kind  = ItemKind::CycleInt;
            it.valueText = NotifStyleName(c.notifStyle);
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Screen Position";
            it.hint  = "Where notifications pop up (Xbox 360 uses Bottom-Center; Stealth uses Top-Right)";
            it.kind  = ItemKind::CycleInt;
            it.valueText = NotifPosName(c.notifPos);
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Duration (Seconds)";
            it.hint  = "How long each notification stays visible on screen";
            it.kind  = ItemKind::SliderInt;
            char b[32]; std::snprintf(b, sizeof(b), "%.1fs", c.notifDurMs / 1000.0f);
            it.valueText = b;
            it.progress01 = static_cast<float>(c.notifDurMs - 1500) / static_cast<float>(15000 - 1500);
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Toast Width";
            it.hint  = "Horizontal width in pixels (Left/Right adjusts by 20px)";
            it.kind  = ItemKind::SliderInt;
            it.valueText = std::to_string(c.notifW) + " px";
            it.progress01 = static_cast<float>(c.notifW - 360) / static_cast<float>(1100 - 360);
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Toast Height";
            it.hint  = "Vertical height in pixels";
            it.kind  = ItemKind::SliderInt;
            it.valueText = std::to_string(c.notifH) + " px";
            it.progress01 = static_cast<float>(c.notifH - 64) / static_cast<float>(220 - 64);
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Border Thickness";
            it.hint  = "0px disables border; 2-4px gives crisp Xbox/Stealth outline";
            it.kind  = ItemKind::SliderInt;
            it.valueText = std::to_string(c.notifBorderW) + " px";
            it.progress01 = static_cast<float>(c.notifBorderW) / 8.0f;
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Toast Opacity";
            it.hint  = "Transparency level of the notification card";
            it.kind  = ItemKind::SliderFloat;
            char b[16]; std::snprintf(b, sizeof(b), "%d%%", static_cast<int>(c.notifOpacity * 100.0f + 0.5f));
            it.valueText = b;
            it.progress01 = (c.notifOpacity - 0.1f) / 0.9f;
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Hide Stock PS4 Popup";
            it.hint  = "ON replaces Sony's default top-left box with your custom toast";
            it.kind  = ItemKind::ToggleBool;
            it.valueText = c.notifSuppress ? "ON (Replace)" : "OFF (Show Both)";
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Badge Tag Text";
            it.hint  = "Short badge inside toast (e.g. 360, STEALTH, VIP, GH) - Cross to edit";
            it.kind  = ItemKind::TextEdit;
            it.valueText = c.notifBadge;
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Toast Title Prefix";
            it.hint  = "Header text on every toast (e.g. Achievement Unlocked) - Cross to edit";
            it.kind  = ItemKind::TextEdit;
            it.valueText = c.notifPrefix;
            items.push_back(std::move(it));
        }
        addColor("Background Color", "Main toast fill color (Left/Right cycles swatches)", c.notifBg);
        addColor("Accent / Ring Color", "Glow stripe and Xbox/Stealth badge color", c.notifAccent);
        addColor("Border Color", "Outer frame color around toast", c.notifBorder);
        addColor("Title Text Color", "Header text color", c.notifTitleC);
        addColor("Body Text Color", "Message text color", c.notifBodyC);
    } else if (st.tab == Tab::LayoutHud) {
        auto addColor = [&](const char* lbl, const char* hint, uint32_t col) {
            EditorItem it;
            it.label = lbl; it.hint = hint; it.kind = ItemKind::ColorSwatch;
            it.swatchColor = col; it.valueText = SwatchName(col);
            items.push_back(std::move(it));
        };
        {
            EditorItem it;
            it.label = "Status Bar Placement";
            it.hint  = "Top bar, Bottom bar, or Hidden";
            it.kind  = ItemKind::CycleInt;
            it.valueText = BarModeName(c.barMode);
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Status Bar Height";
            it.hint  = "Height of top/bottom bar in pixels";
            it.kind  = ItemKind::SliderInt;
            it.valueText = std::to_string(c.barH) + " px";
            it.progress01 = static_cast<float>(c.barH - 28) / static_cast<float>(96 - 28);
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Show Uptime Clock";
            it.hint  = "Display live session uptime on the right side of the bar";
            it.kind  = ItemKind::ToggleBool;
            it.valueText = c.barShowClock ? "ON" : "OFF";
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Bar Left Label";
            it.hint  = "Custom branding/server banner text on left - Cross to edit";
            it.kind  = ItemKind::TextEdit;
            it.valueText = c.barLeft;
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Bar Right Tag";
            it.hint  = "Gamertag or Server status text on right - Cross to edit";
            it.kind  = ItemKind::TextEdit;
            it.valueText = c.barRight;
            items.push_back(std::move(it));
        }
        addColor("Bar Background", "Status bar fill color", c.barBg);
        addColor("Bar Accent Line", "Glowing stripe along status bar edge", c.barAccent);
        {
            EditorItem it;
            it.label = "Guide / Stealth Blade Mode";
            it.hint  = "Overlay panel toggled by L1+R1+Options, Always On, or Off";
            it.kind  = ItemKind::CycleInt;
            it.valueText = GuideModeName(c.guideMode);
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Guide Blade Side";
            it.hint  = "Dock Guide / Stealth panel on Left or Right side of screen";
            it.kind  = ItemKind::CycleInt;
            it.valueText = c.guideSide ? "Right Side" : "Left Side";
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Guide Blade Title";
            it.hint  = "Header inside Guide / Stealth panel - Cross to edit";
            it.kind  = ItemKind::TextEdit;
            it.valueText = c.guideTitle;
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Guide Subtitle / Gamertag";
            it.hint  = "Second line inside Guide panel - Cross to edit";
            it.kind  = ItemKind::TextEdit;
            it.valueText = c.guideSubtitle;
            items.push_back(std::move(it));
        }
        addColor("Guide Accent Color", "Header & border color of Guide / Stealth Blade", c.guideAccent);
        {
            EditorItem it;
            it.label = "Screen Frame Borders";
            it.hint  = "Add glowing borders around screen edges";
            it.kind  = ItemKind::CycleInt;
            it.valueText = FrameModeName(c.frameMode);
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Frame Thickness";
            it.hint  = "Border thickness in pixels";
            it.kind  = ItemKind::SliderInt;
            it.valueText = std::to_string(c.frameThick) + " px";
            it.progress01 = static_cast<float>(c.frameThick - 1) / 15.0f;
            items.push_back(std::move(it));
        }
        addColor("Frame Border Color", "Color of screen edge frame", c.frameColor);
        {
            EditorItem it;
            it.label = "Screen Tint Strength";
            it.hint  = "Subtle full-screen atmospheric color tint (0% = off)";
            it.kind  = ItemKind::SliderFloat;
            char b[16]; std::snprintf(b, sizeof(b), "%d%%", static_cast<int>(c.tintOpacity * 100.0f + 0.5f));
            it.valueText = b;
            it.progress01 = c.tintOpacity / 0.45f;
            items.push_back(std::move(it));
        }
    } else if (st.tab == Tab::Profiles) {
        {
            EditorItem it;
            it.label = "Save Current Theme As Profile";
            it.hint  = "Save all your custom colors, layout & toast settings to disk";
            it.kind  = ItemKind::Action;
            it.valueText = "New Profile";
            it.actionId  = ACT_SAVE_PROFILE_NEW;
            items.push_back(std::move(it));
        }
        for (const auto& p : st.profiles) {
            EditorItem it;
            it.label = p;
            it.hint  = "Cross = Load & Apply  |  Square = Delete this saved profile";
            it.kind  = ItemKind::ProfileEntry;
            it.valueText = "Load";
            it.profileName = p;
            items.push_back(std::move(it));
        }
    } else if (st.tab == Tab::SystemLogs) {
        {
            EditorItem it;
            it.label = "1-Click Install & Activate Live Shell";
            it.hint  = "Copies SmackdThemeShell.prx (0777) & loads it directly into SceShellUI";
            it.kind  = ItemKind::Action;
            it.valueText = st.shell.recentlyActive ? "LIVE (Reload)" : "Activate Now";
            it.actionId  = ACT_INSTALL_SHELL;
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Auto-Boot & In-Game Notifications";
            it.hint  = "Adds SmackdThemeHook.prx to GoldHEN plugins.ini [default] for all games";
            it.kind  = ItemKind::Action;
            it.valueText = st.hookEnabled ? "ENABLED" : "DISABLED";
            it.actionId  = ACT_TOGGLE_HOOK;
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Toggle Guide / Stealth Blade Now";
            it.hint  = "Shows/hides the Guide panel inside SceShellUI right now";
            it.kind  = ItemKind::Action;
            it.valueText = "Toggle";
            it.actionId  = ACT_TOGGLE_GUIDE;
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Export Crash & Debug Logs to USB";
            it.hint  = "Writes combined shell_boot, shell_crash, hook & app logs to USB0";
            it.kind  = ItemKind::Action;
            it.valueText = "Export";
            it.actionId  = ACT_EXPORT_LOGS;
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Clear All Logs";
            it.hint  = "Deletes old crash and boot logs after you have inspected them";
            it.kind  = ItemKind::Action;
            it.valueText = "Clear";
            it.actionId  = ACT_CLEAR_LOGS;
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Auto-Install Updates on Startup";
            it.hint  = "Automatically downloads PKG, sends 1s-delay payload, closes, installs & reopens";
            it.kind  = ItemKind::Action;
            it.valueText = c.autoUpdate ? "ON" : "OFF";
            it.actionId  = ACT_TOGGLE_AUTO_UPD;
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Check & Install App Update Now";
            it.hint  = "Checks GitHub themes_version.txt and runs payload self-updater if newer";
            it.kind  = ItemKind::Action;
            it.valueText = st.updAvailable ? ("Update v" + st.updVersion) : "Check";
            it.actionId  = ACT_CHECK_UPDATE;
            items.push_back(std::move(it));
        }
        {
            EditorItem it;
            it.label = "Refresh Live Status & Logs";
            it.hint  = "Re-reads SceShellUI heartbeat, plugins.ini and log files";
            it.kind  = ItemKind::Action;
            it.valueText = "Refresh";
            it.actionId  = ACT_REFRESH_STATUS;
            items.push_back(std::move(it));
        }
    }
    return items;
}

// ─── Adjust Selected Setting ─────────────────────────────────────────────────

void ApplyLeftRight(AppState& st, int idx, int delta) {
    ThemeConfig& c = st.cfg;
    if (st.tab == Tab::Notifications) {
        switch (idx) {
            case 0: c.notifStyle = (c.notifStyle + delta + 4) % 4; break;
            case 1: c.notifPos = (c.notifPos + delta + 6) % 6; break;
            case 2: c.notifDurMs += delta * 500; break;
            case 3: c.notifW += delta * 20; break;
            case 4: c.notifH += delta * 6; break;
            case 5: c.notifBorderW += delta; break;
            case 6: c.notifOpacity += delta * 0.05f; break;
            case 7: c.notifSuppress = !c.notifSuppress; break;
            case 10: c.notifBg = CycleSwatch(c.notifBg, delta); break;
            case 11: c.notifAccent = CycleSwatch(c.notifAccent, delta); break;
            case 12: c.notifBorder = CycleSwatch(c.notifBorder, delta); break;
            case 13: c.notifTitleC = CycleSwatch(c.notifTitleC, delta); break;
            case 14: c.notifBodyC = CycleSwatch(c.notifBodyC, delta); break;
            default: break;
        }
        ClampThemeConfig(c);
        TriggerPreviewToast(st, c.notifPrefix, "Preview updated — press Triangle to apply live");
    } else if (st.tab == Tab::LayoutHud) {
        switch (idx) {
            case 0: c.barMode = (c.barMode + delta + 3) % 3; break;
            case 1: c.barH += delta * 4; break;
            case 2: c.barShowClock = !c.barShowClock; break;
            case 5: c.barBg = CycleSwatch(c.barBg, delta); break;
            case 6: c.barAccent = CycleSwatch(c.barAccent, delta); break;
            case 7: c.guideMode = (c.guideMode + delta + 3) % 3; break;
            case 8: c.guideSide = c.guideSide ? 0 : 1; break;
            case 11: c.guideAccent = CycleSwatch(c.guideAccent, delta); break;
            case 12: c.frameMode = (c.frameMode + delta + 3) % 3; break;
            case 13: c.frameThick += delta; break;
            case 14: c.frameColor = CycleSwatch(c.frameColor, delta); break;
            case 15: c.tintOpacity += delta * 0.03f; break;
            default: break;
        }
        ClampThemeConfig(c);
    }
}

void ApplyLiveToPs4(AppState& st) {
    g_appAction = "apply_live";
    std::string err;
    if (!SaveThemeConfig(st.paths, st.cfg, err)) {
        SetStatus(st, err, pal::kErr);
        return;
    }
    std::string msg, actErr;
    if (!InstallAndActivateShellPlugin(st.paths, msg, actErr)) {
        SetStatus(st, "Saved theme.cfg — " + actErr, pal::kWarn);
        return;
    }
    RefreshSystemState(st);
    SetStatus(st, "Applied live! " + msg, pal::kGreen);
}

void SendTestToast(AppState& st) {
    g_appAction = "test_toast";
    TriggerPreviewToast(st, st.cfg.notifPrefix, "SmackdThemes Live Test Notification!");
    std::string err;
    if (PushCustomNotification(st.paths, st.cfg.notifPrefix,
                               "SmackdThemes Live Test Notification!", st.cfg.notifBadge, err)) {
        SetStatus(st, "Sent test notification to SceShellUI & preview!", pal::kBlue);
    } else {
        SetStatus(st, "Previewed toast (IPC note: " + err + ")", pal::kWarn);
    }
}

void BeginTextEditForItem(AppState& st, int idx) {
    TextFieldId fid = TXT_NONE;
    std::string title, initial;
    if (st.tab == Tab::Notifications) {
        if (idx == 8) { fid = TXT_NOTIF_BADGE; title = "Badge Text"; initial = st.cfg.notifBadge; }
        else if (idx == 9) { fid = TXT_NOTIF_PREFIX; title = "Notification Title"; initial = st.cfg.notifPrefix; }
    } else if (st.tab == Tab::LayoutHud) {
        if (idx == 3) { fid = TXT_BAR_LEFT; title = "Status Bar Left Text"; initial = st.cfg.barLeft; }
        else if (idx == 4) { fid = TXT_BAR_RIGHT; title = "Status Bar Right Tag"; initial = st.cfg.barRight; }
        else if (idx == 9) { fid = TXT_GUIDE_TITLE; title = "Guide / Stealth Title"; initial = st.cfg.guideTitle; }
        else if (idx == 10) { fid = TXT_GUIDE_SUBTITLE; title = "Guide Subtitle / Gamertag"; initial = st.cfg.guideSubtitle; }
    }
    if (fid == TXT_NONE) return;
    if (ImeDialogBegin(title, initial, 56)) {
        st.pendingText = fid;
    } else {
        SetStatus(st, "PS4 keyboard unavailable; edit " + title + " in theme.cfg if needed", pal::kWarn);
    }
}

void HandleCrossAction(AppState& st, const std::vector<EditorItem>& items, int idx) {
    if (idx < 0 || idx >= static_cast<int>(items.size())) return;
    const EditorItem& it = items[static_cast<size_t>(idx)];

    if (it.kind == ItemKind::ToggleBool || it.kind == ItemKind::CycleInt || it.kind == ItemKind::ColorSwatch) {
        ApplyLeftRight(st, idx, +1);
        return;
    }
    if (it.kind == ItemKind::TextEdit) {
        BeginTextEditForItem(st, idx);
        return;
    }
    if (it.kind == ItemKind::ProfileEntry) {
        std::string err;
        if (LoadProfile(st.paths, it.profileName, st.cfg, err)) {
            ApplyLiveToPs4(st);
            TriggerPreviewToast(st, st.cfg.notifPrefix, "Loaded profile: " + it.profileName);
        } else {
            SetStatus(st, err, pal::kErr);
        }
        return;
    }
    if (it.actionId >= ACT_APPLY_PRESET_BASE && it.actionId < ACT_APPLY_PRESET_BASE + 20) {
        int pidx = it.actionId - ACT_APPLY_PRESET_BASE;
        st.cfg = MakePreset(pidx);
        TriggerPreviewToast(st, st.cfg.notifPrefix, "Preset: " + st.cfg.presetName);
        ApplyLiveToPs4(st);
        return;
    }
    switch (it.actionId) {
        case ACT_SAVE_PROFILE_NEW: {
            if (ImeDialogBegin("Profile Name", st.cfg.presetName, 32)) {
                st.pendingText = TXT_NEW_PROFILE;
            } else {
                std::string err;
                std::string fallback = st.cfg.presetName + "_" + std::to_string(st.profiles.size() + 1);
                if (SaveProfile(st.paths, fallback, st.cfg, err)) {
                    RefreshSystemState(st);
                    SetStatus(st, "Saved profile: " + fallback, pal::kGreen);
                } else {
                    SetStatus(st, err, pal::kErr);
                }
            }
            break;
        }
        case ACT_INSTALL_SHELL: {
            ApplyLiveToPs4(st);
            break;
        }
        case ACT_TOGGLE_HOOK: {
            std::string err;
            bool next = !st.hookEnabled;
            if (SetDefaultHookEnabled(st.paths, next, err)) {
                RefreshSystemState(st);
                SetStatus(st, std::string("In-game Hook + Auto-Boot ") + (next ? "ENABLED" : "DISABLED"), pal::kGreen);
            } else {
                SetStatus(st, err, pal::kErr);
            }
            break;
        }
        case ACT_TOGGLE_GUIDE: {
            TriggerGuideToggle(st.paths);
            SetStatus(st, "Toggled Guide / Stealth Blade inside SceShellUI", pal::kBlue);
            break;
        }
        case ACT_EXPORT_LOGS: {
            std::string outPath, err;
            if (ExportDebugBundle(st.paths, outPath, err)) {
                SetStatus(st, "Exported debug bundle -> " + outPath, pal::kGreen);
            } else {
                SetStatus(st, err, pal::kErr);
            }
            break;
        }
        case ACT_CLEAR_LOGS: {
            ClearAllLogs(st.paths);
            RefreshSystemState(st);
            SetStatus(st, "Cleared all crash & diagnostic logs", pal::kGreen);
            break;
        }
        case ACT_REFRESH_STATUS: {
            RefreshSystemState(st);
            SetStatus(st, "Refreshed GoldHEN / SceShellUI status & logs", pal::kBlue);
            break;
        }
        case ACT_TOGGLE_AUTO_UPD: {
            st.cfg.autoUpdate = !st.cfg.autoUpdate;
            std::string err;
            SaveThemeConfig(st.paths, st.cfg, err);
            SetStatus(st, std::string("Auto-Update on Startup ") + (st.cfg.autoUpdate ? "ON" : "OFF"), pal::kGreen);
            break;
        }
        case ACT_CHECK_UPDATE: {
            st.updDismissed = false;
            if (st.updAvailable && !st.updDownloading) {
                StartUpdateInstallAsync();
                SetStatus(st, "Starting auto-update download & payload install...", pal::kBlue);
            } else {
                StartUpdateCheck(true);
                SetStatus(st, "Checking GitHub for newer SmackdThemes release...", pal::kBlue);
            }
            break;
        }
        default: break;
    }
}

// ─── Render Live 16:9 Mini-PS4 Preview ───────────────────────────────────────

void RenderMiniPs4Preview(Canvas& c, const AppState& st, int px, int py, int pw, int ph) {
    const ThemeConfig& t = st.cfg;
    const float sx = static_cast<float>(pw) / 1920.0f;
    const float sy = static_cast<float>(ph) / 1080.0f;
    auto Sx = [&](float v) { return px + static_cast<int>(v * sx + 0.5f); };
    auto Sy = [&](float v) { return py + static_cast<int>(v * sy + 0.5f); };
    auto Sw = [&](float v) { return std::max(1, static_cast<int>(v * sx + 0.5f)); };
    auto Sh = [&](float v) { return std::max(1, static_cast<int>(v * sy + 0.5f)); };

    // Outer bezel
    c.FillRoundedRect(px - 3, py - 3, pw + 6, ph + 6, 14, StripAlpha(t.frameColor), 160);
    c.FillRectGradH(px, py, pw, ph, 0x09132Au, 0x101E44u, 255);

    // Simulated PS4 Home Screen tiles
    int tileY = Sy(260);
    int tileS = Sw(210);
    for (int i = 0; i < 6; ++i) {
        int tx = Sx(120 + i * 240);
        uint32_t tc = (i == 1) ? StripAlpha(t.barAccent) : 0x1B2648u;
        c.FillRoundedRect(tx, tileY, tileS, tileS, 8, tc, 210);
        c.StrokeRoundedRect(tx, tileY, tileS, tileS, 8, (i == 1) ? 3 : 1,
                            (i == 1) ? 0xFFFFFFu : 0x3A4A78u, 200);
    }
    c.DrawText("PS4 XMB Preview", Sx(120), Sy(220), 16, 0xAAB8DCu, 300);

    // Screen Tint
    if (t.tintOpacity > 0.005f) {
        uint8_t ta = static_cast<uint8_t>(std::min(255.0f, t.tintOpacity * 255.0f));
        c.FillRect(px, py, pw, ph, StripAlpha(t.tintColor), ta);
    }

    // Frame borders
    int ft = std::max(2, Sh(static_cast<float>(t.frameThick)));
    if (t.frameMode == SMKD_FRAME_TOP_BOT || t.frameMode == SMKD_FRAME_FULL) {
        c.FillRect(px, py, pw, ft, StripAlpha(t.frameColor), 255);
        c.FillRect(px, py + ph - ft, pw, ft, StripAlpha(t.frameColor), 255);
    }
    if (t.frameMode == SMKD_FRAME_FULL) {
        c.FillRect(px, py, ft, ph, StripAlpha(t.frameColor), 255);
        c.FillRect(px + pw - ft, py, ft, ph, StripAlpha(t.frameColor), 255);
    }

    // Status Bar
    if (t.barMode != SMKD_BAR_OFF) {
        int barH = Sh(static_cast<float>(t.barH));
        int barY = (t.barMode == SMKD_BAR_BOTTOM) ? (py + ph - barH) : py;
        int accY = (t.barMode == SMKD_BAR_BOTTOM) ? barY : (barY + barH - 2);
        uint8_t ba = static_cast<uint8_t>(t.barOpacity * 255.0f);
        c.FillRect(px, barY, pw, barH, StripAlpha(t.barBg), ba);
        c.FillRect(px, accY, pw, 2, StripAlpha(t.barAccent), 255);
        c.DrawText(t.barLeft, px + 14, barY + barH - 6, 13, StripAlpha(t.barText), pw / 2);
        std::string rTxt = t.barRight;
        if (t.barShowClock) rTxt += (rTxt.empty() ? "UP 00:42" : "  |  UP 00:42");
        int rw = c.MeasureText(rTxt, 13);
        c.DrawText(rTxt, px + pw - rw - 14, barY + barH - 6, 13, StripAlpha(t.barText), pw / 2);
    }

    // Guide / Stealth Blade Preview
    if (t.guideMode != SMKD_GUIDE_OFF) {
        int gw = Sw(static_cast<float>(t.guideW));
        int gh = Sh(430);
        int gx = t.guideSide ? (px + pw - gw - 14) : (px + 14);
        int gy = (t.barMode == SMKD_BAR_TOP) ? (py + Sh(static_cast<float>(t.barH)) + 10) : (py + 14);
        c.FillRoundedRect(gx - 2, gy - 2, gw + 4, gh + 4, 8, StripAlpha(t.guideBorder), 230);
        c.FillRoundedRect(gx, gy, gw, gh, 6, StripAlpha(t.guideBg), 235);
        c.FillRect(gx, gy, gw, Sh(56), StripAlpha(t.guideAccent), 255);
        c.DrawText(t.guideTitle, gx + 10, gy + 20, 14, 0xFFFFFFu, gw - 16);
        c.DrawText(t.guideSubtitle, gx + 10, gy + 44, 11, StripAlpha(t.guideText), gw - 16);
        c.DrawText("• Preset: " + t.presetName, gx + 10, gy + 72, 11, StripAlpha(t.guideText), gw - 16);
        c.DrawText("• GoldHEN Shell Active", gx + 10, gy + 94, 11, StripAlpha(t.guideText), gw - 16);
        c.DrawText("L1+R1+Options to toggle", gx + 10, gy + gh - 10, 10, StripAlpha(t.guideBorder), gw - 16);
    }

    // Live Notification Toast Preview
    if (st.previewToastActive) {
        int tw = Sw(static_cast<float>(t.notifW));
        int th = Sh(static_cast<float>(t.notifH));
        int tx = px + 18, ty = py + 24;
        int topY = (t.barMode == SMKD_BAR_TOP) ? (py + Sh(static_cast<float>(t.barH)) + 12) : (py + 14);
        int botY = (t.barMode == SMKD_BAR_BOTTOM) ? (py + ph - Sh(static_cast<float>(t.barH)) - th - 12) : (py + ph - th - 16);
        switch (t.notifPos) {
            case SMKD_POS_TOP_LEFT:      tx = px + 18; ty = topY; break;
            case SMKD_POS_TOP_CENTER:    tx = px + (pw - tw) / 2; ty = topY; break;
            case SMKD_POS_TOP_RIGHT:     tx = px + pw - tw - 18; ty = topY; break;
            case SMKD_POS_BOTTOM_LEFT:   tx = px + 18; ty = botY; break;
            case SMKD_POS_BOTTOM_CENTER: tx = px + (pw - tw) / 2; ty = botY; break;
            case SMKD_POS_BOTTOM_RIGHT:
            default:                     tx = px + pw - tw - 18; ty = botY; break;
        }
        int bw = std::min(4, t.notifBorderW);
        uint8_t na = static_cast<uint8_t>(t.notifOpacity * 255.0f);
        if (bw > 0) c.FillRoundedRect(tx - bw, ty - bw, tw + bw * 2, th + bw * 2, 10, StripAlpha(t.notifBorder), na);
        c.FillRoundedRect(tx, ty, tw, th, 8, StripAlpha(t.notifBg), na);

        int textX = tx + 14;
        if (t.notifStyle == SMKD_NOTIF_XBOX360_PILL) {
            int bs = std::max(22, th - 14);
            c.FillRect(tx, ty, tw, 3, StripAlpha(t.notifAccent), 255);
            c.FillRoundedRect(tx + 8, ty + (th - bs) / 2, bs, bs, bs / 2, StripAlpha(t.notifAccent), 255);
            int btw = c.MeasureText(t.notifBadge, 11);
            c.DrawText(t.notifBadge, tx + 8 + (bs - btw) / 2, ty + th / 2 + 4, 11, 0xFFFFFFu, bs);
            textX = tx + 16 + bs;
        } else {
            c.FillRect(tx, ty, 5, th, StripAlpha(t.notifAccent), 255);
            if (t.notifStyle == SMKD_NOTIF_STEALTH_BAR) {
                c.FillRoundedRect(tx + 10, ty + 6, 56, 16, 4, StripAlpha(t.notifAccent), 255);
                c.DrawText(t.notifBadge, tx + 14, ty + 18, 10, 0xFFFFFFu, 52);
            }
        }
        int titleX = (t.notifStyle == SMKD_NOTIF_STEALTH_BAR) ? (tx + 72) : textX;
        c.DrawText(st.previewToastTitle, titleX, ty + 20, 12, StripAlpha(t.notifTitleC), tx + tw - titleX - 8);
        c.DrawText(st.previewToastBody,  textX,  ty + 38, 11, StripAlpha(t.notifBodyC),  tx + tw - textX - 8);
    }
}

// ─── Full Frame Render ───────────────────────────────────────────────────────

void RenderFrame(Canvas& c, const AppState& st, const std::vector<EditorItem>& items) {
    c.Clear(pal::kBg0);
    c.FillRectGradH(0, 0, Canvas::Width, 94, 0x0B1028u, 0x161238u, 255);
    c.FillRectFlowH(0, 92, Canvas::Width, 3, 0xFF3DA6u, 0x38A8FFu, static_cast<float>(st.nowUs % 4000000ull) / 4000000.0f, 255);

    // Header Title + Status Pills
    c.FillRoundedRect(36, 18, 230, 52, 12, 0xFF3DA6u, 255);
    c.DrawText("#GetSmackd", 52, 52, 24, 0x12081Cu, 210);
    c.DrawText("Theme & Notification Studio", 286, 42, 28, pal::kText, 520);
    c.DrawText("v01.01  •  Full Xbox 360 / Stealth / Custom PS4 Shell Customizer", 286, 70, 17, pal::kSub, 650);

    // Live Shell Status Pill
    const bool shellLive = st.shell.recentlyActive && st.shell.widgetsOk;
    uint32_t pillCol = shellLive ? pal::kGreen : (st.shell.aliveFilePresent ? pal::kWarn : pal::kMuted);
    std::string pillTxt = shellLive
        ? ("SHELL LIVE (" + st.shell.scene + " rev " + std::to_string(st.shell.rev) + ")")
        : (st.shell.aliveFilePresent ? "SHELL IDLE / RELOAD" : "SHELL NOT LOADED");
    c.FillRoundedRect(1320, 22, 340, 44, 12, pal::kCard, 255);
    c.StrokeRoundedRect(1320, 22, 340, 44, 12, 2, StripAlpha(pillCol), 255);
    c.FillRoundedRect(1334, 37, 14, 14, 7, StripAlpha(pillCol), 255);
    c.DrawText(pillTxt, 1358, 50, 18, pal::kText, 290);

    // Hook Status Pill
    c.FillRoundedRect(1676, 22, 208, 44, 12, pal::kCard, 255);
    c.StrokeRoundedRect(1676, 22, 208, 44, 12, 2, st.hookEnabled ? 0x38A8FFu : 0x44507Au, 255);
    c.DrawText(st.hookEnabled ? "IN-GAME HOOK: ON" : "IN-GAME HOOK: OFF", 1692, 50, 17,
               st.hookEnabled ? 0x66E0FFu : pal::kSub, 180);

    // Tab Strip
    for (int i = 0; i < static_cast<int>(Tab::Count); ++i) {
        int tx = 36 + i * 260;
        int ty = 110;
        bool active = (static_cast<int>(st.tab) == i);
        c.FillRoundedRect(tx, ty, 246, 46, 10, active ? 0x1F2C5Cu : pal::kBg1, 255);
        if (active) c.FillRectFlowH(tx, ty + 42, 246, 4, 0xFF3DA6u, 0x38A8FFu, 0.25f, 255);
        c.StrokeRoundedRect(tx, ty, 246, 46, 10, active ? 2 : 1, active ? 0x38A8FFu : 0x26315Eu, 255);
        c.DrawText(TabName(static_cast<Tab>(i)), tx + 18, ty + 30, 20, active ? pal::kText : pal::kSub, 220);
    }

    // Crash Alert Banner if any
    if (st.hasCrash) {
        c.FillRoundedRect(1360, 110, 524, 46, 10, 0x3A1220u, 255);
        c.StrokeRoundedRect(1360, 110, 524, 46, 10, 2, 0xFF5C7Au, 255);
        c.DrawText("! " + st.crashBanner + " (Check System & Logs)", 1378, 139, 17, 0xFF8AA2u, 490);
    }

    // Left Column: Option List Panel
    constexpr int kListX = 36;
    constexpr int kListY = 174;
    constexpr int kListW = 860;
    constexpr int kListH = 770;
    c.FillRoundedRect(kListX, kListY, kListW, kListH, 16, pal::kBg1, 255);
    c.StrokeRoundedRect(kListX, kListY, kListW, kListH, 16, 2, StripAlpha(pal::kBorder), 255);

    const int tabIdx = static_cast<int>(st.tab);
    const int sel = st.sel[tabIdx];
    const int scroll = st.scroll[tabIdx];
    constexpr int kVisible = 7;
    constexpr int kRowH = 100;

    for (int row = 0; row < kVisible; ++row) {
        int idx = scroll + row;
        if (idx >= static_cast<int>(items.size())) break;
        const EditorItem& it = items[static_cast<size_t>(idx)];
        bool isSel = (idx == sel);
        int rx = kListX + 16;
        int ry = kListY + 16 + row * kRowH;
        int rw = kListW - 32;
        int rh = kRowH - 10;

        c.FillRoundedRect(rx, ry, rw, rh, 12, isSel ? pal::kCardSel : pal::kCard, 255);
        c.StrokeRoundedRect(rx, ry, rw, rh, 12, isSel ? 2 : 1, isSel ? 0x38A8FFu : 0x26315Eu, 255);
        if (isSel) c.FillRect(rx, ry + 10, 5, rh - 20, 0xFF3DA6u, 255);

        c.DrawText(it.label, rx + 18, ry + 34, 22, pal::kText, 480);
        c.DrawText(it.hint,  rx + 18, ry + 64, 15, isSel ? 0xC8D4F8u : pal::kMuted, rw - 240);

        // Right value / swatch / slider
        int valX = rx + rw - 220;
        if (it.kind == ItemKind::ColorSwatch || (it.kind == ItemKind::Action && it.swatchColor != 0)) {
            c.FillRoundedRect(valX - 36, ry + 14, 28, 28, 6, StripAlpha(it.swatchColor), 255);
            c.StrokeRoundedRect(valX - 36, ry + 14, 28, 28, 6, 1, 0xFFFFFFu, 200);
        }
        int vtw = c.MeasureText(it.valueText, 19);
        uint32_t vCol = (it.valueText == "ACTIVE" || it.valueText == "ENABLED" || it.valueText == "LIVE (Reload)")
                        ? pal::kGreen : (isSel ? 0x66E0FFu : pal::kSub);
        c.DrawText(it.valueText, rx + rw - vtw - 18, ry + 35, 19, StripAlpha(vCol), 240);

        if (it.progress01 >= 0.0f) {
            int bx = rx + rw - 210;
            int by = ry + 54;
            int bw = 192;
            c.FillRoundedRect(bx, by, bw, 10, 5, 0x0A0E22u, 255);
            int fw = std::max(6, static_cast<int>(bw * std::max(0.0f, std::min(1.0f, it.progress01))));
            c.FillRoundedRectGradH(bx, by, fw, 10, 5, 0xFF3DA6u, 0x38A8FFu, 255);
        }
    }

    // Right Column: Live 16:9 Preview + Diagnostics Panel
    constexpr int kRightX = 920;
    constexpr int kRightW = 964;
    c.FillRoundedRect(kRightX, kListY, kRightW, 560, 16, pal::kBg1, 255);
    c.StrokeRoundedRect(kRightX, kListY, kRightW, 560, 16, 2, StripAlpha(pal::kBorder), 255);
    c.DrawText("LIVE PS4 PREVIEW  (Updates in Real Time)", kRightX + 20, kListY + 32, 19, 0x66E0FFu, 500);
    RenderMiniPs4Preview(c, st, kRightX + 26, kListY + 46, 912, 496);

    // Right Bottom Card: Log Console (on System & Logs tab) OR Quick Guide Card
    constexpr int kBotY = 750;
    constexpr int kBotH = 194;
    c.FillRoundedRect(kRightX, kBotY, kRightW, kBotH, 16, pal::kBg1, 255);
    c.StrokeRoundedRect(kRightX, kBotY, kRightW, kBotH, 16, 2, StripAlpha(pal::kBorder), 255);

    if (st.tab == Tab::SystemLogs) {
        c.DrawText("LIVE CRASH & DIAGNOSTIC LOGS (L2/R2 to scroll)", kRightX + 20, kBotY + 28, 17, 0xFFC857u, 600);
        int total = static_cast<int>(st.logLines.size());
        int maxOff = std::max(0, total - 6);
        int off = std::max(0, std::min(maxOff, maxOff - st.logScroll));
        for (int i = 0; i < 6 && off + i < total; ++i) {
            const std::string& ln = st.logLines[static_cast<size_t>(off + i)];
            uint32_t lc = pal::kSub;
            if (ln.find("CRASH") != std::string::npos || ln.find("[ERR]") != std::string::npos) lc = pal::kErr;
            else if (ln.find("WARN") != std::string::npos) lc = pal::kWarn;
            else if (ln.find("OK") != std::string::npos || ln.find("Attached") != std::string::npos) lc = pal::kGreen;
            c.DrawText(ln, kRightX + 20, kBotY + 56 + i * 23, 15, StripAlpha(lc), kRightW - 40);
        }
        if (st.logLines.empty()) {
            c.DrawText("No logs yet. Click '1-Click Install & Activate Live Shell' to start.", kRightX + 20, kBotY + 76, 17, pal::kMuted, kRightW - 40);
        }
    } else {
        c.DrawText("QUICK NOOB-FRIENDLY CONTROLS", kRightX + 20, kBotY + 32, 18, 0xFF86C8u, 500);
        c.DrawText("• D-Pad Left / Right : Adjust any slider, color swatch, position, or style", kRightX + 20, kBotY + 64, 17, pal::kText, kRightW - 40);
        c.DrawText("• Cross (X)          : Apply preset, toggle switch, or edit text", kRightX + 20, kBotY + 94, 17, pal::kText, kRightW - 40);
        c.DrawText("• Square ([])        : Send a Test Notification right now (Preview + PS4)", kRightX + 20, kBotY + 124, 17, pal::kText, kRightW - 40);
        c.DrawText("• Triangle (/\\)      : Save & Hot-Reload Live into SceShellUI (No Reboot!)", kRightX + 20, kBotY + 154, 17, pal::kText, kRightW - 40);
    }

    // Bottom Status + Controls Footer
    c.FillRect(0, 964, Canvas::Width, 116, 0x0A0E22u, 255);
    c.FillRect(0, 964, Canvas::Width, 2, 0x26315Eu, 255);
    c.DrawText(st.statusBanner, 36, 1002, 20, StripAlpha(st.statusColor), 1848);
    c.DrawText("[L1/R1] Switch Tabs   [D-Pad] Adjust   [X] Select/Edit   [Square] Test Toast   [Triangle] Apply Live   [O] Exit",
               36, 1044, 18, pal::kSub, 1848);

    // Auto-Update Modal Overlay
    if (!st.updDismissed && (st.updAvailable || st.updDownloading || st.updFailed)) {
        c.FillRect(0, 0, Canvas::Width, Canvas::Height, 0x04060Eu, 195);
        constexpr int mx = 480, my = 320, mw = 960, mh = 380;
        c.FillRoundedRect(mx, my, mw, mh, 20, pal::kBg1, 255);
        c.StrokeRoundedRect(mx, my, mw, mh, 20, 2, st.updFailed ? 0xFF5C7Au : 0x38A8FFu, 255);
        c.FillRectGradH(mx + 24, my, mw - 48, 4, 0xFF3DA6u, 0x38A8FFu, 255);
        c.DrawText("SmackdThemes Auto-Updater", mx + 36, my + 56, 30, pal::kText, mw - 72);
        c.DrawText("Target Version: v" + st.updVersion + "  (Current: v" + kThemeAppVersion + ")",
                   mx + 36, my + 98, 20, 0x66E0FFu, mw - 72);
        c.DrawText(st.updStatus, mx + 36, my + 150, 22, st.updFailed ? 0xFF8AA2u : pal::kGreen, mw - 72);

        // Progress bar
        c.FillRoundedRect(mx + 36, my + 190, mw - 72, 24, 12, 0x0A0E22u, 255);
        int fw = std::max(12, ((mw - 72) * std::max(0, std::min(100, st.updPercent))) / 100);
        c.FillRoundedRectGradH(mx + 36, my + 190, fw, 24, 12, 0xFF3DA6u, 0x38A8FFu, 255);
        c.DrawText(std::to_string(st.updPercent) + "%", mx + 36, my + 248, 20, pal::kText, 120);

        if (st.updDownloading) {
            c.DrawText("App will close automatically -> 1s delay -> payload installs PKG -> reopens!",
                       mx + 36, my + 318, 18, pal::kSub, mw - 72);
        } else {
            c.DrawText("[Cross] Install Update Now     [Circle] Dismiss",
                       mx + 36, my + 318, 20, pal::kText, mw - 72);
        }
    }
}

} // namespace

int main() {
    InstallAppCrashHandlers();

    ThemePaths paths;
    EnsureDirectoryTree(paths.themeDir);
    EnsureDirectoryTree(paths.logsDir);
    EnsureDirectoryTree(paths.profilesDir);

    LogInit();
    LogEnableFile(SMKD_APP_LOG);
    LogMessage(LogLevel::Info, "=== SmackdThemes v01.01 starting ===");

    g_appStage = "preload_assets";
    // Must read /app0/assets/updater.elf BEFORE EscapeSandbox()!
    if (!ReadWholeFile(paths.appRoot + "/assets/updater.elf", g_updaterElfBytes)) {
        ReadWholeFile("assets/updater.elf", g_updaterElfBytes);
    }
    LogMessage(LogLevel::Info, "Preloaded updater.elf: %zu bytes", g_updaterElfBytes.size());

    g_appStage = "escape_sandbox";
    if (!EscapeSandbox()) {
        LogMessage(LogLevel::Warn, "EscapeSandbox failed (continuing)");
    }

    g_appStage = "display_init";
    PlatformDisplay display;
    if (!display.Init()) {
        LogMessage(LogLevel::Error, "PlatformDisplay::Init failed");
        RestoreSandbox();
        LogClose();
        return 1;
    }

    g_appStage = "load_assets";
    Canvas canvas;
    std::string fontBytes;
    if (!ReadWholeFile(paths.appRoot + "/assets/fonts/NotoSans-Regular.ttf", fontBytes)) {
        ReadWholeFile("assets/fonts/NotoSans-Regular.ttf", fontBytes);
    }
    if (!fontBytes.empty()) {
        canvas.InitFont(fontBytes);
    }

    AppState st;
    st.paths = paths;
    st.cfg   = MakePreset(0);
    LoadThemeConfig(st.paths, st.cfg);
    RefreshSystemState(st);
    TriggerPreviewToast(st, st.cfg.notifPrefix, "Pick a preset or tweak anything below!");
    EnsureUpdateNetInit();
    StartUpdateCheck(st.cfg.autoUpdate);

#ifdef __ORBIS__
    sceSystemServiceHideSplashScreen();
#endif

    g_appStage = "main_loop";
    bool quit = false;
    uint32_t prevButtons = 0;
    uint64_t nextRepeatUs = 0;

    while (!quit) {
        st.nowUs = display.NowMicros();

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
            std::vector<EditorItem> itemsSnap = BuildItems(st);
            RenderFrame(canvas, st, itemsSnap);
            display.PresentPixels(canvas.Pixels());
            CloseForUpdate();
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
        if ((edge & kRepeatMask) != 0) {
            nextRepeatUs = st.nowUs + 280000ull;
        } else if ((cur & kRepeatMask) != 0 && st.nowUs >= nextRepeatUs) {
            edge |= (cur & kRepeatMask);
            nextRepeatUs = st.nowUs + 85000ull;
        }
        prevButtons = cur;
        auto pressed = [&](PadButton b) -> bool {
            return (edge & static_cast<uint32_t>(b)) != 0;
        };

        // Poll native IME if open
        if (st.pendingText != TXT_NONE && ImeDialogIsNativeActive()) {
            std::string entered;
            ImePollStatus ps = ImeDialogPoll(entered);
            if (ps == ImePollStatus::Confirmed) {
                switch (st.pendingText) {
                    case TXT_NOTIF_BADGE:    st.cfg.notifBadge = entered; break;
                    case TXT_NOTIF_PREFIX:   st.cfg.notifPrefix = entered; break;
                    case TXT_BAR_LEFT:       st.cfg.barLeft = entered; break;
                    case TXT_BAR_RIGHT:      st.cfg.barRight = entered; break;
                    case TXT_GUIDE_TITLE:    st.cfg.guideTitle = entered; break;
                    case TXT_GUIDE_SUBTITLE: st.cfg.guideSubtitle = entered; break;
                    case TXT_NEW_PROFILE: {
                        std::string err;
                        if (SaveProfile(st.paths, entered, st.cfg, err)) {
                            RefreshSystemState(st);
                            SetStatus(st, "Saved profile: " + entered, pal::kGreen);
                        } else {
                            SetStatus(st, err, pal::kErr);
                        }
                        break;
                    }
                    default: break;
                }
                ClampThemeConfig(st.cfg);
                st.pendingText = TXT_NONE;
            } else if (ps == ImePollStatus::Cancelled) {
                st.pendingText = TXT_NONE;
            }
        }

        std::vector<EditorItem> items = BuildItems(st);
        const int tIdx = static_cast<int>(st.tab);
        if (items.empty()) st.sel[tIdx] = 0;
        else if (st.sel[tIdx] >= static_cast<int>(items.size())) st.sel[tIdx] = static_cast<int>(items.size()) - 1;

        if (st.pendingText == TXT_NONE && !st.updDismissed && (st.updAvailable || st.updDownloading || st.updFailed)) {
            if (!st.updDownloading) {
                if (pressed(PadButton::Cross)) {
                    StartUpdateInstallAsync();
                } else if (pressed(PadButton::Circle)) {
                    st.updDismissed = true;
                }
            }
        } else if (st.pendingText == TXT_NONE) {
            if (pressed(PadButton::Circle)) {
                quit = true;
            } else if (pressed(PadButton::L1)) {
                int nt = (tIdx - 1 + static_cast<int>(Tab::Count)) % static_cast<int>(Tab::Count);
                st.tab = static_cast<Tab>(nt);
                if (st.tab == Tab::SystemLogs || st.tab == Tab::Profiles) RefreshSystemState(st);
            } else if (pressed(PadButton::R1)) {
                int nt = (tIdx + 1) % static_cast<int>(Tab::Count);
                st.tab = static_cast<Tab>(nt);
                if (st.tab == Tab::SystemLogs || st.tab == Tab::Profiles) RefreshSystemState(st);
            } else if (pressed(PadButton::Up) && !items.empty()) {
                st.sel[tIdx] = (st.sel[tIdx] - 1 + static_cast<int>(items.size())) % static_cast<int>(items.size());
            } else if (pressed(PadButton::Down) && !items.empty()) {
                st.sel[tIdx] = (st.sel[tIdx] + 1) % static_cast<int>(items.size());
            } else if (pressed(PadButton::Left)) {
                ApplyLeftRight(st, st.sel[tIdx], -1);
            } else if (pressed(PadButton::Right)) {
                ApplyLeftRight(st, st.sel[tIdx], +1);
            } else if (pressed(PadButton::Cross)) {
                HandleCrossAction(st, items, st.sel[tIdx]);
            } else if (pressed(PadButton::Square)) {
                if (st.tab == Tab::Profiles && st.sel[tIdx] >= 1) {
                    const std::string pName = items[static_cast<size_t>(st.sel[tIdx])].profileName;
                    if (DeleteProfile(st.paths, pName)) {
                        RefreshSystemState(st);
                        SetStatus(st, "Deleted profile: " + pName, pal::kWarn);
                    }
                } else {
                    SendTestToast(st);
                }
            } else if (pressed(PadButton::L2) && st.tab == Tab::SystemLogs) {
                int maxOff = std::max(0, static_cast<int>(st.logLines.size()) - 6);
                st.logScroll = std::min(maxOff, st.logScroll + 4);
            } else if (pressed(PadButton::R2) && st.tab == Tab::SystemLogs) {
                st.logScroll = std::max(0, st.logScroll - 4);
            } else if (pressed(PadButton::Triangle)) {
                ApplyLiveToPs4(st);
            }
        }

        // Scroll window
        if (st.sel[tIdx] < st.scroll[tIdx]) st.scroll[tIdx] = st.sel[tIdx];
        if (st.sel[tIdx] >= st.scroll[tIdx] + 7) st.scroll[tIdx] = st.sel[tIdx] - 6;

        // Auto-expire preview toast after configured duration
        if (st.previewToastActive &&
            st.nowUs - st.previewToastStartUs > static_cast<uint64_t>(st.cfg.notifDurMs) * 1000ull) {
            st.previewToastActive = false;
        }

        items = BuildItems(st);
        RenderFrame(canvas, st, items);
        display.PresentPixels(canvas.Pixels());
    }

    display.Shutdown();
    LogMessage(LogLevel::Info, "SmackdThemes exited cleanly");
    ExitApplication(0);
}
