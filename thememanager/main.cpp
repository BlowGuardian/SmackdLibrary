// thememanager/main.cpp
// C++17 / #GetSmackd Themes Studio (SMKD00005): 1:1 Stealth & Console Blade Studio UI + Live SceShellUI / PS4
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

// ─── Stealth Console Palette ─────────────────────────────────────────────────

namespace ui {
constexpr uint32_t kVoid     = 0x06070Au;
constexpr uint32_t kPanel    = 0x0B0D13u;
constexpr uint32_t kRow      = 0x10131Bu;
constexpr uint32_t kRowFocus = 0x171C28u;
constexpr uint32_t kLine     = 0x1E2434u;
constexpr uint32_t kWhite    = 0xF5F7FCu;
constexpr uint32_t kSilver   = 0x98A2B8u;
constexpr uint32_t kMuted    = 0x5E677Du;
constexpr uint32_t kOk       = 0x2EE59Du;
constexpr uint32_t kWarn     = 0xFFBE3Bu;
constexpr uint32_t kErr      = 0xFF4769u;
} // namespace ui

enum class Blade {
    Themes = 0,
    HudLayout = 1,
    Toasts = 2,
    Profiles = 3,
    System = 4,
    Count = 5
};

enum class ItemKind {
    Action,
    CycleInt,
    ToggleBool,
    SliderInt,
    SliderFloat,
    TextEdit,
    ColorSwatch,
    ProfileEntry
};

enum ActionId {
    ACT_NONE              = 0,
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

struct EditorItem {
    std::string label;
    std::string hint;
    ItemKind    kind = ItemKind::Action;
    std::string valueText;
    uint32_t    swatchColor = 0;
    float       sliderNorm  = -1.0f;
    int         actionId    = ACT_NONE;
    std::string profileName;
};

struct AppState {
    ThemePaths  paths;
    ThemeConfig cfg;        // Working config currently displayed / previewed
    std::string appliedPreset;
    Blade       blade = Blade::Themes;
    int         sel[static_cast<int>(Blade::Count)]    = {};
    int         scroll[static_cast<int>(Blade::Count)] = {};

    ShellStatus shell;
    bool        hookEnabled = false;
    bool        hasCrash    = false;
    std::string crashBanner;
    std::vector<std::string> profiles;
    std::vector<std::string> logLines;
    int         logScroll = 0;

    std::string statusBanner = "D-Pad browses live  |  [X] Apply to PS4 Home  |  [Square] Test Toast";
    uint32_t    statusColor  = ui::kOk;

    bool        previewToastActive  = true;
    uint64_t    previewToastStartUs = 0;
    std::string previewToastTitle   = "NiNJA XBLS";
    std::string previewToastBody    = "1:1 Stealth Engine & Custom Dashboard Ready";

    TextFieldId pendingText = TXT_NONE;
    uint64_t    nowUs = 0;

