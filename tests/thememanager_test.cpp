// tests/thememanager_test.cpp
// Host test / SmackdThemes presets, serialization, profiles, plugins.ini preservation & crash logs / Linux CI
#include "theme_config.hpp"
#include "update.hpp"
#include "system.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace {

using namespace smkd;
using namespace smkd::tm;

int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                        \
        }                                                                        \
    } while (0)

ThemePaths MakeTempPaths(const std::string& root) {
    ThemePaths p;
    p.themeDir    = root + "/user/data/SmackdThemes";
    p.logsDir     = p.themeDir + "/logs";
    p.profilesDir = p.themeDir + "/profiles";
    p.cfgPath     = p.themeDir + "/theme.cfg";
    p.queuePath   = p.themeDir + "/notify_queue.bin";
    p.alivePath   = p.themeDir + "/shell_alive.txt";
    p.togglePath  = p.themeDir + "/toggle_guide.txt";
    p.pluginsDir  = root + "/user/data/GoldHEN/plugins";
    p.pluginsIni  = root + "/data/GoldHEN/plugins.ini";
    p.usbExport   = root + "/mnt/usb0/SmackdThemes_DebugLog.txt";
    p.localExport = p.themeDir + "/SmackdThemes_DebugLog.txt";
    p.appRoot     = root + "/app0";
    EnsureDirectoryTree(p.themeDir);
    EnsureDirectoryTree(p.logsDir);
    EnsureDirectoryTree(p.profilesDir);
    EnsureDirectoryTree(p.pluginsDir);
    EnsureDirectoryTree(root + "/data/GoldHEN");
    EnsureDirectoryTree(root + "/mnt/usb0");
    EnsureDirectoryTree(p.appRoot + "/assets");
    return p;
}

void TestPresetsAndRoundTrip(const ThemePaths& paths) {
    const auto& presets = GetBuiltInPresets();
    CHECK(presets.size() == 6);

    uint32_t lastRev = 0;
    for (size_t i = 0; i < presets.size(); ++i) {
        ThemeConfig orig = MakePreset(static_cast<int>(i));
        CHECK(orig.presetName == presets[i].name);

        std::string err;
        CHECK(SaveThemeConfig(paths, orig, err));
        CHECK(orig.revision > lastRev);
        lastRev = orig.revision;

        ThemeConfig loaded;
        CHECK(LoadThemeConfig(paths, loaded));
        CHECK(loaded.presetName == orig.presetName);
        CHECK(loaded.notifStyle == orig.notifStyle);
        CHECK(loaded.notifPos == orig.notifPos);
        CHECK(loaded.notifBg == orig.notifBg);
        CHECK(loaded.notifAccent == orig.notifAccent);
        CHECK(loaded.barMode == orig.barMode);
        CHECK(loaded.guideMode == orig.guideMode);
        CHECK(loaded.frameMode == orig.frameMode);
        CHECK(loaded.dashCard == orig.dashCard);
        CHECK(loaded.dashBg == orig.dashBg);
        CHECK(loaded.dashAccent == orig.dashAccent);
        CHECK(loaded.x360Style == orig.x360Style);
        CHECK(loaded.stealthServer == orig.stealthServer);
        CHECK(loaded.gamertag == orig.gamertag);
        CHECK(loaded.gamerscore == orig.gamerscore);
        CHECK(loaded.barLeft == orig.barLeft);
        CHECK(loaded.guideTitle == orig.guideTitle);
    }

    // Bounds clamping
    ThemeConfig bad;
    bad.notifStyle = 999;
    bad.notifPos = -5;
    bad.notifDurMs = 50;
    bad.notifW = 50000;
    bad.tintOpacity = 5.0f;
    ClampThemeConfig(bad);
    CHECK(bad.notifStyle == 3);
    CHECK(bad.notifPos == 0);
    CHECK(bad.notifDurMs == 1500);
    CHECK(bad.notifW == 1100);
    CHECK(bad.tintOpacity <= 0.451f);
}

void TestProfiles(const ThemePaths& paths) {
    ThemeConfig cfg = MakePreset(1); // Teapot Live Stealth
    cfg.barLeft = "MY STEALTH SERVER";
    std::string err;
    CHECK(SaveProfile(paths, "Stealth Custom!", cfg, err));

    auto list = ListProfiles(paths);
    CHECK(list.size() == 1);
    CHECK(list[0] == "Stealth Custom");

    ThemeConfig loaded;
    CHECK(LoadProfile(paths, "Stealth Custom", loaded, err));
    CHECK(loaded.barLeft == "MY STEALTH SERVER");
    CHECK(loaded.notifStyle == SMKD_NOTIF_STEALTH_BAR);

    CHECK(DeleteProfile(paths, "Stealth Custom"));
    CHECK(ListProfiles(paths).empty());
}

