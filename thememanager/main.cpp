// thememanager/main.cpp
// C++17 / #GetSmackd Themes Studio (SMKD00004): Console Blade Studio UI + Live SceShellUI + PayLoader Auto-Updater / PS4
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
#include <vector>

#ifdef __ORBIS__
#include <orbis/SystemService.h>
#include <orbis/libkernel.h>
#endif

namespace {

using namespace smkd;
using namespace smkd::tm;

// ─── Crash Signal Handler (resolved via sceKernelDlsym) ──────────────────────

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
    sa.sa_flags = 0x0044;
    g_appSigaction(11, &sa, nullptr);
    g_appSigaction(10, &sa, nullptr);
    g_appSigaction(4,  &sa, nullptr);
    g_appSigaction(6,  &sa, nullptr);
    g_appSigaction(8,  &sa, nullptr);
#endif
}

// ─── Hardware Carbon & Brushed Steel Palette ─────────────────────────────────

namespace ui {
constexpr uint32_t kVoid      = 0x0B0C0Fu; // Matte carbon backdrop
constexpr uint32_t kRail      = 0x111317u; // Left blade dock
constexpr uint32_t kSurface   = 0x16191Eu; // Elevated deck
constexpr uint32_t kTile      = 0x1D2128u; // Control tile
constexpr uint32_t kTileHot   = 0x262B35u; // Focused tile
constexpr uint32_t kLine      = 0x2D333Eu; // Hairline divider
constexpr uint32_t kWhite     = 0xF4F5F7u;
constexpr uint32_t kSilver    = 0xA8B0BEu;
constexpr uint32_t kDim       = 0x6B7382u;
constexpr uint32_t kOk        = 0x2ECC71u;
constexpr uint32_t kWarn      = 0xF5A623u;
constexpr uint32_t kErr       = 0xFF5566u;
} // namespace ui

enum class Blade {
    Presets = 0,
    Toasts,
    HudLayout,
    Profiles,
    System,
    Count
};

const char* BladeTitle(Blade b) {
    switch (b) {
        case Blade::Presets:   return "PRESETS";
        case Blade::Toasts:    return "TOASTS";
        case Blade::HudLayout: return "HUD & BAR";
        case Blade::Profiles:  return "PROFILES";
        case Blade::System:    return "SYSTEM";
        default:               return "";
    }
}