    bool        updAvailable   = false;
    bool        updDownloading = false;
    bool        updFailed      = false;
    bool        updDismissed   = false;
    int         updPercent     = 0;
    std::string updVersion;
    std::string updStatus;
};

// ─── Bundled Assets Preloaded Before EscapeSandbox() ─────────────────────────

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

uint32_t StudioAccent(const ThemeConfig& cfg) {
    uint32_t c = StripAlpha(cfg.dashAccent);
    if (c == 0) c = StripAlpha(cfg.notifBorder);
    if (c == 0) c = StripAlpha(cfg.barAccent);
    return c ? c : 0x9D4EDDu;
}

uint32_t SecondaryAccent(const ThemeConfig& cfg) {
    uint32_t c = StripAlpha(cfg.notifAccent);
    if (c == 0 || c == StudioAccent(cfg)) c = StripAlpha(cfg.guideBorder);
    return c ? c : 0x00F0FFu;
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

    if (st.blade == Blade::Themes) {
        const auto& presets = GetBuiltInPresets();
        for (size_t i = 0; i < presets.size(); ++i) {
            EditorItem it;
            it.label = presets[i].name;
            it.hint  = presets[i].subtitle;
            it.kind  = ItemKind::Action;
            it.swatchColor = presets[i].previewAccent;
            it.valueText = (st.appliedPreset == presets[i].name) ? "ACTIVE" : "";
            it.actionId  = ACT_APPLY_PRESET_BASE + static_cast<int>(i);
            items.push_back(std::move(it));
        }
    } else if (st.blade == Blade::HudLayout) {
        auto addColor = [&](const char* lbl, const char* hint, uint32_t col) {
            EditorItem it;
            it.label = lbl; it.hint = hint; it.kind = ItemKind::ColorSwatch;
            it.swatchColor = col; it.valueText = SwatchName(col);
            items.push_back(std::move(it));
        };
        items.push_back({"Home Status Card", "Floating Stealth / Console Card docked on PS4 Home", ItemKind::CycleInt, DashCardName(c.dashCard), 0, -1.f, 0, ""});
        {
            char b[16]; std::snprintf(b, sizeof(b), "%d%%", static_cast<int>(c.dashOpacity * 100.f + 0.5f));
            items.push_back({"Home Backdrop Dim", "Transforms Sony blue wave into your theme backdrop", ItemKind::SliderFloat, b, 0, c.dashOpacity / 0.90f, 0, ""});
        }
        addColor("Theme Primary Accent", "Main Neon / Blade glow color", c.dashAccent);
        addColor("Dashboard Card Fill", "Background color of Home Card & backdrop", c.dashBg);
        items.push_back({"Status Bar Mode", "Top banner, Bottom ticker, or Off", ItemKind::CycleInt, BarModeName(c.barMode), 0, -1.f, 0, ""});
        items.push_back({"Status Bar Height", "Banner thickness inside safe zone (28..96 px)", ItemKind::SliderInt, std::to_string(c.barH) + " px", 0, static_cast<float>(c.barH - 28) / 68.f, 0, ""});
        items.push_back({"Bar Left Telemetry", "KV / Spoof / Gamertag string on bar", ItemKind::TextEdit, c.barLeft, 0, -1.f, 0, ""});
        items.push_back({"Bar Right Tag", "Status / Days Left / Host indicator", ItemKind::TextEdit, c.barRight, 0, -1.f, 0, ""});
        addColor("Bar Fill Color", "Status bar background fill", c.barBg);
        addColor("Bar Neon Stripe", "Underline/overline accent bar", c.barAccent);
        items.push_back({"Guide / Stealth Blade", "L1+R1+Options toggle, Always On, or Off", ItemKind::CycleInt, GuideModeName(c.guideMode), 0, -1.f, 0, ""});
        items.push_back({"Blade Side", "Dock Guide Blade on Left or Right edge", ItemKind::CycleInt, c.guideSide ? "Right" : "Left", 0, -1.f, 0, ""});
        items.push_back({"Guide Blade Title", "Blade header title text", ItemKind::TextEdit, c.guideTitle, 0, -1.f, 0, ""});
        items.push_back({"Guide Blade Subtitle", "Bypass / Gamertag subtitle", ItemKind::TextEdit, c.guideSubtitle, 0, -1.f, 0, ""});
        addColor("Guide Accent", "Blade header bar color", c.guideAccent);
        items.push_back({"Safe-Zone Frame", "None, Top+Bottom, or Full 4-Side border", ItemKind::CycleInt, FrameModeName(c.frameMode), 0, -1.f, 0, ""});
        addColor("Frame Neon Color", "Border line color", c.frameColor);
    } else if (st.blade == Blade::Toasts) {
        auto addColor = [&](const char* lbl, const char* hint, uint32_t col) {
            EditorItem it;
            it.label = lbl; it.hint = hint; it.kind = ItemKind::ColorSwatch;
            it.swatchColor = col; it.valueText = SwatchName(col);
            items.push_back(std::move(it));
        };
        items.push_back({"Popup Style", "Xbox 360 Pill / Stealth Neon Bar / PS4 Glass / Cyber", ItemKind::CycleInt, NotifStyleName(c.notifStyle), 0, -1.f, 0, ""});
        items.push_back({"Screen Anchor", "Corner or center position inside safe zone", ItemKind::CycleInt, NotifPosName(c.notifPos), 0, -1.f, 0, ""});
        {
            char b[32]; std::snprintf(b, sizeof(b), "%.1fs", c.notifDurMs / 1000.0f);
            items.push_back({"Display Duration", "How long notification stays on screen", ItemKind::SliderInt, b, 0, static_cast<float>(c.notifDurMs - 1500) / 13500.f, 0, ""});
        }
        items.push_back({"Popup Width", "Width in pixels (360..1100)", ItemKind::SliderInt, std::to_string(c.notifW) + " px", 0, static_cast<float>(c.notifW - 360) / 740.f, 0, ""});
        items.push_back({"Popup Height", "Height in pixels (64..220)", ItemKind::SliderInt, std::to_string(c.notifH) + " px", 0, static_cast<float>(c.notifH - 64) / 156.f, 0, ""});
        items.push_back({"Border Width", "Outer rim thickness (0..8 px)", ItemKind::SliderInt, std::to_string(c.notifBorderW) + " px", 0, static_cast<float>(c.notifBorderW) / 8.f, 0, ""});
        items.push_back({"Suppress Stock Popup", "Hide Sony's default top-left alert", ItemKind::ToggleBool, c.notifSuppress ? "ON" : "OFF", 0, -1.f, 0, ""});
        items.push_back({"Emblem Badge Text", "Short tag inside badge (NiNJA / 360 / PS5)", ItemKind::TextEdit, c.notifBadge, 0, -1.f, 0, ""});
        items.push_back({"Default Header", "Header shown on alerts", ItemKind::TextEdit, c.notifPrefix, 0, -1.f, 0, ""});
        addColor("Popup Fill", "Background color of toast", c.notifBg);
        addColor("Popup Accent", "Orb / badge / side bar color", c.notifAccent);
        addColor("Popup Rim", "Border glow color", c.notifBorder);
        addColor("Header Text", "Title color", c.notifTitleC);
        addColor("Body Text", "Message color", c.notifBodyC);
    } else if (st.blade == Blade::Profiles) {
        items.push_back({"Save Current Setup As Profile", "Store all colors, Stealth card & toast settings", ItemKind::Action, "New Profile", 0, -1.f, ACT_SAVE_PROFILE_NEW, ""});
        for (const auto& p : st.profiles) {
            items.push_back({p, "[Cross] Load & Apply   |   [Square] Delete", ItemKind::ProfileEntry, "Saved", 0, -1.f, 0, p});
        }
    } else if (st.blade == Blade::System) {
        items.push_back({"Activate / Reload SceShellUI", "Stage SmackdThemeShell.prx into PS4 Home", ItemKind::Action, st.shell.recentlyActive ? "ONLINE" : "ACTIVATE", 0, -1.f, ACT_INSTALL_SHELL, ""});
        items.push_back({"In-Game Hook [default]", "Auto-boot & L1+R1+Options in games via plugins.ini", ItemKind::Action, st.hookEnabled ? "ENABLED" : "DISABLED", 0, -1.f, ACT_TOGGLE_HOOK, ""});
        items.push_back({"Toggle Guide Blade Live", "Open/close Guide inside SceShellUI right now", ItemKind::Action, "TOGGLE", 0, -1.f, ACT_TOGGLE_GUIDE, ""});
        items.push_back({"Auto-Install Updates", "Download -> 1s delay -> install -> auto-reopen", ItemKind::Action, c.autoUpdate ? "ON" : "OFF", 0, -1.f, ACT_TOGGLE_AUTO_UPD, ""});
        items.push_back({"Check for Update Now", "Check GitHub for newer SmackdThemes PKG", ItemKind::Action, st.updAvailable ? ("v" + st.updVersion) : "CHECK", 0, -1.f, ACT_CHECK_UPDATE, ""});
        items.push_back({"Export Logs to USB0", "Bundle shell/hook/app logs to /mnt/usb0", ItemKind::Action, "EXPORT", 0, -1.f, ACT_EXPORT_LOGS, ""});
        items.push_back({"Clear All Diagnostic Logs", "Reset crash & boot logs", ItemKind::Action, "WIPE", 0, -1.f, ACT_CLEAR_LOGS, ""});
        items.push_back({"Refresh Live Telemetry", "Re-read SceShellUI heartbeat & logs", ItemKind::Action, "SYNC", 0, -1.f, ACT_REFRESH_STATUS, ""});
    }
    return items;
}

void ApplyLeftRight(AppState& st, int idx, int delta) {
    ThemeConfig& c = st.cfg;
    if (st.blade == Blade::HudLayout) {
        switch (idx) {
            case 0: c.dashCard = (c.dashCard + delta + 3) % 3; break;
            case 1: c.dashOpacity += delta * 0.06f; break;
            case 2: c.dashAccent = CycleSwatch(c.dashAccent, delta); break;
            case 3: c.dashBg = CycleSwatch(c.dashBg, delta); break;
            case 4: c.barMode = (c.barMode + delta + 3) % 3; break;
            case 5: c.barH += delta * 4; break;
            case 8: c.barBg = CycleSwatch(c.barBg, delta); break;
            case 9: c.barAccent = CycleSwatch(c.barAccent, delta); break;
            case 10: c.guideMode = (c.guideMode + delta + 3) % 3; break;
            case 11: c.guideSide = c.guideSide ? 0 : 1; break;
            case 14: c.guideAccent = CycleSwatch(c.guideAccent, delta); break;
            case 15: c.frameMode = (c.frameMode + delta + 3) % 3; break;
            case 16: c.frameColor = CycleSwatch(c.frameColor, delta); break;
            default: break;
        }
        ClampThemeConfig(c);
    } else if (st.blade == Blade::Toasts) {
        switch (idx) {
            case 0: c.notifStyle = (c.notifStyle + delta + 4) % 4; break;
            case 1: c.notifPos = (c.notifPos + delta + 6) % 6; break;
            case 2: c.notifDurMs += delta * 500; break;
            case 3: c.notifW += delta * 20; break;
            case 4: c.notifH += delta * 6; break;
            case 5: c.notifBorderW += delta; break;
            case 6: c.notifSuppress = !c.notifSuppress; break;
            case 9: c.notifBg = CycleSwatch(c.notifBg, delta); break;
            case 10: c.notifAccent = CycleSwatch(c.notifAccent, delta); break;
            case 11: c.notifBorder = CycleSwatch(c.notifBorder, delta); break;
            case 12: c.notifTitleC = CycleSwatch(c.notifTitleC, delta); break;
            case 13: c.notifBodyC = CycleSwatch(c.notifBodyC, delta); break;
            default: break;
        }
        ClampThemeConfig(c);
        TriggerPreviewToast(st, c.notifPrefix, "Toast style updated");
    }
}

void ApplyLiveToPs4(AppState& st) {
    g_appAction = "apply_live";
    std::string err;
    if (!SaveThemeConfig(st.paths, st.cfg, err)) {
        SetStatus(st, err, ui::kErr);
        return;
    }
    st.appliedPreset = st.cfg.presetName;
    std::string msg, actErr;
    if (!InstallAndActivateShellPlugin(st.paths, msg, actErr)) {
        SetStatus(st, "Saved theme.cfg — " + actErr, ui::kWarn);
        return;
    }
    RefreshSystemState(st);
    SetStatus(st, "LIVE ON PS4 HOME: " + st.cfg.presetName + " (" + msg + ")", ui::kOk);
}

void SendTestToast(AppState& st) {
    g_appAction = "test_toast";
    std::string err;
    SaveThemeConfig(st.paths, st.cfg, err);
    TriggerPreviewToast(st, st.cfg.notifPrefix, st.cfg.presetName + " — Live Shell Alert");
    if (PushCustomNotification(st.paths, st.cfg.notifPrefix,
                               st.cfg.presetName + " — Live Shell Alert", st.cfg.notifBadge, err)) {
        SetStatus(st, "Sent live notification to PS4 SceShellUI!", StudioAccent(st.cfg));
    } else {
        SetStatus(st, "Stage previewed (" + err + ")", ui::kWarn);
    }
}

void BeginTextEditForItem(AppState& st, int idx) {
    TextFieldId fid = TXT_NONE;
    std::string title, initial;
    if (st.blade == Blade::HudLayout) {
        if (idx == 6)       { fid = TXT_BAR_LEFT;       title = "Bar Left Telemetry"; initial = st.cfg.barLeft; }
        else if (idx == 7)  { fid = TXT_BAR_RIGHT;      title = "Bar Right Tag";      initial = st.cfg.barRight; }
        else if (idx == 12) { fid = TXT_GUIDE_TITLE;    title = "Guide Blade Title";  initial = st.cfg.guideTitle; }
        else if (idx == 13) { fid = TXT_GUIDE_SUBTITLE; title = "Guide Subtitle";     initial = st.cfg.guideSubtitle; }
    } else if (st.blade == Blade::Toasts) {
        if (idx == 7)       { fid = TXT_NOTIF_BADGE;    title = "Badge Text";         initial = st.cfg.notifBadge; }
        else if (idx == 8)  { fid = TXT_NOTIF_PREFIX;   title = "Header Text";        initial = st.cfg.notifPrefix; }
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
            TriggerPreviewToast(st, st.cfg.notifPrefix, "Loaded profile: " + it.profileName);
            ApplyLiveToPs4(st);
        } else {
            SetStatus(st, err, ui::kErr);
        }
        return;
    }
    if (it.actionId >= ACT_APPLY_PRESET_BASE && it.actionId < ACT_APPLY_PRESET_BASE + 20) {
        int pidx = it.actionId - ACT_APPLY_PRESET_BASE;
        uint32_t keepRev = st.cfg.revision;
        bool keepAuto = st.cfg.autoUpdate;
        st.cfg = MakePreset(pidx);
        st.cfg.revision = keepRev;
        st.cfg.autoUpdate = keepAuto;
        TriggerPreviewToast(st, st.cfg.notifPrefix, st.cfg.presetName + " Active");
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
                SetStatus(st, std::string("In-Game Hook ") + (next ? "ENABLED in [default]" : "DISABLED"), ui::kOk);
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
                SetStatus(st, "Downloading update + sending PayLoader...", StudioAccent(st.cfg));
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
            SetStatus(st, "Telemetry refreshed", StudioAccent(st.cfg));
            break;
        default: break;
    }
}

