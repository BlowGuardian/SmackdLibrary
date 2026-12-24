// tests/catalog_test.cpp
// C++17 / Milestone 3 hostile JSON fixtures, cache/304/stale tests, search/merge/update eval, and 6000-entry perf suite / Host target
#include "catalog.hpp"
#include "config.hpp"
#include "draw.hpp"
#include "http.hpp"
#include "log.hpp"
#include "sources.hpp"
#include "system.hpp"
#include "updates_eval.hpp"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {

size_t ReadVmRssKb() {
    std::ifstream f("/proc/self/status");
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("VmRSS:", 0) == 0) {
            size_t kb = 0;
            std::sscanf(line.c_str() + 6, "%zu", &kb);
            return kb;
        }
    }
    return 0;
}

void RunHostileFixtures() {
    smkd::CatalogSource src{"test-games", "https://example.com/games.json", "games", true, 100, false, {}};
    smkd::StringInterner interner;

    // 1. Truncated JSON
    {
        auto r = smkd::ParseSourceJson("{\"DATA\":{\"https://a/1.pkg\":{\"title_id\":\"CUSA00001\"", src, interner);
        assert(!r.ok);
    }
    // 2. Non-object root (array, number, string)
    {
        assert(!smkd::ParseSourceJson("[1,2,3]", src, interner).ok);
        assert(!smkd::ParseSourceJson("42", src, interner).ok);
        assert(!smkd::ParseSourceJson("\"hello\"", src, interner).ok);
    }
    // 3. Missing DATA & wrong DATA type
    {
        assert(!smkd::ParseSourceJson("{\"other\":{}}", src, interner).ok);
        assert(!smkd::ParseSourceJson("{\"DATA\":[1,2,3]}", src, interner).ok);
        assert(!smkd::ParseSourceJson("{\"DATA\":null}", src, interner).ok);
    }
    // 4. Empty DATA
    {
        auto r = smkd::ParseSourceJson("{\"DATA\":{}}", src, interner);
        assert(r.ok && r.parsedCount == 0 && r.skippedCount == 0);
    }
    // 5. UTF-8 BOM + nulls + wrong field types + huge numbers + unicode/emoji + missing size/version + missing title_id
    {
        std::string bomJson = "\xEF\xBB\xBF";
        bomJson += R"({
          "DATA": {
            "https://x/ok1.pkg": {
              "title_id": "CUSA00900",
              "name": "Élden Rîng 🎮🔥",
              "category": "wrong_ignored_cat",
              "region": "eur",
              "size": 1e308,
              "min_fw": "9.00"
            },
            "https://x/ok2.pkg": {
              "title_id": "CUSA00901",
              "name": "No Size Or Ver",
              "size": -500,
              "version": null,
              "online": null,
              "backport": "not_bool"
            },
            "https://x/skip_no_tid.pkg": {
              "name": "Missing TitleID",
              "size": 1024
            },
            "https://x/skip_null_name.pkg": {
              "title_id": "CUSA00902",
              "name": null,
              "size": "abc"
            },
            "https://x/skip_bad_obj.pkg": 12345
          }
        })";
        auto r = smkd::ParseSourceJson(bomJson, src, interner);
        assert(r.ok);
        assert(r.parsedCount == 2);
        assert(r.skippedCount == 3);
        assert(interner.Get(r.entries[0].categoryId) == "games"); // came from source, not entry
        assert(interner.Get(r.entries[0].regionId) == "EUR");
        assert(r.entries[0].sizeBytes == 0); // 1e308 safely clamped/zeroed
        assert(r.entries[0].online == smkd::OnlineState::Unknown);
        assert(std::string(smkd::OnlineBadgeText(r.entries[0].online)) == "ONLINE ?");
        assert(std::string(r.entries[1].version) == "00.00");
        assert(r.entries[1].online == smkd::OnlineState::Unknown);
    }
    // 6. 1 MB single string inside an entry
    {
        std::string hugeStr(1024 * 1024, 'A');
        std::string doc = std::string("{\"DATA\":{\"https://x/big.pkg\":{\"title_id\":\"CUSA11111\",\"name\":\"") +
                          hugeStr + "\",\"description\":\"" + hugeStr + "\"}}}";
        auto r = smkd::ParseSourceJson(doc, src, interner);
        assert(r.ok && r.parsedCount == 1);
        assert(r.slab.Copy(r.entries[0].nameRef).size() <= 512);
    }
    // 7. 64 MB parse hard ceiling check (explicit small ceiling + oversized 65 MB document ceiling abort)
    {
        std::string doc = "{\"DATA\":{\"https://x/a.pkg\":{\"title_id\":\"CUSA11111\",\"name\":\"Big\",\"size\":10}}}";
        auto r = smkd::ParseSourceJson(doc, src, interner, 64);
        assert(!r.ok && r.error.find("ceiling") != std::string::npos);

        // Verify raw > 64 MB document aborts cleanly before tokenizing without OOM
        std::string overCeiling(65ull * 1024ull * 1024ull, ' ');
        overCeiling[0] = '{';
        overCeiling[overCeiling.size() - 1] = '}';
        auto rBig = smkd::ParseSourceJson(overCeiling, src, interner, smkd::BumpArena::kDefaultCeiling);
        assert(!rBig.ok && rBig.error.find("ceiling") != std::string::npos);
        const size_t rssAfterAbortKb = ReadVmRssKb();
        if (rssAfterAbortKb > 0) {
            assert((static_cast<double>(rssAfterAbortKb) / 1024.0) < 96.0);
        }
    }
    std::printf("Hostile JSON fixtures PASSED\n");
}

