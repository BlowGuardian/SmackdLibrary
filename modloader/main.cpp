// modloader/main.cpp
// C++17 / Smackd Mod Loader: lists installed games, local mods (Story / Online / Tool filters),
// toggles them and writes GoldHEN plugins.ini / PS4
#include "logic.hpp"
#include "canvas.hpp"
#include "installer.hpp"
#include "log.hpp"
#include "platform.hpp"
#include "sha256.hpp"
#include "sync.hpp"
#include "system.hpp"
#include "update.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <dirent.h>
#include <functional>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string>
#include <thread>
#include <vector>

#ifdef __ORBIS__
#include <orbis/SystemService.h>
#include <orbis/Sysmodule.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>
#endif

namespace {

using namespace smkd;

// Pink / blue palette for the Mod Loader only (keeps the main launcher theme untouched).
namespace pal {
constexpr uint32_t kBg0      = 0x070A18u;
constexpr uint32_t kBg1      = 0x0D1330u;
constexpr uint32_t kBg2      = 0x151C44u;
constexpr uint32_t kCard     = 0x131A3Cu;
constexpr uint32_t kBorder   = 0x2A3568u;
constexpr uint32_t kPink     = 0xFF3DA6u;
constexpr uint32_t kPinkSoft = 0xFF86C8u;
constexpr uint32_t kBlue     = 0x38A8FFu;
constexpr uint32_t kCyan     = 0x66E0FFu;
constexpr uint32_t kPurple   = 0x9B6BFFu;
constexpr uint32_t kText     = 0xF5F7FFu;
constexpr uint32_t kSub      = 0xAAB6DAu;
constexpr uint32_t kMuted    = 0x6D7AA6u;
constexpr uint32_t kOk       = 0x3BE0B0u;
constexpr uint32_t kWarn     = 0xFFC857u;
constexpr uint32_t kErr      = 0xFF5C7Au;
constexpr uint32_t kDanger   = 0xFF4D6Du;
constexpr uint32_t kDarkText = 0x140A1Eu;
constexpr uint32_t kTool     = 0x7C88ADu;
} // namespace pal

constexpr int kPanelTop = 140;
constexpr int kPanelH = 816;
constexpr int kLeftX = 48;
constexpr int kLeftW = 600;
constexpr int kRightX = 672;
constexpr int kRightW = 1200;

constexpr int kLeftRowStart = 206;
constexpr int kLeftRowH = 84;
constexpr int kLeftRowBoxH = 74;
constexpr int kLeftVisible = 8;

constexpr int kRightRowStart = 322;
constexpr int kRightRowH = 102;
constexpr int kRightRowBoxH = 94;
constexpr int kRightVisible = 4;

// Controls panel under the mod list (shows the open key and buttons of the selected / ON menu).
constexpr int kControlsX = kRightX + 16;
constexpr int kControlsY = 734;
constexpr int kControlsW = kRightW - 32;
constexpr int kControlsH = 178;
constexpr int kControlsMaxLines = 4;

const ml::ModFilter kFilters[ml::kModFilterCount] = {
    ml::ModFilter::All, ml::ModFilter::StoryOnly, ml::ModFilter::Online, ml::ModFilter::Tools
};

// Helper GoldHEN plugin bundled in the PKG. It shows the PS4 toast with the enabled menu name.
constexpr const char* kNotifyPluginName = "SmackdNotify.prx";

// Current app version. Must match VERSION in modloader/build.sh and modloader_version.txt.
constexpr const char* kAppVersion = "01.28";

uint32_t ModeColor(const std::string& mode) {
    if (mode == "story") return pal::kPink;
    if (mode == "online") return pal::kBlue;
    if (mode == "tool") return pal::kTool;
    return pal::kPurple;
}

const char* FilterLabel(ml::ModFilter f) {
    switch (f) {
        case ml::ModFilter::StoryOnly: return "STORY ONLY";
        case ml::ModFilter::Online: return "ONLINE";
        case ml::ModFilter::Tools: return "TOOLS";
        case ml::ModFilter::All:
        default: return "ALL";
    }
}

struct Ui {
    ml::Paths paths;
    std::vector<ml::GameEntry> games;
    std::vector<ml::ModEntry> mods;
    std::vector<int> visible; // indices into mods that match the active filter
    ml::ModFilter filter = ml::ModFilter::All;
    int gameSel = 0;
    int gameScroll = 0;
    int modSel = 0;    // index into visible
    int modScroll = 0;
    bool focusMods = false;
    std::string status;
    uint32_t statusColor = pal::kCyan;
    std::string firmware;
    // Update prompt / downloader state (copied from the background thread each frame).
    bool updAvailable = false;
    bool updDownloading = false;
    bool updDone = false;
    bool updFailed = false;
    bool updBgftStarted = false;
    int updPercent = 0;
    std::string updVersion;
    std::string updPkgName;
    std::string updMsg;
    bool updDismissed = false;
    uint32_t syncGenSeen = 0;
    bool unbanModalOpen = false;
    bool unbanModalOk = false;
    std::string unbanDetails;
};

// ---- App update check and in-app PKG download ----
struct UpdateShared {
    bool checkDone = false;
    bool available = false;
    bool downloading = false;
    bool done = false;
    bool failed = false;
    bool bgftStarted = false;
    int percent = 0;
    std::string version;
    std::string pkgName;
    std::string sha256;
    std::string url;
    std::string msg;
};
std::mutex gUpdMutex;
UpdateShared gUpd;

// ---- GitHub mod catalog sync (background worker) ----
struct SyncShared {
    bool running = false;
    uint32_t doneGen = 0;
    ml::SyncProgress progress;
    bool statusDirty = false;
    std::string statusMsg;
    uint32_t statusColor = pal::kCyan;
};
std::mutex gSyncMutex;
SyncShared gSync;

// Runs background work on a 1 MiB stack pthread on PS4 so TLS/zlib/cJSON never overflow small default stacks.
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
        const int rc = pthread_create(&th, &attr, entry, holder);
        pthread_attr_destroy(&attr);
        if (rc == 0) return;
    }
    if (pthread_create(&th, nullptr, entry, holder) == 0) {
        pthread_detach(th);
        return;
    }
    delete holder;
}

void RunUpdateCheckWork() {
    const ml::UpdateInfo info = ml::FetchUpdateInfo();
    if (!info.ok) {
        LogMessage(LogLevel::Warn, "Update check failed: %s", info.error.c_str());
        std::lock_guard<std::mutex> lock(gUpdMutex);
        gUpd.checkDone = true;
        return;
    }
    const bool newer = ml::IsNewerVersion(info.version, kAppVersion);
    LogMessage(LogLevel::Info, "Update check: current=%s remote=%s newer=%d",
               kAppVersion, info.version.c_str(), newer ? 1 : 0);
    std::lock_guard<std::mutex> lock(gUpdMutex);
    gUpd.checkDone = true;
    if (newer) {
        gUpd.available = true;
        gUpd.version = info.version;
        gUpd.pkgName = info.pkgName;
        gUpd.sha256 = info.sha256;
        gUpd.url = info.url;
    }
}

void RunModSyncWork(const std::vector<ml::GameEntry>& games, const ml::Paths& paths) {
    const auto tr = ml::MakeDefaultSyncTransport();
    const ml::SyncProgress res = ml::SyncModsFromGitHub(paths, games, tr, [](const ml::SyncProgress& p) {
        std::lock_guard<std::mutex> lock(gSyncMutex);
        gSync.progress = p;
        if (!p.currentMod.empty() && p.totalMatched > 0) {
            gSync.statusMsg = "GitHub sync (" + std::to_string(p.completed + 1) + "/" +
                              std::to_string(p.totalMatched) + "): " + p.currentMod + " ...";
            gSync.statusColor = pal::kCyan;
            gSync.statusDirty = true;
        }
    });
    std::lock_guard<std::mutex> lock(gSyncMutex);
    gSync.running = false;
    gSync.progress = res;
    ++gSync.doneGen;
    if (!res.lastError.empty() && res.totalMatched == 0) {
        gSync.statusMsg = "GitHub sync offline/unavailable (" + res.lastError + ")";
        gSync.statusColor = pal::kWarn;
    } else if (res.failedCount > 0) {
        gSync.statusMsg = "GitHub sync: " + std::to_string(res.updatedCount) + " updated, " +
                          std::to_string(res.skippedCount) + " current, " +
                          std::to_string(res.failedCount) + " failed.";
        gSync.statusColor = pal::kWarn;
    } else {
        gSync.statusMsg = "GitHub sync ready: " + std::to_string(res.totalMatched) + " mod(s) for installed games (" +
                          std::to_string(res.updatedCount) + " updated" +
                          (res.removedCount > 0 ? (", " + std::to_string(res.removedCount) + " removed") : "") + ").";
        gSync.statusColor = pal::kOk;
    }
    gSync.statusDirty = true;
}