// ─── Custom Vector Backdrop & Console Crest Drawing ──────────────────────────

void DrawAmbientStudioBackdrop(Canvas& c, uint32_t acc, uint32_t sec) {
    c.Clear(ui::kVoid);
    // Subtle dark metallic diagonal glow + horizon scanline texture via FillRectGradH bands
    c.FillRectGradH(0, 0, Canvas::Width, 130, BlendColor(ui::kVoid, acc, 0.14f), BlendColor(ui::kVoid, sec, 0.08f), 255);
    c.FillRectGradH(0, 130, Canvas::Width, 2, acc, sec, 190);
    // Subtle studio floor gradient
    c.FillRectGradH(0, 960, Canvas::Width, 120, BlendColor(ui::kVoid, acc, 0.05f), BlendColor(ui::kVoid, sec, 0.08f), 255);
}

void DrawConsoleCrest(Canvas& c, int cx, int cy, int sz, uint32_t acc, uint32_t sec, const std::string& presetName) {
    c.FillRoundedRect(cx, cy, sz, sz, sz / 4, 0x10131Cu, 255);
    c.StrokeRoundedRect(cx, cy, sz, sz, sz / 4, 2, acc, 255);
    if (presetName.find("Xbox") != std::string::npos) {
        // Xbox X-sphere geometric emblem
        c.FillRoundedRect(cx + 6, cy + 6, sz - 12, sz - 12, (sz - 12) / 2, acc, 235);
        c.FillRect(cx + 12, cy + sz / 2 - 2, sz - 24, 4, 0x0B0E11u, 255);
        c.FillRect(cx + sz / 2 - 2, cy + 12, 4, sz - 24, 0x0B0E11u, 255);
    } else if (presetName.find("Teapot") != std::string::npos) {
        // Crown / Shield crest
        c.FillRoundedRect(cx + 8, cy + 10, sz - 16, sz - 20, 6, acc, 240);
        c.FillRect(cx + 12, cy + 16, sz - 24, 6, sec, 255);
        c.FillRect(cx + 12, cy + 28, sz - 24, 4, 0x0B0E11u, 255);
    } else {
        // Stealth Diamond / Star Crest
        c.FillRoundedRect(cx + 8, cy + 8, sz - 16, sz - 16, 4, acc, 220);
        c.FillRoundedRect(cx + 14, cy + 14, sz - 28, sz - 28, 12, 0x080A10u, 255);
        c.FillRoundedRect(cx + 19, cy + 19, sz - 38, sz - 38, 6, sec, 255);
    }
}

// ─── 1:1 Live PS4 Home Dashboard + Stealth Preview Stage ─────────────────────