void RunMergeAndUpdateTests() {
    smkd::StringInterner interner;
    smkd::CatalogSource s1{"src-high", "https://a/g.json", "games", true, 100, false, {}};
    smkd::CatalogSource s2{"src-low", "https://b/g.json", "games", true, 50, false, {}};
    smkd::CatalogSource sUpd{"src-upd", "https://a/u.json", "updates", true, 99, false, {}};
    smkd::CatalogSource sDlc{"src-dlc", "https://a/d.json", "dlc", true, 98, false, {}};

    const char* j1 = R"({"DATA":{"https://a/g1.pkg":{"title_id":"CUSA01000","name":"Game A","version":"01.00","size":1000,"online":"offline"}}})";
    const char* j2 = R"({"DATA":{"https://b/g1.pkg":{"title_id":"CUSA01000","name":"Game A Bigger","version":"01.01","size":2000,"online":"risky"}}})";
    const char* jU = R"({"DATA":{
        "https://a/u1.pkg":{"title_id":"CUSA01000","name":"Game A","version":"01.02","size":500,"min_fw":"9.00"},
        "https://a/u2.pkg":{"title_id":"CUSA01000","name":"Game A","version":"01.05","size":600,"min_fw":"9.00"},
        "https://a/u3.pkg":{"title_id":"CUSA01000","name":"Game A","version":"01.09","size":700,"min_fw":"12.00"}
    }})";
    const char* jD = R"({"DATA":{"https://a/d1.pkg":{"title_id":"CUSA01000","name":"DLC Pack 1","size":100}}})";

    std::vector<smkd::ParseResult> perSrc(4);
    perSrc[0] = smkd::ParseSourceJson(j1, s1, interner);
    perSrc[1] = smkd::ParseSourceJson(j2, s2, interner);
    perSrc[2] = smkd::ParseSourceJson(jU, sUpd, interner);
    perSrc[3] = smkd::ParseSourceJson(jD, sDlc, interner);

    auto snap = smkd::MergeAndIndexCatalog(perSrc, {s1, s2, sUpd, sDlc}, interner, 11.00, {"CUSA01000"}, 1);
    auto games = smkd::GetLinkedIndicesByCategory(*snap, "CUSA01000", "games");
    assert(games.size() == 1);
    const auto& winner = snap->entries[games[0]];
    assert(winner.sizeBytes == 2000);       // larger file size won
    assert(winner.sourceCount == 2);        // both sources recorded
    assert(winner.online == smkd::OnlineState::Risky);
    assert(winner.Favorite());

    // Update state machine
    auto upds = smkd::GetLinkedIndicesByCategory(*snap, "CUSA01000", "updates");
    assert(upds.size() == 3);
    std::vector<smkd::UpdateCandidate> cands;
    for (size_t idx : upds) {
        cands.push_back({idx, snap->entries[idx].version, snap->entries[idx].MinFw(), snap->entries[idx].Backport()});
    }
    auto evals = smkd::EvaluateUpdatesForTitle(cands, 11.00, "01.00", "01.02");
    assert(evals[0].verdict == smkd::UpdateVerdict::Installed); // 01.02 == installed
    assert(evals[1].verdict == smkd::UpdateVerdict::Needed);    // 01.05 > installed & <= 11.00
    assert(evals[2].verdict == smkd::UpdateVerdict::Blocked);   // 12.00 > 11.00
    assert(smkd::ParseVersionKey("malformed") == -1);

    // param.json installed version test
    const std::string metaDir = "build/host/appmeta_test/CUSA01000";
    smkd::EnsureDirectoryTree(metaDir);
    smkd::WriteWholeFile(metaDir + "/param.json", "{\"appVersion\":\"01.05\"}");
    assert(smkd::ReadInstalledTitleVersion("CUSA01000", "build/host/appmeta_test", "build/host/none") == "01.05");

    std::printf("Merge & update state machine tests PASSED\n");
}