void StartStartupNetworkJobs(const std::vector<ml::GameEntry>& games, const ml::Paths& paths) {
    {
        std::lock_guard<std::mutex> lock(gSyncMutex);
        if (gSync.running) return;
        gSync.running = true;
        gSync.progress = ml::SyncProgress{};
        gSync.statusMsg = "Checking updates and GitHub mod catalog...";
        gSync.statusColor = pal::kCyan;
        gSync.statusDirty = true;
    }
    SpawnLargeStackTask([games, paths]() {
        // Run update check then mod sync sequentially on one 1 MiB stack worker so
        // OpenOrbis mbedTLS/DNS never runs concurrent handshakes across threads.
        RunUpdateCheckWork();
        RunModSyncWork(games, paths);
    });
}

void StartModSync(const std::vector<ml::GameEntry>& games, const ml::Paths& paths) {
    {
        std::lock_guard<std::mutex> lock(gSyncMutex);
        if (gSync.running) return;
        gSync.running = true;
        gSync.progress = ml::SyncProgress{};
        gSync.statusMsg = "Checking GitHub mod catalog for installed games...";
        gSync.statusColor = pal::kCyan;
        gSync.statusDirty = true;
    }
    SpawnLargeStackTask([games, paths]() { RunModSyncWork(games, paths); });
}

void StartUpdateDownload() {
    {
        std::lock_guard<std::mutex> lock(gUpdMutex);
        if (gUpd.downloading || !gUpd.available) return;
        gUpd.downloading = true;
        gUpd.done = false;
        gUpd.failed = false;
        gUpd.percent = 0;
        gUpd.msg.clear();
    }
    SpawnLargeStackTask([]() {
        std::string url, pkgName, wantSha, version;
        {
            std::lock_guard<std::mutex> lock(gUpdMutex);
            url = gUpd.url;
            pkgName = gUpd.pkgName;
            wantSha = gUpd.sha256;
            version = gUpd.version;
        }
        LogMessage(LogLevel::Info, "Update download start: %s", url.c_str());
        const std::string pkgDir = "/user/data/pkg";
        EnsureDirectoryTree(pkgDir);
        // Remove older Smackd Mod Loader update PKGs from /user/data/pkg (they are not needed).
        if (DIR* d = opendir(pkgDir.c_str())) {
            while (struct dirent* e = readdir(d)) {
                const std::string n(e->d_name);
                if (n.rfind("SmackdModLoader_", 0) != 0) continue;
                if (n == pkgName || n == pkgName + ".part") continue;
                std::remove((pkgDir + "/" + n).c_str());
            }
            closedir(d);
        }
        const std::string partPath = pkgDir + "/" + pkgName + ".part";
        const std::string finalPath = pkgDir + "/" + pkgName;
        std::atomic<int> pct{0};
        bool ok = ml::DownloadUpdatePkg(url, partPath, pct);
        std::string gotMsg;
        if (ok) {
            std::string data;
            if (!ReadWholeFile(partPath, data)) {
                ok = false;
                gotMsg = "Could not read the downloaded file.";
            } else {
                const std::string gotSha = Sha256HexString(data);
                data.clear();
                data.shrink_to_fit();
                if (gotSha != wantSha) {
                    ok = false;
                    gotMsg = "Checksum does not match. Try again.";
                    LogMessage(LogLevel::Warn, "Update sha256 mismatch: want=%s got=%s", wantSha.c_str(), gotSha.c_str());
                } else {
                    LogMessage(LogLevel::Info, "Update sha256 OK: %s", gotSha.c_str());
                }
            }
        } else {
            gotMsg = "Download failed. Check the network and try again.";
        }
        if (ok) {
            std::remove(finalPath.c_str());
            if (std::rename(partPath.c_str(), finalPath.c_str()) != 0) {
                std::string data;
                if (ReadWholeFile(partPath, data) && WriteWholeFile(finalPath, data)) {
                    std::remove(partPath.c_str());
                } else {
                    ok = false;
                    gotMsg = "Could not save the update file.";
                }
            }
        }
        if (!ok) std::remove(partPath.c_str());
        bool bgftStarted = false;
        if (ok) {
            LogMessage(LogLevel::Info, "Update downloaded and verified: %s", finalPath.c_str());
            if (InstallerInit()) {
                const InstallRegisterResult reg = InstallerRegisterLocal(
                    finalPath, "Smackd Mod Loader v" + version, "");
                if (reg.ok) {
                    bgftStarted = true;
                    LogMessage(LogLevel::Info, "Update registered with PS4 BGFT installer (taskId=%d)", reg.taskId);
                } else {
                    LogMessage(LogLevel::Warn, "Update BGFT register fallback: %s", reg.message.c_str());
                }
            }
        }
        std::lock_guard<std::mutex> lock(gUpdMutex);
        gUpd.downloading = false;
        gUpd.done = ok;
        gUpd.failed = !ok;
        gUpd.bgftStarted = bgftStarted;
        gUpd.percent = ok ? 100 : pct.load();
        gUpd.msg = ok ? std::string() : gotMsg;
    });
}

void SyncUpdateIntoUi(Ui& ui) {
    std::lock_guard<std::mutex> lock(gUpdMutex);
    ui.updAvailable = gUpd.available;
    ui.updDownloading = gUpd.downloading;
    ui.updDone = gUpd.done;
    ui.updFailed = gUpd.failed;
    ui.updBgftStarted = gUpd.bgftStarted;
    ui.updPercent = gUpd.percent;
    ui.updVersion = gUpd.version;
    ui.updPkgName = gUpd.pkgName;
    ui.updMsg = gUpd.msg;
}

void SetStatus(Ui& ui, const std::string& msg, uint32_t color) {
    ui.status = msg;
    ui.statusColor = color;
    LogMessage(color == pal::kErr || color == pal::kDanger ? LogLevel::Warn : LogLevel::Info, "%s", msg.c_str());
}

void ClampScroll(int sel, int count, int visible, int& scroll) {
    if (count <= 0) {
        scroll = 0;
        return;
    }
    if (sel < scroll) scroll = sel;
    if (sel >= scroll + visible) scroll = sel - visible + 1;
    const int maxScroll = std::max(0, count - visible);
    scroll = std::clamp(scroll, 0, maxScroll);
}

int FilterCount(const Ui& ui, ml::ModFilter f) {
    int n = 0;
    for (const auto& m : ui.mods) {
        if (ml::ModMatchesFilter(m, f)) ++n;
    }
    return n;
}

void RebuildVisible(Ui& ui, const std::string& keepId = std::string()) {
    ui.visible.clear();
    for (int i = 0; i < static_cast<int>(ui.mods.size()); ++i) {
        if (ml::ModMatchesFilter(ui.mods[static_cast<size_t>(i)], ui.filter)) {
            ui.visible.push_back(i);
        }
    }
    if (ui.visible.empty()) {
        ui.modSel = 0;
        ui.modScroll = 0;
        return;
    }
    if (!keepId.empty()) {
        for (int v = 0; v < static_cast<int>(ui.visible.size()); ++v) {
            if (ui.mods[static_cast<size_t>(ui.visible[static_cast<size_t>(v)])].id == keepId) {
                ui.modSel = v;
                break;
            }
        }
    }
    ui.modSel = std::clamp(ui.modSel, 0, static_cast<int>(ui.visible.size()) - 1);
    ClampScroll(ui.modSel, static_cast<int>(ui.visible.size()), kRightVisible, ui.modScroll);
}