void RenderLivePs4Stage(Canvas& c, const AppState& st, int sx, int sy, int sw, int sh) {
    const ThemeConfig& t = st.cfg;
    const uint32_t acc = StudioAccent(t);
    const uint32_t sec = SecondaryAccent(t);
    const float fx = static_cast<float>(sw) / 1920.0f;
    const float fy = static_cast<float>(sh) / 1080.0f;
    auto X = [&](float v) { return sx + static_cast<int>(v * fx + 0.5f); };
    auto Y = [&](float v) { return sy + static_cast<int>(v * fy + 0.5f); };
    auto W = [&](float v) { return std::max(1, static_cast<int>(v * fx + 0.5f)); };
    auto H = [&](float v) { return std::max(1, static_cast<int>(v * fy + 0.5f)); };

    // Outer metallic TV bezel
    c.FillRect(sx - 2, sy - 2, sw + 4, sh + 4, acc, 175);
    c.FillRect(sx, sy, sw, sh, 0x060A18u, 255);

    // Sony PS4 default wave base blended with user's TopMenu Dash Backdrop
    uint32_t waveLeft  = BlendColor(0x0B245Bu, StripAlpha(t.dashBg), std::min(0.95f, t.dashOpacity + 0.15f));
    uint32_t waveRight = BlendColor(0x11367Au, BlendColor(StripAlpha(t.dashBg), acc, 0.22f), std::min(0.95f, t.dashOpacity + 0.15f));
    c.FillRectGradH(sx, sy, sw, sh, waveLeft, waveRight, 255);

    // Horizon accent shimmer inside TV backdrop
    c.FillRectGradH(sx, Y(540), sw, H(3), acc, sec, 90);
    c.FillRect(sx, Y(565), sw, 1, sec, 45);

    // PS4 Home Screen Game Tiles Row (authentic icons + titles!)
    static const char* kGames[5] = { "THEMES", "FORTNITE", "GTA V", "COD BO3", "SETTINGS" };
    static const uint32_t kGameCols[5] = { 0x9D4EDDu, 0x2563EBu, 0x16A34Au, 0xEA580Cu, 0x475569u };
    for (int i = 0; i < 5; ++i) {
        bool focus = (i == 1);
        int gx = X(86 + i * 246);
        int gy = Y(focus ? 276 : 300);
        int gw = W(focus ? 228 : 210);
        int gh = W(focus ? 228 : 210);
        uint32_t tileBg = (i == 0) ? acc : kGameCols[i];
        c.FillRoundedRect(gx, gy, gw, gh, 6, BlendColor(0x10141Eu, tileBg, 0.48f), 245);
        c.FillRectGradH(gx + 6, gy + 6, gw - 12, H(10), tileBg, sec, 230);
        c.StrokeRoundedRect(gx, gy, gw, gh, 6, focus ? 3 : 1, focus ? 0xFFFFFFu : acc, focus ? 255 : 110);
        c.DrawText(kGames[i], gx + 12, gy + gh - 14, focus ? 16 : 13, 0xF8FAFCu, gw - 20);
        if (focus) {
            c.DrawText("PRESS START", gx + 12, gy + gh + 22, 13, 0xE2E8F0u, gw);
        }
    }

    // Safe-Zone Frame Borders
    int sxOff = W(24), syOff = H(14);
    int ft = std::max(2, H(static_cast<float>(t.frameThick)));
    if (t.frameMode == SMKD_FRAME_TOP_BOT || t.frameMode == SMKD_FRAME_FULL) {
        c.FillRect(sx + sxOff, sy + syOff, sw - sxOff * 2, ft, StripAlpha(t.frameColor), 255);
        c.FillRect(sx + sxOff, sy + sh - syOff - ft, sw - sxOff * 2, ft, StripAlpha(t.frameColor), 255);
    }
    if (t.frameMode == SMKD_FRAME_FULL) {
        c.FillRect(sx + sxOff, sy + syOff, ft, sh - syOff * 2, StripAlpha(t.frameColor), 255);
        c.FillRect(sx + sw - sxOff - ft, sy + syOff, ft, sh - syOff * 2, StripAlpha(t.frameColor), 255);
    }

    // Safe-Zone Stealth / Console Top or Bottom Bar
    int safeBarY = Y(28);
    if (t.barMode != SMKD_BAR_OFF) {
        int bx = X(48);
        int bw = sw - W(96);
        int bh = H(static_cast<float>(t.barH));
        int by = (t.barMode == SMKD_BAR_BOTTOM) ? (sy + sh - H(28) - bh) : Y(28);
        int ay = (t.barMode == SMKD_BAR_BOTTOM) ? by : (by + bh - 3);
        safeBarY = by + bh + H(14);
        c.FillRect(bx, by, bw, bh, StripAlpha(t.barBg), static_cast<uint8_t>(t.barOpacity * 255.f));
        c.FillRectGradH(bx, ay, bw, 3, StripAlpha(t.barAccent), sec, 255);
        c.DrawText(t.barLeft, bx + 14, by + bh - 6, 13, StripAlpha(t.barText), bw / 2 + 120);
        std::string rTxt = t.barRight;
        if (t.barShowClock) rTxt += (rTxt.empty() ? "UP 00:42" : "  |  UP 00:42");
        int rw = c.MeasureText(rTxt, 13);
        c.DrawText(rTxt, bx + bw - rw - 14, by + bh - 6, 13, StripAlpha(t.barText), bw / 2);
    }

    // Floating 1:1 Stealth Server Status Card on TopMenu
    if (t.dashCard != 0) {
        int cw = W((t.dashCard == 2) ? 380.0f : 500.0f);
        int ch = H((t.dashCard == 2) ? 104.0f : 186.0f);
        int cx = sx + sw - W(48) - cw;
        int cy = safeBarY + H(8);
        c.FillRect(cx - 1, cy - 1, cw + 2, ch + 2, StripAlpha(t.dashAccent), 220);
        c.FillRect(cx, cy, cw, ch, StripAlpha(t.dashBg), 240);
        c.FillRectGradH(cx, cy, cw, 4, StripAlpha(t.dashAccent), sec, 255);
        c.DrawText(t.presetName, cx + 12, cy + 22, 14, StripAlpha(t.dashAccent), cw - 20);
        c.DrawText(t.barLeft, cx + 12, cy + 44, 11, StripAlpha(t.barText), cw - 20);
        if (t.dashCard == 1) {
            c.DrawText(t.guideSubtitle, cx + 12, cy + 68, 11, StripAlpha(t.guideText), cw - 20);
            c.DrawText("L1+R1+Options -> Open Blade", cx + 12, cy + ch - 12, 10, StripAlpha(t.notifTitleC), cw - 20);
        }
    }

    // Guide / Stealth Blade Overlay (shown lightly when editing HUD or toggled)
    if (t.guideMode == SMKD_GUIDE_ALWAYS_ON || st.blade == Blade::HudLayout) {
        int gw = W(static_cast<float>(t.guideW));
        int gh = H(420);
        int gx = t.guideSide ? (sx + sw - gw - W(48)) : (sx + W(48));
        int gy = safeBarY + H(8);
        if (t.dashCard != 0 && t.guideSide == 1) gy += H(202);
        c.FillRect(gx - 2, gy - 2, gw + 4, gh + 4, StripAlpha(t.guideBorder), 235);
        c.FillRect(gx, gy, gw, gh, StripAlpha(t.guideBg), 242);
        c.FillRectGradH(gx, gy, gw, H(52), StripAlpha(t.guideAccent), sec, 255);
        c.DrawText(t.guideTitle, gx + 12, gy + 22, 15, 0xFFFFFFu, gw - 20);
        c.DrawText(t.guideSubtitle, gx + 12, gy + 46, 11, StripAlpha(t.guideText), gw - 20);
        static const char* kRows[4] = { "> Bypass & Spoof: ACTIVE", "> ShellUI Hook: ATTACHED", "> Game Notifs: SKINNED", "> Logs: READY" };
        for (int i = 0; i < 4; ++i) {
            c.DrawText(kRows[i], gx + 12, gy + 74 + i * 26, 11, StripAlpha(t.guideText), gw - 20);
        }
    }

    // Custom Notification Toast inside TV Stage
    {
        int nw = W(static_cast<float>(t.notifW));
        int nh = H(static_cast<float>(t.notifH));
        int nTop = (t.barMode == SMKD_BAR_TOP) ? (sy + H(48 + 28 + 20)) : (sy + H(42));
        int nBot = (t.barMode == SMKD_BAR_BOTTOM) ? (sy + sh - H(46 + 28 + 20) - nh) : (sy + sh - H(44) - nh);
        int mx = W(54);
        int nx = sx + mx, ny = nBot;
        switch (t.notifPos) {
            case SMKD_POS_TOP_LEFT:      nx = sx + mx; ny = nTop; break;
            case SMKD_POS_TOP_CENTER:    nx = sx + (sw - nw) / 2; ny = nTop; break;
            case SMKD_POS_TOP_RIGHT:     nx = sx + sw - nw - mx; ny = nTop; break;
            case SMKD_POS_BOTTOM_LEFT:   nx = sx + mx; ny = nBot; break;
            case SMKD_POS_BOTTOM_CENTER: nx = sx + (sw - nw) / 2; ny = nBot; break;
            case SMKD_POS_BOTTOM_RIGHT:  nx = sx + sw - nw - mx; ny = nBot; break;
        }
        int bw = std::max(1, W(static_cast<float>(t.notifBorderW)));
        c.FillRect(nx - bw, ny - bw, nw + bw * 2, nh + bw * 2, StripAlpha(t.notifBorder), 245);
        c.FillRect(nx, ny, nw, nh, StripAlpha(t.notifBg), 248);

        std::string title = st.previewToastActive ? st.previewToastTitle : t.notifPrefix;
        std::string body  = st.previewToastActive ? st.previewToastBody  : (t.presetName + " Active");

        if (t.notifStyle == SMKD_NOTIF_XBOX360_PILL) {
            int bsz = nh - 12;
            c.FillRect(nx, ny, nw, 3, StripAlpha(t.notifAccent), 255);
            c.FillRoundedRect(nx + 8, ny + 6, bsz, bsz, bsz / 2, StripAlpha(t.notifAccent), 255);
            c.FillRoundedRect(nx + 12, ny + 10, bsz - 8, bsz - 8, (bsz - 8) / 2, 0x0D1114u, 220);
            int btw = c.MeasureText(t.notifBadge, 11);
            c.DrawText(t.notifBadge, nx + 8 + (bsz - btw) / 2, ny + nh / 2 + 4, 11, 0xFFFFFFu, bsz);
            c.DrawText(title, nx + 16 + bsz, ny + nh / 2 - 2, 14, StripAlpha(t.notifTitleC), nw - bsz - 24);
            c.DrawText(body,  nx + 16 + bsz, ny + nh - 10,    12, StripAlpha(t.notifBodyC),  nw - bsz - 24);
        } else {
            c.FillRect(nx, ny, 5, nh, StripAlpha(t.notifAccent), 255);
            c.FillRoundedRect(nx + 12, ny + 8, 62, 18, 3, StripAlpha(t.notifAccent), 240);
            c.DrawText(t.notifBadge, nx + 18, ny + 21, 10, 0x080A10u, 52);
            c.DrawText(title, nx + 82, ny + 22, 14, StripAlpha(t.notifTitleC), nw - 90);
            c.DrawText(body,  nx + 14, ny + nh - 12, 12, StripAlpha(t.notifBodyC), nw - 22);
        }
        c.FillRectGradH(nx, ny + nh - 3, (nw * 3) / 4, 3, StripAlpha(t.notifAccent), StripAlpha(t.notifBorder), 255);
    }
}

