// tests/thememanager_test.cpp
// Host test / SmackdThemes presets, param.sfo parsing, SQLite3 trophy->Gamerscore, accounts_index, plugins.ini / Linux CI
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
#include <vector>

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
    p.themeDir        = root + "/user/data/SmackdThemes";
    p.logsDir         = p.themeDir + "/logs";
    p.profilesDir     = p.themeDir + "/profiles";
    p.assetsDir       = p.themeDir + "/assets";
    p.cfgPath         = p.themeDir + "/theme.cfg";
    p.queuePath       = p.themeDir + "/notify_queue.bin";
    p.alivePath       = p.themeDir + "/shell_alive.txt";
    p.togglePath      = p.themeDir + "/toggle_guide.txt";
    p.gamesPath       = p.themeDir + "/games_index.txt";
    p.accountsPath    = p.themeDir + "/accounts_index.txt";
    p.pluginsDir      = root + "/user/data/GoldHEN/plugins";
    p.pluginsIni      = root + "/data/GoldHEN/plugins.ini";
    p.usbExport       = root + "/mnt/usb0/SmackdThemes_DebugLog.txt";
    p.localExport     = p.themeDir + "/SmackdThemes_DebugLog.txt";
    p.appRoot         = root + "/app0";
    p.appmetaRoot     = root + "/user/appmeta";
    p.privAppmetaRoot = root + "/system_data/priv/appmeta";
    p.appRootDir      = root + "/user/app";
    p.homeRoot        = root + "/user/home";
    EnsureDirectoryTree(p.themeDir);
    EnsureDirectoryTree(p.logsDir);
    EnsureDirectoryTree(p.profilesDir);
    EnsureDirectoryTree(p.assetsDir);
    EnsureDirectoryTree(p.pluginsDir);
    EnsureDirectoryTree(root + "/data/GoldHEN");
    EnsureDirectoryTree(root + "/mnt/usb0");
    EnsureDirectoryTree(p.appRoot + "/assets");
    EnsureDirectoryTree(p.appmetaRoot);
    EnsureDirectoryTree(p.privAppmetaRoot);
    EnsureDirectoryTree(p.appRootDir);
    EnsureDirectoryTree(p.homeRoot);
    return p;
}

void PushLe16(std::string& s, uint16_t v) {
    s.push_back(static_cast<char>(v & 0xFFu));
    s.push_back(static_cast<char>((v >> 8) & 0xFFu));
}

void PushLe32(std::string& s, uint32_t v) {
    s.push_back(static_cast<char>(v & 0xFFu));
    s.push_back(static_cast<char>((v >> 8) & 0xFFu));
    s.push_back(static_cast<char>((v >> 16) & 0xFFu));
    s.push_back(static_cast<char>((v >> 24) & 0xFFu));
}

// Builds a real binary PS4 param.sfo with TITLE (including trailing garbage past NUL in maxLen)
std::string BuildTestParamSfo(const std::string& title) {
    std::string keyTbl = "TITLE";
    keyTbl.push_back('\0');
    while (keyTbl.size() % 4 != 0) keyTbl.push_back('\0');

    std::string dataTbl = title;
    dataTbl.push_back('\0');
    uint32_t dataLen = static_cast<uint32_t>(dataTbl.size());
    dataTbl.append("GARBAGE_PAST_NUL");
    uint32_t maxLen = static_cast<uint32_t>(dataTbl.size());

    const uint32_t keyOff  = 20u + 16u;
    const uint32_t dataOff = keyOff + static_cast<uint32_t>(keyTbl.size());

    std::string sfo;
    sfo.push_back('\0'); sfo.push_back('P'); sfo.push_back('S'); sfo.push_back('F');
    PushLe32(sfo, 0x00000101u); // version
    PushLe32(sfo, keyOff);
    PushLe32(sfo, dataOff);
    PushLe32(sfo, 1u);

    PushLe16(sfo, 0u);          // key_offset
    PushLe16(sfo, 0x0204u);     // UTF-8 format
    PushLe32(sfo, dataLen);     // data_len
    PushLe32(sfo, maxLen);      // data_max_len
    PushLe32(sfo, 0u);          // data_offset
    sfo += keyTbl;
    sfo += dataTbl;
    return sfo;
}