void LoadMods(Ui& ui) {
    if (ui.games.empty()) {
        ui.mods.clear();
        ui.visible.clear();
        ui.modSel = 0;
        ui.modScroll = 0;
        return;
    }
    std::string keepId;
    if (ui.modSel >= 0 && ui.modSel < static_cast<int>(ui.visible.size())) {
        const size_t idx = static_cast<size_t>(ui.visible[static_cast<size_t>(ui.modSel)]);
        if (idx < ui.mods.size()) keepId = ui.mods[idx].id;
    }
    ui.mods = ml::ScanMods(ui.paths, ui.games[static_cast<size_t>(ui.gameSel)].titleId);
    if (ui.mods.empty()) {
        ui.modSel = 0;
        ui.modScroll = 0;
    }
    RebuildVisible(ui, keepId);
}

void UpdateGameCounts(Ui& ui) {
    if (ui.games.empty()) return;
    ml::GameEntry& g = ui.games[static_cast<size_t>(ui.gameSel)];
    g.modCount = static_cast<int>(ui.mods.size());
    g.enabledCount = 0;
    for (const auto& m : ui.mods) {
        if (m.enabled) ++g.enabledCount;
    }
}

void RefreshGames(Ui& ui) {
    std::string keepTid;
    if (ui.gameSel >= 0 && ui.gameSel < static_cast<int>(ui.games.size())) {
        keepTid = ui.games[static_cast<size_t>(ui.gameSel)].titleId;
    }
    ui.games = ml::ScanGames(ui.paths);
    // Global [default] GoldHEN plugin entry (applies to every PS4 game launched on the console).
    ml::GameEntry globalEntry;
    globalEntry.titleId = "default";
    globalEntry.name = "All Games (FPS Unlocker)";
    globalEntry.version = "Global";
    const auto gmods = ml::ScanMods(ui.paths, globalEntry.titleId);
    globalEntry.modCount = static_cast<int>(gmods.size());
    for (const auto& gm : gmods) {
        if (gm.enabled) ++globalEntry.enabledCount;
    }
    ui.games.insert(ui.games.begin(), std::move(globalEntry));
    int sel = 0;
    if (!keepTid.empty()) {
        for (int i = 0; i < static_cast<int>(ui.games.size()); ++i) {
            if (ui.games[static_cast<size_t>(i)].titleId == keepTid) {
                sel = i;
                break;
            }
        }
    }
    ui.gameSel = sel;
    ClampScroll(ui.gameSel, static_cast<int>(ui.games.size()), kLeftVisible, ui.gameScroll);
    LoadMods(ui);
}

bool LaunchGame(const std::string& titleId, std::string& outErr) {
#ifdef __ORBIS__
    using FnAppInit = int (*)(void);
    using FnAppLaunch = int (*)(const char*);
    using FnLncInit = int (*)(void);
    using FnLncLaunch = int (*)(const char*, const char*, void*);

    int lastRc = 0;

    // 1. sceAppInstUtilLaunchApp (same API the Smackd launcher uses).
    const int appMod = static_cast<int>(sceKernelLoadStartModule(
        "/system/common/lib/libSceAppInstUtil.sprx", 0, nullptr, 0, nullptr, nullptr));
    if (appMod >= 0) {
        void* a = nullptr;
        FnAppInit appInit = nullptr;
        FnAppLaunch appLaunch = nullptr;
        if (sceKernelDlsym(appMod, "sceAppInstUtilInitialize", &a) == 0) {
            appInit = reinterpret_cast<FnAppInit>(a);
        }
        a = nullptr;
        if (sceKernelDlsym(appMod, "sceAppInstUtilLaunchApp", &a) == 0) {
            appLaunch = reinterpret_cast<FnAppLaunch>(a);
        }
        if (appInit) appInit();
        if (appLaunch) {
            lastRc = appLaunch(titleId.c_str());
            if (lastRc == 0) return true;
        }
    }

    // 2. Fallback: sceLncUtilLaunchApp.
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE);
    int userId = -1;
    sceUserServiceGetForegroundUser(&userId);

    const int sysMod = static_cast<int>(sceKernelLoadStartModule(
        "/system/common/lib/libSceSystemService.sprx", 0, nullptr, 0, nullptr, nullptr));
    if (sysMod >= 0) {
        void* addr = nullptr;
        FnLncInit lncInit = nullptr;
        FnLncLaunch lncLaunch = nullptr;
        if (sceKernelDlsym(sysMod, "sceLncUtilInitialize", &addr) == 0) {
            lncInit = reinterpret_cast<FnLncInit>(addr);
        }
        addr = nullptr;
        if (sceKernelDlsym(sysMod, "sceLncUtilLaunchApp", &addr) == 0) {
            lncLaunch = reinterpret_cast<FnLncLaunch>(addr);
        }
        if (lncInit) lncInit();
        if (lncLaunch) {
            struct {
                uint32_t size;
                int32_t userId;
                uint32_t flag;
            } param{12, userId, 1};
            const int rc = lncLaunch(titleId.c_str(), nullptr, &param);
            if (rc == 0) return true;
            if (lastRc == 0) lastRc = rc;
        }
    }

    if (lastRc != 0) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "Launch failed (0x%08X)", static_cast<unsigned>(lastRc));
        outErr = buf;
    } else {
        outErr = "Launch API not found";
    }
    return false;
#else
    (void)titleId;
    outErr.clear();
    return true;
#endif
}

void ToggleSelected(Ui& ui) {
    if (ui.games.empty() || ui.visible.empty()) return;
    if (ui.modSel < 0 || ui.modSel >= static_cast<int>(ui.visible.size())) return;

    const std::string tid = ui.games[static_cast<size_t>(ui.gameSel)].titleId;
    const ml::ModEntry cur = ui.mods[static_cast<size_t>(ui.visible[static_cast<size_t>(ui.modSel)])];
    const bool want = !cur.enabled;
    const std::string keepId = cur.id;
    // Load one plugin only: the menu itself (same as the working Expulsion installer).
    // The SmackdNotify toast helper is opt-in: create the empty file
    // /data/SmackdModLoader/use_notify to add it. GoldHEN 2.4b19/b19.2 can fail to load
    // a GTA V menu plus a second plugin; GoldHEN 2.4b19.3+ fixes that.
    const bool isGlobal = ml::IsGlobalTitleId(tid);
    const bool useNotify = !isGlobal && FileExists(ui.paths.homeDir + "/use_notify");
    // Pass the helper path even when it is off, so old SmackdNotify lines are always cleaned from game sections.
    const std::string helperPath = isGlobal ? std::string() : (ui.paths.pluginsDir() + "/" + kNotifyPluginName);

    std::string err;
    // Per-game menus are exclusive (one menu ON at a time); global [default] plugins toggle independently.
    if (!ml::SetModEnabled(ui.paths, tid, ui.mods, cur.id, want, err, !isGlobal, helperPath, useNotify)) {
        SetStatus(ui, "ERROR: " + err, pal::kErr);
        ui.mods = ml::ScanMods(ui.paths, tid);
        RebuildVisible(ui, keepId);
        UpdateGameCounts(ui);
        return;
    }

    if (want && !isGlobal) {
        // SmackdNotify.prx reads this at GTA start and shows the PS4 notification.
        WriteWholeFile(ui.paths.homeDir + "/notify.txt", cur.name + "\n" + cur.pluginName + "\n");
    }

    ui.mods = ml::ScanMods(ui.paths, tid);
    RebuildVisible(ui, keepId);
    UpdateGameCounts(ui);

    if (want) {
        if (isGlobal) {
            SetStatus(ui, cur.name + " is ON for ALL PS4 games ([default]). Restart any running game.", pal::kOk);
        } else {
            SetStatus(ui, cur.name + " is ON. Other menus turned OFF. Close the game fully and start it again.", pal::kOk);
        }
    } else {
        SetStatus(ui, cur.name + " is OFF. plugins.ini saved. Close the game fully and start it again.", pal::kWarn);
    }
}