void RunHttpCacheAndConfigTests() {
    const std::string cacheDir = "build/host/http_cache_test";
    smkd::EnsureDirectoryTree(cacheDir);
    smkd::CatalogSource src{"cache-test", "https://example.com/cache.json", "games", true, 100, false, {}};
    smkd::ClearSourceCache(cacheDir, src);

    int phase = 0;
    smkd::HttpSetMockTransport([&](const std::string&, const smkd::HttpRequestHeaders& req,
                                   long& status, std::string& body, std::string& etag,
                                   std::string& lastMod, std::string& err) -> bool {
        if (phase == 0) {
            status = 200;
            body = R"({"DATA":{"https://a/1.pkg":{"title_id":"CUSA22222","name":"Cached Game","size":100}}})";
            etag = "\"v1\"";
            lastMod = "Wed, 24 Dec 2026 00:00:00 GMT";
            return true;
        }
        if (phase == 1) {
            assert(req.ifNoneMatch == "\"v1\"");
            status = 304;
            return true;
        }
        status = 0;
        err = "Network down";
        return false;
    });

    auto r1 = smkd::FetchSourceWithCache(src, cacheDir, "");
    assert(r1.ok && r1.httpStatus == 200 && !r1.fromCache && !r1.staleCache);

    phase = 1;
    auto r2 = smkd::FetchSourceWithCache(src, cacheDir, "");
    assert(r2.ok && r2.httpStatus == 304 && r2.fromCache && !r2.staleCache);

    phase = 2;
    auto r3 = smkd::FetchSourceWithCache(src, cacheDir, "");
    assert(r3.ok && r3.fromCache && r3.staleCache); // offline stale cache fallback

    smkd::ClearSourceCache(cacheDir, src);
    auto r4 = smkd::FetchSourceWithCache(src, cacheDir, "");
    assert(!r4.ok); // no cache + no network -> error

    smkd::HttpSetMockTransport(nullptr);

    // Config & Sources persistence round-trip
    const std::string cfgPath = "build/host/test_config.json";
    smkd::AppConfig cfg;
    cfg.favorites.push_back("CUSA22222");
    auto& tf = smkd::GetTabFilter(cfg, "games");
    tf.region = "EUR";
    tf.onlineMode = smkd::OnlineFilterMode::OfflineOnly;
    tf.sortField = smkd::SortField::Size;
    tf.sortAscending = false;
    assert(smkd::SaveAppConfig(cfgPath, cfg));
    smkd::AppConfig loaded;
    assert(smkd::LoadAppConfig(cfgPath, loaded));
    assert(loaded.favorites.size() == 1 && loaded.favorites[0] == "CUSA22222");
    assert(loaded.tabFilters["games"].region == "EUR");
    assert(loaded.tabFilters["games"].onlineMode == smkd::OnlineFilterMode::OfflineOnly);
    assert(loaded.tabFilters["games"].sortField == smkd::SortField::Size);
    assert(!loaded.tabFilters["games"].sortAscending);

    std::printf("HTTP cache / 304 / stale fallback & config tests PASSED\n");
}