void TestPluginsIniPreservation(const ThemePaths& paths) {
    // Seed existing user plugins.ini with [default] and [CUSA00419]
    const std::string seed =
        "; User mods\n"
        "[default]\n"
        "/data/GoldHEN/plugins/SmackdFPSUnlock.prx\n"
        "\n"
        "[CUSA00419]\n"
        "/data/GoldHEN/plugins/GetSmackd.prx\n";
    CHECK(WriteWholeFile(paths.pluginsIni, seed));
    CHECK(WriteWholeFile(paths.appRoot + "/assets/" + SMKD_HOOK_PRX_NAME, "DUMMY_PRX"));
    CHECK(WriteWholeFile(paths.appRoot + "/assets/" + SMKD_SHELL_PRX_NAME, "DUMMY_SHELL"));

    std::string err;
    CHECK(!IsDefaultHookEnabled(paths));
    CHECK(SetDefaultHookEnabled(paths, true, err));
    CHECK(IsDefaultHookEnabled(paths));

    std::string afterOn;
    CHECK(ReadWholeFile(paths.pluginsIni, afterOn));
    CHECK(afterOn.find("SmackdFPSUnlock.prx") != std::string::npos);
    CHECK(afterOn.find("[CUSA00419]") != std::string::npos);
    CHECK(afterOn.find("GetSmackd.prx") != std::string::npos);
    CHECK(afterOn.find(SMKD_HOOK_PRX_PATH) != std::string::npos);

    // Disable again — other mods must remain intact
    CHECK(SetDefaultHookEnabled(paths, false, err));
    CHECK(!IsDefaultHookEnabled(paths));
    std::string afterOff;
    CHECK(ReadWholeFile(paths.pluginsIni, afterOff));
    CHECK(afterOff.find("SmackdFPSUnlock.prx") != std::string::npos);
    CHECK(afterOff.find("GetSmackd.prx") != std::string::npos);
    CHECK(afterOff.find(SMKD_HOOK_PRX_NAME) == std::string::npos);

    std::string status;
    CHECK(InstallAndActivateShellPlugin(paths, status, err));
    CHECK(FileExists(paths.pluginsDir + "/" + SMKD_SHELL_PRX_NAME));
}

void TestNotifyQueueAndCrashLogs(const ThemePaths& paths) {
    std::string err;
    CHECK(PushCustomNotification(paths, "Achievement Unlocked", "100G - Theme Studio", "360", err));
    CHECK(PushCustomNotification(paths, "Stealth", "Connected OK", "STEALTH", err));

    int fd = ::open(paths.queuePath.c_str(), O_RDONLY);
    CHECK(fd >= 0);
    SmkdNotifyQueue q{};
    CHECK(::read(fd, &q, sizeof(q)) == static_cast<ssize_t>(sizeof(q)));
    ::close(fd);
    CHECK(q.magic == SMKD_QUEUE_MAGIC);
    CHECK(q.write_idx == 2);
    CHECK(std::string(q.slots[0].body) == "100G - Theme Studio");
    CHECK(std::string(q.slots[1].badge) == "STEALTH");

    // Crash log detection & export
    std::string summary;
    CHECK(!HasAnyCrashLogs(paths, summary));
    CHECK(WriteWholeFile(paths.logsDir + "/shell_crash.log", "=== CRASH ===\nsignal=SIGSEGV stage=S3\n"));
    CHECK(HasAnyCrashLogs(paths, summary));
    CHECK(summary.find("shell_crash") != std::string::npos);

    std::string outPath;
    CHECK(ExportDebugBundle(paths, outPath, err));
    CHECK(outPath == paths.usbExport);
    std::string exported;
    CHECK(ReadWholeFile(outPath, exported));
    CHECK(exported.find("SIGSEGV") != std::string::npos);

    ClearAllLogs(paths);
    CHECK(!HasAnyCrashLogs(paths, summary));
}

void TestAutoUpdater(const ThemePaths& paths) {
    const std::string manifest =
        "01.04\n"
        "SmackdThemes_v01.04.pkg\n"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
        "https://example.com/SmackdThemes_v01.04.pkg\n";
    ThemeUpdateInfo info;
    CHECK(ParseThemeUpdateFile(manifest, info));
    CHECK(info.version == "01.04");
    CHECK(info.pkgName == "SmackdThemes_v01.04.pkg");
    CHECK(IsNewerThemeVersion("01.04", "01.03"));
    CHECK(!IsNewerThemeVersion("01.03", "01.03"));

    const std::string reqPath = paths.themeDir + "/update_req.txt";
    CHECK(WriteUpdateRequestFile(reqPath, 4242, 0x10000001u, "SMKD00005", "/user/data/pkg/SmackdThemes_v01.04.pkg", 1000));
    std::string reqRaw;
    CHECK(ReadWholeFile(reqPath, reqRaw));
    CHECK(reqRaw.find("delay_ms=1000") != std::string::npos);
    CHECK(reqRaw.find("title=SMKD00005") != std::string::npos);
}

} // namespace

int main() {
    char tmpl[] = "/tmp/smkd_tm_test_XXXXXX";
    char* tmp = ::mkdtemp(tmpl);
    CHECK(tmp != nullptr);
    if (!tmp) return 1;

    ThemePaths paths = MakeTempPaths(tmp);
    TestPresetsAndRoundTrip(paths);
    TestProfiles(paths);
    TestPluginsIniPreservation(paths);
    TestNotifyQueueAndCrashLogs(paths);
    TestAutoUpdater(paths);

    if (g_failures == 0) {
        std::printf("thememanager_test: ALL PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "thememanager_test: %d FAILED\n", g_failures);
    return 1;
}