// Wraps text to maxWidth pixels. Keeps explicit new lines. Max maxLines lines.
std::vector<std::string> WrapLines(Canvas& c, const std::string& text, int maxWidth, int font, size_t maxLines) {
    std::vector<std::string> out;
    if (maxLines == 0) return out;
    size_t pos = 0;
    while (pos <= text.size() && out.size() < maxLines) {
        const size_t nl = text.find('\n', pos);
        const std::string para = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? text.size() + 1 : nl + 1;
        size_t i = 0;
        std::string line;
        while (i < para.size() && out.size() < maxLines) {
            while (i < para.size() && (para[i] == ' ' || para[i] == '\t')) ++i;
            size_t j = i;
            while (j < para.size() && para[j] != ' ' && para[j] != '\t') ++j;
            if (j == i) break;
            std::string word = para.substr(i, j - i);
            i = j;
            const std::string cand = line.empty() ? word : line + " " + word;
            if (c.MeasureText(cand, font) <= maxWidth) {
                line = cand;
                continue;
            }
            if (!line.empty()) {
                out.push_back(line);
                line.clear();
                if (out.size() >= maxLines) break;
            }
            while (c.MeasureText(word, font) > maxWidth) {
                size_t cut = word.size();
                while (cut > 1 && c.MeasureText(word.substr(0, cut), font) > maxWidth) --cut;
                out.push_back(word.substr(0, cut));
                word = word.substr(cut);
                if (out.size() >= maxLines) break;
            }
            if (out.size() >= maxLines) break;
            line = word;
        }
        if (out.size() < maxLines && !line.empty()) out.push_back(line);
    }
    return out;
}

void DrawControlsBox(Canvas& c, const Ui& ui) {
    if (ui.visible.empty()) return;
    if (ui.modSel < 0 || ui.modSel >= static_cast<int>(ui.visible.size())) return;
    const ml::ModEntry& m = ui.mods[static_cast<size_t>(ui.visible[static_cast<size_t>(ui.modSel)])];

    const int x = kControlsX;
    const int y = kControlsY;
    c.FillRoundedRect(x, y, kControlsW, kControlsH, 12, pal::kCard, 255);
    c.StrokeRoundedRect(x, y, kControlsW, kControlsH, 12, 1, m.enabled ? pal::kOk : pal::kBorder);
    if (m.enabled) c.FillRect(x + 2, y + 10, 5, kControlsH - 20, pal::kOk);

    const int tx = x + 22;
    const int tw = kControlsW - 44;
    const std::string hdr = "CONTROLS  ·  " + m.name + (m.enabled ? "  ·  ON" : "  ·  OFF");
    c.DrawText(hdr, tx, y + 26, 18, m.enabled ? pal::kOk : pal::kPinkSoft, tw);
    c.FillRect(tx, y + 38, tw, 1, pal::kBorder);

    const std::string openLine = m.openKey.empty() ? std::string("OPEN: not listed for this menu")
                                                   : ("OPEN: " + m.openKey);
    c.DrawText(openLine, tx, y + 65, 22, pal::kCyan, tw);

    std::vector<std::string> lines = WrapLines(c, m.controls, tw, 17, kControlsMaxLines);
    if (lines.empty()) {
        lines.push_back("No controls listed for this menu. Add a controls.txt in its folder.");
    }
    for (size_t i = 0; i < lines.size(); ++i) {
        c.DrawText(lines[i], tx, y + 93 + static_cast<int>(i) * 24, 17, pal::kText, tw);
    }
}

void DrawModeBadge(Canvas& c, const std::string& mode, int xRight, int y, int h) {
    const char* label = ml::ModeLabel(mode);
    const int tw = c.MeasureText(label, 15);
    const int bw = tw + 22;
    const int bx = xRight - bw;
    c.FillRoundedRect(bx, y, bw, h, 8, ModeColor(mode), 255);
    c.DrawText(label, bx + 11, y + h - 10, 15, pal::kDarkText, bw);
}

void DrawUpdateModal(Canvas& c, const Ui& ui) {
    c.FillRect(0, 0, 1920, 1080, pal::kBg0, 240);
    const int x = 440;
    const int y = 310;
    const int w = 1040;
    const int h = 430;
    c.FillRoundedRect(x, y, w, h, 18, pal::kBg1, 255);
    c.StrokeRoundedRect(x, y, w, h, 18, 2, pal::kPink);
    const int tx = x + 48;
    const int tw = w - 96;
    int ty = y + 72;

    if (ui.updDownloading) {
        c.DrawText("DOWNLOADING UPDATE  ·  v" + ui.updVersion, tx, ty, 34, pal::kCyan, tw);
        ty += 62;
        c.DrawText("Progress: " + std::to_string(ui.updPercent) + "%", tx, ty, 26, pal::kText, tw);
        ty += 34;
        c.FillRoundedRect(tx, ty, tw, 28, 8, pal::kBg2, 255);
        const int fill = (tw * std::clamp(ui.updPercent, 0, 100)) / 100;
        if (fill > 0) c.FillRoundedRect(tx, ty, fill, 28, 8, pal::kOk, 255);
        ty += 66;
        c.DrawText("Keep the app open. The new PKG goes to /data/pkg/.", tx, ty, 21, pal::kSub, tw);
    } else if (ui.updDone) {
        if (ui.updBgftStarted) {
            c.DrawText("UPDATE INSTALLING  ·  v" + ui.updVersion, tx, ty, 34, pal::kOk, tw);
            ty += 64;
            c.DrawText("Queued directly in PS4 Notifications / Downloads.", tx, ty, 24, pal::kText, tw);
            ty += 44;
            c.DrawText("Saved to: /user/data/pkg/" + ui.updPkgName, tx, ty, 20, pal::kSub, tw);
            ty += 42;
            c.DrawText("Wait for the PS4 install popup, then relaunch Smackd Mod Loader.", tx, ty, 21, pal::kSub, tw);
            ty += 76;
            c.DrawText("Cross: Close app now     Circle: Continue using app", tx, ty, 23, pal::kCyan, tw);
        } else {
            c.DrawText("UPDATE DOWNLOADED  ·  v" + ui.updVersion, tx, ty, 34, pal::kOk, tw);
            ty += 64;
            c.DrawText("Saved to: /data/pkg/" + ui.updPkgName, tx, ty, 22, pal::kText, tw);
            ty += 48;
            c.DrawText("Now open GoldHEN > Debug Settings > Package Installer.", tx, ty, 24, pal::kText, tw);
            ty += 40;
            c.DrawText("Set Package Source to Hdd [hdd:/data/pkg/] and install it.", tx, ty, 21, pal::kSub, tw);
            ty += 38;
            c.DrawText("Then start Smackd Mod Loader again.", tx, ty, 21, pal::kSub, tw);
            ty += 72;
            c.DrawText("Cross: Close app now     Circle: Later", tx, ty, 23, pal::kCyan, tw);
        }
    } else if (ui.updFailed) {
        c.DrawText("UPDATE FAILED", tx, ty, 34, pal::kErr, tw);
        ty += 64;
        c.DrawText(ui.updMsg.empty() ? std::string("Something went wrong.") : ui.updMsg, tx, ty, 24, pal::kText, tw);
        ty += 72;
        c.DrawText("Cross: Retry     Circle: Close", tx, ty, 23, pal::kCyan, tw);
    } else if (ui.updAvailable) {
        c.DrawText("UPDATE AVAILABLE  ·  v" + ui.updVersion, tx, ty, 34, pal::kPinkSoft, tw);
        ty += 64;
        c.DrawText("A new version of Smackd Mod Loader is ready.", tx, ty, 26, pal::kText, tw);
        ty += 46;
        c.DrawText(std::string("Current version: v") + kAppVersion, tx, ty, 22, pal::kSub, tw);
        ty += 40;
        c.DrawText("The app downloads the new PKG to /data/pkg/ and checks it.", tx, ty, 20, pal::kMuted, tw);
        ty += 72;
        c.DrawText("Cross: Update now     Circle: Not now", tx, ty, 24, pal::kCyan, tw);
    }
}