const char* BladeSub(Blade b) {
    switch (b) {
        case Blade::Presets:   return "Console Skins";
        case Blade::Toasts:    return "Alert Popups";
        case Blade::HudLayout: return "Bar & Guide";
        case Blade::Profiles:  return "Save / Load";
        case Blade::System:    return "Shell & Logs";
        default:               return "";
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
    float       progress01  = -1.0f;
    int         actionId    = 0;
    std::string profileName;
};

enum ActionId {
    ACT_APPLY_PRESET_BASE = 100,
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

    Blade blade = Blade::Presets;
    int sel[5] = {0, 0, 0, 0, 0};
    int scroll[5] = {0, 0, 0, 0, 0};

    std::vector<std::string> profiles;
    std::vector<std::string> logLines;
    int logScroll = 0;

    std::string statusBanner = "Ready. Pick a skin below or tweak anything — Triangle applies live to PS4.";
    uint32_t    statusColor  = ui::kOk;

    bool     previewToastActive = true;
    uint64_t previewToastStartUs = 0;
    std::string previewToastTitle;
    std::string previewToastBody;

    TextFieldId pendingText = TXT_NONE;
    uint64_t    nowUs = 0;

    bool updAvailable   = false;
    bool updDownloading = false;
    bool updFailed      = false;
    bool updDismissed   = false;
    int  updPercent     = 0;
    std::string updVersion;
    std::string updStatus;
};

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
std::string  g_updaterElfBytes;
std::string  g_shellPrxBytes;
std::string  g_hookPrxBytes;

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
    LogMessage(LogLevel::Info, "Closing SmackdThemes so updater payload installs and reopens");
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
                    errMsg = "Failed to save PKG to " + finalPath;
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

        {
            std::lock_guard<std::mutex> lock(g_updMutex);
            g_upd.status = "Sending payload (1s delay -> install -> auto-open)...";
        }
        EnsureDirectoryTree(SMKD_THEME_DIR);
        const uint32_t uid = ResolveForegroundUserId();
        WriteUpdateRequestFile(kUpdateReqPath, static_cast<int>(getpid()), uid,
                               kThemeTitleId, finalPath, 1000);

        std::string payErr;
        if (DispatchUpdaterPayload(g_updaterElfBytes, kUpdateAckPath, payErr)) {
            LogMessage(LogLevel::Info, "Updater payload ACK OK; closing app");
            std::lock_guard<std::mutex> lock(g_updMutex);
            g_upd.downloading = false;
            g_upd.closeForPayload = true;
            g_upd.status = "Closing now — payload installs v" + ver + " in 1s & opens it!";
            return;
        }

        LogMessage(LogLevel::Warn, "PayLoader unavailable (%s); trying in-app overwrite", payErr.c_str());
        std::string overMsg;
        if (InstallerInit() && InstallerOverwriteLocal(finalPath, kThemeTitleId, overMsg)) {
            std::string launchErr;
            if (InstallerLaunchTitle(kThemeTitleId, launchErr)) {
                std::lock_guard<std::mutex> lock(g_updMutex);
                g_upd.downloading = false;
                g_upd.closeForPayload = true;
                g_upd.status = "Installed v" + ver + "! Reopening...";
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

// ─── Helpers & State Updates ─────────────────────────────────────────────────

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

uint32_t StripAlpha(uint32_t argb) { return argb & 0x00FFFFFFu; }

uint32_t StudioAccent(const ThemeConfig& cfg) {
    uint32_t c = StripAlpha(cfg.notifAccent);
    if (c == 0) c = StripAlpha(cfg.barAccent);
    return c ? c : 0x28B828u;
}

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

std::vector<EditorItem> BuildItems(const AppState& st) {
    std::vector<EditorItem> items;
    const ThemeConfig& c = st.cfg;

    if (st.blade == Blade::Presets) {
        const auto& presets = GetBuiltInPresets();
        for (size_t i = 0; i < presets.size(); ++i) {
            EditorItem it;
            it.label = presets[i].name;
            it.hint  = presets[i].subtitle;
            it.kind  = ItemKind::Action;
            it.swatchColor = presets[i].previewAccent;
            it.valueText = (c.presetName == presets[i].name) ? "ACTIVE" : "Select";
            it.actionId  = ACT_APPLY_PRESET_BASE + static_cast<int>(i);
            items.push_back(std::move(it));
        }
    } else if (st.blade == Blade::Toasts) {
        auto addColor = [&](const char* lbl, const char* hint, uint32_t col) {
            EditorItem it;
            it.label = lbl; it.hint = hint; it.kind = ItemKind::ColorSwatch;
            it.swatchColor = col; it.valueText = SwatchName(col);
            items.push_back(std::move(it));
        };
        items.push_back({"Notification Style", "Xbox 360 Pill / Stealth Bar / PS4 Glass / Minimal", ItemKind::CycleInt, NotifStyleName(c.notifStyle), 0, -1.f, 0, ""});
        items.push_back({"Screen Position", "Anchor corner on PS4 screen (see diagram right)", ItemKind::CycleInt, NotifPosName(c.notifPos), 0, -1.f, 0, ""});
        {
            char b[32]; std::snprintf(b, sizeof(b), "%.1fs", c.notifDurMs / 1000.0f);
            items.push_back({"Duration", "Seconds toast remains visible", ItemKind::SliderInt, b, 0, static_cast<float>(c.notifDurMs - 1500) / 13500.f, 0, ""});
        }
        items.push_back({"Toast Width", "Pixel width (360..1100)", ItemKind::SliderInt, std::to_string(c.notifW) + " px", 0, static_cast<float>(c.notifW - 360) / 740.f, 0, ""});
        items.push_back({"Toast Height", "Pixel height (64..220)", ItemKind::SliderInt, std::to_string(c.notifH) + " px", 0, static_cast<float>(c.notifH - 64) / 156.f, 0, ""});
        items.push_back({"Border Size", "Outline thickness (0..8 px)", ItemKind::SliderInt, std::to_string(c.notifBorderW) + " px", 0, static_cast<float>(c.notifBorderW) / 8.f, 0, ""});
        {
            char b[16]; std::snprintf(b, sizeof(b), "%d%%", static_cast<int>(c.notifOpacity * 100.f + 0.5f));
            items.push_back({"Opacity", "Card transparency", ItemKind::SliderFloat, b, 0, (c.notifOpacity - 0.1f) / 0.9f, 0, ""});
        }
        items.push_back({"Replace Stock PS4 Popup", "ON hides Sony's default top-left popup", ItemKind::ToggleBool, c.notifSuppress ? "ON" : "OFF", 0, -1.f, 0, ""});
        items.push_back({"Badge Tag", "Short badge text (360 / STEALTH / VIP)", ItemKind::TextEdit, c.notifBadge, 0, -1.f, 0, ""});
        items.push_back({"Title Prefix", "Header on every alert", ItemKind::TextEdit, c.notifPrefix, 0, -1.f, 0, ""});
        addColor("Fill Color", "Toast background", c.notifBg);
        addColor("Accent Color", "Badge & highlight stripe", c.notifAccent);
        addColor("Border Color", "Outer frame line", c.notifBorder);
        addColor("Title Color", "Header font color", c.notifTitleC);
        addColor("Body Color", "Message font color", c.notifBodyC);
    } else if (st.blade == Blade::HudLayout) {
        auto addColor = [&](const char* lbl, const char* hint, uint32_t col) {
            EditorItem it;
            it.label = lbl; it.hint = hint; it.kind = ItemKind::ColorSwatch;
            it.swatchColor = col; it.valueText = SwatchName(col);
            items.push_back(std::move(it));
        };
        items.push_back({"Status Bar Mode", "Top bar, Bottom bar, or Off", ItemKind::CycleInt, BarModeName(c.barMode), 0, -1.f, 0, ""});
        items.push_back({"Status Bar Height", "Height in pixels (28..96)", ItemKind::SliderInt, std::to_string(c.barH) + " px", 0, static_cast<float>(c.barH - 28) / 68.f, 0, ""});
        items.push_back({"Uptime Clock", "Show live session timer in bar", ItemKind::ToggleBool, c.barShowClock ? "ON" : "OFF", 0, -1.f, 0, ""});
        items.push_back({"Bar Left Text", "Banner on left side of bar", ItemKind::TextEdit, c.barLeft, 0, -1.f, 0, ""});
        items.push_back({"Bar Right Tag", "Gamertag / Server state on right", ItemKind::TextEdit, c.barRight, 0, -1.f, 0, ""});
        addColor("Bar Fill", "Status bar background", c.barBg);
        addColor("Bar Stripe", "Accent line under/above bar", c.barAccent);
        items.push_back({"Guide / Stealth Blade", "L1+R1+Options toggle, Always On, or Off", ItemKind::CycleInt, GuideModeName(c.guideMode), 0, -1.f, 0, ""});
        items.push_back({"Blade Side", "Dock Guide Blade on Left or Right", ItemKind::CycleInt, c.guideSide ? "Right" : "Left", 0, -1.f, 0, ""});
        items.push_back({"Guide Title", "Blade header text", ItemKind::TextEdit, c.guideTitle, 0, -1.f, 0, ""});
        items.push_back({"Guide Subtitle", "Gamertag / Bypass line", ItemKind::TextEdit, c.guideSubtitle, 0, -1.f, 0, ""});
        addColor("Guide Accent", "Blade header & frame accent", c.guideAccent);
        items.push_back({"Screen Frame", "None, Top+Bottom, or Full 4-Side", ItemKind::CycleInt, FrameModeName(c.frameMode), 0, -1.f, 0, ""});
        items.push_back({"Frame Thickness", "Border width (1..16 px)", ItemKind::SliderInt, std::to_string(c.frameThick) + " px", 0, static_cast<float>(c.frameThick - 1) / 15.f, 0, ""});
        addColor("Frame Color", "Screen border color", c.frameColor);
        {
            char b[16]; std::snprintf(b, sizeof(b), "%d%%", static_cast<int>(c.tintOpacity * 100.f + 0.5f));
            items.push_back({"Screen Tint", "Atmospheric screen tint (0..45%)", ItemKind::SliderFloat, b, 0, c.tintOpacity / 0.45f, 0, ""});
        }
    } else if (st.blade == Blade::Profiles) {
        items.push_back({"Save Current Theme As Profile", "Store your colors, toast & layout to disk", ItemKind::Action, "Save New", 0, -1.f, ACT_SAVE_PROFILE_NEW, ""});
        for (const auto& p : st.profiles) {
            items.push_back({p, "Cross = Load & Apply  |  Square = Delete", ItemKind::ProfileEntry, "Load", 0, -1.f, 0, p});
        }
    } else if (st.blade == Blade::System) {
        items.push_back({"1-Click Activate Live Shell", "Stage SmackdThemeShell.prx (0777) into SceShellUI", ItemKind::Action, st.shell.recentlyActive ? "LIVE (Reload)" : "Activate", 0, -1.f, ACT_INSTALL_SHELL, ""});
        items.push_back({"In-Game Hook & Auto-Boot", "Register SmackdThemeHook.prx in [default] plugins.ini", ItemKind::Action, st.hookEnabled ? "ENABLED" : "DISABLED", 0, -1.f, ACT_TOGGLE_HOOK, ""});
        items.push_back({"Toggle Guide Blade Live", "Flip Guide Blade visibility inside SceShellUI", ItemKind::Action, "Toggle", 0, -1.f, ACT_TOGGLE_GUIDE, ""});
        items.push_back({"Auto-Install Updates", "Auto-download, 1s payload delay, install & reopen", ItemKind::Action, c.autoUpdate ? "ON" : "OFF", 0, -1.f, ACT_TOGGLE_AUTO_UPD, ""});
        items.push_back({"Check for App Update Now", "Query GitHub manifest & trigger PayLoader update", ItemKind::Action, st.updAvailable ? ("Install v" + st.updVersion) : "Check", 0, -1.f, ACT_CHECK_UPDATE, ""});
        items.push_back({"Export Debug Logs to USB", "Save shell/hook/updater/app logs to USB0", ItemKind::Action, "Export", 0, -1.f, ACT_EXPORT_LOGS, ""});
        items.push_back({"Clear All Logs", "Wipe old log files", ItemKind::Action, "Clear", 0, -1.f, ACT_CLEAR_LOGS, ""});
        items.push_back({"Refresh Status & Logs", "Re-scan SceShellUI heartbeat & logs", ItemKind::Action, "Refresh", 0, -1.f, ACT_REFRESH_STATUS, ""});
    }
    return items;
}

void ApplyLeftRight(AppState& st, int idx, int delta) {
    ThemeConfig& c = st.cfg;
    if (st.blade == Blade::Toasts) {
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
        TriggerPreviewToast(st, c.notifPrefix, "Live toast preview updated");
    } else if (st.blade == Blade::HudLayout) {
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
        SetStatus(st, err, ui::kErr);
        return;
    }
    std::string msg, actErr;
    if (!InstallAndActivateShellPlugin(st.paths, msg, actErr)) {
        SetStatus(st, "Saved theme.cfg — " + actErr, ui::kWarn);
        return;
    }
    RefreshSystemState(st);
    SetStatus(st, "Applied live! " + msg, ui::kOk);
}

void SendTestToast(AppState& st) {
    g_appAction = "test_toast";
    TriggerPreviewToast(st, st.cfg.notifPrefix, "SmackdThemes Live Test Notification!");
    std::string err;
    if (PushCustomNotification(st.paths, st.cfg.notifPrefix,
                               "SmackdThemes Live Test Notification!", st.cfg.notifBadge, err)) {
        SetStatus(st, "Fired test notification to SceShellUI & stage!", StudioAccent(st.cfg));
    } else {
        SetStatus(st, "Stage previewed (" + err + ")", ui::kWarn);
    }
}

void BeginTextEditForItem(AppState& st, int idx) {
    TextFieldId fid = TXT_NONE;
    std::string title, initial;
    if (st.blade == Blade::Toasts) {
        if (idx == 8) { fid = TXT_NOTIF_BADGE; title = "Badge Text"; initial = st.cfg.notifBadge; }
        else if (idx == 9) { fid = TXT_NOTIF_PREFIX; title = "Notification Title"; initial = st.cfg.notifPrefix; }
    } else if (st.blade == Blade::HudLayout) {
        if (idx == 3) { fid = TXT_BAR_LEFT; title = "Bar Left Text"; initial = st.cfg.barLeft; }
        else if (idx == 4) { fid = TXT_BAR_RIGHT; title = "Bar Right Tag"; initial = st.cfg.barRight; }
        else if (idx == 9) { fid = TXT_GUIDE_TITLE; title = "Guide Title"; initial = st.cfg.guideTitle; }
        else if (idx == 10) { fid = TXT_GUIDE_SUBTITLE; title = "Guide Subtitle"; initial = st.cfg.guideSubtitle; }
    }
    if (fid == TXT_NONE) return;
    if (ImeDialogBegin(title, initial, 56)) {
        st.pendingText = fid;
    } else {
        SetStatus(st, "OSK unavailable; edit " + title + " in theme.cfg", ui::kWarn);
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
            SetStatus(st, err, ui::kErr);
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
                    SetStatus(st, "Saved profile: " + fallback, ui::kOk);
                } else {
                    SetStatus(st, err, ui::kErr);
                }
            }
            break;
        }
        case ACT_INSTALL_SHELL:
            ApplyLiveToPs4(st);
            break;
        case ACT_TOGGLE_HOOK: {
            std::string err;
            bool next = !st.hookEnabled;
            if (SetDefaultHookEnabled(st.paths, next, err)) {
                RefreshSystemState(st);
                SetStatus(st, std::string("In-game Hook ") + (next ? "ENABLED" : "DISABLED"), ui::kOk);
            } else {
                SetStatus(st, err, ui::kErr);
            }
            break;
        }
        case ACT_TOGGLE_GUIDE:
            TriggerGuideToggle(st.paths);
            SetStatus(st, "Toggled Guide Blade inside SceShellUI", StudioAccent(st.cfg));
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
            if (st.updAvailable && !st.updDownloading) {
                StartUpdateInstallAsync();
                SetStatus(st, "Starting PayLoader self-update...", StudioAccent(st.cfg));
            } else {
                StartUpdateCheck(true);
                SetStatus(st, "Checking GitHub for updates...", StudioAccent(st.cfg));
            }
            break;
        case ACT_EXPORT_LOGS: {
            std::string outPath, err;
            if (ExportDebugBundle(st.paths, outPath, err)) {
                SetStatus(st, "Exported logs -> " + outPath, ui::kOk);
            } else {
                SetStatus(st, err, ui::kErr);
            }
            break;
        }
        case ACT_CLEAR_LOGS:
            ClearAllLogs(st.paths);
            RefreshSystemState(st);
            SetStatus(st, "Cleared all diagnostic logs", ui::kOk);
            break;
        case ACT_REFRESH_STATUS:
            RefreshSystemState(st);
            SetStatus(st, "Refreshed ShellUI & log status", StudioAccent(st.cfg));
            break;
        default: break;
    }
}