void WriteBe16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[1] = static_cast<uint8_t>(v & 0xFFu);
}

void WriteBe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<uint8_t>(v & 0xFFu);
}

void PushVarint(std::vector<uint8_t>& out, uint64_t v) {
    uint8_t buf[9];
    int n = 0;
    do {
        buf[n++] = static_cast<uint8_t>(v & 0x7Fu);
        v >>= 7;
    } while (v > 0 && n < 9);
    for (int i = n - 1; i >= 0; --i) {
        uint8_t b = buf[i];
        if (i > 0) b |= 0x80u;
        out.push_back(b);
    }
}

std::vector<uint8_t> MakeMasterRecord(const std::string& tblName, uint32_t rootPage, const std::string& sql) {
    std::vector<uint8_t> hdr;
    PushVarint(hdr, 0); // placeholder for header_size
    PushVarint(hdr, 13 + 2 * 5);                   // type = "table"
    PushVarint(hdr, 13 + 2 * tblName.size());      // name
    PushVarint(hdr, 13 + 2 * tblName.size());      // tbl_name
    PushVarint(hdr, 1);                            // rootpage (int8)
    PushVarint(hdr, 13 + 2 * sql.size());          // sql
    hdr[0] = static_cast<uint8_t>(hdr.size());     // fits in 1 byte (<128)

    std::vector<uint8_t> rec = hdr;
    const char* tp = "table";
    rec.insert(rec.end(), tp, tp + 5);
    rec.insert(rec.end(), tblName.begin(), tblName.end());
    rec.insert(rec.end(), tblName.begin(), tblName.end());
    rec.push_back(static_cast<uint8_t>(rootPage));
    rec.insert(rec.end(), sql.begin(), sql.end());
    return rec;
}

std::vector<uint8_t> MakeTrophyTitleRecord(int plat, int gold, int silver, int bronze) {
    std::vector<uint8_t> hdr;
    hdr.push_back(5); // 1 byte header size + 4 serial types
    hdr.push_back(1); // int8
    hdr.push_back(1);
    hdr.push_back(1);
    hdr.push_back(1);
    std::vector<uint8_t> rec = hdr;
    rec.push_back(static_cast<uint8_t>(plat));
    rec.push_back(static_cast<uint8_t>(gold));
    rec.push_back(static_cast<uint8_t>(silver));
    rec.push_back(static_cast<uint8_t>(bronze));
    return rec;
}

