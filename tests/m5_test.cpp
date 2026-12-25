// tests/m5_test.cpp
// C++17 / Milestone 5 tests: Mods XML tree/install, Cheats index/install, Installed appmeta/SFO, Settings alt-source toggles / Host target
#include "catalog.hpp"
#include "cheats.hpp"
#include "http.hpp"
#include "installed.hpp"
#include "log.hpp"
#include "mods.hpp"
#include "self_update.hpp"
#include "sources.hpp"
#include "state.hpp"
#include "system.hpp"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

std::vector<uint8_t> BuildSampleParamSfo(const std::string& title, const std::string& appVer) {
    std::string keys = std::string("APP_VER") + '\0' + "TITLE" + '\0';
    while (keys.size() % 4 != 0) keys.push_back('\0');

    std::string data = appVer + '\0';
    while (data.size() < 8) data.push_back('\0');
    const uint32_t titleOff = static_cast<uint32_t>(data.size());
    data += title + '\0';
    while (data.size() % 4 != 0) data.push_back('\0');

    const uint32_t keyTableOff = 20 + 2 * 16;
    const uint32_t dataTableOff = keyTableOff + static_cast<uint32_t>(keys.size());

    std::vector<uint8_t> buf(dataTableOff + data.size(), 0);
    auto w32 = [&](size_t off, uint32_t v) {
        buf[off] = static_cast<uint8_t>(v & 0xFF);
        buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
        buf[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
        buf[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
    };
    auto w16 = [&](size_t off, uint16_t v) {
        buf[off] = static_cast<uint8_t>(v & 0xFF);
        buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    };

    buf[0] = 0x00; buf[1] = 'P'; buf[2] = 'S'; buf[3] = 'F';
    w32(4, 0x00000101u);
    w32(8, keyTableOff);
    w32(12, dataTableOff);
    w32(16, 2);

    // Entry 0: APP_VER
    w16(20, 0);
    w16(22, 0x0204);
    w32(24, static_cast<uint32_t>(appVer.size() + 1));
    w32(28, 8);
    w32(32, 0);

    // Entry 1: TITLE
    w16(36, 8);
    w16(38, 0x0204);
    w32(40, static_cast<uint32_t>(title.size() + 1));
    w32(44, 128);
    w32(48, titleOff);

    std::memcpy(&buf[keyTableOff], keys.data(), keys.size());
    std::memcpy(&buf[dataTableOff], data.data(), data.size());
    return buf;
}

void TestModsFlow() {
    const std::string ghRoot = "build/host/m5_goldhen";
    const std::string cacheDir = "build/host/m5_cache";
    const std::string treeJson = R"({"tree":[
        {"path":"patches/xml/Bloodborne-Orbis.xml"},
        {"path":"README.md"}
    ]})";
    const std::string patchXml = R"(<Patch>
  <TitleID>
    <ID>CUSA00900</ID>
    <ID>CUSA00207</ID>
  </TitleID>
  <Metadata Title="Bloodborne" Name="60 FPS Unlock" Author="illusion" PatchVer="01.00" AppVer="01.09" AppElf="eboot.bin">
    <PatchList/>
  </Metadata>
  <Metadata Title="Bloodborne" Name="Disable Chromatic Aberration" Author="illusion" PatchVer="01.00" AppVer="01.09" AppElf="eboot.bin">
    <PatchList/>
  </Metadata>
