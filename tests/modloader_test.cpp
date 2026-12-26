// tests/modloader_test.cpp
// Host test / Mod loader scan + plugins.ini rewriting / Linux CI
#include "logic.hpp"
#include "sha256.hpp"
#include "sync.hpp"
#include "system.hpp"
#include "update.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include <zlib.h>

namespace {

using namespace smkd;

int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                        \
        }                                                                        \
    } while (0)

void Write(const std::string& path, const std::string& data) {
    CHECK(WriteWholeFile(path, data));
}

void PutU16(std::string& s, uint16_t v) {
    s.push_back(static_cast<char>(v & 0xFF));
    s.push_back(static_cast<char>((v >> 8) & 0xFF));
}
void PutU32(std::string& s, uint32_t v) {
    s.push_back(static_cast<char>(v & 0xFF));
    s.push_back(static_cast<char>((v >> 8) & 0xFF));
    s.push_back(static_cast<char>((v >> 16) & 0xFF));
    s.push_back(static_cast<char>((v >> 24) & 0xFF));
}

// Minimal Sony PSF builder for tests.
std::string BuildSfo(const std::vector<std::pair<std::string, std::string>>& fields) {
    const uint32_t count = static_cast<uint32_t>(fields.size());
    std::string keys;
    std::string data;
    struct Entry {
        uint16_t kRel;
        uint32_t len;
        uint32_t vRel;
    };
    std::vector<Entry> entries;
    for (const auto& f : fields) {
        Entry e{};
        e.kRel = static_cast<uint16_t>(keys.size());
        keys += f.first;
        keys.push_back('\0');
        while (keys.size() % 4 != 0) keys.push_back('\0');
        e.vRel = static_cast<uint32_t>(data.size());
        e.len = static_cast<uint32_t>(f.second.size() + 1);
        data += f.second;
        data.push_back('\0');
        while (data.size() % 4 != 0) data.push_back('\0');
        entries.push_back(e);
    }
    const uint32_t keyOff = 20 + count * 16;
    const uint32_t dataOff = keyOff + static_cast<uint32_t>(keys.size());
    std::string out;
    out += std::string("\0PSF", 4);
    PutU32(out, 0x00000101u);
    PutU32(out, keyOff);
    PutU32(out, dataOff);
    PutU32(out, count);
    for (const auto& e : entries) {
        PutU16(out, e.kRel);
        PutU16(out, 0x0204);
        PutU32(out, e.len);
        PutU32(out, e.len);
        PutU32(out, e.vRel);
    }
    out += keys;
    out += data;
    return out;
}

} // namespace