// Builds a genuine 2-page 1024-byte/page SQLite3 database with tbl_trophy_title or user_title_map
std::string BuildTestTrophyDb(bool netSchema = false) {
    constexpr uint32_t kPg = 1024;
    std::string db(kPg * 2, '\0');
    auto* p1 = reinterpret_cast<uint8_t*>(&db[0]);
    std::memcpy(p1, "SQLite format 3\0", 16);
    WriteBe16(p1 + 16, kPg);
    p1[18] = 1; p1[19] = 1;
    p1[20] = 0; // reserved
    p1[21] = 64; p1[22] = 32; p1[23] = 32;
    WriteBe32(p1 + 28, 2); // page count

    const std::string tblName = netSchema ? "user_title_map" : "tbl_trophy_title";
    const std::string sql = netSchema
        ? "CREATE TABLE user_title_map (user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE, title_id INTEGER NOT NULL REFERENCES titles(id) ON DELETE CASCADE, progress INTEGER NOT NULL DEFAULT 0, unlocked_trophy_num INTEGER NOT NULL DEFAULT 0, unlocked_platinum_num INTEGER NOT NULL DEFAULT 0, unlocked_gold_num INTEGER NOT NULL DEFAULT 0, unlocked_silver_num INTEGER NOT NULL DEFAULT 0, unlocked_bronze_num INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(user_id, title_id))"
        : "CREATE TABLE tbl_trophy_title (unlocked_platinum INTEGER, unlocked_gold INTEGER, unlocked_silver INTEGER, unlocked_bronze INTEGER)";
    auto r1 = MakeMasterRecord(tblName, 2, sql);
    std::vector<uint8_t> cell1;
    PushVarint(cell1, r1.size());
    PushVarint(cell1, 1); // rowid
    cell1.insert(cell1.end(), r1.begin(), r1.end());

    uint16_t off1 = static_cast<uint16_t>(kPg - cell1.size());
    std::memcpy(p1 + off1, cell1.data(), cell1.size());
    p1[100] = 0x0D;
    WriteBe16(p1 + 103, 1);
    WriteBe16(p1 + 105, off1);
    WriteBe16(p1 + 108, off1);

    // Page 2: two trophy title rows: (1, 3, 8, 20) and (0, 2, 4, 10)
    auto* p2 = reinterpret_cast<uint8_t*>(&db[kPg]);
    auto makeNetRow = [](int plat, int gold, int silver, int bronze) {
        std::vector<uint8_t> rec = {9, 1, 1, 1, 1, 1, 1, 1, 1};
        rec.push_back(1);
        rec.push_back(1);
        rec.push_back(50);
        rec.push_back(static_cast<uint8_t>(plat + gold + silver + bronze));
        rec.push_back(static_cast<uint8_t>(plat));
        rec.push_back(static_cast<uint8_t>(gold));
        rec.push_back(static_cast<uint8_t>(silver));
        rec.push_back(static_cast<uint8_t>(bronze));
        return rec;
    };
    auto rowA = netSchema ? makeNetRow(1, 3, 8, 20) : MakeTrophyTitleRecord(1, 3, 8, 20);
    auto rowB = netSchema ? makeNetRow(0, 2, 4, 10) : MakeTrophyTitleRecord(0, 2, 4, 10);
    std::vector<uint8_t> cA, cB;
    PushVarint(cA, rowA.size()); PushVarint(cA, 1); cA.insert(cA.end(), rowA.begin(), rowA.end());
    PushVarint(cB, rowB.size()); PushVarint(cB, 2); cB.insert(cB.end(), rowB.begin(), rowB.end());

    uint16_t oA = static_cast<uint16_t>(kPg - cA.size());
    uint16_t oB = static_cast<uint16_t>(oA - cB.size());
    std::memcpy(p2 + oA, cA.data(), cA.size());
    std::memcpy(p2 + oB, cB.data(), cB.size());
    p2[0] = 0x0D;
    WriteBe16(p2 + 3, 2);
    WriteBe16(p2 + 5, oB);
    WriteBe16(p2 + 8, oA);
    WriteBe16(p2 + 10, oB);
    return db;
}