void DrawUnbanModal(Canvas& c, const Ui& ui) {
    c.FillRect(0, 0, 1920, 1080, pal::kBg0, 240);
    const int x = 360;
    const int y = 260;
    const int w = 1200;
    const int h = 520;
    c.FillRoundedRect(x, y, w, h, 18, pal::kBg1, 255);
    c.StrokeRoundedRect(x, y, w, h, 18, 2, ui.unbanModalOk ? pal::kOk : pal::kErr);
    const int tx = x + 48;
    const int tw = w - 96;
    int ty = y + 72;

    if (ui.unbanModalOk) {
        c.DrawText("BOOM Unbanned!  ·  Fortnite HWID Clean", tx, ty, 36, pal::kOk, tw);
        ty += 64;
        const std::vector<std::string> msgLines = WrapLines(
            c,
            "You Have Been Un HWID Banned. Please Make A New Playstation Account "
            "(dont worry activate you psn account as primary playstation and your new account will have PS Plus ! <3",
            tw, 24, 5);
        for (const auto& line : msgLines) {
            c.DrawText(line, tx, ty, 24, pal::kText, tw);
            ty += 38;
        }
        ty += 22;
        const std::vector<std::string> detLines = WrapLines(c, ui.unbanDetails, tw, 18, 3);
        for (const auto& line : detLines) {
            c.DrawText(line, tx, ty, 18, pal::kSub, tw);
            ty += 28;
        }
    } else {
        c.DrawText("FORTNITE UNBAN FAILED", tx, ty, 36, pal::kErr, tw);
        ty += 68;
        const std::vector<std::string> errLines = WrapLines(
            c, ui.unbanDetails.empty() ? std::string("Could not delete download0 files.") : ui.unbanDetails,
            tw, 22, 4);
        for (const auto& line : errLines) {
            c.DrawText(line, tx, ty, 22, pal::kText, tw);
            ty += 34;
        }
    }
    c.DrawText("Cross or Circle: Close", tx, y + h - 42, 24, pal::kCyan, tw);
}