int main() {
    char tmpl[] = "/tmp/smkd_modloader_XXXXXX";
    char* tmp = mkdtemp(tmpl);
    if (!tmp) {
        std::fprintf(stderr, "mkdtemp failed\n");
        return 1;
    }
    const std::string base(tmp);
    std::string cleanup = "rm -rf '" + base + "'";

    // ---- SFO parser ----
    {
        const std::string sfo = BuildSfo({{"TITLE", "Grand Theft Auto V"},
                                          {"APP_VER", "01.57"},
                                          {"CATEGORY", "gd"}});
        std::string title, ver, cat;
        CHECK(ml::ParseSfoFields(sfo, &title, &ver, &cat));
        CHECK(title == "Grand Theft Auto V");
        CHECK(ver == "01.57");
        CHECK(cat == "gd");
        CHECK(!ml::ParseSfoFields("junk", &title, &ver, &cat));
    }

    // ---- Title IDs ----
    CHECK(ml::IsGameTitleId("CUSA00419"));
    CHECK(ml::IsGameTitleId("PCAS00001"));
    CHECK(!ml::IsGameTitleId("NPXS12345"));
    CHECK(!ml::IsGameTitleId("CUSA0041"));
    CHECK(!ml::IsValidTitleId("cusa00419"));

    // ---- Paths ----
    ml::Paths P;
    P.dataRoot = base + "/data";
    P.homeDir = base + "/data/SmackdModLoader";
    P.modsDir = base + "/data/SmackdModLoader/mods";
    P.goldhenDir = base + "/data/GoldHEN";
    P.userAppmeta = base + "/user/appmeta";
    P.privAppmeta = base + "/system_data/priv/appmeta";

    // Installed games: US GTA, JP game, system app (must be filtered), plus a stale dir entry.
    const std::string usDir = P.userAppmeta + "/CUSA00419";
    const std::string jpDir = P.privAppmeta + "/PCAS00001";
    const std::string sysDir = P.userAppmeta + "/NPXS12345";
    CHECK(EnsureDirectoryTree(usDir));
    CHECK(EnsureDirectoryTree(jpDir));
    CHECK(EnsureDirectoryTree(sysDir));
    Write(usDir + "/param.sfo", BuildSfo({{"TITLE", "Grand Theft Auto V"}, {"APP_VER", "01.00"}, {"CATEGORY", "gd"}}));
    Write(usDir + "/param.json", "{\"titleName\":\"Grand Theft Auto V\",\"appVersion\":\"01.57\"}");
    Write(jpDir + "/param.sfo", BuildSfo({{"TITLE", "Nihon Game"}, {"APP_VER", "01.03"}, {"CATEGORY", "gd"}}));
    Write(sysDir + "/param.sfo", BuildSfo({{"TITLE", "System App"}, {"APP_VER", "01.00"}}));

    // Mods for the US game:
    //  Crystalis/ (folder) with Crystalis.sprx + data/Crystalis/... + version.txt
    //  Loose/ -> a single Velora.sprx file
    const std::string usMods = P.modsDir + "/CUSA00419";
    const std::string crys = usMods + "/Crystalis";
    CHECK(EnsureDirectoryTree(crys + "/data/Crystalis/imgs"));
    Write(crys + "/Crystalis.sprx", "SPRX-CRYSTALIS");
    Write(crys + "/data/Crystalis/imgs/icon.png", "PNG-ICON");
    Write(crys + "/version.txt", "1.57\n");
    Write(crys + "/meta.ini",
          "; Crystalis metadata\nname=Crystalis Classic\nversion=1.57\nmode=story\n"
          "desc=Story test menu\nopen=L1 + Circle\nauthor=Tester\n"
          "controls=Meta controls line\n");
    Write(crys + "/controls.txt", "D-pad: move.  Cross: select.\r\nCircle: back.\r\n\r\n");
    Write(usMods + "/Velora.sprx", "SPRX-VELORA");
    Write(usMods + "/readme.txt", "ignored");

    // Existing user plugins.ini: settings + manual plugin + managed Crystalis line + other title.
    const std::string crPath = P.pluginsDir() + "/Crystalis.sprx";
    const std::string velPath = P.pluginsDir() + "/Velora.sprx";
    const std::string manualPath = P.pluginsDir() + "/LSOPlugin.prx";
    std::string ini;
    ini += "; my plugins\n";
    ini += "[settings]\n";
    ini += "show_load_notification=true\n\n";
    CHECK(EnsureDirectoryTree(P.pluginsDir()));
    Write(manualPath, "PRX-LSO");
    ini += "[CUSA00419]\n";
    ini += manualPath + "\n";
    ini += crPath + "\n";
    ini += P.pluginsDir() + "/Ghost.prx\n\n";
    const std::string euOnlyPath = P.pluginsDir() + "/EUOnly.prx";
    Write(euOnlyPath, "PRX-EU");
    ini += "[CUSA00411]\n";
    ini += euOnlyPath + "\n";
    CHECK(EnsureDirectoryTree(P.goldhenDir));
    Write(P.pluginsIni(), ini);

    // ---- Scan ----
    const auto mods = ml::ScanMods(P, "CUSA00419");
    CHECK(mods.size() == 2);
    if (mods.size() == 2) {
        CHECK(mods[0].id == "Crystalis");
        CHECK(mods[0].enabled);
        CHECK(mods[0].hasData);
        CHECK(mods[0].version == "1.57");
        CHECK(mods[0].pluginName == "Crystalis.sprx");
        CHECK(mods[0].name == "Crystalis Classic");
        CHECK(mods[0].mode == "story");
        CHECK(mods[0].desc == "Story test menu");
        CHECK(mods[0].openKey == "L1 + Circle");
        CHECK(mods[0].controls == "Meta controls line\nD-pad: move.  Cross: select.\nCircle: back.");
        CHECK(mods[0].author == "Tester");
        CHECK(mods[0].hasMeta);
        CHECK(mods[1].id == "Velora.sprx");
        CHECK(!mods[1].enabled);
        CHECK(mods[1].name == "Velora");
        CHECK(!mods[1].hasData);
        CHECK(mods[1].mode == "both");
        CHECK(mods[1].controls.empty());
        CHECK(!mods[1].hasMeta);

        // Mode filters: story only / online supported / tools.
        CHECK(ml::ModMatchesFilter(mods[0], ml::ModFilter::All));
        CHECK(ml::ModMatchesFilter(mods[0], ml::ModFilter::StoryOnly));
        CHECK(!ml::ModMatchesFilter(mods[0], ml::ModFilter::Online));
        CHECK(!ml::ModMatchesFilter(mods[0], ml::ModFilter::Tools));
        CHECK(ml::ModMatchesFilter(mods[1], ml::ModFilter::Online));
        CHECK(!ml::ModMatchesFilter(mods[1], ml::ModFilter::StoryOnly));
        CHECK(std::string(ml::ModeLabel("story")) == "STORY MODE ONLY");
        CHECK(std::string(ml::ModeLabel("online")) == "ONLINE SUPPORTED");
        CHECK(std::string(ml::ModeLabel("both")) == "STORY + ONLINE");
        CHECK(std::string(ml::ModeLabel("tool")) == "TOOL / DATA");
    }
    // Missing mods dir for a non-GTA title must not crash (GTA titles fall back to CUSA00419).
    CHECK(ml::ScanMods(P, "PCAS00001").empty());

    auto games = ml::ScanGames(P);
    CHECK(games.size() == 2);
    if (games.size() == 2) {
        CHECK(games[0].titleId == "CUSA00419");
        CHECK(games[0].name == "Grand Theft Auto V");
        CHECK(games[0].version == "01.57");
        CHECK(games[0].modCount == 2);
        CHECK(games[0].enabledCount == 1);
        CHECK(games[1].titleId == "PCAS00001");
        CHECK(games[1].name == "Nihon Game");
        CHECK(games[1].version == "01.03");
        CHECK(games[1].modCount == 0);
    }

    // ---- Toggle 1: disable Crystalis (already enabled) ----
    std::string err;
    CHECK(ml::SetModEnabled(P, "CUSA00419", mods, "Crystalis", false, err));
    std::string after;
    CHECK(ReadWholeFile(P.pluginsIni(), after));
    CHECK(after.find("[settings]") != std::string::npos);
    CHECK(after.find("show_load_notification=true") != std::string::npos);
    CHECK(after.find("; my plugins") != std::string::npos);
    CHECK(after.find(manualPath) != std::string::npos);
    CHECK(after.find("Ghost.prx") == std::string::npos);
    CHECK(after.find("Crystalis.sprx") == std::string::npos);
    CHECK(after.find("[CUSA00411]") != std::string::npos);
    CHECK(after.find(euOnlyPath) != std::string::npos);
    CHECK(FileExists(P.pluginsIni() + ".bak"));
    // Section header must remain because the manual plugin line is still there.
    const size_t t = after.find("[CUSA00419]");
    CHECK(t != std::string::npos);
    if (t != std::string::npos) {
        const size_t next = after.find("[CUSA00411]", t);
        const std::string block = after.substr(t, next == std::string::npos ? std::string::npos : next - t);
        CHECK(block.find("[/data") == std::string::npos);
    }

    auto mods2 = ml::ScanMods(P, "CUSA00419");
    CHECK(mods2.size() == 2);
    if (mods2.size() == 2) {
        CHECK(!mods2[0].enabled);
        CHECK(!mods2[1].enabled);
    }

    // ---- Toggle 2: enable Velora (loose file) ----
    CHECK(ml::SetModEnabled(P, "CUSA00419", mods2, "Velora.sprx", true, err));
    CHECK(FileExists(velPath));
    std::string velCopy;
    CHECK(ReadWholeFile(velPath, velCopy));
    CHECK(velCopy == "SPRX-VELORA");
    CHECK(ReadWholeFile(P.pluginsIni(), after));
    CHECK(after.find(velPath) != std::string::npos);
    CHECK(after.find(crPath) == std::string::npos);
    CHECK(after.find(manualPath) != std::string::npos);

    // ---- Toggle 3: enable Crystalis again (copies sprx + data folder) ----
    auto mods3 = ml::ScanMods(P, "CUSA00419");
    CHECK(mods3.size() == 2);
    if (mods3.size() == 2) {
        CHECK(!mods3[0].enabled);
        CHECK(mods3[1].enabled);
        CHECK(ml::SetModEnabled(P, "CUSA00419", mods3, "Crystalis", true, err));
    }
    CHECK(FileExists(crPath));
    std::string copied;
    CHECK(ReadWholeFile(crPath, copied));
    CHECK(copied == "SPRX-CRYSTALIS");
    CHECK(FileExists(P.dataRoot + "/Crystalis/imgs/icon.png"));
    CHECK(ReadWholeFile(P.dataRoot + "/Crystalis/imgs/icon.png", copied));
    CHECK(copied == "PNG-ICON");
    CHECK(ReadWholeFile(P.pluginsIni(), after));
    CHECK(after.find(crPath) != std::string::npos);
    CHECK(after.find(velPath) != std::string::npos);

    auto mods4 = ml::ScanMods(P, "CUSA00419");
    CHECK(mods4.size() == 2);
    if (mods4.size() == 2) {
        CHECK(mods4[0].enabled);
        CHECK(mods4[1].enabled);
    }

    // ---- Brand-new plugins.ini + new title section ----
    std::remove(P.pluginsIni().c_str());
    ml::Paths fresh = P;
    fresh.goldhenDir = base + "/fresh/GoldHEN";
    CHECK(ml::SetModEnabled(fresh, "CUSA00419", mods4, "Crystalis", true, err));
    std::string freshIni;
    CHECK(ReadWholeFile(fresh.pluginsIni(), freshIni));
    CHECK(freshIni.find("[CUSA00419]\n" + fresh.pluginsDir() + "/Crystalis.sprx\n") != std::string::npos);
    CHECK(freshIni.find("[settings]\nshow_load_notification=true\n") != std::string::npos);
    CHECK(FileExists(fresh.pluginsDir() + "/Crystalis.sprx"));

    // Disabling everything on a fresh title must remove its section.
    auto freshMods = ml::ScanMods(fresh, "CUSA00419");
    CHECK(freshMods.size() == 2);
    if (freshMods.size() == 2) {
        CHECK(ml::SetModEnabled(fresh, "CUSA00419", freshMods, "Crystalis", false, err));
        std::string midIni;
        CHECK(ReadWholeFile(fresh.pluginsIni(), midIni));
        CHECK(midIni.find("[CUSA00419]") != std::string::npos);
        CHECK(midIni.find("Crystalis.sprx") == std::string::npos);
        CHECK(midIni.find("Velora.sprx") != std::string::npos);

        auto freshMods2 = ml::ScanMods(fresh, "CUSA00419");
        CHECK(freshMods2.size() == 2);
        if (freshMods2.size() == 2) {
            CHECK(ml::SetModEnabled(fresh, "CUSA00419", freshMods2, "Velora.sprx", false, err));
        }
    }
    std::string freshIni2;
    CHECK(ReadWholeFile(fresh.pluginsIni(), freshIni2));
    CHECK(freshIni2.find("[CUSA00419]") == std::string::npos);

    // Unknown mod id must fail with a message.
    CHECK(!ml::SetModEnabled(P, "CUSA00419", mods4, "does-not-exist", true, err));
    CHECK(!err.empty());

    // ---- CopyDirectoryTree (bundled menu install) ----
    CHECK(ml::CopyDirectoryTree(crys + "/data", base + "/bundled_copy"));
    CHECK(FileExists(base + "/bundled_copy/Crystalis/imgs/icon.png"));

    // ---- GTA region fallback: EU/JP GTA sees the mods stored under CUSA00419 ----
    {
        CHECK(ml::IsGtaTitleId("CUSA00419"));
        CHECK(ml::IsGtaTitleId("CUSA00411"));
        CHECK(ml::IsGtaTitleId("CUSA00880"));
        CHECK(!ml::IsGtaTitleId("PCAS00001"));
        const auto euMods = ml::ScanMods(P, "CUSA00411");
        CHECK(euMods.size() == 2);
        CHECK(ml::ScanMods(P, "PCAS00001").empty());
        if (euMods.size() == 2) {
            std::string rerr;
            const std::string euHelper = P.pluginsDir() + "/SmackdNotify.prx";
            CHECK(ml::SetModEnabled(P, "CUSA00411", euMods, "Crystalis", true, rerr, true, euHelper));
            std::string euIni;
            CHECK(ReadWholeFile(P.pluginsIni(), euIni));
            CHECK(euIni.find("[CUSA00411]") != std::string::npos);
            CHECK(euIni.find(P.pluginsDir() + "/Crystalis.sprx") != std::string::npos);
            CHECK(euIni.find(euHelper + "\n") != std::string::npos);
            CHECK(euIni.find(P.pluginsDir() + "/Crystalis.sprx\n") != std::string::npos);
            CHECK(euIni.find("=true ") == std::string::npos);
            CHECK(euIni.find(velPath) == std::string::npos);
        }
    }

    // ---- Clean junk plugins.ini lines, exclusive ON, notify helper on/off ----
    {
        ml::Paths q = P;
        q.goldhenDir = base + "/junk/GoldHEN";
        CHECK(EnsureDirectoryTree(q.goldhenDir));
        std::string junk = "; c\n[settings]\nshow_load_notification=true\n\n[default]\n\n[CUSA00419]\n";
        junk += q.pluginsDir() + "/\n";
        junk += q.pluginsDir() + "/\n\n[CUSA00411]\n/data/GoldHEN/plugins/\n";
        Write(q.pluginsIni(), junk);
        auto qm = ml::ScanMods(q, "CUSA00419");
        CHECK(qm.size() == 2);
        std::string qerr;
        const std::string qHelper = q.pluginsDir() + "/SmackdNotify.prx";
        if (qm.size() == 2) {
            CHECK(ml::SetModEnabled(q, "CUSA00419", qm, "Crystalis", true, qerr, true, qHelper));
            std::string qi;
            CHECK(ReadWholeFile(q.pluginsIni(), qi));
            CHECK(qi.find(q.pluginsDir() + "/\n") == std::string::npos);
            CHECK(qi.find("\n/data/GoldHEN/plugins/\n") == std::string::npos);
            CHECK(qi.find("show_load_notification=true") != std::string::npos);
            CHECK(qi.find(q.pluginsDir() + "/Crystalis.sprx") != std::string::npos);
            CHECK(qi.find(q.pluginsDir() + "/Velora.sprx") == std::string::npos);
            CHECK(qi.find(qHelper) != std::string::npos);

            // Helper off (enableHelper=false) must remove an old SmackdNotify line.
            CHECK(ml::SetModEnabled(q, "CUSA00419", qm, "Crystalis", true, qerr, true, qHelper, false));
            std::string qiNoHelper;
            CHECK(ReadWholeFile(q.pluginsIni(), qiNoHelper));
            CHECK(qiNoHelper.find("SmackdNotify.prx") == std::string::npos);
            CHECK(qiNoHelper.find(q.pluginsDir() + "/Crystalis.sprx") != std::string::npos);

            auto qm2 = ml::ScanMods(q, "CUSA00419");
            CHECK(qm2.size() == 2);
            if (qm2.size() == 2) {
                CHECK(qm2[0].enabled);
                CHECK(!qm2[1].enabled);
                CHECK(ml::SetModEnabled(q, "CUSA00419", qm2, "Crystalis", false, qerr, true, qHelper, false));
                std::string qi2;
                CHECK(ReadWholeFile(q.pluginsIni(), qi2));
                CHECK(qi2.find("SmackdNotify.prx") == std::string::npos);
                CHECK(qi2.find("[CUSA00419]") == std::string::npos);
            }
        }
    }

    // ---- Pack manifest: refuse old/broken files; output matches the working Expulsion installer ----
    {
        ml::Paths w = P;
        w.homeDir = base + "/w/SmackdModLoader";
        w.modsDir = w.homeDir + "/mods";
        w.goldhenDir = base + "/w/GoldHEN";
        const std::string expDir = w.modsDir + "/CUSA00419/Expulsion";
        CHECK(EnsureDirectoryTree(expDir));
        Write(expDir + "/LushModz-Expulsion-1.57.prx", "V8-PRX-BYTES");
        Write(expDir + "/meta.ini", "name=Expulsion V8.0\nversion=1.57\nmode=both\n");
        Write(expDir + "/README.txt", "x");
        // Old extra plugin in the same folder must not win over the manifest-listed file.
        Write(expDir + "/OldExpulsion.sprx", "OLD-V7");
        const std::string expLine = w.pluginsDir() + "/LushModz-Expulsion-1.57.prx";
        const std::string workingIni =
            "[settings]\nshow_load_notification=true\n\n"
            "[CUSA00411]\n" + expLine + "\n\n"
            "[CUSA00419]\n" + expLine + "\n";
        CHECK(EnsureDirectoryTree(w.goldhenDir));
        Write(w.pluginsIni(), workingIni);
        std::string expHash;
        CHECK(Sha256FileHex(expDir + "/LushModz-Expulsion-1.57.prx", expHash));

        // Wrong hash in the manifest -> select listed file, but refuse to enable it.
        Write(w.hashManifest(), std::string(64, '0') + "  LushModz-Expulsion-1.57.prx\n");
        auto wm = ml::ScanMods(w, "CUSA00419");
        CHECK(wm.size() == 1);
        if (wm.size() == 1) {
            CHECK(wm[0].id == "Expulsion");
            CHECK(wm[0].pluginName == "LushModz-Expulsion-1.57.prx");
            CHECK(wm[0].enabled);
            std::string werr;
            CHECK(ml::SetModEnabled(w, "CUSA00419", wm, "Expulsion", false, werr, true));
            CHECK(!ml::SetModEnabled(w, "CUSA00419", wm, "Expulsion", true, werr, true));
            CHECK(!werr.empty());
            CHECK(werr.find("Old or broken file") != std::string::npos);
            CHECK(!FileExists(w.pluginsDir() + "/LushModz-Expulsion-1.57.prx"));

            // Correct hash -> enable works and plugins.ini equals the working installer file.
            Write(w.hashManifest(), expHash + "  LushModz-Expulsion-1.57.prx\n");
            auto wm2 = ml::ScanMods(w, "CUSA00419");
            CHECK(wm2.size() == 1);
            if (wm2.size() == 1) {
                CHECK(ml::SetModEnabled(w, "CUSA00419", wm2, "Expulsion", true, werr, true));
                std::string gotIni;
                CHECK(ReadWholeFile(w.pluginsIni(), gotIni));
                CHECK(gotIni == workingIni);
                std::string gotPrx;
                CHECK(ReadWholeFile(w.pluginsDir() + "/LushModz-Expulsion-1.57.prx", gotPrx));
                CHECK(gotPrx == "V8-PRX-BYTES");
                CHECK(!FileExists(w.pluginsDir() + "/OldExpulsion.sprx"));
                struct stat iniSt {};
                if (stat(w.pluginsIni().c_str(), &iniSt) == 0) {
                    CHECK((iniSt.st_mode & 0777) == 0666);
                }

                // Old pack copy on the PS4, but the plugin already in GoldHEN's folder is good:
                // keep the good file, skip old data, and enable works.
                Write(expDir + "/LushModz-Expulsion-1.57.prx", "OLD-V7-PRX");
                CHECK(EnsureDirectoryTree(expDir + "/data/Old"));
                Write(expDir + "/data/Old/old.txt", "old");
                CHECK(ml::SetModEnabled(w, "CUSA00419", wm2, "Expulsion", false, werr, true));
                auto wm3 = ml::ScanMods(w, "CUSA00419");
                CHECK(wm3.size() == 1);
                if (wm3.size() == 1) {
                    CHECK(!wm3[0].enabled);
                    CHECK(wm3[0].hasData);
                    CHECK(ml::SetModEnabled(w, "CUSA00419", wm3, "Expulsion", true, werr, true));
                    std::string keptPrx;
                    CHECK(ReadWholeFile(w.pluginsDir() + "/LushModz-Expulsion-1.57.prx", keptPrx));
                    CHECK(keptPrx == "V8-PRX-BYTES");
                    CHECK(!FileExists(w.dataRoot + "/Old/old.txt"));
                    std::string gotIni2;
                    CHECK(ReadWholeFile(w.pluginsIni(), gotIni2));
                    CHECK(gotIni2 == workingIni);
                }
            }
        }
    }

    // ---- Update version file parsing and version compare ----
    {
        const std::string sha = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        ml::UpdateInfo info;
        CHECK(ml::ParseUpdateFile("01.23\r\nSmackdModLoader_v01.23.pkg\r\n" + sha + "\r\n", info));
        CHECK(info.ok);
        CHECK(info.version == "01.23");
        CHECK(info.pkgName == "SmackdModLoader_v01.23.pkg");
        CHECK(info.sha256 == sha);
        CHECK(info.url == "https://1405.smackd.xyz/SmackdModLoader_v01.23.pkg");
        CHECK(ml::ParseUpdateFile("01.23\nSmackdModLoader_v01.23.pkg\n" + sha +
                                  "\nhttps://raw.githubusercontent.com/BlowGuardian/SmackdLibrary/main/SmackdModLoader_v01.23.pkg\n",
                                  info));
        CHECK(info.url == "https://raw.githubusercontent.com/BlowGuardian/SmackdLibrary/main/SmackdModLoader_v01.23.pkg");
        CHECK(!ml::ParseUpdateFile("01.23\n", info));
        CHECK(!ml::ParseUpdateFile("01.23\nSmackdModLoader_v01.23.pkg\nxyz\n", info));
        CHECK(!ml::ParseUpdateFile("01.23\n../evil.pkg\n" + sha + "\n", info));
        CHECK(ml::IsNewerVersion("01.23", "01.22"));
        CHECK(ml::IsNewerVersion("1.100", "1.99"));
        CHECK(!ml::IsNewerVersion("01.22", "01.22"));
        CHECK(!ml::IsNewerVersion("01.21", "01.22"));
    }

    // ---- Fortnite cross-region plugins.ini + GitHub catalog sync + tar.gz extract ----
    {
        auto buildTarGz = [](const std::string& entryPath, const std::string& content) -> std::string {
            std::string hdr(512, '\0');
            std::memcpy(&hdr[0], entryPath.data(), std::min<size_t>(entryPath.size(), 99));
            std::snprintf(&hdr[100], 8, "%07o", 0666);
            std::snprintf(&hdr[108], 8, "%07o", 0);
            std::snprintf(&hdr[116], 8, "%07o", 0);
            std::snprintf(&hdr[124], 12, "%011lo", static_cast<unsigned long>(content.size()));
            std::snprintf(&hdr[136], 12, "%011o", 0);
            std::memset(&hdr[148], ' ', 8);
            hdr[156] = '0';
            std::memcpy(&hdr[257], "ustar\0", 6);
            std::memcpy(&hdr[263], "00", 2);
            unsigned sum = 0;
            for (unsigned char ch : hdr) sum += ch;
            std::snprintf(&hdr[148], 7, "%06o", sum);
            hdr[155] = ' ';

            std::string tar = hdr + content;
            while (tar.size() % 512 != 0) tar.push_back('\0');
            tar.append(1024, '\0');

            z_stream zs{};
            if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
                return {};
            }
            zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(tar.data()));
            zs.avail_in = static_cast<uInt>(tar.size());
            std::string gz;
            char out[8192];
            int rc = Z_OK;
            do {
                zs.next_out = reinterpret_cast<Bytef*>(out);
                zs.avail_out = sizeof(out);
                rc = deflate(&zs, Z_FINISH);
                gz.append(out, sizeof(out) - zs.avail_out);
            } while (rc == Z_OK);
            deflateEnd(&zs);
            return gz;
        };

        std::string err;
        const std::string badGz = buildTarGz("../evil.txt", "nope");
        CHECK(!badGz.empty());
        CHECK(!ml::ExtractTarGz(badGz, base + "/tar_bad", err));

        const std::string goodGz = buildTarGz("FnCfg/cfg.ini", "ok=1\n");
        CHECK(!goodGz.empty());
        CHECK(ml::ExtractTarGz(goodGz, base + "/tar_good", err));
        std::string extTxt;
        CHECK(ReadWholeFile(base + "/tar_good/FnCfg/cfg.ini", extTxt));
        CHECK(extTxt == "ok=1\n");

        CHECK(WriteWholeFile(base + "/sample.tar.gz", goodGz));
        CHECK(ml::ExtractTarGzFile(base + "/sample.tar.gz", base + "/tar_good_stream", err));
        std::string extTxt2;
        CHECK(ReadWholeFile(base + "/tar_good_stream/FnCfg/cfg.ini", extTxt2));
        CHECK(extTxt2 == "ok=1\n");

        ml::Paths sp;
        sp.dataRoot = base + "/sync_data";
        sp.homeDir = base + "/sync_home";
        sp.modsDir = sp.homeDir + "/mods";
        sp.goldhenDir = base + "/sync_goldhen";
        CHECK(EnsureDirectoryTree(sp.homeDir));
        CHECK(EnsureDirectoryTree(sp.goldhenDir));

        const std::string fnPrx = "FN-SPRX-V1";
        const std::string gtaPrx = "GTA-PRX-V2";
        const std::string otherPrx = "UNINSTALLED";
        const std::string fnMeta = "name=FN Menu\nversion=1.0\nmode=both\n";
        const std::string gtaMeta = "name=GTA Menu\nversion=2.0\nmode=online\n";
        const std::string fnCtrl = "R1+Square: Open\n";

        const std::string fnSha = Sha256HexString(fnPrx);
        const std::string gtaSha = Sha256HexString(gtaPrx);
        const std::string gzSha = Sha256HexString(goodGz);

        const std::string catalogJson =
            std::string("{\"schema\":1,\"mods\":[") +
            "{\"id\":\"fn_chests\",\"primaryTitleId\":\"CUSA07022\",\"titleIds\":[\"CUSA07022\",\"CUSA07669\"],"
            "\"name\":\"FN Menu\",\"version\":\"1.0\",\"mode\":\"both\",\"pluginName\":\"fn_chests.sprx\","
            "\"pluginUrl\":\"https://mock/fn.sprx\",\"pluginSha256\":\"" + fnSha + "\","
            "\"metaUrl\":\"https://mock/fn.meta\",\"controlsUrl\":\"https://mock/fn.ctrl\","
            "\"dataBundleUrl\":\"https://mock/fn.tar.gz\",\"dataBundleSha256\":\"" + gzSha + "\"}," +
            "{\"id\":\"GtaMenu\",\"primaryTitleId\":\"CUSA00419\",\"titleIds\":[\"CUSA00419\",\"CUSA00411\",\"CUSA00880\"],"
            "\"name\":\"GTA Menu\",\"version\":\"2.0\",\"mode\":\"online\",\"pluginName\":\"GtaMenu.prx\","
            "\"pluginUrl\":\"https://mock/gta.prx\",\"pluginSha256\":\"" + gtaSha + "\","
            "\"metaUrl\":\"https://mock/gta.meta\"}," +
            "{\"id\":\"OtherMod\",\"primaryTitleId\":\"CUSA99999\",\"titleIds\":[\"CUSA99999\"],"
            "\"name\":\"Other\",\"version\":\"1.0\",\"mode\":\"both\",\"pluginName\":\"Other.prx\","
            "\"pluginUrl\":\"https://mock/other.prx\",\"pluginSha256\":\"" + Sha256HexString(otherPrx) + "\"}" +
            "]}";

        ml::SyncTransport tr;
        tr.getText = [&](const std::string& url, std::string& outBody, std::string& outErr) -> bool {
            (void)outErr;
            if (url == ml::kModsHashesUrl) {
                outBody = fnSha + "  fn_chests.sprx\n" + gtaSha + "  GtaMenu.prx\n";
                return true;
            }
            if (url == ml::kModsCatalogUrl) {
                outBody = catalogJson;
                return true;
            }
            return false;
        };
        tr.downloadFile = [&](const std::string& url, const std::string& partPath, std::string& outErr) -> bool {
            (void)outErr;
            if (url == "https://mock/fn.sprx") return WriteWholeFile(partPath, fnPrx);
            if (url == "https://mock/fn.meta") return WriteWholeFile(partPath, fnMeta);
            if (url == "https://mock/fn.ctrl") return WriteWholeFile(partPath, fnCtrl);
            if (url == "https://mock/fn.tar.gz") return WriteWholeFile(partPath, goodGz);
            if (url == "https://mock/gta.prx") return WriteWholeFile(partPath, gtaPrx);
            if (url == "https://mock/gta.meta") return WriteWholeFile(partPath, gtaMeta);
            return false;
        };

        std::vector<ml::GameEntry> installed = {
            {"CUSA07669", "Fortnite", "01.00", 0, 0},
            {"CUSA00411", "Grand Theft Auto V", "01.57", 0, 0},
        };
        const ml::SyncProgress p1 = ml::SyncModsFromGitHub(sp, installed, tr);
        CHECK(p1.totalMatched == 2);
        CHECK(p1.updatedCount == 2);
        CHECK(p1.failedCount == 0);
        CHECK(!FileExists(sp.modsDir + "/CUSA99999/OtherMod/Other.prx"));

        // Second sync should skip unchanged files.
        const ml::SyncProgress p2 = ml::SyncModsFromGitHub(sp, installed, tr);
        CHECK(p2.totalMatched == 2);
        CHECK(p2.updatedCount == 0);
        CHECK(p2.skippedCount == 2);
        CHECK(p2.removedCount == 0);

        // Stale mods deleted off GitHub (plus active GoldHEN copies/ini lines) must be pruned,
        // while bundled global mods under [default] stay untouched.
        const std::string staleDir = sp.modsDir + "/CUSA07022/WeDoItBetterFN";
        CHECK(EnsureDirectoryTree(staleDir));
        Write(staleDir + "/wedoitbetterfn.prx", "STALE-PRX");
        Write(staleDir + "/meta.ini", "name=WeDoItBetter\n");
        CHECK(EnsureDirectoryTree(sp.pluginsDir()));
        Write(sp.pluginsDir() + "/wedoitbetterfn.prx", "STALE-PRX");
        Write(sp.pluginsIni(),
              "[settings]\nshow_load_notification=true\n\n[CUSA07022]\n" +
              sp.pluginsDir() + "/wedoitbetterfn.prx\n");
        const std::string keepDef = sp.modsDir + "/default/LocalTool";
        CHECK(EnsureDirectoryTree(keepDef));
        Write(keepDef + "/LocalTool.prx", "KEEP-LOCAL");

        const ml::SyncProgress pPrune = ml::SyncModsFromGitHub(sp, installed, tr);
        CHECK(pPrune.removedCount == 1);
        CHECK(!FileExists(staleDir + "/wedoitbetterfn.prx"));
        CHECK(!FileExists(sp.pluginsDir() + "/wedoitbetterfn.prx"));
        std::string prunedIni;
        CHECK(ReadWholeFile(sp.pluginsIni(), prunedIni));
        CHECK(prunedIni.find("wedoitbetterfn.prx") == std::string::npos);
        CHECK(prunedIni.find("[CUSA07022]") == std::string::npos);
        CHECK(FileExists(keepDef + "/LocalTool.prx"));

        // Offline / failed catalog fetch must never prune existing local mods.
        ml::SyncTransport offlineTr = tr;
        offlineTr.getText = [](const std::string& url, std::string& outBody, std::string& outErr) -> bool {
            (void)url; (void)outBody;
            outErr = "offline";
            return false;
        };
        const ml::SyncProgress pOffline = ml::SyncModsFromGitHub(sp, installed, offlineTr);
        CHECK(pOffline.removedCount == 0);
        CHECK(FileExists(sp.modsDir + "/CUSA07022/fn_chests/fn_chests.sprx"));
        CHECK(FileExists(keepDef + "/LocalTool.prx"));
        std::remove((keepDef + "/LocalTool.prx").c_str());
        rmdir(keepDef.c_str());

        // ScanMods on EU Fortnite CUSA07669 must see fn_chests synced under CUSA07022 and write both regions.
        auto fnMods = ml::ScanMods(sp, "CUSA07669");
        CHECK(fnMods.size() == 1);
        if (fnMods.size() == 1) {
            CHECK(fnMods[0].id == "fn_chests");
            CHECK(fnMods[0].hasData);
            std::string ferr;
            CHECK(ml::SetModEnabled(sp, "CUSA07669", fnMods, "fn_chests", true, ferr, true));
            std::string fnIni;
            CHECK(ReadWholeFile(sp.pluginsIni(), fnIni));
            CHECK(fnIni.find("[CUSA07022]") != std::string::npos);
            CHECK(fnIni.find("[CUSA07669]") != std::string::npos);
            CHECK(fnIni.find(sp.pluginsDir() + "/fn_chests.sprx") != std::string::npos);
            CHECK(FileExists(sp.dataRoot + "/FnCfg/cfg.ini"));
        }

        // Global [default] mods (FPS Unlocker for all games) scan & toggle without wiping game sections.
        const std::string fpsDir = sp.modsDir + "/default/SmackdFPSUnlock";
        CHECK(EnsureDirectoryTree(fpsDir));
        Write(fpsDir + "/SmackdFPSUnlock.prx", "PRX-FPSUNLOCK");
        Write(fpsDir + "/meta.ini", "name=PS4 FPS Unlocker\nmode=tool\n");
        auto defMods = ml::ScanMods(sp, "default");
        CHECK(defMods.size() == 1);
        if (defMods.size() == 1) {
            std::string derr;
            CHECK(ml::SetModEnabled(sp, "default", defMods, "SmackdFPSUnlock", true, derr, false));
            std::string defIni;
            CHECK(ReadWholeFile(sp.pluginsIni(), defIni));
            CHECK(defIni.find("[default]") != std::string::npos);
            CHECK(defIni.find(sp.pluginsDir() + "/SmackdFPSUnlock.prx") != std::string::npos);
            CHECK(defIni.find("[CUSA07022]") != std::string::npos);
            CHECK(FileExists(sp.pluginsDir() + "/SmackdFPSUnlock.prx"));
            std::string fpsFlag;
            CHECK(ReadWholeFile(sp.homeDir + "/fps_enabled.txt", fpsFlag));
            CHECK(fpsFlag == "1\n");

            // Turning FPS Unlocker OFF must remove [default], delete the GoldHEN PRX, and set fps_enabled.txt to 0.
            auto defMods2 = ml::ScanMods(sp, "default");
            CHECK(defMods2.size() == 1 && defMods2[0].enabled);
            CHECK(ml::SetModEnabled(sp, "default", defMods2, "SmackdFPSUnlock", false, derr, false));
            std::string offIni;
            CHECK(ReadWholeFile(sp.pluginsIni(), offIni));
            CHECK(offIni.find("[default]") == std::string::npos);
            CHECK(offIni.find("SmackdFPSUnlock.prx") == std::string::npos);
            CHECK(!FileExists(sp.pluginsDir() + "/SmackdFPSUnlock.prx"));
            CHECK(ReadWholeFile(sp.homeDir + "/fps_enabled.txt", fpsFlag));
            CHECK(fpsFlag == "0\n");
        }

        // Fortnite HWID unban must delete download0*.dat across all regions without touching other games.
        sp.userDownload = base + "/user_download";
        CHECK(EnsureDirectoryTree(sp.userDownload + "/CUSA07022"));
        CHECK(EnsureDirectoryTree(sp.userDownload + "/CUSA07669"));
        CHECK(EnsureDirectoryTree(sp.userDownload + "/CUSA07822"));
        CHECK(EnsureDirectoryTree(sp.userDownload + "/CUSA00419"));
        Write(sp.userDownload + "/CUSA07022/download0.dat", "us-0");
        Write(sp.userDownload + "/CUSA07022/download0_info.dat", "us-info");
        Write(sp.userDownload + "/CUSA07669/download0.dat", "eu-0");
        Write(sp.userDownload + "/CUSA07669/download0_infomation.dat", "eu-info");
        Write(sp.userDownload + "/CUSA07822/download0_information.dat", "jp-info");
        Write(sp.userDownload + "/CUSA00419/download0.dat", "keep-gta");
        std::string uDetails, uErr;
        CHECK(ml::UnbanFortniteHwid(sp, "CUSA07022", uDetails, uErr));
        CHECK(uDetails.find("Deleted 5 file(s)") != std::string::npos);
        CHECK(!FileExists(sp.userDownload + "/CUSA07022/download0.dat"));
        CHECK(!FileExists(sp.userDownload + "/CUSA07022/download0_info.dat"));
        CHECK(!FileExists(sp.userDownload + "/CUSA07669/download0.dat"));
        CHECK(!FileExists(sp.userDownload + "/CUSA07669/download0_infomation.dat"));
        CHECK(!FileExists(sp.userDownload + "/CUSA07822/download0_information.dat"));
        CHECK(FileExists(sp.userDownload + "/CUSA00419/download0.dat"));
        // Idempotent second call succeeds cleanly.
        CHECK(ml::UnbanFortniteHwid(sp, "CUSA07022", uDetails, uErr));
    }

    const int cleanupRc = std::system(cleanup.c_str());
    (void)cleanupRc;

    if (g_failures == 0) {
        std::printf("modloader_test: all checks passed\n");
        return 0;
    }
    std::printf("modloader_test: %d check(s) failed\n", g_failures);
    return 1;
}
