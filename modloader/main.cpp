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
#include <cmath>
#include <cstdio>
#include <dirent.h>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string>
#include <thread>
#include <vector>

#ifdef __ORBIS__
#include <netinet/in.h>
#include <orbis/SystemService.h>
#include <orbis/Sysmodule.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>
#include <sys/socket.h>
#include <unistd.h>
extern "C" int32_t sceLncUtilInitialize(void);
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

// ---- animation toolkit (time = seconds since app start) ----
namespace anim {
uint64_t gNowUs = 0;
double Now() { return static_cast<double>(gNowUs) / 1000000.0; }
double Since(uint64_t startUs) { return gNowUs > startUs ? static_cast<double>(gNowUs - startUs) / 1000000.0 : 0.0; }
float Clamp01(float t) { return t < 0.f ? 0.f : (t > 1.f ? 1.f : t); }
float EaseOut(float t) { t = Clamp01(t); const float u = 1.f - t; return 1.f - u * u * u; }
float Pulse(double t, double period) {
    const double p = std::fmod(t, period) / period;
    return static_cast<float>(0.5 - 0.5 * std::cos(p * 6.283185307179586));
}
uint8_t A8(float a) { return static_cast<uint8_t>(Clamp01(a) * 255.f + 0.5f); }
} // namespace anim

// Draw wrapper with a shared vertical offset + opacity, used for slide / fade animations.
struct Pen {
    Canvas& c;
    int dy = 0;
    uint8_t op = 255;
    uint8_t S(uint8_t a) const { return static_cast<uint8_t>((static_cast<unsigned>(a) * static_cast<unsigned>(op)) / 255u); }
    void Rect(int x, int y, int w, int h, uint32_t col, uint8_t a = 255) const { c.FillRect(x, y + dy, w, h, col, S(a)); }
    void RR(int x, int y, int w, int h, int r, uint32_t col, uint8_t a = 255) const { c.FillRoundedRect(x, y + dy, w, h, r, col, S(a)); }
    void SR(int x, int y, int w, int h, int r, int th, uint32_t col, uint8_t a = 255) const { c.StrokeRoundedRect(x, y + dy, w, h, r, th, col, S(a)); }
    void Text(const std::string& s, int x, int base, int px, uint32_t col, int maxW = Canvas::Width, uint8_t a = 255) const { c.DrawText(s, x, base + dy, px, col, maxW, S(a)); }
    int Tw(const std::string& s, int px) const { return c.MeasureText(s, px); }
    void Grad(int x, int y, int w, int h, uint32_t colA, uint32_t colB, uint8_t a = 255) const { c.FillRectGradH(x, y + dy, w, h, colA, colB, S(a)); }
    void Flow(int x, int y, int w, int h, uint32_t colA, uint32_t colB, float phase, uint8_t a = 255) const { c.FillRectFlowH(x, y + dy, w, h, colA, colB, phase, S(a)); }
    void RRGrad(int x, int y, int w, int h, int r, uint32_t colA, uint32_t colB, uint8_t a = 255) const { c.FillRoundedRectGradH(x, y + dy, w, h, r, colA, colB, S(a)); }
    void RRFlow(int x, int y, int w, int h, int r, uint32_t colA, uint32_t colB, float phase, uint8_t a = 255) const { c.FillRoundedRectFlowH(x, y + dy, w, h, r, colA, colB, phase, S(a)); }
};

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
constexpr const char* kAppVersion = "01.35";
constexpr const char* kLoaderTitleId = "SMKD00003";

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
    bool updInstalled = false;
    int updPercent = 0;
    std::string updVersion;
    std::string updPkgName;
    std::string updMsg;
    bool updDismissed = false;
    uint32_t syncGenSeen = 0;
    bool syncing = false;
    bool unbanModalOpen = false;
    bool unbanModalOk = false;
    std::string unbanDetails;
    uint64_t tStatusUs = 0;      // when the status line changed (toast animation)
    uint64_t tToggleUs = 0;      // last ON / OFF switch time (row flash animation)
    std::string toggleId;        // mod that was toggled last
    uint64_t tModalUs = 0;       // when the unban modal opened
    uint64_t tUpdateUs = 0;      // when the update popup opened
};

// ---- App update check and in-app PKG download ----
struct UpdateShared {
    bool checkDone = false;
    bool available = false;
    bool downloading = false;
    bool done = false;
    bool failed = false;
    bool bgftStarted = false;
    bool installed = false; // new PKG installed in place over the running app
    bool restart = false;   // new PKG installed and the helper will open it automatically
    int percent = 0;
    std::string version;
    std::string pkgName;
    std::string sha256;
    std::string url;
    std::string msg;
};
std::mutex gUpdMutex;
UpdateShared gUpd;

#ifdef __ORBIS__
// ---- relaunch helper (GoldHEN PayLoader) ----
// After an in-place update the new version must start with no app open. This app sends a
// small helper ELF (assets/relaunch.elf) to GoldHEN's PayLoader on 127.0.0.1:9090 and then
// closes itself. GoldHEN runs the helper in a system process, which stays alive; the helper
// waits until this app is fully closed, then opens the new version.
// The ELF is read from the PKG before the sandbox escape (after it, /app0 is gone).
std::string gHelperElf;
constexpr const char* kHelperDir = "/data/GetSmackd";

bool TryHelperLaunch(const std::string& titleId, std::string& outDetail) {
    const std::string reqPath = std::string(kHelperDir) + "/relaunch.txt";
    const std::string ackPath = std::string(kHelperDir) + "/relaunch.ack";
    // A stale answer from an older try must never count.
    unlink(ackPath.c_str());

    if (gHelperElf.size() < 64) {
        outDetail = "helper file missing";
        return false;
    }
    int32_t userId = -1;
    if (sceUserServiceGetForegroundUser(&userId) < 0 || userId < 0) {
        if (sceUserServiceGetInitialUser(&userId) < 0 || userId < 0) {
            outDetail = "no active PS4 user";
            return false;
        }
    }

    char req[160];
    const int reqLen = std::snprintf(req, sizeof(req), "pid=%d\nuser=%u\ntitle=%s\n",
                                     static_cast<int>(getpid()), static_cast<unsigned>(userId),
                                     titleId.c_str());
    const std::string tmpPath = reqPath + ".tmp";
    if (reqLen <= 0 || static_cast<size_t>(reqLen) >= sizeof(req) || !EnsureDirectoryTree(kHelperDir) ||
        !WriteWholeFile(tmpPath, std::string(req, static_cast<size_t>(reqLen))) ||
        std::rename(tmpPath.c_str(), reqPath.c_str()) != 0) {
        outDetail = "request file write failed";
        return false;
    }

    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        outDetail = "socket failed";
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(9090);
    addr.sin_addr.s_addr = htonl(0x7F000001u); // 127.0.0.1
    bool sent = connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
    if (sent) {
        size_t off = 0;
        while (off < gHelperElf.size()) {
            const ssize_t w = send(fd, gHelperElf.data() + off, gHelperElf.size() - off, 0);
            if (w <= 0) {
                sent = false;
                break;
            }
            off += static_cast<size_t>(w);
        }
        if (sent) shutdown(fd, SHUT_WR);
    }
    close(fd);
    if (!sent) {
        outDetail = "GoldHEN PayLoader (port 9090) not reachable";
        return false;
    }

    // Wait for the helper to confirm that it runs and found the launch function.
    for (int i = 0; i < 60; ++i) {
        std::string ack;
        if (ReadWholeFile(ackPath, ack)) {
            if (ack.find("ok=1") != std::string::npos) return true;
            if (ack.find("ok=0") != std::string::npos) {
                while (!ack.empty() && (ack.back() == '\n' || ack.back() == '\r')) ack.pop_back();
                outDetail = "helper: " + ack;
                return false;
            }
        }
        sceKernelUsleep(50000);
    }
    outDetail = "helper did not answer";
    return false;
}