void DrawUi(Canvas& c, const Ui& ui) {
    c.Clear(pal::kBg0);

    // Top pink / blue accent bars and header band.
    c.FillRect(0, 0, 960, 5, pal::kPink);
    c.FillRect(960, 0, 960, 5, pal::kBlue);
    c.FillRect(0, 5, 1920, 121, pal::kBg1, 220);

    c.DrawText("Smackd Mod Loader", 64, 74, 44, pal::kText, 1100);
    c.DrawText(std::string("#Get Smackd  ·  GitHub Auto-Sync Mod Manager  ·  v") + kAppVersion,
               64, 108, 21, pal::kCyan, 1100);
    {
        const std::string right = "FW " + ui.firmware + "  ·  " + ui.paths.goldhenDir;
        const int w = c.MeasureText(right, 19);
        c.DrawText(right, 1856 - w, 76, 19, pal::kMuted, 1000);
        const std::string right2 = "Copy mods to /data/SmackdModLoader/mods/<TITLEID>/";
        const int w2 = c.MeasureText(right2, 16);
        c.DrawText(right2, 1856 - w2, 102, 16, pal::kMuted, 1000);
    }

    // Left panel: installed games
    c.FillRoundedRect(kLeftX, kPanelTop, kLeftW, kPanelH, 16, pal::kBg1, 240);
    c.StrokeRoundedRect(kLeftX, kPanelTop, kLeftW, kPanelH, 16, 1, pal::kBorder);
    {
        char hdr[64];
        std::snprintf(hdr, sizeof(hdr), "INSTALLED GAMES  (%d)", static_cast<int>(ui.games.size()));
        c.DrawText(hdr, kLeftX + 28, kPanelTop + 44, 20, pal::kPinkSoft, kLeftW - 56);
        c.FillRect(kLeftX + 24, kPanelTop + 60, kLeftW - 48, 1, pal::kBorder);
    }

    if (ui.games.empty()) {
        c.DrawText("No games found.", kLeftX + 32, kPanelTop + 132, 26, pal::kText, kLeftW - 64);
        c.DrawText("Check that /user/appmeta is readable.", kLeftX + 32, kPanelTop + 170, 18, pal::kSub, kLeftW - 64);
        c.DrawText("Run this app with GoldHEN active.", kLeftX + 32, kPanelTop + 200, 18, pal::kSub, kLeftW - 64);
    } else {
        const int n = static_cast<int>(ui.games.size());
        const int start = std::clamp(ui.gameScroll, 0, std::max(0, n - kLeftVisible));
        for (int row = 0; row < kLeftVisible; ++row) {
            const int idx = start + row;
            if (idx >= n) break;
            const ml::GameEntry& g = ui.games[static_cast<size_t>(idx)];
            const int y = kLeftRowStart + row * kLeftRowH;
            const bool sel = (idx == ui.gameSel);
            const bool focus = sel && !ui.focusMods;

            if (sel) {
                c.FillRoundedRect(kLeftX + 16, y, kLeftW - 32, kLeftRowBoxH, 12, pal::kCard, 255);
                c.StrokeRoundedRect(kLeftX + 16, y, kLeftW - 32, kLeftRowBoxH, 12, 1, pal::kBorder);
            }
            if (focus) {
                c.FillRect(kLeftX + 18, y + 10, 5, kLeftRowBoxH - 20, pal::kPink);
                c.StrokeRoundedRect(kLeftX + 16, y, kLeftW - 32, kLeftRowBoxH, 12, 2, pal::kPink);
            }
            c.DrawText(g.name, kLeftX + 38, y + 32, 24, sel ? pal::kText : pal::kSub, kLeftW - 76);

            std::string meta = g.titleId + "  ·  v" + (g.version.empty() ? std::string("?") : g.version) +
                               "  ·  " + std::to_string(g.modCount) +
                               (g.modCount == 1 ? " mod" : " mods");
            if (g.enabledCount > 0) meta += "  ·  " + std::to_string(g.enabledCount) + " on";
            c.DrawText(meta, kLeftX + 38, y + 58, 16, sel ? pal::kSub : pal::kMuted, kLeftW - 76);
        }

        if (n > kLeftVisible) {
            const int trackX = kLeftX + kLeftW - 14;
            const int trackY = kLeftRowStart;
            const int trackH = kLeftVisible * kLeftRowH - 10;
            c.FillRoundedRect(trackX, trackY, 4, trackH, 2, pal::kBg2, 255);
            const int thumbH = std::max(24, (trackH * kLeftVisible) / n);
            const int thumbY = trackY + ((trackH - thumbH) * ui.gameScroll) / std::max(1, n - kLeftVisible);
            c.FillRoundedRect(trackX, thumbY, 4, thumbH, 2, pal::kPink, 255);
        }
    }

    // Right panel: mods for the selected game
    c.FillRoundedRect(kRightX, kPanelTop, kRightW, kPanelH, 16, pal::kBg1, 240);
    c.StrokeRoundedRect(kRightX, kPanelTop, kRightW, kPanelH, 16, 1, pal::kBorder);

    if (!ui.games.empty()) {
        const ml::GameEntry& g = ui.games[static_cast<size_t>(ui.gameSel)];
        const bool isFortnite = ml::IsFortniteTitleId(g.titleId);
        const int headerMaxW = isFortnite ? (kRightW - 310) : (kRightW - 56);
        c.DrawText(g.name, kRightX + 28, kPanelTop + 46, 30, pal::kText, headerMaxW);

        const std::string ver = g.version.empty() ? std::string("?") : g.version;
        std::string meta = g.titleId + "  ·  version " + ver + "  ·  " +
                           std::to_string(ui.mods.size()) + (ui.mods.size() == 1 ? " mod" : " mods");
        if (g.enabledCount > 0) meta += "  ·  " + std::to_string(g.enabledCount) + " on";
        c.DrawText(meta, kRightX + 28, kPanelTop + 76, 17, pal::kSub, headerMaxW);

        if (isFortnite) {
            const int btnW = 246;
            const int btnH = 42;
            const int btnX = kRightX + kRightW - 28 - btnW;
            const int btnY = kPanelTop + 22;
            c.FillRoundedRect(btnX, btnY, btnW, btnH, 10, pal::kPink, 255);
            c.StrokeRoundedRect(btnX, btnY, btnW, btnH, 10, 1, pal::kPinkSoft);
            const char* lbl = "R2: HWID UNBAN";
            const int lw = c.MeasureText(lbl, 18);
            c.DrawText(lbl, btnX + (btnW - lw) / 2, btnY + 28, 18, pal::kDarkText, btnW);
        }

        // Filter tabs: ALL / STORY ONLY / ONLINE / TOOLS
        int tabX = kRightX + 28;
        const int tabY = kPanelTop + 94;
        const int tabH = 40;
        for (int i = 0; i < ml::kModFilterCount; ++i) {
            const ml::ModFilter f = kFilters[i];
            const std::string label = std::string(FilterLabel(f)) + "  " + std::to_string(FilterCount(ui, f));
            const int tw = c.MeasureText(label, 17);
            const int w = tw + 30;
            const bool active = (ui.filter == f);
            if (active) {
                c.FillRoundedRect(tabX, tabY, w, tabH, 10, f == ml::ModFilter::Online ? pal::kBlue : pal::kPink, 255);
            } else {
                c.FillRoundedRect(tabX, tabY, w, tabH, 10, pal::kCard, 255);
                c.StrokeRoundedRect(tabX, tabY, w, tabH, 10, 1, pal::kBorder);
            }
            c.DrawText(label, tabX + 15, tabY + 27, 17, active ? pal::kDarkText : pal::kSub, w);
            tabX += w + 10;
        }
        {
            const char* hint = "L1 / R1: Filter";
            const int hw = c.MeasureText(hint, 15);
            c.DrawText(hint, kRightX + kRightW - 28 - hw, tabY + 26, 15, pal::kMuted, 200);
        }

        if (ui.mods.empty()) {
            const int x = kRightX + 36;
            int y = kPanelTop + 178;
            c.DrawText("No mods for this game yet.", x, y, 28, pal::kText, kRightW - 72);
            y += 40;
            c.DrawText("Put each menu here (FTP or file manager):", x, y, 20, pal::kSub, kRightW - 72);
            y += 34;
            const std::string folder = ui.paths.modsDir + "/" + g.titleId + "/";
            c.DrawText(folder, x, y, 23, pal::kPinkSoft, kRightW - 72);
            y += 48;
            c.DrawText("Mod folder layout:", x, y, 20, pal::kSub, kRightW - 72);
            y += 30;
            c.DrawText("<ModName>/", x + 14, y, 20, pal::kText, kRightW - 90);
            y += 30;
            c.DrawText("<menu>.sprx or .prx   the menu plugin (one plugin file in the folder)", x + 44, y, 18, pal::kMuted, kRightW - 120);
            y += 28;
            c.DrawText("data/                 optional folder copied into /data/ (for example data/Crystalis/...)", x + 44, y, 18, pal::kMuted, kRightW - 120);
            y += 28;
            c.DrawText("version.txt           optional menu version, for example 1.57", x + 44, y, 18, pal::kMuted, kRightW - 120);
            y += 28;
            c.DrawText("meta.ini              name, version, mode (story / online / both / tool), desc, open", x + 44, y, 18, pal::kMuted, kRightW - 120);
            y += 28;
            c.DrawText("controls.txt          optional controls shown in the CONTROLS panel when you select the mod", x + 44, y, 18, pal::kMuted, kRightW - 120);
            y += 36;
            c.DrawText("You can also put a single .sprx or .prx file straight into that folder.", x, y, 18, pal::kSub, kRightW - 72);
            y += 36;
            c.DrawText("Then press Triangle to refresh, select the mod and press Cross to turn it on.", x, y, 20, pal::kCyan, kRightW - 72);
        } else if (ui.visible.empty()) {
            const int x = kRightX + 36;
            int y = kPanelTop + 190;
            c.DrawText("No mods in this filter.", x, y, 28, pal::kText, kRightW - 72);
            y += 42;
            c.DrawText("Press L1 or R1 to change the filter tab.", x, y, 20, pal::kSub, kRightW - 72);
        } else {
            const int n = static_cast<int>(ui.visible.size());
            const int start = std::clamp(ui.modScroll, 0, std::max(0, n - kRightVisible));
            for (int row = 0; row < kRightVisible; ++row) {
                const int vpos = start + row;
                if (vpos >= n) break;
                const ml::ModEntry& m = ui.mods[static_cast<size_t>(ui.visible[static_cast<size_t>(vpos)])];
                const int y = kRightRowStart + row * kRightRowH;
                const bool sel = (vpos == ui.modSel);
                const bool focus = sel && ui.focusMods;

                if (sel) {
                    c.FillRoundedRect(kRightX + 16, y, kRightW - 32, kRightRowBoxH, 12, pal::kCard, 255);
                    c.StrokeRoundedRect(kRightX + 16, y, kRightW - 32, kRightRowBoxH, 12, 1, pal::kBorder);
                }
                if (focus) {
                    c.FillRect(kRightX + 18, y + 10, 5, kRightRowBoxH - 20, pal::kPink);
                    c.StrokeRoundedRect(kRightX + 16, y, kRightW - 32, kRightRowBoxH, 12, 2, pal::kPink);
                }

                // ON / OFF pill
                const int pillW = 84;
                const int pillH = 36;
                const int pillX = kRightX + kRightW - 36 - pillW;
                const int pillY = y + 20;
                if (m.enabled) {
                    c.FillRoundedRect(pillX, pillY, pillW, pillH, 10, pal::kOk, 255);
                } else {
                    c.FillRoundedRect(pillX, pillY, pillW, pillH, 10, pal::kBg2, 255);
                    c.StrokeRoundedRect(pillX, pillY, pillW, pillH, 10, 1, pal::kBorder);
                }
                const char* label = m.enabled ? "ON" : "OFF";
                const int lw = c.MeasureText(label, 18);
                c.DrawText(label, pillX + (pillW - lw) / 2, pillY + 25, 18,
                           m.enabled ? pal::kDarkText : pal::kSub, pillW);

                // Mode badge just left of the ON/OFF pill.
                DrawModeBadge(c, m.mode, pillX - 10, pillY + 1, 34);

                const int contentX = kRightX + 38;
                const int nameMax = (pillX - 10 - (c.MeasureText(ml::ModeLabel(m.mode), 15) + 22)) - contentX - 12;
                c.DrawText(m.name, contentX, y + 36, 24, sel ? pal::kText : pal::kSub, std::max(80, nameMax));

                std::string sub = m.pluginName;
                if (!m.version.empty()) sub += "  ·  v" + m.version;
                if (!m.openKey.empty()) sub += "  ·  Open: " + m.openKey;
                if (m.hasData) sub += "  ·  data";
                c.DrawText(sub, contentX, y + 60, 16, pal::kMuted, kRightX + kRightW - 38 - contentX);

                if (!m.desc.empty()) {
                    c.DrawText(m.desc, contentX, y + 82, 16, sel ? pal::kSub : pal::kMuted,
                               kRightX + kRightW - 38 - contentX);
                }
            }

            if (n > kRightVisible) {
                const int trackX = kRightX + kRightW - 14;
                const int trackY = kRightRowStart;
                const int trackH = kRightVisible * kRightRowH - 10;
                c.FillRoundedRect(trackX, trackY, 4, trackH, 2, pal::kBg2, 255);
                const int thumbH = std::max(24, (trackH * kRightVisible) / n);
                const int thumbY = trackY + ((trackH - thumbH) * ui.modScroll) / std::max(1, n - kRightVisible);
                c.FillRoundedRect(trackX, thumbY, 4, thumbH, 2, pal::kBlue, 255);
            }

            DrawControlsBox(c, ui);

            c.DrawText("Cross: ON / OFF (other menus turn OFF).  Fully close the game and start it again.",
                       kRightX + 28, kPanelTop + 798, 16, pal::kMuted, kRightW - 56);
        }
    } else {
        c.DrawText("Select a game on the left to see its mods.", kRightX + 36, kPanelTop + 150, 24, pal::kSub, kRightW - 72);
    }

    // Status line + footer
    if (!ui.status.empty()) {
        c.DrawText(ui.status, 64, 996, 20, ui.statusColor, 1792);
    }
    c.FillRect(48, 1012, 1824, 1, pal::kBorder);
    const bool isFortniteFooter = !ui.games.empty() && ml::IsFortniteTitleId(ui.games[static_cast<size_t>(ui.gameSel)].titleId);
    const std::string footerText = std::string("D-pad: Move   Cross: Open / Toggle   Square: Start game   Triangle: Refresh   L1 / R1: Filter") +
                                   (isFortniteFooter ? "   R2: HWID Unban" : "") +
                                   "   Circle: Back / Exit";
    c.DrawText(footerText, 64, 1046, 18, pal::kMuted, 1800);

    if (ui.unbanModalOpen) {
        DrawUnbanModal(c, ui);
    } else if (!ui.updDismissed && (ui.updAvailable || ui.updDownloading || ui.updDone || ui.updFailed)) {
        DrawUpdateModal(c, ui);
    }
}