void TestPresetsAndRoundTrip(const ThemePaths& paths) {
    const auto& presets = GetBuiltInPresets();
    CHECK(presets.size() == 4);

    uint32_t lastRev = 0;
    for (size_t i = 0; i < presets.size(); ++i) {
        ThemeConfig orig = MakePreset(static_cast<int>(i));
        CHECK(orig.presetName == presets[i].name);
        CHECK(orig.stealthServer == SMKD_STEALTH_RETAIL || orig.stealthServer == SMKD_STEALTH_NINJA);

        orig.activeUserId   = 0x10000001u;
        orig.gamertag       = "Smackd";
        orig.gamerscore     = 1560;
        orig.trophyPlatinum = 1;
        orig.trophyGold     = 5;
        orig.trophySilver   = 12;
        orig.trophyBronze   = 30;
        orig.trophyGames    = 2;

        std::string err;
        CHECK(SaveThemeConfig(paths, orig, err));
        CHECK(orig.revision > lastRev);
        lastRev = orig.revision;

        ThemeConfig loaded;
        CHECK(LoadThemeConfig(paths, loaded));
        CHECK(loaded.presetName == orig.presetName);
        CHECK(loaded.x360Style == orig.x360Style);
        CHECK(loaded.stealthServer == orig.stealthServer);
        CHECK(loaded.activeUserId == orig.activeUserId);
        CHECK(loaded.gamertag == orig.gamertag);
        CHECK(loaded.gamerscore == orig.gamerscore);
        CHECK(loaded.trophyPlatinum == 1);
        CHECK(loaded.trophyGold == 5);
        CHECK(loaded.trophySilver == 12);
        CHECK(loaded.trophyBronze == 30);
        CHECK(loaded.trophyGames == 2);
    }

    // Legacy value & bounds clamping (no Teapot/Proto/xbGuard/Tethered/Metro)
    ThemeConfig bad;
    bad.x360Style = 3; // old Metro
    bad.stealthServer = 4; // old xbGuard
    bad.notifStyle = 999;
    bad.notifPos = -5;
    bad.notifDurMs = 50;
    bad.notifW = 50000;
    bad.tintOpacity = 5.0f;
    ClampThemeConfig(bad);
    CHECK(bad.x360Style == SMKD_X360_NXE);
    CHECK(bad.stealthServer == SMKD_STEALTH_NINJA);
    CHECK(bad.notifStyle == 3);
    CHECK(bad.notifPos == 0);
    CHECK(bad.notifDurMs == 1500);
    CHECK(bad.notifW == 1100);
    CHECK(bad.tintOpacity <= 0.451f);
}

void TestParamSfoAndGamesIndex(const ThemePaths& paths) {
    // 1. Binary param.sfo with NUL + garbage past NUL in maxLen
    EnsureDirectoryTree(paths.appmetaRoot + "/CUSA00419");
    CHECK(WriteWholeFile(paths.appmetaRoot + "/CUSA00419/param.sfo", BuildTestParamSfo("Grand Theft Auto V")));
    CHECK(WriteWholeFile(paths.appmetaRoot + "/CUSA00419/icon0.png", "PNG_FAKE"));

    // 2. External HDD param.json fallback
    EnsureDirectoryTree(paths.appmetaRoot + "/external/CUSA02290");
    CHECK(WriteWholeFile(paths.appmetaRoot + "/external/CUSA02290/param.json",
                         "{\"title\":\"Call of Duty: Black Ops III\"}"));

    // 3. System title NPXS20001 must be ignored
    EnsureDirectoryTree(paths.appmetaRoot + "/NPXS20001");
    CHECK(WriteWholeFile(paths.appmetaRoot + "/NPXS20001/param.sfo", BuildTestParamSfo("PlayStation Store")));

    auto games = ScanInstalledGames(paths, true);
    CHECK(games.size() == 2);
    if (games.size() == 2) {
        CHECK(games[0].titleId == "CUSA02290");
        CHECK(games[0].title == "Call of Duty: Black Ops III");
        CHECK(games[1].titleId == "CUSA00419");
        CHECK(games[1].title == "Grand Theft Auto V");
        CHECK(games[1].iconPath == paths.appmetaRoot + "/CUSA00419/icon0.png");
    }

    std::string idx;
    CHECK(ReadWholeFile(paths.gamesPath, idx));
    CHECK(idx.find("CUSA00419|Grand Theft Auto V|") != std::string::npos);
    CHECK(idx.find("NPXS20001") == std::string::npos);
}