// Close this app and keep the jailbreak until the process is gone. Restoring the sandbox
// first can stop the exit, and the helper must still be able to open the new version after
// this app is fully closed.
[[noreturn]] void CloseLoaderForLaunch() {
    LogMessage(LogLevel::Info, "Closing app process now");
    LogFlush();
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE);
    for (int i = 0; i < 3; ++i) {
        const int rc = sceSystemServiceLoadExec("exit", nullptr);
        LogMessage(LogLevel::Warn, "sceSystemServiceLoadExec(exit) -> 0x%08X",
                   static_cast<unsigned>(rc));
        LogFlush();
        sceKernelUsleep(100000);
    }
    for (;;) sceKernelUsleep(1000000);
}
#endif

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

// ---- mod list cache (game switching reuses the last scan instead of reading /data again) ----
std::mutex gModCacheMutex;
std::map<std::string, std::vector<ml::ModEntry>> gModCache;

void ClearModCache() {
    std::lock_guard<std::mutex> lock(gModCacheMutex);
    gModCache.clear();
}

std::vector<ml::ModEntry> ScanModsCached(const ml::Paths& paths, const std::string& titleId, bool refresh = false) {
    if (!refresh) {
        std::lock_guard<std::mutex> lock(gModCacheMutex);
        const auto it = gModCache.find(titleId);
        if (it != gModCache.end()) return it->second;
    }
    std::vector<ml::ModEntry> mods = ml::ScanMods(paths, titleId);
    {
        std::lock_guard<std::mutex> lock(gModCacheMutex);
        gModCache[titleId] = mods;
    }
    return mods;
}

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
        // Warm the mod cache for every game so switching games does not read /data.
        for (const auto& g : games) {
            if (ml::IsValidTitleId(g.titleId) || ml::IsGlobalTitleId(g.titleId)) {
                ScanModsCached(paths, g.titleId);
            }
        }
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
        gUpd.bgftStarted = false;
        gUpd.installed = false;
        gUpd.restart = false;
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
        bool installed = false;
        bool restart = false;
        if (ok) {
            LogMessage(LogLevel::Info, "Update downloaded and verified: %s", finalPath.c_str());
            // BGFT refuses an app PKG while the same app is installed (0x80990088), so install
            // the new PKG directly over the current app first. No Package Installer, no uninstall.
            std::string overMsg;
            if (InstallerInit() && InstallerOverwriteLocal(finalPath, kLoaderTitleId, overMsg)) {
                installed = true;
                LogMessage(LogLevel::Info, "Update installed in place (no reinstall): %s", finalPath.c_str());
                // Start the helper now: after this app closes, the helper opens the new version.
                sceKernelUsleep(1500000);
                std::string helperDetail;
                if (TryHelperLaunch(kLoaderTitleId, helperDetail)) {
                    restart = true;
                    LogMessage(LogLevel::Info, "Update: new version opens automatically");
                } else {
                    LogMessage(LogLevel::Warn, "Update: auto-open not available (%s)", helperDetail.c_str());
                }
            } else {
                LogMessage(LogLevel::Warn, "Update in-place install failed: %s; trying BGFT", overMsg.c_str());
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
        }
        std::lock_guard<std::mutex> lock(gUpdMutex);
        gUpd.downloading = false;
        gUpd.done = ok;
        gUpd.failed = !ok;
        gUpd.bgftStarted = bgftStarted;
        gUpd.installed = installed;
        gUpd.restart = restart;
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
    ui.updInstalled = gUpd.installed;
    ui.updPercent = gUpd.percent;
    ui.updVersion = gUpd.version;
    ui.updPkgName = gUpd.pkgName;
    ui.updMsg = gUpd.msg;
    static bool wasUpdOpen = false;
    const bool isUpdOpen = !ui.updDismissed && (gUpd.available || gUpd.downloading || gUpd.done || gUpd.failed);
    if (isUpdOpen && !wasUpdOpen) ui.tUpdateUs = anim::gNowUs;
    wasUpdOpen = isUpdOpen;
    std::lock_guard<std::mutex> syncLock(gSyncMutex);
    ui.syncing = gSync.running;
}