// ─── Render Screen ───────────────────────────────────────────────────────────

void RenderFrame(Canvas& c, const AppState& st, const std::vector<EditorItem>& items) {
    const uint32_t acc = StudioAccent(st.cfg);
    const uint32_t sec = SecondaryAccent(st.cfg);
    DrawAmbientStudioBackdrop(c, acc, sec);

    // 1. Top Stealth / Console Header
    DrawConsoleCrest(c, 56, 36, 56, acc, sec, st.cfg.presetName);
    c.DrawText("#GETSMACKD", 128, 62, 28, ui::kWhite, 280);
    c.DrawText("STEALTH & DASH STUDIO v" + std::string(kThemeAppVersion), 128, 86, 15, acc, 340);

    // Horizontal Console Blade Tabs
    static const char* kTabNames[5] = { "1  THEMES", "2  HUD & CARD", "3  TOASTS", "4  PROFILES", "5  SYSTEM" };
    int tx = 530;
    c.FillRoundedRect(472, 46, 44, 30, 4, ui::kRow, 255);
    c.DrawText("L1", 484, 67, 15, ui::kSilver, 40);
    for (int i = 0; i < static_cast<int>(Blade::Count); ++i) {
        bool act = (static_cast<int>(st.blade) == i);
        int tw = c.MeasureText(kTabNames[i], 18) + 34;
        if (act) {
            c.FillRect(tx, 38, tw, 46, ui::kRowFocus, 240);
            c.FillRectGradH(tx, 84, tw, 4, acc, sec, 255);
        }
        c.DrawText(kTabNames[i], tx + 17, 68, 18, act ? ui::kWhite : ui::kSilver, tw);
        tx += tw + 12;
    }
    c.FillRoundedRect(tx + 4, 46, 44, 30, 4, ui::kRow, 255);
    c.DrawText("R1", tx + 15, 67, 15, ui::kSilver, 40);

    // Live Telemetry LED (right side)
    const bool shellLive = st.shell.recentlyActive;
    c.FillRect(1600, 38, 264, 52, ui::kPanel, 255);
    c.StrokeRoundedRect(1600, 38, 264, 52, 4, 1, shellLive ? ui::kOk : ui::kWarn, 200);
    c.FillRoundedRect(1616, 57, 12, 12, 6, shellLive ? ui::kOk : ui::kWarn, 255);
    c.DrawText(shellLive ? "SHELL ONLINE" : "SHELL STANDBY", 1638, 60, 15, shellLive ? ui::kOk : ui::kWarn, 210);
    c.DrawText(st.hookEnabled ? "HOOK: ENABLED [default]" : "HOOK: OFF", 1638, 80, 13, ui::kSilver, 210);

    const int bIdx = static_cast<int>(st.blade);
    const int sel  = st.sel[bIdx];

    if (st.blade == Blade::Themes) {
        // ─── TAB 1: THEMES (Left 8-Theme Selector | Right Huge 1:1 PS4 Live Stage) ─
        const auto& presets = GetBuiltInPresets();
        constexpr int lx = 56, ly = 132, lw = 684, rowH = 98, gap = 8;
        for (size_t i = 0; i < presets.size(); ++i) {
            bool foc = (static_cast<int>(i) == sel);
            bool app = (st.appliedPreset == presets[i].name);
            int ry = ly + static_cast<int>(i) * (rowH + gap);
            uint32_t pAcc = StripAlpha(presets[i].previewAccent);

            c.FillRect(lx, ry, lw, rowH, foc ? ui::kRowFocus : ui::kPanel, 255);
            c.StrokeRoundedRect(lx, ry, lw, rowH, 2, 1, foc ? acc : ui::kLine, foc ? 255 : 210);
            c.FillRect(lx, ry, foc ? 7 : 4, rowH, pAcc, 255);

            // Color swatch pair
            c.FillRect(lx + 22, ry + 20, 44, 58, StripAlpha(presets[i].previewBg), 255);
            c.StrokeRoundedRect(lx + 22, ry + 20, 44, 58, 3, 1, pAcc, 255);
            c.FillRect(lx + 22, ry + 20, 44, 16, pAcc, 255);

            c.DrawText(presets[i].name, lx + 82, ry + 43, 21, foc ? ui::kWhite : 0xDCE2F0u, lw - 210);
            c.DrawText(presets[i].subtitle, lx + 82, ry + 72, 15, ui::kSilver, lw - 110);

            if (app) {
                c.FillRoundedRect(lx + lw - 110, ry + 18, 92, 26, 4, pAcc, 240);
                c.DrawText("ACTIVE", lx + lw - 96, ry + 36, 14, 0x06080Eu, 80);
            } else if (foc) {
                c.DrawText("[X] APPLY", lx + lw - 108, ry + 36, 14, acc, 96);
            }
        }

        // Right: Huge 1:1 PS4 Live Screen Stage (1098x618 exact 16:9!)
        RenderLivePs4Stage(c, st, 768, 132, 1096, 617);

        // Compact Stealth Spec Strip below Stage
        constexpr int dx = 768, dy = 770, dw = 1096, dh = 202;
        c.FillRect(dx, dy, dw, dh, ui::kPanel, 255);
        c.StrokeRoundedRect(dx, dy, dw, dh, 2, 1, ui::kLine, 255);
        c.FillRectGradH(dx, dy, dw, 4, acc, sec, 255);

        c.DrawText("LIVE THEME PREVIEW: " + st.cfg.presetName, dx + 26, dy + 42, 22, ui::kWhite, 700);
        c.DrawText("PS4 Title ID: " + std::string(kThemeTitleId) + "   |   Hook Target: SceShellUI TopMenu + SystemOverlay",
                   dx + 26, dy + 72, 15, acc, dw - 52);

        c.DrawText("Toast Style: " + std::string(NotifStyleName(st.cfg.notifStyle)) +
                   " (" + NotifPosName(st.cfg.notifPos) + ")", dx + 26, dy + 114, 17, ui::kSilver, 520);
        c.DrawText("Home Card: " + std::string(DashCardName(st.cfg.dashCard)) +
                   "   |   Top Bar: " + BarModeName(st.cfg.barMode), dx + 560, dy + 114, 17, ui::kSilver, 510);

        c.FillRect(dx + 26, dy + 140, 260, 42, acc, 255);
        c.DrawText("[X] APPLY TO PS4 HOME", dx + 44, dy + 167, 16, 0x06080Eu, 230);
        c.FillRect(dx + 306, dy + 140, 250, 42, ui::kRowFocus, 255);
        c.StrokeRoundedRect(dx + 306, dy + 140, 250, 42, 2, 1, sec, 220);
        c.DrawText("[Square] TEST TOAST", dx + 332, dy + 167, 16, ui::kWhite, 220);
        c.FillRect(dx + 576, dy + 140, 270, 42, ui::kRowFocus, 255);
        c.StrokeRoundedRect(dx + 576, dy + 140, 270, 42, 2, 1, ui::kLine, 220);
        c.DrawText("[R1] CUSTOMIZE HUD", dx + 606, dy + 167, 16, ui::kSilver, 230);

    } else if (st.blade == Blade::HudLayout || st.blade == Blade::Toasts) {
        // ─── TABS 2 & 3: CLEAN SINGLE-COLUMN CONSOLE SETTINGS + LIVE TV PREVIEW ─
        constexpr int lx = 56, ly = 132, lw = 736, rowH = 58, gap = 8, visRows = 12;
        int start = st.scroll[bIdx];
        for (int i = 0; i < visRows && (start + i) < static_cast<int>(items.size()); ++i) {
            const int idx = start + i;
            const EditorItem& it = items[static_cast<size_t>(idx)];
            bool foc = (idx == sel);
            int ry = ly + i * (rowH + gap);

            c.FillRect(lx, ry, lw, rowH, foc ? ui::kRowFocus : ui::kPanel, 255);
            c.StrokeRoundedRect(lx, ry, lw, rowH, 2, 1, foc ? acc : ui::kLine, 255);
            if (foc) c.FillRect(lx, ry, 5, rowH, acc, 255);

            c.DrawText(it.label, lx + 20, ry + 36, 18, foc ? ui::kWhite : 0xDCE2F0u, 360);

            if (it.kind == ItemKind::ColorSwatch) {
                c.FillRoundedRect(lx + lw - 246, ry + 15, 28, 28, 4, StripAlpha(it.swatchColor), 255);
                c.StrokeRoundedRect(lx + lw - 246, ry + 15, 28, 28, 4, 1, 0xFFFFFFu, 200);
                c.DrawText(it.valueText, lx + lw - 208, ry + 36, 16, foc ? acc : ui::kSilver, 194);
            } else if ((it.kind == ItemKind::SliderInt || it.kind == ItemKind::SliderFloat) && it.sliderNorm >= 0.f) {
                int bx = lx + lw - 270, by = ry + 24, bw = 150, bh = 10;
                c.FillRoundedRect(bx, by, bw, bh, 5, ui::kVoid, 255);
                int fw = std::max(8, static_cast<int>(bw * std::max(0.f, std::min(1.f, it.sliderNorm))));
                c.FillRoundedRectGradH(bx, by, fw, bh, 5, acc, sec, 255);
                c.DrawText(it.valueText, lx + lw - 106, ry + 36, 16, foc ? acc : ui::kSilver, 94);
            } else {
                int vw = c.MeasureText(it.valueText, 16);
                c.DrawText(it.valueText, lx + lw - std::min(280, vw) - 18, ry + 36, 16, foc ? acc : ui::kSilver, 280);
            }
        }

        // Right Stage + Contextual Bar
        RenderLivePs4Stage(c, st, 822, 132, 1042, 586);

        constexpr int ix = 822, iy = 738, iw = 1042, ih = 234;
        c.FillRect(ix, iy, iw, ih, ui::kPanel, 255);
        c.StrokeRoundedRect(ix, iy, iw, ih, 2, 1, ui::kLine, 255);
        c.FillRect(ix, iy, 5, ih, acc, 255);

        if (sel >= 0 && sel < static_cast<int>(items.size())) {
            const EditorItem& cur = items[static_cast<size_t>(sel)];
            c.DrawText(cur.label + "   —   " + cur.valueText, ix + 24, iy + 40, 21, ui::kWhite, iw - 48);
            c.DrawText(cur.hint, ix + 24, iy + 70, 16, ui::kSilver, iw - 48);

            if (cur.kind == ItemKind::ColorSwatch) {
                c.DrawText("SWATCH PALETTE  (Left / Right cycles):", ix + 24, iy + 114, 15, acc, iw - 48);
                const auto& swatches = GetColorSwatches();
                for (size_t si = 0; si < swatches.size() && si < 16; ++si) {
                    int bx = ix + 24 + static_cast<int>(si) * 61;
                    bool hit = (StripAlpha(swatches[si].argb) == StripAlpha(cur.swatchColor));
                    c.FillRoundedRect(bx, iy + 130, 52, 52, 6, StripAlpha(swatches[si].argb), 255);
                    c.StrokeRoundedRect(bx, iy + 130, 52, 52, 6, hit ? 3 : 1, hit ? 0xFFFFFFu : ui::kLine, 255);
                }
            } else if (st.blade == Blade::Toasts && sel == 1) {
                c.DrawText("SCREEN ANCHOR POSITIONS  (Left / Right cycles):", ix + 24, iy + 114, 15, acc, iw - 48);
                for (int p = 0; p < 6; ++p) {
                    int px = ix + 24 + p * 165;
                    bool act = (p == st.cfg.notifPos);
                    c.FillRoundedRect(px, iy + 134, 150, 48, 4, act ? acc : ui::kRow, 255);
                    c.DrawText(NotifPosName(p), px + 16, iy + 164, 15, act ? 0x06080Eu : ui::kSilver, 130);
                }
            } else {
                c.DrawText("[D-Pad Left / Right] Adjust     [X] Toggle / Edit Text     [Square] Test Toast     [Triangle] Apply Live to PS4",
                           ix + 24, iy + 170, 16, acc, iw - 48);
            }
        }

    } else if (st.blade == Blade::Profiles) {
        // ─── TAB 4: PROFILES ──────────────────────────────────────────────────
        constexpr int lx = 56, ly = 132, lw = 736, rowH = 68, gap = 10;
        for (size_t i = 0; i < items.size() && i < 10; ++i) {
            bool foc = (static_cast<int>(i) == sel);
            int ry = ly + static_cast<int>(i) * (rowH + gap);
            c.FillRect(lx, ry, lw, rowH, foc ? ui::kRowFocus : ui::kPanel, 255);
            c.StrokeRoundedRect(lx, ry, lw, rowH, 2, 1, foc ? acc : ui::kLine, 255);
            if (foc) c.FillRect(lx, ry, 5, rowH, acc, 255);
            c.DrawText(items[i].label, lx + 20, ry + 32, 19, ui::kWhite, lw - 140);
            c.DrawText(items[i].hint,  lx + 20, ry + 54, 14, ui::kSilver, lw - 140);
            c.DrawText(items[i].valueText, lx + lw - 116, ry + 40, 15, foc ? acc : ui::kMuted, 100);
        }
        RenderLivePs4Stage(c, st, 822, 132, 1042, 586);
        c.FillRect(822, 738, 1042, 234, ui::kPanel, 255);
        c.StrokeRoundedRect(822, 738, 1042, 234, 2, 1, ui::kLine, 255);
        c.DrawText("SAVED USER PROFILES (/user/data/SmackdThemes/profiles/)", 846, 782, 20, ui::kWhite, 980);
        c.DrawText("Save unlimited custom Stealth & Console presets, then apply them live with one press.", 846, 822, 17, ui::kSilver, 980);
        c.DrawText("[Cross] Save / Load & Apply   |   [Square] Delete Saved Profile", 846, 882, 17, acc, 980);

    } else {
        // ─── TAB 5: SYSTEM TELEMETRY & LOGS ───────────────────────────────────
        constexpr int lx = 56, ly = 132, lw = 736, rowH = 74, gap = 10;
        for (size_t i = 0; i < items.size() && i < 9; ++i) {
            bool foc = (static_cast<int>(i) == sel);
            int ry = ly + static_cast<int>(i) * (rowH + gap);
            c.FillRect(lx, ry, lw, rowH, foc ? ui::kRowFocus : ui::kPanel, 255);
            c.StrokeRoundedRect(lx, ry, lw, rowH, 2, 1, foc ? acc : ui::kLine, 255);
            if (foc) c.FillRect(lx, ry, 5, rowH, acc, 255);
            c.DrawText(items[i].label, lx + 20, ry + 34, 19, ui::kWhite, lw - 160);
            c.DrawText(items[i].hint,  lx + 20, ry + 58, 14, ui::kSilver, lw - 160);
            int vw = c.MeasureText(items[i].valueText, 16);
            c.DrawText(items[i].valueText, lx + lw - vw - 22, ry + 42, 16, foc ? acc : ui::kOk, 140);
        }

        // Right Top: 4 Telemetry Cards
        struct Card { const char* k; std::string v; uint32_t col; };
        Card cards[4] = {
            {"SceShellUI", shellLive ? ("PID " + std::to_string(st.shell.pid) + " LIVE") : "NOT LOADED", shellLive ? ui::kOk : ui::kWarn},
            {"PUI SCENE",  st.shell.widgetsOk ? st.shell.scene : "WAITING", st.shell.widgetsOk ? ui::kOk : ui::kSilver},
            {"GAME HOOK",  st.hookEnabled ? "ENABLED" : "DISABLED", st.hookEnabled ? ui::kOk : ui::kWarn},
            {"CRASH GUARD", st.hasCrash ? "CRASH LOGGED" : "CLEAN", st.hasCrash ? ui::kErr : ui::kOk}
        };
        for (int i = 0; i < 4; ++i) {
            int cx = 822 + i * 265;
            c.FillRect(cx, 132, 248, 108, ui::kPanel, 255);
            c.StrokeRoundedRect(cx, 132, 248, 108, 2, 1, cards[i].col, 210);
            c.FillRect(cx, 132, 248, 4, cards[i].col, 255);
            c.DrawText(cards[i].k, cx + 18, 168, 15, ui::kSilver, 212);
            c.DrawText(cards[i].v, cx + 18, 212, 20, cards[i].col, 212);
        }

        // Right Bottom: Diagnostic Log Console
        constexpr int cx = 822, cy = 258, cw = 1042, ch = 714;
        c.FillRect(cx, cy, cw, ch, ui::kPanel, 255);
        c.StrokeRoundedRect(cx, cy, cw, ch, 2, 1, ui::kLine, 255);
        c.DrawText("DIAGNOSTIC LOG CONSOLE   (/user/data/SmackdThemes/logs/)", cx + 22, cy + 38, 18, ui::kWhite, 700);
        c.DrawText("[L2 / R2] Scroll", cx + cw - 150, cy + 38, 15, acc, 130);
        c.FillRect(cx + 22, cy + 52, cw - 44, 1, ui::kLine, 255);

        int maxVis = 18;
        int total  = static_cast<int>(st.logLines.size());
        int endIdx = std::max(0, total - st.logScroll);
        int startI = std::max(0, endIdx - maxVis);
        for (int li = startI; li < endIdx; ++li) {
            const std::string& ln = st.logLines[static_cast<size_t>(li)];
            uint32_t lc = ui::kSilver;
            if (ln.find("CRASH") != std::string::npos || ln.find("ERR") != std::string::npos) lc = ui::kErr;
            else if (ln.find("BOOT") != std::string::npos || ln.find("ONLINE") != std::string::npos || ln.find("OK") != std::string::npos) lc = ui::kOk;
            else if (ln.find("WARN") != std::string::npos) lc = ui::kWarn;
            c.DrawText(ln, cx + 22, cy + 88 + (li - startI) * 34, 15, lc, cw - 44);
        }
        if (total == 0) {
            c.DrawText("No logs yet. Apply a theme on Tab 1 to initialize SceShellUI.", cx + 22, cy + 110, 17, ui::kSilver, cw - 44);
        }
    }

    // 3. Clean Footer Bar
    c.DrawText(st.statusBanner, 56, 1018, 18, StripAlpha(st.statusColor), 1080);
    c.DrawText("[D-Pad] Browse   [X] Apply/Select   [Square] Test Toast   [Triangle] Apply Live   [L1/R1] Blade   [O] Exit",
               980, 1052, 15, ui::kSilver, 884);

    // 4. Auto-Updater Overlay
    if (!st.updDismissed && (st.updAvailable || st.updDownloading || st.updFailed)) {
        c.FillRect(0, 0, Canvas::Width, Canvas::Height, 0x040508u, 205);
        constexpr int mx = 460, my = 320, mw = 1000, mh = 360;
        c.FillRect(mx, my, mw, mh, ui::kPanel, 255);
        c.StrokeRoundedRect(mx, my, mw, mh, 4, 2, st.updFailed ? ui::kErr : acc, 255);
        c.FillRectGradH(mx, my, mw, 5, acc, sec, 255);
        c.DrawText("SMACKDTHEMES AUTO-UPDATER", mx + 36, my + 56, 26, ui::kWhite, mw - 72);
        c.DrawText("New Release: v" + st.updVersion + "   (Installed: v" + std::string(kThemeAppVersion) + ")",
                   mx + 36, my + 96, 18, acc, mw - 72);
        c.DrawText(st.updStatus, mx + 36, my + 146, 20, st.updFailed ? ui::kErr : ui::kOk, mw - 72);

        c.FillRoundedRect(mx + 36, my + 186, mw - 72, 20, 4, ui::kVoid, 255);
        int fw = std::max(10, ((mw - 72) * std::max(0, std::min(100, st.updPercent))) / 100);
        c.FillRoundedRectGradH(mx + 36, my + 186, fw, 20, 4, acc, sec, 255);
        c.DrawText(std::to_string(st.updPercent) + "%", mx + 36, my + 240, 18, ui::kWhite, 120);

        if (st.updDownloading) {
            c.DrawText("Closing -> 1s delay -> PayLoader installs & opens v" + st.updVersion + "...",
                       mx + 36, my + 306, 16, ui::kSilver, mw - 72);
        } else {
            c.DrawText("[Cross] Install Update Now     [Circle] Dismiss",
                       mx + 36, my + 306, 18, ui::kWhite, mw - 72);
        }
    }
}

} // namespace