void TestTrophyDbAndPs4Accounts(const ThemePaths& paths) {
    const std::string userDir = paths.homeRoot + "/10000000";
    EnsureDirectoryTree(userDir + "/trophy/db");
    CHECK(WriteWholeFile(userDir + "/username.txt", "Smackd\n"));
    CHECK(WriteWholeFile(userDir + "/trophy/db/trophy_local.db", BuildTestTrophyDb(false)));

    const std::string netUserDir = paths.homeRoot + "/1d3bb82e";
    EnsureDirectoryTree(netUserDir + "/trophy/db");
    CHECK(WriteWholeFile(netUserDir + "/username.txt", "SmackdDistro\n"));
    CHECK(WriteWholeFile(netUserDir + "/trophy/db/trophy_net.db", BuildTestTrophyDb(true)));

    auto accounts = ScanLocalPs4Accounts(paths, true);
    CHECK(accounts.size() == 2);
    if (accounts.size() == 2) {
        CHECK(accounts[0].userId == 0x10000000u);
        CHECK(accounts[0].userName == "Smackd");
        CHECK(accounts[0].trophyGames == 2);
        CHECK(accounts[0].platinum == 1);
        CHECK(accounts[0].gold == 5);
        CHECK(accounts[0].silver == 12);
        CHECK(accounts[0].bronze == 30);
        CHECK(accounts[0].totalTrophies == 48);
        // 1*300 + 5*90 + 12*30 + 30*15 = 300 + 450 + 360 + 450 = 1560
        CHECK(accounts[0].gamerscore == 1560);

        CHECK(accounts[1].userId == 0x1d3bb82eu);
        CHECK(accounts[1].userName == "SmackdDistro");
        CHECK(accounts[1].gamerscore == 1560);
    }

    std::string accIdx;
    CHECK(ReadWholeFile(paths.accountsPath, accIdx));
    CHECK(accIdx.find("10000000|Smackd|1560|1|5|12|30") != std::string::npos);
    CHECK(accIdx.find("1d3bb82e|SmackdDistro|1560|1|5|12|30") != std::string::npos);
}

void TestProfiles(const ThemePaths& paths) {
    ThemeConfig cfg = MakePreset(1); // NiNJA NXE
    cfg.barLeft = "NiNJA STEALTH TEST";
    std::string err;
    CHECK(SaveProfile(paths, "Stealth Custom!", cfg, err));

    auto list = ListProfiles(paths);
    CHECK(list.size() == 1);
    CHECK(list[0] == "Stealth Custom");

    ThemeConfig loaded;
    CHECK(LoadProfile(paths, "Stealth Custom", loaded, err));
    CHECK(loaded.barLeft == "NiNJA STEALTH TEST");
    CHECK(loaded.notifStyle == SMKD_NOTIF_STEALTH_BAR);

    CHECK(DeleteProfile(paths, "Stealth Custom"));
    CHECK(ListProfiles(paths).empty());
}

void TestPluginsIniPreservation(const ThemePaths& paths) {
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
    CHECK(PushCustomNotification(paths, "NiNJA Stealth", "Connected OK", "NiNJA", err));

    int fd = ::open(paths.queuePath.c_str(), O_RDONLY);
    CHECK(fd >= 0);
    SmkdNotifyQueue q{};
    CHECK(::read(fd, &q, sizeof(q)) == static_cast<ssize_t>(sizeof(q)));
    ::close(fd);
    CHECK(q.magic == SMKD_QUEUE_MAGIC);
    CHECK(q.write_idx == 2);
    CHECK(std::string(q.slots[0].body) == "100G - Theme Studio");
    CHECK(std::string(q.slots[1].badge) == "NiNJA");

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
        "01.06\n"
        "SmackdThemes_v01.06.pkg\n"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
        "https://example.com/SmackdThemes_v01.06.pkg\n";
    ThemeUpdateInfo info;
    CHECK(ParseThemeUpdateFile(manifest, info));
    CHECK(info.version == "01.06");
    CHECK(info.pkgName == "SmackdThemes_v01.06.pkg");
    CHECK(IsNewerThemeVersion("01.06", "01.05"));
    CHECK(!IsNewerThemeVersion("01.06", "01.06"));

    const std::string reqPath = paths.themeDir + "/update_req.txt";
    CHECK(WriteUpdateRequestFile(reqPath, 4242, 0x10000001u, "SMKD00005", "/user/data/pkg/SmackdThemes_v01.06.pkg", 1000));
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
    TestParamSfoAndGamesIndex(paths);
    TestTrophyDbAndPs4Accounts(paths);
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