bool HandleButton(Ui& ui, PlatformDisplay& display, Canvas& canvas, PadButton button) {
    if (ui.unbanModalOpen) {
        if (button == PadButton::Cross || button == PadButton::Circle) {
            ui.unbanModalOpen = false;
        }
        return true;
    }

    // Update popup takes all input while it is open.
    if (!ui.updDismissed && (ui.updAvailable || ui.updDownloading || ui.updDone || ui.updFailed)) {
        if (ui.updDownloading) return true;
        if (button == PadButton::Cross) {
            if (ui.updDone) return false; // exit the app so the user can install it
            if (ui.updFailed) {
                ui.updFailed = false;
                ui.updDone = false;
                StartUpdateDownload();
                return true;
            }
            if (ui.updAvailable) {
                StartUpdateDownload();
                return true;
            }
        }
        if (button == PadButton::Circle) {
            ui.updDismissed = true;
            return true;
        }
        return true;
    }

    if (button == PadButton::Options) return false;

    if (button == PadButton::Up || button == PadButton::Down) {
        const int delta = (button == PadButton::Up) ? -1 : 1;
        if (!ui.focusMods) {
            const int n = static_cast<int>(ui.games.size());
            if (n == 0) return true;
            const int next = std::clamp(ui.gameSel + delta, 0, n - 1);
            if (next != ui.gameSel) {
                ui.gameSel = next;
                ClampScroll(ui.gameSel, n, kLeftVisible, ui.gameScroll);
                ui.modSel = 0;
                ui.modScroll = 0;
                LoadMods(ui);
            }
        } else {
            const int n = static_cast<int>(ui.visible.size());
            if (n == 0) return true;
            ui.modSel = std::clamp(ui.modSel + delta, 0, n - 1);
            ClampScroll(ui.modSel, n, kRightVisible, ui.modScroll);
        }
        return true;
    }

    if (button == PadButton::L1 || button == PadButton::R1) {
        int idx = 0;
        for (int i = 0; i < ml::kModFilterCount; ++i) {
            if (kFilters[i] == ui.filter) {
                idx = i;
                break;
            }
        }
        idx = (button == PadButton::R1) ? (idx + 1) % ml::kModFilterCount
                                        : (idx + ml::kModFilterCount - 1) % ml::kModFilterCount;
        ui.filter = kFilters[idx];
        ui.modSel = 0;
        ui.modScroll = 0;
        RebuildVisible(ui);
        return true;
    }

    if (button == PadButton::Left) {
        ui.focusMods = false;
        return true;
    }
    if (button == PadButton::Right) {
        if (!ui.games.empty()) ui.focusMods = true;
        return true;
    }
    if (button == PadButton::Cross) {
        if (!ui.games.empty()) {
            if (!ui.focusMods) {
                ui.focusMods = true;
            } else {
                ToggleSelected(ui);
            }
        }
        return true;
    }
    if (button == PadButton::Circle) {
        if (ui.focusMods) {
            ui.focusMods = false;
            return true;
        }
        return false; // exit
    }
    if (button == PadButton::Triangle) {
        RefreshGames(ui);
        UpdateGameCounts(ui);
        StartModSync(ui.games, ui.paths);
        SetStatus(ui, "Refreshing games and syncing mods from GitHub...", pal::kCyan);
        return true;
    }
    if (button == PadButton::Square) {
        if (ui.games.empty()) return true;
        const ml::GameEntry g = ui.games[static_cast<size_t>(ui.gameSel)];
        if (ml::IsGlobalTitleId(g.titleId)) {
            SetStatus(ui, "Select FPS Unlocker on the right and press Cross to toggle it for ALL games.", pal::kWarn);
            return true;
        }
        SetStatus(ui, "Starting " + g.name + " (" + g.titleId + ") ...", pal::kCyan);
        DrawUi(canvas, ui);
        display.PresentPixels(canvas.Pixels());
        std::string err;
        if (LaunchGame(g.titleId, err)) {
            ExitApplication(0);
        } else {
            SetStatus(ui, "ERROR: " + err, pal::kErr);
        }
        return true;
    }
    if (button == PadButton::R2) {
        if (ui.games.empty()) return true;
        const ml::GameEntry g = ui.games[static_cast<size_t>(ui.gameSel)];
        if (!ml::IsFortniteTitleId(g.titleId)) return true;
        std::string details, err;
        const bool ok = ml::UnbanFortniteHwid(ui.paths, g.titleId, details, err);
        ui.unbanModalOpen = true;
        ui.unbanModalOk = ok;
        ui.unbanDetails = ok ? details : err;
        SetStatus(ui, ok ? "BOOM Unbanned! Create a new PlayStation account and set Primary PS4." : ("ERROR: " + err),
                  ok ? pal::kOk : pal::kErr);
        return true;
    }
    return true;
}

#ifdef __ORBIS__
// Files bundled in the PKG. They MUST be read before EscapeSandbox(): after the sandbox
// escape, /app0 (the app's own PKG content) is not reachable from the new credentials.
struct BundledData {
    std::string manifest;
    std::string getSmackdPrx;
    std::string getSmackdMeta;
    std::string getSmackdControls;
    std::string notifyPrx;
    std::string fpsUnlockPrx;
    std::string fpsUnlockMeta;
    std::string fpsUnlockControls;
};
BundledData gBundled;

void PreloadBundledData() {
    ReadWholeFile("/app0/assets/plugin_hashes.txt", gBundled.manifest);
    ReadWholeFile("/app0/assets/mods/default/GetSmackd/GetSmackd.prx", gBundled.getSmackdPrx);
    ReadWholeFile("/app0/assets/mods/default/GetSmackd/meta.ini", gBundled.getSmackdMeta);
    ReadWholeFile("/app0/assets/mods/default/GetSmackd/controls.txt", gBundled.getSmackdControls);
    ReadWholeFile("/app0/assets/notify/SmackdNotify.prx", gBundled.notifyPrx);
    ReadWholeFile("/app0/assets/mods/default/SmackdFPSUnlock/SmackdFPSUnlock.prx", gBundled.fpsUnlockPrx);
    ReadWholeFile("/app0/assets/mods/default/SmackdFPSUnlock/meta.ini", gBundled.fpsUnlockMeta);
    ReadWholeFile("/app0/assets/mods/default/SmackdFPSUnlock/controls.txt", gBundled.fpsUnlockControls);
}