int main() {
    InstallAppCrashHandlers();

    ThemePaths paths;

    // Step 1: Preload /app0 assets BEFORE EscapeSandbox() (unreachable after jbc_set_cred).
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

    // Step 3: Enable disk logging under /user/data/SmackdThemes/logs/.
    EnsureDirectoryTree(paths.themeDir);
    EnsureDirectoryTree(paths.logsDir);
    EnsureDirectoryTree(paths.profilesDir);
    LogEnableFile(SMKD_APP_LOG);
    LogMessage(LogLevel::Info, "=== SmackdThemes v%s (%s) starting ===", kThemeAppVersion, kThemeTitleId);
    LogMessage(LogLevel::Info, "Preloaded: font=%zu shellPrx=%zu hookPrx=%zu updater=%zu",
               fontBytes.size(), g_shellPrxBytes.size(), g_hookPrxBytes.size(), g_updaterElfBytes.size());

    // Step 4: Display + FreeType Font.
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
    if (LoadThemeConfig(st.paths, st.cfg)) {
        st.appliedPreset = st.cfg.presetName;
    }
    RefreshSystemState(st);
    TriggerPreviewToast(st, st.cfg.notifPrefix, st.cfg.presetName + " Ready");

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
            nextRepeatUs = st.nowUs + 260000ull;
        } else if ((cur & kRepeatMask) != 0 && st.nowUs >= nextRepeatUs) {
            edge |= (cur & kRepeatMask);
            nextRepeatUs = st.nowUs + 80000ull;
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
                st.sel[bIdx] = (st.sel[bIdx] - 1 + static_cast<int>(items.size())) % static_cast<int>(items.size());
                if (st.blade == Blade::Themes) {
                    uint32_t keepRev = st.cfg.revision;
                    bool keepAuto = st.cfg.autoUpdate;
                    st.cfg = MakePreset(st.sel[bIdx]);
                    st.cfg.revision = keepRev;
                    st.cfg.autoUpdate = keepAuto;
                    TriggerPreviewToast(st, st.cfg.notifPrefix, st.cfg.presetName + " Preview");
                }
            } else if (pressed(PadButton::Down) && !items.empty()) {
                st.sel[bIdx] = (st.sel[bIdx] + 1) % static_cast<int>(items.size());
                if (st.blade == Blade::Themes) {
                    uint32_t keepRev = st.cfg.revision;
                    bool keepAuto = st.cfg.autoUpdate;
                    st.cfg = MakePreset(st.sel[bIdx]);
                    st.cfg.revision = keepRev;
                    st.cfg.autoUpdate = keepAuto;
                    TriggerPreviewToast(st, st.cfg.notifPrefix, st.cfg.presetName + " Preview");
                }
            } else if (pressed(PadButton::Left)) {
                ApplyLeftRight(st, st.sel[bIdx], -1);
            } else if (pressed(PadButton::Right)) {
                ApplyLeftRight(st, st.sel[bIdx], +1);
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
                int maxOff = std::max(0, static_cast<int>(st.logLines.size()) - 18);
                st.logScroll = std::min(maxOff, st.logScroll + 5);
            } else if (pressed(PadButton::R2) && st.blade == Blade::System) {
                st.logScroll = std::max(0, st.logScroll - 5);
            } else if (pressed(PadButton::Triangle)) {
                ApplyLiveToPs4(st);
            }
        }

        // Single-column scroll window (12 visible rows)
        if (st.blade == Blade::HudLayout || st.blade == Blade::Toasts) {
            if (st.sel[bIdx] < st.scroll[bIdx]) st.scroll[bIdx] = st.sel[bIdx];
            if (st.sel[bIdx] >= st.scroll[bIdx] + 12) st.scroll[bIdx] = st.sel[bIdx] - 11;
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