// ─── Render Live Console Screen Stage ────────────────────────────────────────

void RenderLiveStage(Canvas& c, const AppState& st, int sx, int sy, int sw, int sh) {
    const ThemeConfig& t = st.cfg;
    const uint32_t acc = StudioAccent(t);
    const float fx = static_cast<float>(sw) / 1920.0f;
    const float fy = static_cast<float>(sh) / 1080.0f;
    auto X = [&](float v) { return sx + static_cast<int>(v * fx + 0.5f); };
    auto Y = [&](float v) { return sy + static_cast<int>(v * fy + 0.5f); };
    auto W = [&](float v) { return std::max(1, static_cast<int>(v * fx + 0.5f)); };
    auto H = [&](float v) { return std::max(1, static_cast<int>(v * fy + 0.5f)); };

    // Studio stage chassis
    c.FillRect(sx - 2, sy - 2, sw + 4, sh + 4, acc, 140);
    c.FillRectGradH(sx, sy, sw, sh, 0x0B0E14u, 0x151A24u, 255);

    // Subtle simulated PS4/Xbox dashboard tiles inside stage
    const int tileY = Y(290);
    const int tileS = W(220);
    for (int i = 0; i < 6; ++i) {
        int tx = X(110 + i * 255);
        bool focus = (i == 1);
        c.FillRoundedRect(tx, tileY, tileS, tileS, 6, focus ? acc : 0x202632u, focus ? 215 : 180);
        c.StrokeRoundedRect(tx, tileY, tileS, tileS, 6, focus ? 3 : 1, focus ? 0xFFFFFFu : 0x353D4Eu, 220);
    }
    c.DrawText("HOME DASHBOARD", X(110), Y(250), 17, 0x9AA3B5u, 320);

    // Screen Tint
    if (t.tintOpacity > 0.005f) {
        c.FillRect(sx, sy, sw, sh, StripAlpha(t.tintColor),
                   static_cast<uint8_t>(std::min(255.f, t.tintOpacity * 255.f)));
    }

    // Screen Frame Borders
    int ft = std::max(2, H(static_cast<float>(t.frameThick)));
    if (t.frameMode == SMKD_FRAME_TOP_BOT || t.frameMode == SMKD_FRAME_FULL) {
        c.FillRect(sx, sy, sw, ft, StripAlpha(t.frameColor), 255);
        c.FillRect(sx, sy + sh - ft, sw, ft, StripAlpha(t.frameColor), 255);
    }
    if (t.frameMode == SMKD_FRAME_FULL) {
        c.FillRect(sx, sy, ft, sh, StripAlpha(t.frameColor), 255);
        c.FillRect(sx + sw - ft, sy, ft, sh, StripAlpha(t.frameColor), 255);
    }

    // Status Bar
    if (t.barMode != SMKD_BAR_OFF) {
        int bh = H(static_cast<float>(t.barH));
        int by = (t.barMode == SMKD_BAR_BOTTOM) ? (sy + sh - bh) : sy;
        int ay = (t.barMode == SMKD_BAR_BOTTOM) ? by : (by + bh - 3);
        c.FillRect(sx, by, sw, bh, StripAlpha(t.barBg), static_cast<uint8_t>(t.barOpacity * 255.f));
        c.FillRect(sx, ay, sw, 3, StripAlpha(t.barAccent), 255);
        c.DrawText(t.barLeft, sx + 18, by + bh - 7, 15, StripAlpha(t.barText), sw / 2);
        std::string rTxt = t.barRight;
        if (t.barShowClock) rTxt += (rTxt.empty() ? "UP 00:42" : "  |  UP 00:42");
        int rw = c.MeasureText(rTxt, 15);
        c.DrawText(rTxt, sx + sw - rw - 18, by + bh - 7, 15, StripAlpha(t.barText), sw / 2);
    }

    // Guide / Stealth Blade Overlay
    if (t.guideMode != SMKD_GUIDE_OFF) {
        int gw = W(static_cast<float>(t.guideW));
        int gh = H(430);
        int gx = t.guideSide ? (sx + sw - gw - 16) : (sx + 16);
        int gy = (t.barMode == SMKD_BAR_TOP) ? (sy + H(static_cast<float>(t.barH)) + 12) : (sy + 16);
        c.FillRect(gx - 2, gy - 2, gw + 4, gh + 4, StripAlpha(t.guideBorder), 235);
        c.FillRect(gx, gy, gw, gh, StripAlpha(t.guideBg), 240);
        c.FillRect(gx, gy, gw, H(56), StripAlpha(t.guideAccent), 255);
        c.DrawText(t.guideTitle, gx + 12, gy + 22, 16, 0xFFFFFFu, gw - 20);
        c.DrawText(t.guideSubtitle, gx + 12, gy + 48, 12, StripAlpha(t.guideText), gw - 20);
        c.DrawText("Preset: " + t.presetName, gx + 12, gy + 82, 13, StripAlpha(t.guideText), gw - 20);
        c.DrawText("GoldHEN SceShellUI Active", gx + 12, gy + 106, 13, StripAlpha(t.guideText), gw - 20);
        c.DrawText("L1+R1+Options to toggle", gx + 12, gy + gh - 12, 12, StripAlpha(t.guideBorder), gw - 20);
    }

    // Live Notification Toast
    if (st.previewToastActive) {
        int tw = W(static_cast<float>(t.notifW));
        int th = H(static_cast<float>(t.notifH));
        int tx = sx + 20, ty = sy + 24;
        int topY = (t.barMode == SMKD_BAR_TOP) ? (sy + H(static_cast<float>(t.barH)) + 14) : (sy + 16);
        int botY = (t.barMode == SMKD_BAR_BOTTOM) ? (sy + sh - H(static_cast<float>(t.barH)) - th - 14) : (sy + sh - th - 18);
        switch (t.notifPos) {
            case SMKD_POS_TOP_LEFT:      tx = sx + 20; ty = topY; break;
            case SMKD_POS_TOP_CENTER:    tx = sx + (sw - tw) / 2; ty = topY; break;
            case SMKD_POS_TOP_RIGHT:     tx = sx + sw - tw - 20; ty = topY; break;
            case SMKD_POS_BOTTOM_LEFT:   tx = sx + 20; ty = botY; break;
            case SMKD_POS_BOTTOM_CENTER: tx = sx + (sw - tw) / 2; ty = botY; break;
            case SMKD_POS_BOTTOM_RIGHT:
            default:                     tx = sx + sw - tw - 20; ty = botY; break;
        }
        int bw = std::min(4, t.notifBorderW);
        uint8_t na = static_cast<uint8_t>(t.notifOpacity * 255.0f);
        if (bw > 0) c.FillRoundedRect(tx - bw, ty - bw, tw + bw * 2, th + bw * 2, 12, StripAlpha(t.notifBorder), na);
        c.FillRoundedRect(tx, ty, tw, th, 10, StripAlpha(t.notifBg), na);

        int textX = tx + 16;
        if (t.notifStyle == SMKD_NOTIF_XBOX360_PILL) {
            int bs = std::max(26, th - 16);
            c.FillRect(tx, ty, tw, 3, StripAlpha(t.notifAccent), 255);
            c.FillRoundedRect(tx + 10, ty + (th - bs) / 2, bs, bs, bs / 2, StripAlpha(t.notifAccent), 255);
            int btw = c.MeasureText(t.notifBadge, 12);
            c.DrawText(t.notifBadge, tx + 10 + (bs - btw) / 2, ty + th / 2 + 5, 12, 0xFFFFFFu, bs);
            textX = tx + 18 + bs;
        } else {
            c.FillRect(tx, ty, 6, th, StripAlpha(t.notifAccent), 255);
            if (t.notifStyle == SMKD_NOTIF_STEALTH_BAR) {
                c.FillRoundedRect(tx + 12, ty + 8, 66, 18, 4, StripAlpha(t.notifAccent), 255);
                c.DrawText(t.notifBadge, tx + 17, ty + 21, 11, 0xFFFFFFu, 58);
            }
        }
        int titleX = (t.notifStyle == SMKD_NOTIF_STEALTH_BAR) ? (tx + 86) : textX;
        c.DrawText(st.previewToastTitle, titleX, ty + 23, 14, StripAlpha(t.notifTitleC), tx + tw - titleX - 10);
        c.DrawText(st.previewToastBody,  textX,  ty + 44, 13, StripAlpha(t.notifBodyC),  tx + tw - textX - 10);
    }
}