void SetStatus(Ui& ui, const std::string& msg, uint32_t color) {
    ui.status = msg;
    ui.statusColor = color;
    ui.tStatusUs = anim::gNowUs;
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
    ui.mods = ScanModsCached(ui.paths, ui.games[static_cast<size_t>(ui.gameSel)].titleId);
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
    ClearModCache();
    ui.games = ml::ScanGames(ui.paths);
    // Global [default] GoldHEN plugin entry (applies to every PS4 game launched on the console).
    ml::GameEntry globalEntry;
    globalEntry.titleId = "default";
    globalEntry.name = "All Games (FPS Unlocker)";
    globalEntry.version = "Global";
    const auto gmods = ScanModsCached(ui.paths, globalEntry.titleId);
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
    if (!ml::IsValidTitleId(titleId)) {
        outErr = "Invalid title ID";
        return false;
    }
#ifdef __ORBIS__
    const int modRc = static_cast<int>(
        sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE));
    if (modRc < 0) {
        LogMessage(LogLevel::Warn, "sceSysmoduleLoadModuleInternal(SYSTEM_SERVICE) -> 0x%08X",
                   static_cast<unsigned>(modRc));
    }

    const int32_t initRc = sceLncUtilInitialize();
    if (initRc < 0 && static_cast<uint32_t>(initRc) != 0x80940018u) {
        LogMessage(LogLevel::Warn, "sceLncUtilInitialize -> 0x%08X", static_cast<unsigned>(initRc));
    }

    int32_t userId = -1;
    if (sceUserServiceGetForegroundUser(&userId) < 0 || userId < 0) {
        if (sceUserServiceGetInitialUser(&userId) < 0 || userId < 0) {
            outErr = "No active PS4 user signed in";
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
    if (lncRc >= 0) {
        LogMessage(LogLevel::Info, "sceLncUtilLaunchApp(%s) -> 0x%08X",
                   titleId.c_str(), static_cast<unsigned>(lncRc));
        return true;
    }
    LogMessage(LogLevel::Warn, "sceLncUtilLaunchApp(%s) failed: 0x%08X",
               titleId.c_str(), static_cast<unsigned>(lncRc));

    using FnSysLaunch = int32_t (*)(const char*, const char**, LncAppParam*);
    auto sysLaunch = reinterpret_cast<FnSysLaunch>(&sceSystemServiceLaunchApp);
    const int32_t sysRc = sysLaunch(titleId.c_str(), nullptr, &param);
    if (sysRc >= 0) {
        LogMessage(LogLevel::Info, "sceSystemServiceLaunchApp(%s) -> 0x%08X",
                   titleId.c_str(), static_cast<unsigned>(sysRc));
        return true;
    }
    LogMessage(LogLevel::Warn, "sceSystemServiceLaunchApp(%s) failed: 0x%08X",
               titleId.c_str(), static_cast<unsigned>(sysRc));

    char buf[64];
    std::snprintf(buf, sizeof(buf), "Launch failed (0x%08X)", static_cast<unsigned>(lncRc));
    outErr = buf;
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
        ui.mods = ScanModsCached(ui.paths, tid, true);
        RebuildVisible(ui, keepId);
        UpdateGameCounts(ui);
        return;
    }

    if (want && !isGlobal) {
        // SmackdNotify.prx reads this at GTA start and shows the PS4 notification.
        WriteWholeFile(ui.paths.homeDir + "/notify.txt", cur.name + "\n" + cur.pluginName + "\n");
    }

    ui.mods = ScanModsCached(ui.paths, tid, true);
    RebuildVisible(ui, keepId);
    UpdateGameCounts(ui);

    ui.tToggleUs = anim::gNowUs;
    ui.toggleId = cur.id;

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

// ---- animated widget toolkit (time = seconds since app start) ----
void DrawGradStrip(const Pen& p, int x, int y, int w, int h, uint32_t colA, uint32_t colB, double t, bool flow) {
    const float phase = flow ? static_cast<float>(std::fmod(t * 0.10, 1.0)) : 0.f;
    p.Flow(x, y, w, h, colA, colB, phase);
}

void DrawSpinner(const Pen& p, int cx, int cy, int r, uint32_t col, double t) {
    const int n = 8;
    const int active = static_cast<int>(t * 9.0) % n;
    for (int i = 0; i < n; ++i) {
        const double ang = (static_cast<double>(i) / n) * 6.283185307179586;
        const int x = cx + static_cast<int>(std::cos(ang) * r) - 4;
        const int y = cy + static_cast<int>(std::sin(ang) * r) - 4;
        const float f = 1.f - (static_cast<float>((active - i + n) % n) / static_cast<float>(n));
        p.RR(x, y, 8, 8, 4, col, anim::A8(0.25f + 0.75f * f));
    }
}

void DrawBar(const Pen& p, int x, int y, int w, int h, int pct, uint32_t colA, uint32_t colB, double t) {
    p.RR(x, y, w, h, h / 2, pal::kBg2, 255);
    p.SR(x, y, w, h, h / 2, 1, pal::kBorder, 255);
    pct = std::clamp(pct, 0, 100);
    const int fillW = (w * pct) / 100;
    if (fillW > 6) {
        p.RRFlow(x + 2, y + 2, fillW - 4, h - 4, (h - 4) / 2, colA, colB,
                 static_cast<float>(std::fmod(t * 0.35, 1.0)));
    }
}

void DrawPanel(const Pen& p, int x, int y, int w, int h, int radius, uint32_t border) {
    // Cheap soft shadow: thin bands below and right of the panel (no full-size blended fill).
    p.RR(x + 12, y + h - 4, w - 16, 14, 7, 0x000000u, 80);
    p.RR(x + w - 4, y + 16, 12, h - 28, 6, 0x000000u, 55);
    p.RR(x, y, w, h, radius, pal::kBg1, 255);
    p.SR(x, y, w, h, radius, 1, border, 255);
    DrawGradStrip(p, x + 28, y, w - 56, 3, pal::kPink, pal::kBlue, anim::Now(), true);
}

// Rounded gradient pill button with a pulsing glow.
void DrawPillButton(const Pen& p, int x, int y, int w, int h, const std::string& label, uint32_t colA, uint32_t colB,
                    double t, bool enabled = true) {
    const int r = h / 2;
    const float pul = anim::Pulse(t, 2.4);
    if (enabled) {
        p.RR(x - 4, y - 4, w + 8, h + 8, r + 4, colA, anim::A8(0.14f + 0.20f * pul));
        p.RRGrad(x, y, w, h, r, colA, colB, 255);
        p.SR(x + 1, y + 1, w - 2, h - 2, r - 1, 1, 0xFFFFFFu, 60);
    } else {
        p.RR(x, y, w, h, r, pal::kBg2, 180);
        p.SR(x, y, w, h, r, 1, pal::kBorder, 255);
    }
    const uint32_t txt = enabled ? pal::kDarkText : pal::kMuted;
    const int lw = p.Tw(label, 18);
    p.Text(label, x + (w - lw) / 2, y + h / 2 + 7, 18, txt, w - 10);
}

// ON / OFF switch with a sliding knob.
void DrawToggle(const Pen& p, int pillX, int pillY, bool enabled) {
    const int w = 92, h = 38;
    if (enabled) {
        p.RRGrad(pillX, pillY, w, h, h / 2, pal::kOk, pal::kCyan, 255);
        p.SR(pillX + w - 34, pillY + 4, 30, 30, 15, 2, 0x000000u, 40);
        p.RR(pillX + w - 34, pillY + 4, 30, 30, 15, pal::kText, 255);
        p.Text("ON", pillX + 16, pillY + 25, 16, pal::kDarkText, 40);
    } else {
        p.RR(pillX, pillY, w, h, h / 2, pal::kBg2, 255);
        p.SR(pillX, pillY, w, h, h / 2, 1, pal::kBorder, 255);
        p.RR(pillX + 4, pillY + 4, 30, 30, 15, pal::kMuted, 255);
        p.Text("OFF", pillX + w - 12 - p.Tw("OFF", 16), pillY + 25, 16, pal::kSub, 44);
    }
}

void DrawModeBadge(const Pen& p, const std::string& mode, int xRight, int y, int h) {
    const char* label = ml::ModeLabel(mode);
    const int tw = p.Tw(label, 15);
    const int bw = tw + 22;
    const int bx = xRight - bw;
    p.RR(bx, y, bw, h, 8, ModeColor(mode), 255);
    p.Text(label, bx + 11, y + h - 10, 15, pal::kDarkText, bw);
}

void DrawModHeader(const Pen& p, const Ui& ui, double t) {
    DrawGradStrip(p, 0, 0, 1920, 6, pal::kPink, pal::kBlue, t, true);
    p.Rect(0, 6, 1920, 130, pal::kBg1, 255);
    p.Rect(0, 136, 1920, 1, pal::kBorder, 255);

    const float pul = anim::Pulse(t, 3.0);
    p.RR(42, 26, 88, 88, 26, pal::kPink, anim::A8(0.10f + 0.16f * pul));
    p.RRGrad(48, 32, 76, 76, 20, pal::kPink, pal::kBlue, 255);
    p.SR(49, 33, 74, 74, 19, 1, 0xFFFFFFu, 60);
    p.Text("S", 48 + 20, 32 + 52, 42, pal::kDarkText, 60);

    p.Text("#GetSmackd Mods", 150, 74, 42, pal::kText, 1000);
    p.Text(std::string("#Get Smackd  ·  GitHub Auto-Sync Mod Manager  ·  v") + kAppVersion, 150, 108, 20, pal::kCyan,
           1000);

    const std::string right = "FW " + ui.firmware + "  ·  " + ui.paths.goldhenDir;
    const int w = p.Tw(right, 19);
    p.Text(right, 1856 - w, 64, 19, pal::kSub, 1000);
    const std::string right2 = "Copy mods to /data/SmackdModLoader/mods/<TITLEID>/";
    const int w2 = p.Tw(right2, 16);
    p.Text(right2, 1856 - w2, 90, 16, pal::kMuted, 1000);

    const uint32_t col = ui.syncing ? pal::kCyan : pal::kOk;
    const std::string chip = ui.syncing ? std::string("SYNCING MODS") : std::string("AUTO-SYNC ON");
    const int cw = p.Tw(chip, 15);
    const int bw = cw + 46;
    const int bx = 1856 - bw;
    p.RR(bx, 102, bw, 30, 15, col, 40);
    p.SR(bx, 102, bw, 30, 15, 1, col, 190);
    if (ui.syncing) DrawSpinner(p, bx + 18, 117, 9, col, t);
    else p.RR(bx + 13, 112, 10, 10, 5, col, anim::A8(0.35f + 0.65f * pul));
    p.Text(chip, bx + 31, 123, 15, col, cw + 10);
}

void DrawControlsBox(const Pen& p, Canvas& c, const Ui& ui, double t) {
    if (ui.visible.empty()) return;
    if (ui.modSel < 0 || ui.modSel >= static_cast<int>(ui.visible.size())) return;
    const ml::ModEntry& m = ui.mods[static_cast<size_t>(ui.visible[static_cast<size_t>(ui.modSel)])];

    const int x = kControlsX;
    const int y = kControlsY;
    p.RR(x, y, kControlsW, kControlsH, 12, pal::kCard, 255);
    if (m.enabled) {
        const float pul = anim::Pulse(t, 2.2);
        p.SR(x, y, kControlsW, kControlsH, 12, 2, pal::kOk, anim::A8(0.35f + 0.45f * pul));
        p.RR(x + 2, y + 10, 5, kControlsH - 20, 2, pal::kOk, 255);
    } else {
        p.SR(x, y, kControlsW, kControlsH, 12, 1, pal::kBorder, 255);
    }

    const int tx = x + 22;
    const int tw = kControlsW - 44;
    const std::string hdr = "CONTROLS  ·  " + m.name + (m.enabled ? "  ·  ON" : "  ·  OFF");
    p.Text(hdr, tx, y + 26, 18, m.enabled ? pal::kOk : pal::kPinkSoft, tw);
    p.Rect(tx, y + 38, tw, 1, pal::kBorder, 200);

    if (m.openKey.empty()) {
        p.Text("OPEN: not listed for this menu", tx, y + 65, 20, pal::kCyan, tw);
    } else {
        const std::string op = "OPEN";
        const int ow = p.Tw(op, 13);
        p.RR(tx, y + 45, ow + 20, 24, 12, pal::kCyan, 46);
        p.SR(tx, y + 45, ow + 20, 24, 12, 1, pal::kCyan, 200);
        p.Text(op, tx + 10, y + 62, 13, pal::kCyan, ow + 8);
        p.Text(m.openKey, tx + ow + 34, y + 65, 22, pal::kCyan, tw - ow - 34);
    }

    std::vector<std::string> lines = WrapLines(c, m.controls, tw, 17, kControlsMaxLines);
    if (lines.empty()) {
        lines.push_back("No controls listed for this menu. Add a controls.txt in its folder.");
    }
    for (size_t i = 0; i < lines.size(); ++i) {
        p.Text(lines[i], tx, y + 93 + static_cast<int>(i) * 24, 17, pal::kText, tw);
    }
}

void DrawUpdateModal(Canvas& c, const Ui& ui) {
    const double t = anim::Now();
    const float enter = anim::EaseOut(anim::Clamp01(static_cast<float>(anim::Since(ui.tUpdateUs) / 0.28)));
    Pen bg{c, 0, anim::A8(anim::Clamp01(static_cast<float>(anim::Since(ui.tUpdateUs) / 0.20)))};
    bg.Rect(0, 0, 1920, 1080, pal::kBg0, 240);
    Pen p{c, static_cast<int>((1.f - enter) * 24.f), anim::A8(0.1f + 0.9f * enter)};

    const int x = 440;
    const int y = 300;
    const int w = 1040;
    const int h = 440;
    uint32_t accent = pal::kPink;
    if (ui.updFailed) accent = pal::kErr;
    else if (ui.updDone) accent = pal::kOk;
    else if (ui.updDownloading) accent = pal::kCyan;

    p.RR(x + 8, y + 14, w, h, 24, 0x000000u, 130);
    p.RR(x, y, w, h, 24, pal::kBg1, 255);
    p.SR(x, y, w, h, 24, 2, accent, 255);
    DrawGradStrip(p, x + 40, y, w - 80, 4, accent, pal::kBlue, t, true);

    const int tx = x + 48;
    const int tw = w - 96;
    int ty = y + 82;
    const uint8_t hintA = anim::A8(0.55f + 0.45f * anim::Pulse(t, 1.8));

    if (ui.updDownloading) {
        DrawSpinner(p, tx + 14, ty - 10, 14, pal::kCyan, t);
        p.Text("DOWNLOADING UPDATE  ·  v" + ui.updVersion, tx + 44, ty, 32, pal::kCyan, tw - 44);
        ty += 60;
        p.Text("Progress: " + std::to_string(ui.updPercent) + "%", tx, ty, 24, pal::kText, tw);
        ty += 30;
        DrawBar(p, tx, ty, tw, 28, ui.updPercent, pal::kPink, pal::kBlue, t);
        ty += 62;
        p.Text("Keep the app open. The new PKG goes to /data/pkg/.", tx, ty, 20, pal::kSub, tw);
    } else if (ui.updDone) {
        if (ui.updInstalled) {
            p.Text("UPDATE INSTALLED  ·  v" + ui.updVersion, tx, ty, 32, pal::kOk, tw);
            ty += 62;
            p.Text("The new version is already on this PS4. No Package Installer.", tx, ty, 23, pal::kText, tw);
            ty += 44;
            p.Text("Close the app and open #GetSmackd Mods again to use it.", tx, ty, 20, pal::kSub, tw);
            ty += 36;
            p.Text("Your mods and settings stay on the console.", tx, ty, 20, pal::kSub, tw);
            p.Text("Cross: Close app now", tx, y + h - 38, 22, pal::kCyan, tw, hintA);
        } else if (ui.updBgftStarted) {
            p.Text("UPDATE INSTALLING  ·  v" + ui.updVersion, tx, ty, 32, pal::kOk, tw);
            ty += 62;
            p.Text("Queued directly in PS4 Notifications / Downloads.", tx, ty, 23, pal::kText, tw);
            ty += 44;
            p.Text("Saved to: /user/data/pkg/" + ui.updPkgName, tx, ty, 19, pal::kSub, tw);
            ty += 40;
            p.Text("Wait for the PS4 install popup, then relaunch #GetSmackd Mods.", tx, ty, 20, pal::kSub, tw);
            p.Text("Cross: Close app now", tx, y + h - 38, 22, pal::kCyan, tw, hintA);
        } else {
            p.Text("UPDATE DOWNLOADED  ·  v" + ui.updVersion, tx, ty, 32, pal::kOk, tw);
            ty += 62;
            p.Text("Saved to: /data/pkg/" + ui.updPkgName, tx, ty, 22, pal::kText, tw);
            ty += 44;
            p.Text("Now open GoldHEN > Debug Settings > Package Installer.", tx, ty, 23, pal::kText, tw);
            ty += 40;
            p.Text("Set Package Source to Hdd [hdd:/data/pkg/] and install it.", tx, ty, 20, pal::kSub, tw);
            ty += 36;
            p.Text("Then start #GetSmackd Mods again.", tx, ty, 20, pal::kSub, tw);
            p.Text("Cross: Close app now", tx, y + h - 38, 22, pal::kCyan, tw, hintA);
        }
    } else if (ui.updFailed) {
        p.Text("UPDATE FAILED", tx, ty, 32, pal::kErr, tw);
        ty += 62;
        const auto lines = WrapLines(c, ui.updMsg.empty() ? std::string("Something went wrong.") : ui.updMsg, tw, 22, 2);
        for (const auto& l : lines) {
            p.Text(l, tx, ty, 22, pal::kText, tw);
            ty += 32;
        }
        p.Text("Cross: Retry     Options: Exit app", tx, y + h - 38, 22, pal::kCyan, tw, hintA);
    } else if (ui.updAvailable) {
        p.Text("UPDATE REQUIRED  ·  v" + ui.updVersion, tx, ty, 32, pal::kPinkSoft, tw);
        ty += 62;
        p.Text("A new version of #GetSmackd Mods is required.", tx, ty, 24, pal::kText, tw);
        ty += 44;
        p.Text(std::string("Current version: v") + kAppVersion, tx, ty, 21, pal::kSub, tw);
        ty += 38;
        p.Text("Old versions stop working when a new version is out.", tx, ty, 19, pal::kMuted, tw);
        p.Text("Cross: Update now", tx, y + h - 38, 23, pal::kCyan, tw, hintA);
    }
}

void DrawUnbanModal(Canvas& c, const Ui& ui) {
    const double t = anim::Now();
    const float enter = anim::EaseOut(anim::Clamp01(static_cast<float>(anim::Since(ui.tModalUs) / 0.28)));
    Pen bg{c, 0, anim::A8(anim::Clamp01(static_cast<float>(anim::Since(ui.tModalUs) / 0.20)))};
    bg.Rect(0, 0, 1920, 1080, pal::kBg0, 242);
    Pen p{c, static_cast<int>((1.f - enter) * 24.f), anim::A8(0.1f + 0.9f * enter)};

    const int x = 360;
    const int y = 250;
    const int w = 1200;
    const int h = 540;
    const uint32_t accent = ui.unbanModalOk ? pal::kOk : pal::kErr;
    p.RR(x + 8, y + 14, w, h, 26, 0x000000u, 130);
    p.RR(x, y, w, h, 26, pal::kBg1, 255);
    p.SR(x, y, w, h, 26, 2, accent, 255);
    DrawGradStrip(p, x + 40, y, w - 80, 4, accent, ui.unbanModalOk ? pal::kCyan : pal::kPink, t, true);

    const int tx = x + 56;
    const int tw = w - 112;
    const std::string glyph = ui.unbanModalOk ? "OK" : "!";
    p.RR(tx, y + 56, 64, 64, 18, accent, 42);
    p.SR(tx, y + 56, 64, 64, 18, 2, accent, 200);
    p.Text(glyph, tx + (64 - p.Tw(glyph, 28)) / 2, y + 56 + 42, 28, accent, 64);

    int ty = y + 98;
    if (ui.unbanModalOk) {
        p.Text("BOOM Unbanned!  ·  Fortnite HWID Clean", tx + 88, ty, 34, pal::kOk, tw - 88);
        ty += 62;
        const std::vector<std::string> msgLines = WrapLines(
            c,
            "You Have Been Un HWID Banned. Please Make A New Playstation Account "
            "(dont worry activate you psn account as primary playstation and your new account will have PS Plus ! <3",
            tw, 24, 5);
        for (const auto& line : msgLines) {
            p.Text(line, tx, ty, 24, pal::kText, tw);
            ty += 38;
        }
        ty += 18;
        const std::vector<std::string> detLines = WrapLines(c, ui.unbanDetails, tw, 18, 3);
        for (const auto& line : detLines) {
            p.Text(line, tx, ty, 18, pal::kSub, tw);
            ty += 28;
        }
    } else {
        p.Text("FORTNITE UNBAN FAILED", tx + 88, ty, 34, pal::kErr, tw - 88);
        ty += 68;
        const std::vector<std::string> errLines = WrapLines(
            c, ui.unbanDetails.empty() ? std::string("Could not delete download0 files.") : ui.unbanDetails,
            tw, 22, 4);
        for (const auto& line : errLines) {
            p.Text(line, tx, ty, 22, pal::kText, tw);
            ty += 34;
        }
    }
    p.Text("Cross or Circle: Close", tx, y + h - 40, 22, pal::kCyan, tw,
           anim::A8(0.55f + 0.45f * anim::Pulse(t, 1.8)));
}

void DrawUi(Canvas& c, const Ui& ui) {
    const double t = anim::Now();
    c.Clear(pal::kBg0);
    const float enter = anim::EaseOut(anim::Clamp01(static_cast<float>(t / 0.45)));
    Pen p{c, static_cast<int>((1.f - enter) * 26.f), anim::A8(0.2f + 0.8f * enter)};
    DrawModHeader(p, ui, t);

    // ---------- left panel: installed games ----------
    DrawPanel(p, kLeftX, kPanelTop, kLeftW, kPanelH, 16, pal::kBorder);
    {
        p.Text("INSTALLED GAMES", kLeftX + 28, kPanelTop + 44, 20, pal::kPinkSoft, kLeftW - 140);
        const std::string cnt = std::to_string(ui.games.size());
        const int cw = p.Tw(cnt, 15);
        const int px = kLeftX + kLeftW - 28 - cw - 24;
        p.RR(px, kPanelTop + 22, cw + 24, 28, 14, pal::kPink, 44);
        p.SR(px, kPanelTop + 22, cw + 24, 28, 14, 1, pal::kPink, 190);
        p.Text(cnt, px + 12, kPanelTop + 42, 15, pal::kPinkSoft, cw + 8);
        p.Rect(kLeftX + 24, kPanelTop + 60, kLeftW - 48, 1, pal::kBorder, 200);
    }

    if (ui.games.empty()) {
        p.Text("No games found.", kLeftX + 32, kPanelTop + 132, 26, pal::kText, kLeftW - 64);
        p.Text("Check that /user/appmeta is readable.", kLeftX + 32, kPanelTop + 170, 18, pal::kSub, kLeftW - 64);
        p.Text("Run this app with GoldHEN active.", kLeftX + 32, kPanelTop + 200, 18, pal::kSub, kLeftW - 64);
    } else {
        const int n = static_cast<int>(ui.games.size());
        const int start = std::clamp(ui.gameScroll, 0, std::max(0, n - kLeftVisible));
        const int hx = kLeftX + 16;
        const int hw = kLeftW - 32;

        // Selection highlight slides to the selected row.
        const float targetY = static_cast<float>(kLeftRowStart + (ui.gameSel - start) * kLeftRowH);
        static float leftY = -1.f;
        static uint64_t leftLastUs = 0;
        const float ldt = std::clamp(static_cast<float>(anim::gNowUs > leftLastUs ? (anim::gNowUs - leftLastUs) / 1000000.0 : 0.0), 0.f, 0.05f);
        leftLastUs = anim::gNowUs;
        if (leftY < 0.f || std::fabs(leftY - targetY) > kLeftRowH * 3.f) leftY = targetY;
        leftY += (targetY - leftY) * (1.f - std::exp(-16.f * ldt));
        const int hy = static_cast<int>(leftY);
        p.RR(hx, hy, hw, kLeftRowBoxH, 12, pal::kCard, 255);
        p.SR(hx, hy, hw, kLeftRowBoxH, 12, 1, pal::kBorder, 255);
        if (!ui.focusMods) {
            const float pul = anim::Pulse(t, 2.0);
            p.RR(hx + 2, hy + 10, 5, kLeftRowBoxH - 20, 2, pal::kPink, 255);
            p.SR(hx, hy, hw, kLeftRowBoxH, 12, 2, pal::kPink, anim::A8(0.55f + 0.45f * pul));
        }

        for (int row = 0; row < kLeftVisible; ++row) {
            const int idx = start + row;
            if (idx >= n) break;
            const ml::GameEntry& g = ui.games[static_cast<size_t>(idx)];
            const int y = kLeftRowStart + row * kLeftRowH;
            const bool sel = (idx == ui.gameSel);

            int nameW = hw - 44;
            if (g.enabledCount > 0) {
                const std::string on = std::to_string(g.enabledCount) + " ON";
                const int ow = p.Tw(on, 14);
                const int pw = ow + 22;
                const int px = hx + hw - 14 - pw;
                const int py = y + 12;
                if (sel) {
                    p.RR(px, py, pw, 26, 13, pal::kOk, 46);
                    p.SR(px, py, pw, 26, 13, 1, pal::kOk, 200);
                    p.Text(on, px + 11, py + 18, 14, pal::kOk, pw);
                } else {
                    p.RR(px, py, pw, 26, 13, pal::kBg2, 255);
                    p.SR(px, py, pw, 26, 13, 1, pal::kBorder, 255);
                    p.Text(on, px + 11, py + 18, 14, pal::kMuted, pw);
                }
                nameW = px - (hx + 24) - 10;
                p.Text(g.name, hx + 24, y + 33, 24, sel ? pal::kText : pal::kSub, std::max(80, nameW));
            } else {
                p.Text(g.name, hx + 24, y + 33, 24, sel ? pal::kText : pal::kSub, nameW);
            }

            std::string meta = g.titleId + "  ·  v" + (g.version.empty() ? std::string("?") : g.version) +
                               "  ·  " + std::to_string(g.modCount) + (g.modCount == 1 ? " mod" : " mods");
            p.Text(meta, hx + 24, y + 58, 16, sel ? pal::kSub : pal::kMuted, hw - 40);
        }

        if (n > kLeftVisible) {
            const int trackX = kLeftX + kLeftW - 14;
            const int trackY = kLeftRowStart;
            const int trackH = kLeftVisible * kLeftRowH - 10;
            p.RR(trackX, trackY, 4, trackH, 2, pal::kBg2, 255);
            const int thumbH = std::max(24, (trackH * kLeftVisible) / n);
            const int thumbY = trackY + ((trackH - thumbH) * ui.gameScroll) / std::max(1, n - kLeftVisible);
            p.RR(trackX, thumbY, 4, thumbH, 2, pal::kPink, 255);
        }
    }

    // ---------- right panel: mods for the selected game ----------
    DrawPanel(p, kRightX, kPanelTop, kRightW, kPanelH, 16, pal::kBorder);

    if (!ui.games.empty()) {
        const ml::GameEntry& g = ui.games[static_cast<size_t>(ui.gameSel)];
        const bool isFortnite = ml::IsFortniteTitleId(g.titleId);
        const int headerMaxW = isFortnite ? (kRightW - 330) : (kRightW - 56);
        p.Text(g.name, kRightX + 28, kPanelTop + 46, 30, pal::kText, headerMaxW);

        const std::string ver = g.version.empty() ? std::string("?") : g.version;
        std::string meta = g.titleId + "  ·  version " + ver + "  ·  " +
                           std::to_string(ui.mods.size()) + (ui.mods.size() == 1 ? " mod" : " mods");
        if (g.enabledCount > 0) meta += "  ·  " + std::to_string(g.enabledCount) + " on";
        p.Text(meta, kRightX + 28, kPanelTop + 76, 17, pal::kSub, headerMaxW);

        if (isFortnite) {
            const int btnW = 250;
            const int btnH = 44;
            const int btnX = kRightX + kRightW - 28 - btnW;
            const int btnY = kPanelTop + 20;
            DrawPillButton(p, btnX, btnY, btnW, btnH, "R2  HWID UNBAN", pal::kPink, pal::kPurple, t, true);
        }

        // Filter tabs: ALL / STORY ONLY / ONLINE / TOOLS
        int tabX = kRightX + 28;
        const int tabY = kPanelTop + 94;
        const int tabH = 40;
        for (int i = 0; i < ml::kModFilterCount; ++i) {
            const ml::ModFilter f = kFilters[i];
            const std::string label = std::string(FilterLabel(f)) + "  " + std::to_string(FilterCount(ui, f));
            const int tw = p.Tw(label, 17);
            const int w = tw + 30;
            const bool active = (ui.filter == f);
            const uint32_t accent = (f == ml::ModFilter::Online) ? pal::kBlue : pal::kPink;
            if (active) {
                const float pul = anim::Pulse(t, 2.2);
                const uint32_t accentB = (f == ml::ModFilter::Online) ? pal::kCyan : pal::kPurple;
                p.RR(tabX - 4, tabY - 4, w + 8, tabH + 8, 13, accent, anim::A8(0.12f + 0.18f * pul));
                p.RRGrad(tabX, tabY, w, tabH, 10, accent, accentB, 255);
                p.SR(tabX + 1, tabY + 1, w - 2, tabH - 2, 9, 1, 0xFFFFFFu, 55);
                p.Text(label, tabX + 15, tabY + 27, 17, pal::kDarkText, w);
            } else {
                p.RR(tabX, tabY, w, tabH, 10, pal::kCard, 255);
                p.SR(tabX, tabY, w, tabH, 10, 1, pal::kBorder, 255);
                p.Text(label, tabX + 15, tabY + 27, 17, pal::kSub, w);
            }
            tabX += w + 10;
        }
        {
            const char* hint = "L1 / R1: Filter";
            const int hw = p.Tw(hint, 15);
            p.Text(hint, kRightX + kRightW - 28 - hw, tabY + 26, 15, pal::kMuted, 200);
        }

        if (ui.mods.empty()) {
            const int x = kRightX + 36;
            int y = kPanelTop + 178;
            p.Text("No mods for this game yet.", x, y, 28, pal::kText, kRightW - 72);
            y += 40;
            p.Text("Put each menu here (FTP or file manager):", x, y, 20, pal::kSub, kRightW - 72);
            y += 34;
            const std::string folder = ui.paths.modsDir + "/" + g.titleId + "/";
            p.Text(folder, x, y, 23, pal::kPinkSoft, kRightW - 72);
            y += 48;
            p.Text("Mod folder layout:", x, y, 20, pal::kSub, kRightW - 72);
            y += 30;
            p.Text("<ModName>/", x + 14, y, 20, pal::kText, kRightW - 90);
            y += 30;
            p.Text("<menu>.sprx or .prx   the menu plugin (one plugin file in the folder)", x + 44, y, 18, pal::kMuted, kRightW - 120);
            y += 28;
            p.Text("data/                 optional folder copied into /data/ (for example data/Crystalis/...)", x + 44, y, 18, pal::kMuted, kRightW - 120);
            y += 28;
            p.Text("version.txt           optional menu version, for example 1.57", x + 44, y, 18, pal::kMuted, kRightW - 120);
            y += 28;
            p.Text("meta.ini              name, version, mode (story / online / both / tool), desc, open", x + 44, y, 18, pal::kMuted, kRightW - 120);
            y += 28;
            p.Text("controls.txt          optional controls shown in the CONTROLS panel when you select the mod", x + 44, y, 18, pal::kMuted, kRightW - 120);
            y += 36;
            p.Text("You can also put a single .sprx or .prx file straight into that folder.", x, y, 18, pal::kSub, kRightW - 72);
            y += 36;
            p.Text("Then press Triangle to refresh, select the mod and press Cross to turn it on.", x, y, 20, pal::kCyan, kRightW - 72);
        } else if (ui.visible.empty()) {
            const int x = kRightX + 36;
            int y = kPanelTop + 190;
            p.Text("No mods in this filter.", x, y, 28, pal::kText, kRightW - 72);
            y += 42;
            p.Text("Press L1 or R1 to change the filter tab.", x, y, 20, pal::kSub, kRightW - 72);
        } else {
            const int n = static_cast<int>(ui.visible.size());
            const int start = std::clamp(ui.modScroll, 0, std::max(0, n - kRightVisible));
            const int hx = kRightX + 16;
            const int hw = kRightW - 32;

            // Selection highlight slides to the selected mod row.
            const float targetY = static_cast<float>(kRightRowStart + (ui.modSel - start) * kRightRowH);
            static float rightY = -1.f;
            static uint64_t rightLastUs = 0;
            const float rdt = std::clamp(static_cast<float>(anim::gNowUs > rightLastUs ? (anim::gNowUs - rightLastUs) / 1000000.0 : 0.0), 0.f, 0.05f);
            rightLastUs = anim::gNowUs;
            if (rightY < 0.f || std::fabs(rightY - targetY) > kRightRowH * 3.f) rightY = targetY;
            rightY += (targetY - rightY) * (1.f - std::exp(-16.f * rdt));
            const int hy = static_cast<int>(rightY);
            p.RR(hx, hy, hw, kRightRowBoxH, 12, pal::kCard, 255);
            p.SR(hx, hy, hw, kRightRowBoxH, 12, 1, pal::kBorder, 255);
            if (ui.focusMods) {
                const float pul = anim::Pulse(t, 2.0);
                p.RR(hx + 2, hy + 10, 5, kRightRowBoxH - 20, 2, pal::kPink, 255);
                p.SR(hx, hy, hw, kRightRowBoxH, 12, 2, pal::kPink, anim::A8(0.55f + 0.45f * pul));
            }

            for (int row = 0; row < kRightVisible; ++row) {
                const int vpos = start + row;
                if (vpos >= n) break;
                const ml::ModEntry& m = ui.mods[static_cast<size_t>(ui.visible[static_cast<size_t>(vpos)])];
                const int y = kRightRowStart + row * kRightRowH;
                const bool sel = (vpos == ui.modSel);

                // Flash ring after the ON / OFF switch changes.
                if (!ui.toggleId.empty() && m.id == ui.toggleId && ui.tToggleUs != 0) {
                    const double dtg = anim::Since(ui.tToggleUs);
                    if (dtg < 0.7) {
                        const float f = static_cast<float>(1.0 - dtg / 0.7);
                        p.SR(hx, y, hw, kRightRowBoxH, 12, 3, m.enabled ? pal::kOk : pal::kWarn, anim::A8(f * 0.85f));
                    }
                }

                // ON / OFF switch
                const int pillW = 92;
                const int pillX = kRightX + kRightW - 36 - pillW;
                const int pillY = y + 18;
                DrawToggle(p, pillX, pillY, m.enabled);

                // Mode badge just left of the switch.
                DrawModeBadge(p, m.mode, pillX - 10, pillY + 2, 34);

                const int contentX = kRightX + 38;
                const int badgeW = p.Tw(ml::ModeLabel(m.mode), 15) + 22;
                const int nameMax = (pillX - 10 - badgeW) - contentX - 12;
                p.Text(m.name, contentX, y + 36, 24, sel ? pal::kText : pal::kSub, std::max(80, nameMax));

                std::string sub = m.pluginName;
                if (!m.version.empty()) sub += "  ·  v" + m.version;
                if (!m.openKey.empty()) sub += "  ·  Open: " + m.openKey;
                if (m.hasData) sub += "  ·  data";
                p.Text(sub, contentX, y + 60, 16, pal::kMuted, kRightX + kRightW - 38 - contentX);

                if (!m.desc.empty()) {
                    p.Text(m.desc, contentX, y + 82, 16, sel ? pal::kSub : pal::kMuted,
                           kRightX + kRightW - 38 - contentX);
                }
            }

            if (n > kRightVisible) {
                const int trackX = kRightX + kRightW - 14;
                const int trackY = kRightRowStart;
                const int trackH = kRightVisible * kRightRowH - 10;
                p.RR(trackX, trackY, 4, trackH, 2, pal::kBg2, 255);
                const int thumbH = std::max(24, (trackH * kRightVisible) / n);
                const int thumbY = trackY + ((trackH - thumbH) * ui.modScroll) / std::max(1, n - kRightVisible);
                p.RR(trackX, thumbY, 4, thumbH, 2, pal::kBlue, 255);
            }

            DrawControlsBox(p, c, ui, t);

            p.Text("Cross: ON / OFF (other menus turn OFF).  Fully close the game and start it again.",
                   kRightX + 28, kPanelTop + 802, 16, pal::kMuted, kRightW - 56);
        }
    } else {
        p.Text("Select a game on the left to see its mods.", kRightX + 36, kPanelTop + 150, 24, pal::kSub, kRightW - 72);
    }

    // ---------- animated status toast ----------
    if (!ui.status.empty()) {
        const float a = anim::EaseOut(anim::Clamp01(static_cast<float>(anim::Since(ui.tStatusUs) / 0.25)));
        Pen sp{c, static_cast<int>((1.f - a) * 16.f), anim::A8(0.25f + 0.75f * a)};
        sp.RR(48, 946, 1824, 52, 14, pal::kBg2, 255);
        sp.SR(48, 946, 1824, 52, 14, 1, pal::kBorder, 255);
        sp.RR(58, 956, 6, 32, 3, ui.statusColor, 255);
        sp.Text(ui.status, 82, 979, 20, ui.statusColor, 1760);
    }

    Pen f{c, 0, 255};
    f.Rect(48, 1012, 1824, 1, pal::kBorder, 255);
    const bool isFortniteFooter = !ui.games.empty() && ml::IsFortniteTitleId(ui.games[static_cast<size_t>(ui.gameSel)].titleId);
    const std::string footerText = std::string("D-pad: Move   Cross: Open / Toggle   Square: Start game   Triangle: Refresh   L1 / R1: Filter") +
                                   (isFortniteFooter ? "   R2: HWID Unban" : "") + "   Circle: Back / Exit";
    f.Text(footerText, 64, 1046, 18, pal::kMuted, 1800);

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
        // An update is required: the popup cannot be skipped. Options exits the app.
        if (button == PadButton::Options) return false;
        if (ui.updDownloading) return true;
        if (button == PadButton::Cross) {
            if (ui.updDone) return false; // close the app so the new version starts next time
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
        ui.tModalUs = anim::gNowUs;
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
            // In-place update finished and the helper is ready: close now so it opens the new version.
            bool restart = false;
            {
                std::lock_guard<std::mutex> lock(gUpdMutex);
                restart = gUpd.restart;
                gUpd.restart = false;
            }
            if (restart) {
                SetStatus(ui, "Update installed. Opening the new version...", pal::kOk);
                DrawUi(canvas, ui);
                display.PresentPixels(canvas.Pixels());
                CloseLoaderForLaunch();
            }
        }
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
        anim::gNowUs = now;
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
    smkd::LogMessage(smkd::LogLevel::Info, "#GetSmackd Mods v01.35 starting");

    smkd::SystemAssets assets;
    smkd::PreloadAppAssets("/app0", assets);
#ifdef __ORBIS__
    PreloadBundledData();
    // The relaunch helper ELF must be read now: after the sandbox escape /app0 is not reachable.
    if (ReadWholeFile("/app0/assets/relaunch.elf", gHelperElf) && gHelperElf.size() > 64) {
        LogMessage(LogLevel::Info, "Relaunch helper loaded (%zu bytes)", gHelperElf.size());
    } else {
        gHelperElf.clear();
        LogMessage(LogLevel::Warn, "Relaunch helper missing from the package");
    }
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