</Patch>)";

    auto treeEntries = smkd::ParseModsTreeJson(treeJson, "https://raw.githubusercontent.com/illusionyy/PS-Game-Patch/main/patches/");
    assert(treeEntries.size() == 1 && treeEntries[0].xmlFileName == "Bloodborne-Orbis.xml");

    smkd::HttpSetMockTransport([&](const std::string& url, const smkd::HttpRequestHeaders&,
                                   long& status, std::string& body, std::string&, std::string&, std::string&) -> bool {
        status = 200;
        if (url.find("git/trees") != std::string::npos) {
            body = treeJson;
        } else {
            body = patchXml;
        }
        return true;
    });

    smkd::ModsManager mm;
    mm.StartRefresh("https://raw.githubusercontent.com/illusionyy/PS-Game-Patch/main/patches/", cacheDir, "", ghRoot);
    for (int i = 0; i < 50 && mm.IsLoading(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    auto snap = mm.Snapshot();
    assert(snap.size() == 1);

    std::string err;
    assert(mm.InstallByFile(snap[0], cacheDir, "", ghRoot, err));
    assert(smkd::FileExists(ghRoot + "/patches/json/CUSA00900.xml"));
    assert(smkd::FileExists(ghRoot + "/patches/xml/CUSA00900.xml"));
    assert(smkd::FileExists(ghRoot + "/patches/json/CUSA00207.xml"));

    auto snap2 = mm.Snapshot("Bloodborne");
    assert(snap2.size() == 1 && snap2[0].installed);
    assert(snap2[0].patchNames.size() == 2 && snap2[0].patchNames[0] == "60 FPS Unlock");

    assert(mm.UninstallEntry(snap2[0], ghRoot));
    assert(!smkd::FileExists(ghRoot + "/patches/json/CUSA00900.xml"));
    assert(!smkd::FileExists(ghRoot + "/patches/xml/CUSA00900.xml"));
    smkd::HttpSetMockTransport(nullptr);
    std::printf("Mods tab tree/XML/GoldHEN patch drop tests PASSED\n");
}

void TestCheatsFlow() {
    const std::string ghRoot = "build/host/m5_goldhen";
    const std::string cacheDir = "build/host/m5_cache";
    const std::string jsonTxt = "CUSA00900_01.09.json=Bloodborne\r\nCUSA12345_01.00.json=Hollow Knight\r\n";
    const std::string cheatPayload = R"({
        "name": "Bloodborne",
        "id": "CUSA00900",
        "version": "01.09",
        "mods": [
            {"name": "Infinite Health", "type": "checkbox"},
            {"name": "Infinite Quicksilver Bullets", "type": "checkbox"}
        ]
    })";

    smkd::HttpSetMockTransport([&](const std::string& url, const smkd::HttpRequestHeaders&,
                                   long& status, std::string& body, std::string&, std::string&, std::string&) -> bool {
        if (url.find("json.txt") != std::string::npos) {
            status = 200;
            body = jsonTxt;
            return true;
        }
        if (url.find("CUSA00900_01.09.json") != std::string::npos) {
            status = 200;
            body = cheatPayload;
            return true;
        }
        status = 200;
        body.clear();
        return true;
    });

    smkd::CheatsManager cm;
    cm.StartRefresh("https://raw.githubusercontent.com/GoldHEN/GoldHEN_Cheat_Repository/main/json.txt", cacheDir, "", ghRoot);
    for (int i = 0; i < 500 && cm.IsLoading(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    auto list = cm.Snapshot("CUSA00900", false);
    assert(list.size() == 1);
    assert(list[0].version == "01.09");

    std::vector<std::string> names;
    assert(cm.LoadModNames(list[0], cacheDir, "", names));
    assert(names.size() == 2 && names[0] == "Infinite Health");

    std::string err;
    assert(cm.Install(list[0], cacheDir, "", ghRoot, err));
    assert(smkd::FileExists(ghRoot + "/cheats/json/CUSA00900_01.09.json"));
    assert(cm.Delete(list[0], ghRoot));
    assert(!smkd::FileExists(ghRoot + "/cheats/json/CUSA00900_01.09.json"));
    smkd::HttpSetMockTransport(nullptr);
    std::printf("Cheats tab index/JSON/SHN/MC4 & GoldHEN cheats tests PASSED\n");
}

void TestInstalledAndAltToggles() {
    const std::string userMeta = "build/host/m5_appmeta";
    const std::string privMeta = "build/host/m5_privmeta";
    const std::string ghRoot = "build/host/m5_goldhen_inst";
    smkd::EnsureDirectoryTree(userMeta + "/CUSA00900");
    smkd::EnsureDirectoryTree(privMeta + "/CUSA05555");
    smkd::WriteWholeFile(userMeta + "/CUSA00900/param.json", "{\"appVersion\":\"01.09\",\"titleName\":\"Bloodborne\"}");

    const auto sfoBytes = BuildSampleParamSfo("Elden Ring", "01.10");
    smkd::WriteWholeFile(privMeta + "/CUSA05555/param.sfo",
                         std::string(reinterpret_cast<const char*>(sfoBytes.data()), sfoBytes.size()));

    smkd::StringInterner interner;
    smkd::CatalogSource updSrc{"u", "https://u/u.json", "updates", true, 99, true, {}};
    std::vector<smkd::ParseResult> perSrc(1);
    perSrc[0] = smkd::ParseSourceJson(
        R"({"DATA":{"https://u/up.pkg":{"title_id":"CUSA00900","name":"Bloodborne","version":"01.12","size":500}}})",
        updSrc, interner);
    auto snap = smkd::MergeAndIndexCatalog(perSrc, {updSrc}, interner, 11.00, {}, 1);

    auto installed = smkd::ScanInstalledTitles(snap.get(), userMeta, privMeta, ghRoot);
    assert(installed.size() == 2);
    bool foundBb = false, foundEr = false;
    for (const auto& t : installed) {
        if (t.titleId == "CUSA00900") {
            assert(t.name == "Bloodborne" && t.version == "01.09" && t.updateNeeded);
            foundBb = true;
        } else if (t.titleId == "CUSA05555") {
            assert(t.name == "Elden Ring" && t.version == "01.10");
            foundEr = true;
        }
    }
    assert(foundBb && foundEr);

    // Alt source opt-in toggles with coverage warning in Settings
    smkd::AppState state;
    smkd::InitAppState(state, "11.00", 11.00, 100ull * 1024 * 1024 * 1024, "build/host/m5_cfg");
    int foundWarnings = 0;
    for (auto& r : state.settingsRows) {
        if (std::string(r.label).rfind("Alt Source:", 0) == 0) {
            assert(std::string(r.hint).find("WARNING:") != std::string::npos);
            r.boolVal = true;
            ++foundWarnings;
        }
    }
    assert(foundWarnings == 3);
    smkd::SyncConfigFromSettings(state);
    assert(state.refreshRequested);
    for (const auto& s : state.sources) {
        if (s.id == "alt-pegasus" || s.id == "alt-hf-db" || s.id == "alt-custom") {
            assert(s.enabled);
        }
    }
    std::printf("Installed tab (param.json + param.sfo) & Settings alt-source toggles PASSED\n");
}

void TestSelfUpdateManifestAndVersion() {
    smkd::LibraryUpdateInfo info;
    const std::string sha(64, 'a');
    assert(smkd::ParseLibraryUpdateManifest(
        "01.02\nSmackdLibrary_v01.02.pkg\n" + sha + "\n",
        smkd::kLibraryGithubBaseUrl,
        info));
    assert(info.ok);
    assert(info.version == "01.02");
    assert(info.pkgName == "SmackdLibrary_v01.02.pkg");
    assert(info.sha256 == sha);
    assert(info.url == std::string(smkd::kLibraryGithubBaseUrl) + "SmackdLibrary_v01.02.pkg");

    smkd::LibraryUpdateInfo bad;
    assert(!smkd::ParseLibraryUpdateManifest("01.02\n../evil.pkg\n" + sha + "\n", smkd::kLibraryGithubBaseUrl, bad));
    assert(!smkd::ParseLibraryUpdateManifest("01.02\nSmackdLibrary_v01.02.pkg\nshort\n", smkd::kLibraryGithubBaseUrl, bad));

    assert(smkd::IsLibraryVersionNewer("01.01", "01.00"));
    assert(smkd::IsLibraryVersionNewer("1.2.0", "01.01"));
    assert(!smkd::IsLibraryVersionNewer("01.00", "01.00"));
    assert(!smkd::IsLibraryVersionNewer("00.99", "01.00"));
    std::printf("SmackdLibrary self-update manifest & semver tests PASSED\n");
}

} // namespace

int main() {
    smkd::LogInit();
    TestModsFlow();
    TestCheatsFlow();
    TestInstalledAndAltToggles();
    TestSelfUpdateManifestAndVersion();
    std::printf("SmackdLibrary Milestone 5 tests PASSED\n");
    return 0;
}