// ─── Right Visual Inspector Drawer ───────────────────────────────────────────

void RenderRightInspector(Canvas& c, const AppState& st, const std::vector<EditorItem>& items, int rx, int ry, int rw, int rh) {
    const uint32_t acc = StudioAccent(st.cfg);
    c.FillRect(rx, ry, rw, rh, ui::kSurface, 255);
    c.FillRect(rx, ry, 4, rh, acc, 255);
    c.FillRect(rx, ry + rh - 1, rw, 1, ui::kLine, 255);

    const int bIdx = static_cast<int>(st.blade);
    const int sel  = st.sel[bIdx];

    if (st.blade == Blade::Toasts || st.blade == Blade::HudLayout) {
        // 1. Visual 3x2 Screen Anchor Map (shows where toasts & bars sit)
        c.DrawText("SCREEN ANCHOR MAP", rx + 22, ry + 34, 18, ui::kWhite, rw - 40);
        const int mapX = rx + 22, mapY = ry + 50, mapW = rw - 44, mapH = 148;
        c.FillRect(mapX, mapY, mapW, mapH, ui::kVoid, 255);
        c.StrokeRoundedRect(mapX, mapY, mapW, mapH, 6, 1, ui::kLine, 255);
        for (int pos = 0; pos < 6; ++pos) {
            int col = pos % 3;
            int row = pos / 3;
            int cx = mapX + 14 + col * ((mapW - 28) / 3);
            int cy = mapY + 14 + row * 68;
            int cw = ((mapW - 44) / 3);
            int ch = 48;
            bool active = (pos == st.cfg.notifPos);
            c.FillRoundedRect(cx, cy, cw, ch, 6, active ? acc : ui::kTile, 255);
            c.StrokeRoundedRect(cx, cy, cw, ch, 6, active ? 2 : 1, active ? 0xFFFFFFu : ui::kLine, 255);
            const char* lbl = (pos == 0) ? "TOP-L" : (pos == 1) ? "TOP-C" : (pos == 2) ? "TOP-R" :
                              (pos == 3) ? "BOT-L" : (pos == 4) ? "BOT-C" : "BOT-R";
            c.DrawText(lbl, cx + 14, cy + 31, 15, active ? 0x0B0C0Fu : ui::kSilver, cw - 12);
        }

        // 2. 4x4 Color Swatch Matrix
        c.DrawText("COLOR SWATCHES (Left / Right cycles)", rx + 22, ry + 236, 17, ui::kWhite, rw - 40);
        uint32_t activeSwatch = acc;
        if (sel >= 0 && sel < static_cast<int>(items.size()) && items[static_cast<size_t>(sel)].kind == ItemKind::ColorSwatch) {
            activeSwatch = StripAlpha(items[static_cast<size_t>(sel)].swatchColor);
        }
        const auto& swatches = GetColorSwatches();
        for (size_t i = 0; i < swatches.size() && i < 16; ++i) {
            int sc = static_cast<int>(i % 4);
            int sr = static_cast<int>(i / 4);
            int bx = rx + 22 + sc * 102;
            int by = ry + 252 + sr * 56;
            bool hit = (StripAlpha(swatches[i].argb) == StripAlpha(activeSwatch));
            c.FillRoundedRect(bx, by, 92, 46, 6, StripAlpha(swatches[i].argb), 255);
            c.StrokeRoundedRect(bx, by, 92, 46, 6, hit ? 3 : 1, hit ? 0xFFFFFFu : ui::kLine, 255);
        }

        // 3. Active Field Hint Box
        c.FillRect(rx + 22, ry + 492, rw - 44, 100, ui::kTile, 255);
        c.FillRect(rx + 22, ry + 492, 4, 100, acc, 255);
        if (sel >= 0 && sel < static_cast<int>(items.size())) {
            c.DrawText(items[static_cast<size_t>(sel)].label, rx + 36, ry + 522, 18, ui::kWhite, rw - 68);
            c.DrawText(items[static_cast<size_t>(sel)].hint,  rx + 36, ry + 552, 15, ui::kSilver, rw - 68);
            c.DrawText("Value: " + items[static_cast<size_t>(sel)].valueText, rx + 36, ry + 578, 15, acc, rw - 68);
        }
    } else if (st.blade == Blade::System) {
        c.DrawText("HARDWARE & SHELL TELEMETRY", rx + 22, ry + 34, 18, ui::kWhite, rw - 40);
        auto drawStat = [&](int row, const char* k, const std::string& v, uint32_t col) {
            int y = ry + 56 + row * 40;
            c.FillRect(rx + 22, y, rw - 44, 34, ui::kTile, 255);
            c.DrawText(k, rx + 34, y + 23, 15, ui::kSilver, 170);
            int vw = c.MeasureText(v, 15);
            c.DrawText(v, rx + rw - 34 - vw, y + 23, 15, col, 220);
        };
        const bool live = st.shell.recentlyActive && st.shell.widgetsOk;
        drawStat(0, "SceShellUI PRX", live ? ("LIVE PID " + std::to_string(st.shell.pid)) : "NOT LOADED", live ? ui::kOk : ui::kWarn);
        drawStat(1, "Mono / PUI Layer", st.shell.monoOk ? ("OK (" + st.shell.scene + ")") : "WAITING", st.shell.monoOk ? ui::kOk : ui::kDim);
        drawStat(2, "Notif Detour", st.shell.detourOk ? "HOOKED" : "INACTIVE", st.shell.detourOk ? ui::kOk : ui::kDim);
        drawStat(3, "In-Game Hook", st.hookEnabled ? "ENABLED [default]" : "DISABLED", st.hookEnabled ? ui::kOk : ui::kSilver);
        drawStat(4, "Auto-Update", st.cfg.autoUpdate ? ("ON (v" + std::string(kThemeAppVersion) + ")") : "OFF", st.cfg.autoUpdate ? acc : ui::kSilver);

        c.DrawText("DIAGNOSTIC LOGS (L2/R2 scroll)", rx + 22, ry + 280, 16, ui::kWarn, rw - 40);
        c.FillRect(rx + 22, ry + 292, rw - 44, 300, ui::kVoid, 255);
        int total = static_cast<int>(st.logLines.size());
        int maxOff = std::max(0, total - 10);
        int off = std::max(0, std::min(maxOff, maxOff - st.logScroll));
        for (int i = 0; i < 10 && off + i < total; ++i) {
            const std::string& ln = st.logLines[static_cast<size_t>(off + i)];
            uint32_t lc = ui::kSilver;
            if (ln.find("CRASH") != std::string::npos || ln.find("[ERR") != std::string::npos) lc = ui::kErr;
            else if (ln.find("WARN") != std::string::npos) lc = ui::kWarn;
            else if (ln.find("OK") != std::string::npos || ln.find("BOOT") != std::string::npos) lc = ui::kOk;
            c.DrawText(ln, rx + 30, ry + 318 + i * 27, 13, lc, rw - 60);
        }
        if (st.logLines.empty()) {
            c.DrawText("No log lines yet. Activate Shell!", rx + 32, ry + 332, 15, ui::kDim, rw - 60);
        }
    } else {
        // Presets & Profiles Inspector: Active Theme DNA + Quick Guide
        c.DrawText("ACTIVE SKIN DNA", rx + 22, ry + 34, 18, ui::kWhite, rw - 40);
        c.DrawText(st.cfg.presetName, rx + 22, ry + 68, 24, acc, rw - 40);

        const uint32_t dna[5] = {
            StripAlpha(st.cfg.barBg), StripAlpha(st.cfg.barAccent),
            StripAlpha(st.cfg.notifBg), StripAlpha(st.cfg.notifAccent),
            StripAlpha(st.cfg.guideAccent)
        };
        for (int i = 0; i < 5; ++i) {
            c.FillRoundedRect(rx + 22 + i * 82, ry + 88, 74, 34, 6, dna[i], 255);
            c.StrokeRoundedRect(rx + 22 + i * 82, ry + 88, 74, 34, 6, 1, ui::kLine, 255);
        }

        auto rowInfo = [&](int row, const char* k, const std::string& v) {
            int y = ry + 144 + row * 42;
            c.FillRect(rx + 22, y, rw - 44, 36, ui::kTile, 255);
            c.DrawText(k, rx + 34, y + 24, 15, ui::kSilver, 160);
            int vw = c.MeasureText(v, 15);
            c.DrawText(v, rx + rw - 34 - vw, y + 24, 15, ui::kWhite, 240);
        };
        rowInfo(0, "Toast Style", NotifStyleName(st.cfg.notifStyle));
        rowInfo(1, "Toast Anchor", NotifPosName(st.cfg.notifPos));
        rowInfo(2, "Status Bar", BarModeName(st.cfg.barMode));
        rowInfo(3, "Guide Blade", GuideModeName(st.cfg.guideMode));
        rowInfo(4, "Frame Border", FrameModeName(st.cfg.frameMode));

        c.FillRect(rx + 22, ry + 380, rw - 44, 210, ui::kTile, 255);
        c.FillRect(rx + 22, ry + 380, 4, 210, acc, 255);
        c.DrawText("CONTROLS", rx + 38, ry + 412, 17, acc, rw - 68);
        c.DrawText("L1 / R1      Switch Left Blade", rx + 38, ry + 446, 15, ui::kWhite, rw - 68);
        c.DrawText("D-Pad        Pick / Adjust Values", rx + 38, ry + 474, 15, ui::kWhite, rw - 68);
        c.DrawText("Cross (X)    Apply / Toggle / Edit", rx + 38, ry + 502, 15, ui::kWhite, rw - 68);
        c.DrawText("Square ([])  Fire Test Toast", rx + 38, ry + 530, 15, ui::kWhite, rw - 68);
        c.DrawText("Triangle     Apply Live to PS4", rx + 38, ry + 558, 15, ui::kWhite, rw - 68);
    }
}