void RunPerfAndConcurrencyBench() {
    // Generate 6,000-entry REAL-SHAPED JSON payload (description, 3 genres, 4 screenshot URLs, cover_url, content_id, etc.)
    std::string bigJson;
    bigJson.reserve(6500000);
    bigJson += "{\"DATA\":{";
    const char* genrePool[6] = {"Action", "Adventure", "RPG", "Shooter", "Racing", "Indie"};
    const std::string sampleDesc =
        "Explore a sprawling hand-crafted open world with upgraded PS4 Pro rendering, full trophy support, "
        "photorealistic dynamic weather, deep RPG progression, and standalone offline campaign challenges. "
        "Includes 60fps performance mode compatibility, dual-audio tracks, and expanded post-launch story quests.";
    for (int i = 0; i < 6000; ++i) {
        if (i > 0) bigJson += ",";
        char row[1200];
        const char* title = (i == 4200) ? "Élden Rîng Deluxe" : (i == 100) ? "Ascension of Elden" : "Bench Action Odyssey";
        const char* g0 = genrePool[i % 6];
        const char* g1 = genrePool[(i + 1) % 6];
        const char* g2 = genrePool[(i + 2) % 6];
        std::snprintf(row, sizeof(row),
                      "\"https://cdn.example.com/ps4/pkgs/CUSA%05d_v01.%02d.pkg\":{"
                      "\"title_id\":\"CUSA%05d\",\"name\":\"%s %04d\","
                      "\"version\":\"01.%02d\",\"region\":\"%s\",\"release\":\"11-15-2024\","
                      "\"size\":%llu,\"min_fw\":\"9.00\",\"online\":\"%s\","
                      "\"content_id\":\"UP0001-CUSA%05d_00-GAME000000000000\","
                      "\"cover_url\":\"https://image.api.playstation.com/vulcan/ap/rnd/202411/cusa%05d.png\","
                      "\"genres\":[\"%s\",\"%s\",\"%s\"],"
                      "\"description\":\"%s\","
                      "\"screenshots\":["
                      "\"https://image.api.playstation.com/vulcan/ap/rnd/202411/ss/%05d_1.jpg\","
                      "\"https://image.api.playstation.com/vulcan/ap/rnd/202411/ss/%05d_2.jpg\","
                      "\"https://image.api.playstation.com/vulcan/ap/rnd/202411/ss/%05d_3.jpg\","
                      "\"https://image.api.playstation.com/vulcan/ap/rnd/202411/ss/%05d_4.jpg\"]}",
                      20000 + i, i % 20, 20000 + i, title, i, i % 20, (i % 2 == 0) ? "USA" : "EUR",
                      1000000000ULL + static_cast<unsigned long long>(i) * 1000000ULL,
                      (i % 3 == 0) ? "offline" : "risky", 20000 + i, 20000 + i, g0, g1, g2,
                      sampleDesc.c_str(), i, i, i, i);
        bigJson += row;
    }
    bigJson += "}}";

    smkd::CatalogSource src{"bench-6k", "https://cdn.example.com/games.json", "games", true, 100, false, {}};
    smkd::StringInterner interner;
    const std::string benchSidecarDir = "build/host/perf_meta";

    const auto p0 = std::chrono::steady_clock::now();
    smkd::ParseResult parsed = smkd::ParseSourceJson(bigJson, src, interner, smkd::BumpArena::kDefaultCeiling, benchSidecarDir);
    assert(parsed.ok && parsed.parsedCount == 6000);
    std::vector<smkd::ParseResult> perSrc(1);
    perSrc[0] = std::move(parsed);
    auto snap = smkd::MergeAndIndexCatalog(perSrc, {src}, interner, 11.00, {}, 1);
    const auto p1 = std::chrono::steady_clock::now();
    const double parseMs = std::chrono::duration<double, std::milli>(p1 - p0).count();

    // Free raw JSON text buffer before checking resident catalog memory
    {
        std::string tmp;
        tmp.swap(bigJson);
    }

    // Verify URL prefix + genre interning kept interner small (< 64 unique strings for 6k entries)
    assert(snap->interner.Count() < 64);
    assert(snap->entries[4200].HasSidecar());
    assert(snap->EntryCoverUrl(snap->entries[4200]) ==
           "https://image.api.playstation.com/vulcan/ap/rnd/202411/cusa24200.png");

    // Verify lazy sidecar load (descriptions + 4 screenshots NOT in RAM until loaded here)
    smkd::TitleSidecar loadedSc;
    assert(smkd::LoadTitleSidecar(benchSidecarDir, snap->interner, snap->entries[4200], loadedSc));
    assert(loadedSc.description == sampleDesc);
    assert(loadedSc.screenshots.size() == 4);

    // Accent-insensitive prefix vs substring ranking + < 50 ms search check
    smkd::TabFilterConfig tf;
    const auto s0 = std::chrono::steady_clock::now();
    auto qRes = smkd::QueryCatalog(*snap, "games", tf, "elden", 11.00);
    const auto s1 = std::chrono::steady_clock::now();
    const double searchMs = std::chrono::duration<double, std::milli>(s1 - s0).count();
    assert(qRes.totalMatches == 2);
    // Prefix match ("Élden Rîng Deluxe") ranked ahead of substring ("Ascension of Elden")
    assert(snap->EntryName(snap->entries[qRes.indices[0]]).find("Deluxe") != std::string::npos);

    // 200-cap check
    auto allRes = smkd::QueryCatalog(*snap, "games", tf, "", 11.00);
    assert(allRes.totalMatches == 6000);
    assert(allRes.indices.size() == 200);

    const size_t catalogOnlyRssKb = ReadVmRssKb();
    const double catalogOnlyRssMb = static_cast<double>(catalogOnlyRssKb) / 1024.0;
    const double residentBytesMb =
        static_cast<double>(snap->entries.size() * sizeof(smkd::CatalogEntry) +
                            snap->slab.Bytes() +
                            snap->byTitleId.size() * sizeof(smkd::TitleIndexRow)) / (1024.0 * 1024.0);

    // Concurrent worker parse while rendering 60 frames on main thread
    std::string fontBytes;
    assert(smkd::ReadWholeFile("assets/fonts/NotoSans-Regular.ttf", fontBytes));
    smkd::DrawContext draw;
    assert(draw.InitFontAtlas(fontBytes));
    draw.InitBackdrop(nullptr, nullptr);

    smkd::AppState uiState;
    smkd::InitAppState(uiState, "11.00", 11.00, 200ull * 1024 * 1024 * 1024, "build/host/perf_data");
    uiState.catalog = snap;
    smkd::SwitchTab(uiState, smkd::TabId::Games);

    // Minimal valid worker payload to test concurrent render while worker parses
    const std::string workerJson =
        "{\"DATA\":{\"https://cdn.example.com/w1.pkg\":{\"title_id\":\"CUSA55555\",\"name\":\"Worker Test\",\"size\":1024}}}";
    smkd::HttpSetMockTransport([&](const std::string&, const smkd::HttpRequestHeaders&,
                                   long& status, std::string& body, std::string&, std::string&, std::string&) -> bool {
        status = 200;
        body = workerJson;
        return true;
    });

    smkd::CatalogEngine engine;
    engine.StartRefresh({src}, "build/host/perf_cache", "", 11.00, {});

    double maxFrameMs = 0.0;
    for (int f = 0; f < 60; ++f) {
        const auto f0 = std::chrono::steady_clock::now();
        smkd::DrawFrame(draw, uiState, static_cast<uint64_t>(f) * 16667ull);
        const auto f1 = std::chrono::steady_clock::now();
        const double fMs = std::chrono::duration<double, std::milli>(f1 - f0).count();
        if (fMs > maxFrameMs) maxFrameMs = fMs;
    }
    while (engine.IsLoading()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    smkd::HttpSetMockTransport(nullptr);

    const size_t rssKb = ReadVmRssKb();
    const double rssMb = static_cast<double>(rssKb) / 1024.0;
    std::printf("Perf 6000 real-shaped entries: parse+index=%.2f ms (<400), search=%.3f ms (<50), maxFrameDuringWorker=%.2f ms (<16.6), "
                "struct+slab=%.2f MB, catalogVmRSS=%.2f MB, totalVmRSS=%.2f MB (<64 MB)\n",
                parseMs, searchMs, maxFrameMs, residentBytesMb, catalogOnlyRssMb, rssMb);

    assert(parseMs < 400.0);
    assert(searchMs < 50.0);
    assert(maxFrameMs < 16.6);
    if (catalogOnlyRssKb > 0) {
        assert(catalogOnlyRssMb < 64.0);
    }
    if (rssKb > 0) {
        assert(rssMb < 64.0);
    }
}

void RunRealCatalogMemoryAudit() {
    const std::string dir = "build/host/real_catalog";
    const char* files[3] = {"games.json", "dlc.json", "updates.json"};
    const char* cats[3] = {"games", "dlc", "updates"};
    smkd::StringInterner interner;
    std::vector<smkd::ParseResult> perSrc(3);
    std::vector<smkd::CatalogSource> srcs;
    size_t loadedFiles = 0;

    for (int i = 0; i < 3; ++i) {
        std::string raw;
        smkd::CatalogSource s{"real-" + std::string(cats[i]), "https://real/" + std::string(files[i]), cats[i], true, 100 - i, true, {}};
        srcs.push_back(s);
        if (smkd::ReadWholeFile(dir + "/" + files[i], raw)) {
            auto pr = smkd::ParseSourceJson(raw, s, interner, smkd::BumpArena::kDefaultCeiling, "build/host/real_meta");
            if (pr.ok) {
                perSrc[static_cast<size_t>(i)] = std::move(pr);
                ++loadedFiles;
            }
        }
    }

    if (loadedFiles == 0) {
        std::printf("Real catalog audit skipped (offline / no build/host/real_catalog files)\n");
        return;
    }

    auto snap = smkd::MergeAndIndexCatalog(perSrc, srcs, interner, 11.00, {}, 1);
    const double rssMb = static_cast<double>(ReadVmRssKb()) / 1024.0;
    const double structMb = static_cast<double>(snap->entries.size() * sizeof(smkd::CatalogEntry) + snap->slab.Bytes()) / (1024.0 * 1024.0);
    std::printf("Real catalog audit (games+dlc+updates): entries=%zu, residentStruct+slab=%.2f MB, VmRSS=%.2f MB (<64 MB)\n",
                snap->entries.size(), structMb, rssMb);
    assert(snap->entries.size() > 0);
    if (rssMb > 0.0) {
        assert(rssMb < 64.0);
    }
}

} // namespace

int main() {
    smkd::LogInit();
    RunHostileFixtures();
    RunMergeAndUpdateTests();
    RunHttpCacheAndConfigTests();
    RunPerfAndConcurrencyBench();
    RunRealCatalogMemoryAudit();
    std::printf("SmackdLibrary Milestone 3/4 catalog tests PASSED\n");
    return 0;
}