// Writes the preloaded PKG files into /data (called after the sandbox escape).
void InstallBundledMenu(const ml::Paths& paths) {
    // Notification helper: always refresh the copy in /data/GoldHEN/plugins/.
    if (!gBundled.notifyPrx.empty() && EnsureDirectoryTree(paths.pluginsDir())) {
        const std::string notifyDst = paths.pluginsDir() + "/" + kNotifyPluginName;
        if (WriteWholeFile(notifyDst, gBundled.notifyPrx)) {
            ::chmod(notifyDst.c_str(), 0777);
        } else {
            LogMessage(LogLevel::Warn, "Could not install SmackdNotify.prx to %s", paths.pluginsDir().c_str());
        }
    }

    // Pack checksum manifest: the app uses it to refuse old or half-copied menu files.
    if (!gBundled.manifest.empty() && EnsureDirectoryTree(paths.homeDir) &&
        WriteWholeFile(paths.hashManifest(), gBundled.manifest)) {
        ::chmod(paths.hashManifest().c_str(), 0666);
        LogMessage(LogLevel::Info, "Installed plugin hash manifest (%zu bytes)", gBundled.manifest.size());
    } else {
        LogMessage(LogLevel::Warn, "Could not install plugin hash manifest (preloaded %zu bytes)", gBundled.manifest.size());
    }

    // Always refresh the bundled #Get Smackd menu + meta + controls from the PKG.
    const std::string dst = paths.modsDir + "/CUSA00419/GetSmackd";
    if (gBundled.getSmackdPrx.empty()) {
        LogMessage(LogLevel::Warn, "Bundled #Get Smackd PRX is missing from the PKG");
        return;
    }
    if (!EnsureDirectoryTree(dst)) {
        LogMessage(LogLevel::Warn, "Could not create %s", dst.c_str());
        return;
    }
    ::chmod(dst.c_str(), 0777);
    const std::string bundledPrxDst = dst + "/GetSmackd.prx";
    bool ok = WriteWholeFile(bundledPrxDst, gBundled.getSmackdPrx);
    if (ok) ::chmod(bundledPrxDst.c_str(), 0777);
    if (!gBundled.getSmackdMeta.empty()) {
        const std::string metaDst = dst + "/meta.ini";
        if (WriteWholeFile(metaDst, gBundled.getSmackdMeta)) ::chmod(metaDst.c_str(), 0666);
        else ok = false;
    }
    if (!gBundled.getSmackdControls.empty()) {
        const std::string ctrlDst = dst + "/controls.txt";
        if (WriteWholeFile(ctrlDst, gBundled.getSmackdControls)) ::chmod(ctrlDst.c_str(), 0666);
        else ok = false;
    }
    if (ok) {
        LogMessage(LogLevel::Info, "Refreshed bundled #Get Smackd menu in %s (%zu bytes)", dst.c_str(), gBundled.getSmackdPrx.size());
    } else {
        LogMessage(LogLevel::Warn, "Could not install bundled #Get Smackd menu to %s", dst.c_str());
    }

    // Install bundled universal PS4 FPS Unlocker under mods/default/SmackdFPSUnlock/
    if (!gBundled.fpsUnlockPrx.empty()) {
        const std::string fdst = paths.modsDir + "/default/SmackdFPSUnlock";
        if (EnsureDirectoryTree(fdst)) {
            ::chmod(fdst.c_str(), 0777);
            const std::string fprx = fdst + "/SmackdFPSUnlock.prx";
            if (WriteWholeFile(fprx, gBundled.fpsUnlockPrx)) ::chmod(fprx.c_str(), 0777);
            if (!gBundled.fpsUnlockMeta.empty()) {
                const std::string fm = fdst + "/meta.ini";
                if (WriteWholeFile(fm, gBundled.fpsUnlockMeta)) ::chmod(fm.c_str(), 0666);
            }
            if (!gBundled.fpsUnlockControls.empty()) {
                const std::string fc = fdst + "/controls.txt";
                if (WriteWholeFile(fc, gBundled.fpsUnlockControls)) ::chmod(fc.c_str(), 0666);
            }
            LogMessage(LogLevel::Info, "Refreshed bundled SmackdFPSUnlock.prx in %s (%zu bytes)", fdst.c_str(), gBundled.fpsUnlockPrx.size());
        }
    }

    // Keep GoldHEN's global [default] FPS Unlocker state consistent on startup:
    // if turned off in plugins.ini, remove any lingering PRX and keep fps_enabled.txt = 0.
    bool fpsOn = false;
    for (const auto& gm : ml::ScanMods(paths, "default")) {
        if (gm.pluginName == "SmackdFPSUnlock.prx" && gm.enabled) {
            fpsOn = true;
            break;
        }
    }
    const std::string flagPath = paths.homeDir + "/fps_enabled.txt";
    if (WriteWholeFile(flagPath, fpsOn ? "1\n" : "0\n")) {
        ::chmod(flagPath.c_str(), 0666);
    }
    if (!fpsOn) {
        std::remove((paths.pluginsDir() + "/SmackdFPSUnlock.prx").c_str());
    }
}
#endif

int RunModLoader(const SystemAssets& assets) {
    PlatformDisplay display;
    if (!display.Init()) {
        LogMessage(LogLevel::Error, "Display initialization failed");
        return 1;
    }

    Canvas canvas;
    if (!canvas.InitFont(assets.fontData)) {
        LogMessage(LogLevel::Error, "Font initialization failed");
        display.Shutdown();
        return 1;
    }

#ifdef __ORBIS__
    sceSystemServiceHideSplashScreen();
#endif

    ml::EnsureNetworkInit();

    Ui ui;
    ui.firmware = GetFirmwareString();
    RefreshGames(ui);
    UpdateGameCounts(ui);
    StartStartupNetworkJobs(ui.games, ui.paths);

    uint32_t prevButtons = 0;
    uint32_t heldDir = 0;
    uint64_t nextRepeatUs = 0;
    bool running = true;

    while (running) {
        RawPadState raw {};
        display.ReadRawPad(raw);
        const uint32_t cur = raw.buttons;
        uint32_t edge = cur & ~prevButtons;
        prevButtons = cur;

        SyncUpdateIntoUi(ui);
        {
            uint32_t doneGen = 0;
            bool dirty = false;
            std::string smsg;
            uint32_t scol = pal::kCyan;
            {
                std::lock_guard<std::mutex> lock(gSyncMutex);
                doneGen = gSync.doneGen;
                if (gSync.statusDirty) {
                    dirty = true;
                    smsg = gSync.statusMsg;
                    scol = gSync.statusColor;
                    gSync.statusDirty = false;
                }
            }
            if (doneGen != ui.syncGenSeen) {
                ui.syncGenSeen = doneGen;
                RefreshGames(ui);
                UpdateGameCounts(ui);
            }
            if (dirty) {
                SetStatus(ui, smsg, scol);
            }
        }

        const uint64_t now = display.NowMicros();
        const uint32_t dirMask = static_cast<uint32_t>(PadButton::Up) | static_cast<uint32_t>(PadButton::Down);
        if (edge & dirMask) {
            heldDir = edge & dirMask;
            nextRepeatUs = now + 380000ull;
        } else if (!(cur & dirMask)) {
            heldDir = 0;
        } else if ((cur & dirMask) != heldDir) {
            heldDir = cur & dirMask;
            nextRepeatUs = now + 380000ull;
        } else if (heldDir != 0 && now >= nextRepeatUs) {
            edge |= heldDir;
            nextRepeatUs = now + 90000ull;
        }

        static const PadButton kOrder[] = {
            PadButton::Cross, PadButton::Square, PadButton::Triangle, PadButton::Circle,
            PadButton::Options, PadButton::Left, PadButton::Right, PadButton::Up, PadButton::Down,
            PadButton::L1, PadButton::R1, PadButton::L2, PadButton::R2
        };
        for (PadButton b : kOrder) {
            if ((edge & static_cast<uint32_t>(b)) == 0) continue;
            if (!HandleButton(ui, display, canvas, b)) {
                running = false;
                break;
            }
        }
        if (!running) break;

        DrawUi(canvas, ui);
        display.PresentPixels(canvas.Pixels());
    }

    display.Shutdown();
    return 0;
}

} // namespace

int main() {
    smkd::LogInit();
    smkd::LogMessage(smkd::LogLevel::Info, "Smackd Mod Loader v01.28 starting");

    smkd::SystemAssets assets;
    smkd::PreloadAppAssets("/app0", assets);
#ifdef __ORBIS__
    PreloadBundledData();
#endif

    if (!smkd::EscapeSandbox()) {
        smkd::LogMessage(smkd::LogLevel::Warn, "Running without sandbox escape");
    }

    ml::Paths paths;
    smkd::EnsureDirectoryTree(paths.homeDir);
    smkd::EnsureDirectoryTree(paths.modsDir);
    smkd::LogEnableFile(paths.homeDir + "/modloader.log");
#ifdef __ORBIS__
    InstallBundledMenu(paths);
#endif

    const int rc = RunModLoader(assets);
    smkd::ExitApplication(rc);
}