// ─── Full Studio Frame ───────────────────────────────────────────────────────

void RenderFrame(Canvas& c, const AppState& st, const std::vector<EditorItem>& items) {
    const uint32_t acc = StudioAccent(st.cfg);
    c.Clear(ui::kVoid);

    // 1. Left Vertical Blade Rail (x=0..268)
    c.FillRect(0, 0, 268, Canvas::Height, ui::kRail, 255);
    c.FillRect(267, 0, 1, Canvas::Height, ui::kLine, 255);

    c.FillRect(0, 0, 268, 6, acc, 255);
    c.DrawText("#GetSmackd", 24, 48, 28, ui::kWhite, 224);
    c.DrawText("THEME STUDIO v01.02", 24, 76, 15, acc, 224);
    c.FillRect(24, 94, 220, 1, ui::kLine, 255);

    for (int i = 0; i < static_cast<int>(Blade::Count); ++i) {
        Blade b = static_cast<Blade>(i);
        bool active = (st.blade == b);
        int by = 122 + i * 104;
        int bw = active ? 276 : 244;
        int bh = 88;
        c.FillRect(0, by, bw, bh, active ? ui::kTileHot : ui::kSurface, 255);
        if (active) {
            c.FillRect(0, by, 8, bh, acc, 255);
            c.FillRect(bw - 2, by, 2, bh, acc, 255);
        } else {
            c.FillRect(0, by, 3, bh, ui::kLine, 255);
        }
        c.DrawText(BladeTitle(b), 24, by + 40, 22, active ? ui::kWhite : ui::kSilver, 220);
        c.DrawText(BladeSub(b),   24, by + 66, 14, active ? acc : ui::kDim, 220);
    }

    // Telemetry LEDs at bottom of Left Rail
    const bool shellLive = st.shell.recentlyActive && st.shell.widgetsOk;
    c.FillRect(24, 720, 220, 1, ui::kLine, 255);
    auto led = [&](int y, const char* lbl, bool on, uint32_t col) {
        c.FillRoundedRect(24, y - 11, 12, 12, 6, on ? col : ui::kDim, 255);
        c.DrawText(lbl, 46, y, 15, on ? ui::kWhite : ui::kDim, 200);
    };
    led(760, shellLive ? "SceShellUI: LIVE" : "SceShellUI: OFF", shellLive, ui::kOk);
    led(794, st.hookEnabled ? "Game Hook: ON" : "Game Hook: OFF", st.hookEnabled, acc);
    led(828, st.cfg.autoUpdate ? "Auto-Update: ON" : "Auto-Update: OFF", st.cfg.autoUpdate, acc);
    if (st.hasCrash) {
        led(862, "Crash Log Found!", true, ui::kErr);
    }

    // 2. Center Live Console Stage (x=296..1382, y=24..628)
    RenderLiveStage(c, st, 296, 24, 1086, 604);

    // 3. Right Visual Inspector Drawer (x=1406..1896, y=24..628)
    RenderRightInspector(c, st, items, 1406, 24, 490, 604);

    // 4. Bottom Horizontal Card Deck (x=296..1896, y=648..994)
    constexpr int deckX = 296, deckY = 648, deckW = 1600, deckH = 346;
    c.FillRect(deckX, deckY, deckW, deckH, ui::kSurface, 255);
    c.FillRect(deckX, deckY, deckW, 2, ui::kLine, 255);

    const int bIdx = static_cast<int>(st.blade);
    const int sel  = st.sel[bIdx];

    if (st.blade == Blade::Presets) {
        // 3x2 Visual Theme Cards with mini theme silhouettes
        const auto& presets = GetBuiltInPresets();
        c.DrawText("CHOOSE A CONSOLE SKIN  (Cross to Apply Live)", deckX + 20, deckY + 32, 18, ui::kWhite, 700);
        for (size_t i = 0; i < presets.size() && i < 6; ++i) {
            int col = static_cast<int>(i % 3);
            int row = static_cast<int>(i / 3);
            int cx = deckX + 20 + col * 524;
            int cy = deckY + 48 + row * 144;
            int cw = 508, ch = 132;
            bool isSel = (static_cast<int>(i) == sel);
            bool isAct = (st.cfg.presetName == presets[i].name);

            c.FillRect(cx, cy, cw, ch, isSel ? ui::kTileHot : ui::kTile, 255);
            c.FillRect(cx, cy, 8, ch, StripAlpha(presets[i].previewAccent), 255);
            if (isSel) {
                c.StrokeRoundedRect(cx, cy, cw, ch, 2, 2, StripAlpha(presets[i].previewAccent), 255);
            }
            // Mini swatch header strip inside card
            c.FillRect(cx + 22, cy + 16, cw - 40, 14, StripAlpha(presets[i].previewBg), 255);
            c.FillRect(cx + 22, cy + 28, cw - 40, 3, StripAlpha(presets[i].previewAccent), 255);

            c.DrawText(presets[i].name, cx + 22, cy + 64, 21, ui::kWhite, cw - 120);
            c.DrawText(presets[i].subtitle, cx + 22, cy + 92, 14, ui::kSilver, cw - 40);
            if (isAct) {
                c.FillRoundedRect(cx + cw - 102, cy + 40, 84, 26, 4, StripAlpha(presets[i].previewAccent), 255);
                c.DrawText("ACTIVE", cx + cw - 92, cy + 59, 14, 0x0B0C0Fu, 72);
            }
        }
    } else {
        // Clean 2-column hardware control deck (8 visible tiles: 4 rows x 2 cols)
        const int scroll = st.scroll[bIdx];
        c.DrawText(std::string(BladeTitle(st.blade)) + " CONTROLS  (Left/Right adjust  •  Cross edit/toggle)",
                   deckX + 20, deckY + 30, 17, ui::kWhite, 900);

        for (int slot = 0; slot < 8; ++slot) {
            int idx = scroll + slot;
            if (idx >= static_cast<int>(items.size())) break;
            const EditorItem& it = items[static_cast<size_t>(idx)];
            int col = slot % 2;
            int row = slot / 2;
            int tx = deckX + 20 + col * 784;
            int ty = deckY + 44 + row * 73;
            int tw = 768, th = 64;
            bool isSel = (idx == sel);

            c.FillRect(tx, ty, tw, th, isSel ? ui::kTileHot : ui::kTile, 255);
            c.FillRect(tx, ty, 5, th, isSel ? acc : ui::kLine, 255);
            if (isSel) c.StrokeRoundedRect(tx, ty, tw, th, 2, 1, acc, 255);

            c.DrawText(it.label, tx + 18, ty + 28, 19, ui::kWhite, 420);
            c.DrawText(it.hint,  tx + 18, ty + 51, 13, ui::kSilver, 460);

            if (it.kind == ItemKind::ColorSwatch) {
                c.FillRoundedRect(tx + tw - 246, ty + 14, 24, 24, 4, StripAlpha(it.swatchColor), 255);
                c.StrokeRoundedRect(tx + tw - 246, ty + 14, 24, 24, 4, 1, 0xFFFFFFu, 200);
            }
            int vw = c.MeasureText(it.valueText, 18);
            uint32_t vc = (it.valueText == "ON" || it.valueText == "ENABLED" || it.valueText == "LIVE (Reload)")
                          ? ui::kOk : (isSel ? acc : ui::kWhite);
            c.DrawText(it.valueText, tx + tw - vw - 18, ty + 29, 18, vc, 220);

            if (it.progress01 >= 0.0f) {
                int bx = tx + tw - 216, by = ty + 42, bw = 198;
                c.FillRect(bx, by, bw, 8, ui::kVoid, 255);
                int fw = std::max(4, static_cast<int>(bw * std::max(0.0f, std::min(1.0f, it.progress01))));
                c.FillRect(bx, by, fw, 8, acc, 255);
            }
        }
    }

    // 5. Bottom Hardware Status Bar (y=1008..1080)
    c.FillRect(268, 1008, Canvas::Width - 268, 72, ui::kRail, 255);
    c.FillRect(268, 1008, Canvas::Width - 268, 1, ui::kLine, 255);
    c.DrawText(st.statusBanner, 296, 1044, 18, StripAlpha(st.statusColor), 920);
    const char* leg = "[L1/R1] Blade  [D-Pad] Adjust  [X] Select  [Square] Test Toast  [Triangle] Apply Live  [O] Exit";
    int lw = c.MeasureText(leg, 15);
    c.DrawText(leg, Canvas::Width - lw - 24, 1044, 15, ui::kSilver, 760);

    // 6. Auto-Update Modal Overlay
    if (!st.updDismissed && (st.updAvailable || st.updDownloading || st.updFailed)) {
        c.FillRect(0, 0, Canvas::Width, Canvas::Height, 0x050608u, 205);
        constexpr int mx = 480, my = 330, mw = 960, mh = 360;
        c.FillRect(mx, my, mw, mh, ui::kSurface, 255);
        c.FillRect(mx, my, mw, 5, st.updFailed ? ui::kErr : acc, 255);
        c.StrokeRoundedRect(mx, my, mw, mh, 4, 2, st.updFailed ? ui::kErr : acc, 255);

        c.DrawText("SmackdThemes Auto-Updater", mx + 36, my + 56, 28, ui::kWhite, mw - 72);
        c.DrawText("Target v" + st.updVersion + "  (Installed: v" + kThemeAppVersion + ")",
                   mx + 36, my + 96, 19, acc, mw - 72);
        c.DrawText(st.updStatus, mx + 36, my + 148, 21, st.updFailed ? ui::kErr : ui::kOk, mw - 72);

        c.FillRect(mx + 36, my + 186, mw - 72, 20, ui::kVoid, 255);
        int fw = std::max(8, ((mw - 72) * std::max(0, std::min(100, st.updPercent))) / 100);
        c.FillRect(mx + 36, my + 186, fw, 20, acc, 255);
        c.DrawText(std::to_string(st.updPercent) + "%", mx + 36, my + 240, 18, ui::kWhite, 120);

        if (st.updDownloading) {
            c.DrawText("App closes automatically -> 1s delay -> payload installs PKG -> reopens!",
                       mx + 36, my + 306, 17, ui::kSilver, mw - 72);
        } else {
            c.DrawText("[Cross] Install Update Now     [Circle] Dismiss",
                       mx + 36, my + 306, 19, ui::kWhite, mw - 72);
        }
    }
}

} // namespace

