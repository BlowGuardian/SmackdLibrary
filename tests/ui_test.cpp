// tests/ui_test.cpp
// C++17 / Milestone 2 & 3 UI shell verification: navigation, screens, states, OSK, and 5000-row 60fps perf / Host target
#include "catalog.hpp"
#include "draw.hpp"
#include "input.hpp"
#include "log.hpp"
#include "platform.hpp"
#include "state.hpp"
#include "system.hpp"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

int main() {
    smkd::LogInit();

    const std::string testDir = "build/host/ui_test_data";
    std::remove((testDir + "/config.json").c_str());
    std::remove((testDir + "/sources.json").c_str());
    smkd::EnsureDirectoryTree(testDir + "/cache");

    std::string fontBytes;
    assert(smkd::ReadWholeFile("assets/fonts/NotoSans-Regular.ttf", fontBytes));

    smkd::ImageBuffer pic1Img, coverImg;
    std::string tmp;
    if (smkd::ReadWholeFile("sce_sys/pic1.png", tmp)) {
        smkd::DecodePngOrJpg(tmp.data(), tmp.size(), pic1Img);
    }
    if (smkd::ReadWholeFile("assets/images/placeholder_cover.png", tmp)) {
        smkd::DecodePngOrJpg(tmp.data(), tmp.size(), coverImg);
    }

    smkd::DrawContext draw;
    assert(draw.InitFontAtlas(fontBytes));
    draw.InitBackdrop(&pic1Img, &coverImg);

    smkd::AppState state;
    smkd::InitAppState(state, "11.00", 11.00, 250ull * 1024 * 1024 * 1024, testDir);
    assert(state.screen == smkd::ScreenId::Home);

    // Populate a 5,000-entry catalog snapshot to exercise virtualized browse + filters + detail grouping
    smkd::StringInterner interner;
    std::vector<smkd::ParseResult> perSrc(1);
    perSrc[0].entries.resize(5000);
    const uint16_t catGames = interner.Intern("games");
    const uint16_t regUsa = interner.Intern("USA");
    const uint16_t srcId = interner.Intern("dinos-games");
    const uint16_t urlPfx = interner.Intern("https://example.com/");
    for (size_t i = 0; i < 5000; ++i) {
        auto& e = perSrc[0].entries[i];
        char buf[64];
        std::snprintf(buf, sizeof(buf), "Test Title #%04zu", i + 1);
        e.nameRef = perSrc[0].slab.Add(buf);
        e.foldedNameRef = perSrc[0].slab.Add(smkd::FoldAccentLower(buf));
        std::snprintf(buf, sizeof(buf), "CUSA%05zu", 10000 + i);
        smkd::TryPackTitleId(buf, 9, e.titleId);
        e.urlPrefixId = urlPfx;
        e.urlSuffix = perSrc[0].slab.Add(std::string(buf) + ".pkg");
        e.categoryId = catGames;
        e.regionId = regUsa;
        e.AddSourceId(srcId);
        e.SetVersion("01.00");
        e.versionKey = 100;
        e.sizeBytes = 2ull * 1024 * 1024 * 1024;
        std::snprintf(e.sizeText, sizeof(e.sizeText), "2.0 GB");
        e.SetMinFw(9.00);
    }
    state.catalog = smkd::MergeAndIndexCatalog(perSrc, state.sources, interner, 11.00, {}, 1);
    smkd::RefreshActiveQuery(state);
    assert(state.activeQuery.totalMatches == 5000);
    assert(state.activeQuery.indices.size() == 200);

    smkd::InputController input;
    uint64_t now = 1000000ull;

    // 1. Stick deadzone + initial delay + repeat
    smkd::RawPadState raw{};
    raw.connected = true;
    raw.leftX = 20;
    assert(input.ProcessRaw(raw, now).empty());
    raw.leftX = 100;
    auto b1 = input.ProcessRaw(raw, now + 10000);
    assert(b1.size() == 1 && b1[0] == smkd::PadButton::Right);
    assert(input.ProcessRaw(raw, now + 200000).empty());
    auto b2 = input.ProcessRaw(raw, now + 370000);
    assert(b2.size() == 1 && b2[0] == smkd::PadButton::Right);
    raw.leftX = 0;
    input.ProcessRaw(raw, now + 400000);

    // 2. Home navigation + Browse + 14-tab L1/R1/L2/R2
    assert(input.DispatchButton(state, smkd::PadButton::Left, now));
    assert(state.homeFocus == 7);
    assert(input.DispatchButton(state, smkd::PadButton::Right, now));
    assert(state.homeFocus == 0);
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now));
    assert(state.screen == smkd::ScreenId::Browse);
    assert(state.activeTab == smkd::TabId::Games);

    assert(input.DispatchButton(state, smkd::PadButton::R1, now));
    assert(state.activeTab == smkd::TabId::Updates);
    assert(input.DispatchButton(state, smkd::PadButton::R2, now));
    assert(state.activeTab == smkd::TabId::Apps);
    assert(input.DispatchButton(state, smkd::PadButton::L2, now));
    assert(state.activeTab == smkd::TabId::Updates);
    assert(input.DispatchButton(state, smkd::PadButton::L1, now));
    assert(state.activeTab == smkd::TabId::Games);
    assert(input.DispatchButton(state, smkd::PadButton::L1, now));
    assert(state.activeTab == smkd::TabId::Settings);
    assert(state.screen == smkd::ScreenId::Settings);

    // 3. Settings -> Sources & Filters & OnlineInfo & About reachable via controller
    assert(state.settingsFocus == 1); // Manage Catalog Sources
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now));
    assert(state.screen == smkd::ScreenId::Sources);
    smkd::DrawFrame(draw, state, now);
    assert(input.DispatchButton(state, smkd::PadButton::Circle, now));
    assert(state.screen == smkd::ScreenId::Settings);

    // Options -> Download & Install Queue (index 0), then Search & Filters (index 1)
    assert(input.DispatchButton(state, smkd::PadButton::Triangle, now));
    assert(state.overlay == smkd::OverlayId::Options);
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now));
    assert(state.screen == smkd::ScreenId::Queue);
    smkd::DrawFrame(draw, state, now);
    assert(input.DispatchButton(state, smkd::PadButton::Circle, now));
    assert(state.screen == smkd::ScreenId::Settings);

    assert(input.DispatchButton(state, smkd::PadButton::Triangle, now));
    assert(state.overlay == smkd::OverlayId::Options);
    assert(input.DispatchButton(state, smkd::PadButton::Down, now));
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now));
    assert(state.screen == smkd::ScreenId::Filters);
    smkd::DrawFrame(draw, state, now);

    // Open OSK for Search Query, cancel, then edit & confirm
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now));
    assert(state.overlay == smkd::OverlayId::Keyboard);
    assert(input.DispatchButton(state, smkd::PadButton::Circle, now));
    assert(state.overlay == smkd::OverlayId::None);
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now));
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now)); // types '1'
    assert(input.DispatchButton(state, smkd::PadButton::Options, now));
    assert(state.searchQuery == "1");
    assert(input.DispatchButton(state, smkd::PadButton::Square, now)); // reset search & filters
    assert(state.searchQuery.empty());

    assert(input.DispatchButton(state, smkd::PadButton::Circle, now)); // Back to Settings
    assert(input.DispatchButton(state, smkd::PadButton::Circle, now)); // Back to Home

    // 4. Detail + OnlineInfo + Loading/Empty/Error render checks
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now)); // Browse
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now)); // Detail
    assert(state.screen == smkd::ScreenId::Detail);
    smkd::DrawFrame(draw, state, now);
    assert(input.DispatchButton(state, smkd::PadButton::Circle, now));
    assert(state.screen == smkd::ScreenId::Browse);

    state.gridMode = smkd::GridStatusMode::Loading;
    smkd::DrawFrame(draw, state, now);
    state.gridMode = smkd::GridStatusMode::Empty;
    smkd::DrawFrame(draw, state, now);
    state.gridMode = smkd::GridStatusMode::Error;
    smkd::DrawFrame(draw, state, now);
    state.gridMode = smkd::GridStatusMode::Normal;

    // 5. Frame timing benchmark scrolling virtualized grid
    uint64_t totalUs = 0;
    uint64_t maxUs = 0;
    for (int f = 0; f < 60; ++f) {
        input.DispatchButton(state, smkd::PadButton::Down, now);
        const auto t0 = std::chrono::steady_clock::now();
        smkd::DrawFrame(draw, state, now);
        const auto t1 = std::chrono::steady_clock::now();
        const uint64_t us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
        totalUs += us;
        if (us > maxUs) maxUs = us;
    }
    std::printf("SmackdLibrary UI shell tests PASSED (avg %.2f ms, max %.2f ms)\n",
                static_cast<double>(totalUs) / 60000.0, static_cast<double>(maxUs) / 1000.0);
    assert((static_cast<double>(totalUs) / 60000.0) < 16.67);
    return 0;
}
