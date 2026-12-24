// tests/ui_test.cpp
// C++17 / Milestone 2 UI shell verification: navigation, screens, states, OSK, and 5000-row 60fps perf / Host target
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

int main() {
    smkd::LogInit();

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
    smkd::InitAppState(state, "11.00", 250ull * 1024 * 1024 * 1024);
    assert(state.syntheticItems.size() == 5000);
    assert(state.screen == smkd::ScreenId::Home);

    smkd::InputController input;
    uint64_t now = 1000000ull;

    // 1. Stick deadzone + initial delay + repeat timing check
    smkd::RawPadState raw{};
    raw.connected = true;
    raw.leftX = 20; // inside deadzone (<= 48)
    assert(input.ProcessRaw(raw, now).empty());
    raw.leftX = 100; // Right pressed
    auto b1 = input.ProcessRaw(raw, now + 10000);
    assert(b1.size() == 1 && b1[0] == smkd::PadButton::Right);
    assert(input.ProcessRaw(raw, now + 200000).empty()); // before 350ms initial delay
    auto b2 = input.ProcessRaw(raw, now + 370000);        // after 350ms initial delay
    assert(b2.size() == 1 && b2[0] == smkd::PadButton::Right);
    raw.leftX = 0;
    input.ProcessRaw(raw, now + 400000);

    // 2. Focus wrap on Home, Cross activates Browse Games
    assert(input.DispatchButton(state, smkd::PadButton::Left, now));
    assert(state.homeFocus == 7); // wrapped 0 -> 7
    assert(state.screen == smkd::ScreenId::Home); // focus alone never activates
    assert(input.DispatchButton(state, smkd::PadButton::Right, now));
    assert(state.homeFocus == 0);
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now));
    assert(state.screen == smkd::ScreenId::Browse);
    assert(state.activeTab == smkd::TabId::Games);

    // 3. L1/R1 cycles tabs, L2/R2 jumps 5 tabs, wraps at edges
    assert(input.DispatchButton(state, smkd::PadButton::R1, now));
    assert(state.activeTab == smkd::TabId::Updates);
    assert(input.DispatchButton(state, smkd::PadButton::R2, now));
    assert(state.activeTab == smkd::TabId::Apps); // 1 + 5 = 6 (Apps)
    assert(input.DispatchButton(state, smkd::PadButton::L2, now));
    assert(state.activeTab == smkd::TabId::Updates);
    assert(input.DispatchButton(state, smkd::PadButton::L1, now));
    assert(state.activeTab == smkd::TabId::Games);
    assert(input.DispatchButton(state, smkd::PadButton::L1, now));
    assert(state.activeTab == smkd::TabId::Settings); // wrapped 0 -> 13 (Settings)
    assert(state.screen == smkd::ScreenId::Settings);

    // 4. Settings: toggle, cycle, OSK confirm & cancel returning focus to row, and About
    assert(state.settingsFocus == 1); // Text row: Games Catalog URL
    const std::string origUrl = state.settingsRows[1].textVal;
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now));
    assert(state.overlay == smkd::OverlayId::Keyboard);
    assert(input.DispatchButton(state, smkd::PadButton::Circle, now)); // cancel returns focus
    assert(state.overlay == smkd::OverlayId::None);
    assert(state.settingsFocus == 1);
    assert(state.settingsRows[1].textVal == origUrl);

    // Confirm OSK edit (type one char + Options confirm)
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now));
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now)); // types '1'
    assert(input.DispatchButton(state, smkd::PadButton::Options, now));
    assert(state.overlay == smkd::OverlayId::None);
    assert(state.settingsFocus == 1);
    assert(state.settingsRows[1].textVal == origUrl + "1");

    // Toggle row (row 2)
    assert(input.DispatchButton(state, smkd::PadButton::Down, now));
    assert(state.settingsFocus == 2);
    const bool beforeToggle = state.settingsRows[2].boolVal;
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now));
    assert(state.settingsRows[2].boolVal == !beforeToggle);

    // Reach About from Settings via Options -> Open About (index 6)
    assert(input.DispatchButton(state, smkd::PadButton::Triangle, now));
    assert(state.overlay == smkd::OverlayId::Options);
    for (int k = 0; k < 6; ++k) {
        assert(input.DispatchButton(state, smkd::PadButton::Down, now));
    }
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now));
    assert(state.screen == smkd::ScreenId::About);
    smkd::DrawFrame(draw, state, now);

    // Circle backs out to Settings, then back to Home
    assert(input.DispatchButton(state, smkd::PadButton::Circle, now));
    assert(state.screen == smkd::ScreenId::Settings);
    assert(input.DispatchButton(state, smkd::PadButton::Circle, now));
    assert(state.screen == smkd::ScreenId::Home);

    // 5. Detail screen reachable from Browse, and Loading / Empty / Error states
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now)); // Browse Games
    assert(state.screen == smkd::ScreenId::Browse);
    assert(input.DispatchButton(state, smkd::PadButton::Cross, now)); // Detail
    assert(state.screen == smkd::ScreenId::Detail);
    smkd::DrawFrame(draw, state, now);
    assert(input.DispatchButton(state, smkd::PadButton::Circle, now)); // Back to Browse
    assert(state.screen == smkd::ScreenId::Browse);

    // Empty & Error & Loading states render cleanly (including 0 synthetic items)
    state.gridMode = smkd::GridStatusMode::Loading;
    smkd::DrawFrame(draw, state, now);
    state.gridMode = smkd::GridStatusMode::Empty;
    smkd::DrawFrame(draw, state, now);
    state.gridMode = smkd::GridStatusMode::Error;
    smkd::DrawFrame(draw, state, now);

    auto savedItems = state.syntheticItems;
    state.syntheticItems.clear();
    state.gridMode = smkd::GridStatusMode::Normal;
    smkd::DrawFrame(draw, state, now);
    state.syntheticItems = std::move(savedItems);

    // 6. Benchmark 60 frames scrolling through the 5,000-row virtualized grid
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
        if (us > maxUs) {
            maxUs = us;
        }
    }
    const double avgMs = static_cast<double>(totalUs) / 60000.0;
    const double maxMs = static_cast<double>(maxUs) / 1000.0;
    std::printf("SmackdLibrary UI shell tests PASSED (5000-row virtualized grid: avg %.2f ms, max %.2f ms)\n",
                avgMs, maxMs);
    assert(avgMs < 16.67);
    return 0;
}