int main() {
    InstallAppCrashHandlers();

    ThemePaths paths;

    // Step 1: Initialize logger in memory and PRELOAD all /app0 PKG assets BEFORE EscapeSandbox()!
    // After jbc_set_cred(), /app0 is unreachable under jailbroken credentials.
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

    // Step 2: Escape PS4 sandbox.
    g_appStage = "escape_sandbox";
    if (!EscapeSandbox()) {
        LogMessage(LogLevel::Warn, "EscapeSandbox failed (continuing)");
    }

    // Step 3: Now /user/data/SmackdThemes/logs is writable! Enable file log immediately.
    EnsureDirectoryTree(paths.themeDir);
    EnsureDirectoryTree(paths.logsDir);
    EnsureDirectoryTree(paths.profilesDir);
    LogEnableFile(SMKD_APP_LOG);
    LogMessage(LogLevel::Info, "=== SmackdThemes v01.02 starting ===");
    LogMessage(LogLevel::Info, "Preloaded: font=%zu shellPrx=%zu hookPrx=%zu updater=%zu",
               fontBytes.size(), g_shellPrxBytes.size(), g_hookPrxBytes.size(), g_updaterElfBytes.size());

    // Step 4: Initialize PS4 display & FreeType font.
    g_appStage = "display_init";
    PlatformDisplay display;
    if (!display.Init()) {
        LogMessage(LogLevel::Error, "PlatformDisplay::Init failed");
        RestoreSandbox();
        LogClose();
        return 1;
    }

    Canvas canvas;
    if (!canvas.InitFont(fontBytes)) {
        LogMessage(LogLevel::Error, "Canvas::InitFont failed (fontBytes=%zu)", fontBytes.size());
    } else {
        LogMessage(LogLevel::Info, "FreeType font initialized OK");
    }

    AppState st;
    st.paths = paths;
    st.cfg   = MakePreset(0);
    LoadThemeConfig(st.paths, st.cfg);
    RefreshSystemState(st);
    TriggerPreviewToast(st, st.cfg.notifPrefix, "Pick a skin or tweak anything!");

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
                            SetStatus(st, "Saved profile: " + entered, ui::kOk);
                        } else {
                            SetStatus(st, err, ui::kErr);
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

        std::vector<EditorItem> items = BuildItems(st);
        const int bIdx = static_cast<int>(st.blade);
        if (items.empty()) st.sel[bIdx] = 0;
        else if (st.sel[bIdx] >= static_cast<int>(items.size())) st.sel[bIdx] = static_cast<int>(items.size()) - 1;

        if (st.pendingText == TXT_NONE && !st.updDismissed && (st.updAvailable || st.updDownloading || st.updFailed)) {
            if (!st.updDownloading) {
                if (pressed(PadButton::Cross)) StartUpdateInstallAsync();
                else if (pressed(PadButton::Circle)) st.updDismissed = true;
            }
        } else if (st.pendingText == TXT_NONE) {
            const bool isPresets = (st.blade == Blade::Presets);
            const bool isTwoCol  = (!isPresets && st.blade != Blade::Profiles);
            const int stepV = isPresets ? 3 : (isTwoCol ? 2 : 1);

            if (pressed(PadButton::Circle)) {
                quit = true;
            } else if (pressed(PadButton::L1)) {
                int nb = (bIdx - 1 + static_cast<int>(Blade::Count)) % static_cast<int>(Blade::Count);
                st.blade = static_cast<Blade>(nb);
                if (st.blade == Blade::System || st.blade == Blade::Profiles) RefreshSystemState(st);
            } else if (pressed(PadButton::R1)) {
                int nb = (bIdx + 1) % static_cast<int>(Blade::Count);
                st.blade = static_cast<Blade>(nb);
                if (st.blade == Blade::System || st.blade == Blade::Profiles) RefreshSystemState(st);
            } else if (pressed(PadButton::Up) && !items.empty()) {
                st.sel[bIdx] = (st.sel[bIdx] - stepV + static_cast<int>(items.size())) % static_cast<int>(items.size());
            } else if (pressed(PadButton::Down) && !items.empty()) {
                st.sel[bIdx] = (st.sel[bIdx] + stepV) % static_cast<int>(items.size());
            } else if (pressed(PadButton::Left)) {
                if (isPresets && !items.empty()) {
                    st.sel[bIdx] = (st.sel[bIdx] - 1 + static_cast<int>(items.size())) % static_cast<int>(items.size());
                } else {
                    ApplyLeftRight(st, st.sel[bIdx], -1);
                }
            } else if (pressed(PadButton::Right)) {
                if (isPresets && !items.empty()) {
                    st.sel[bIdx] = (st.sel[bIdx] + 1) % static_cast<int>(items.size());
                } else {
                    ApplyLeftRight(st, st.sel[bIdx], +1);
                }
            } else if (pressed(PadButton::Cross)) {
                HandleCrossAction(st, items, st.sel[bIdx]);
            } else if (pressed(PadButton::Square)) {
                if (st.blade == Blade::Profiles && st.sel[bIdx] >= 1) {
                    const std::string pName = items[static_cast<size_t>(st.sel[bIdx])].profileName;
                    if (DeleteProfile(st.paths, pName)) {
                        RefreshSystemState(st);
                        SetStatus(st, "Deleted profile: " + pName, ui::kWarn);
                    }
                } else {
                    SendTestToast(st);
                }
            } else if (pressed(PadButton::L2) && st.blade == Blade::System) {
                int maxOff = std::max(0, static_cast<int>(st.logLines.size()) - 10);
                st.logScroll = std::min(maxOff, st.logScroll + 4);
            } else if (pressed(PadButton::R2) && st.blade == Blade::System) {
                st.logScroll = std::max(0, st.logScroll - 4);
            } else if (pressed(PadButton::Triangle)) {
                ApplyLiveToPs4(st);
            }
        }

        // Scroll window for 2-column (8 visible) deck
        if (st.blade != Blade::Presets) {
            if (st.sel[bIdx] < st.scroll[bIdx]) st.scroll[bIdx] = (st.sel[bIdx] / 2) * 2;
            if (st.sel[bIdx] >= st.scroll[bIdx] + 8) st.scroll[bIdx] = ((st.sel[bIdx] - 6) / 2) * 2;
        }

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
