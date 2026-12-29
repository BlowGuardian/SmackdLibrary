// src/ui/home_screen.cpp
// C++17 / Home screen with #Get Smackd watermark, status strip, and quick action bar / PS4 + Host / SmackdLibrary target
#include "ui/screens.hpp"
#include "input.hpp"
#include "theme.hpp"

#include <cstdio>

namespace smkd {
namespace {

struct HomeAction {
    const char* title;
    const char* subtitle;
    TabId targetTab;
    ScreenId specialScreen; // Browse/Settings handled via SwitchTab unless special
    bool useSpecial;
};

constexpr HomeAction kHomeActions[] = {
    {"Browse Games", "Commercial FPKG catalog", TabId::Games, ScreenId::Browse, false},
    {"Updates", "FW-checked title patches", TabId::Updates, ScreenId::Browse, false},
    {"DLC", "Add-on packages & status", TabId::DLC, ScreenId::Browse, false},
    {"Download Queue", "Progress, pause/resume & BGFT", TabId::Games, ScreenId::Queue, true},
    {"Mods", "GoldHEN XML game patches", TabId::Mods, ScreenId::Browse, false},
    {"Cheats", "JSON / SHN / MC4 cheat drops", TabId::Cheats, ScreenId::Browse, false},
    {"Sources & Cache", "Edit URLs, retry & diagnostics", TabId::Settings, ScreenId::Sources, true},
    {"Settings", "Paths, filters & preferences", TabId::Settings, ScreenId::Settings, false}
};
constexpr int kHomeActionCount = static_cast<int>(sizeof(kHomeActions) / sizeof(kHomeActions[0]));

void FormatBytes(uint64_t bytes, char* out, size_t cap) {
    const double gb = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
    if (gb >= 1.0) {
        std::snprintf(out, cap, "%.1f GB", gb);
    } else {
        const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
        std::snprintf(out, cap, "%.0f MB", mb);
    }
}

} // namespace

void RenderHomeScreen(DrawContext& ctx, const AppState& state) {
    if (state.config.showWatermark) {
        ctx.DrawText("#Get Smackd", 1060, 415, DrawContext::Size72, 0x1A2136u, 820);
    }

    ctx.FillRoundedRect(48, 176, 1824, 240, 18, theme::kBgSurface, 235);
    ctx.StrokeRoundedRect(48, 176, 1824, 240, 18, 2, theme::kBorderSubtle);

    ctx.DrawText("SmackdLibrary", 88, 260, DrawContext::Size48, theme::kTextPrimary, 700);
    ctx.DrawText("#Get Smackd — Native PS4 FPKG Catalog, Mods & Cheats", 88, 312, DrawContext::Size26, theme::kAccentSoft, 1100);
    if (state.catalog && state.catalog->allFailed && !state.catalog->errorBanner.empty()) {
        ctx.DrawText(state.catalog->errorBanner.c_str(), 88, 366, DrawContext::Size22, theme::kStatusError, 1600);
    } else {
        ctx.DrawText("Bundled sources load automatically on launch. Press Cross to open any section or Triangle for Search & Filters.",
                     88, 366, DrawContext::Size22, theme::kTextSecondary, 1600);
    }

    // Status strip
    ctx.FillRoundedRect(48, 444, 1824, 104, 14, theme::kBgCard, 235);
    ctx.StrokeRoundedRect(48, 444, 1824, 104, 14, 1, theme::kBorderSubtle);

    char freeBuf[32];
    FormatBytes(state.status.freeBytes, freeBuf, sizeof(freeBuf));
    char srcBuf[48];
    const size_t totalEntries = state.catalog ? state.catalog->entries.size() : 0;
    std::snprintf(srcBuf, sizeof(srcBuf), "%d src / %zu pkgs", state.status.sourceCount, totalEntries);
    char instBuf[32];
    std::snprintf(instBuf, sizeof(instBuf), "%d titles", state.status.installedCount);

    const char* netLabel = !state.catalog ? "Fetching..."
                           : (state.catalog->allFailed ? "Fetch Error"
                              : (state.offlineCacheBanner ? "Offline Cache" : "Online"));
    const uint32_t netColor = !state.catalog ? theme::kAccentSoft
                              : (state.catalog->allFailed ? theme::kStatusError
                                 : (state.offlineCacheBanner ? theme::kStatusWarn : theme::kStatusOk));

    struct StatCol {
        const char* label;
        const char* val;
        uint32_t color;
    };
    const StatCol stats[5] = {
        {"FIRMWARE", state.status.firmware.c_str(), theme::kTextPrimary},
        {"FREE SPACE", freeBuf, theme::kTextPrimary},
        {"CATALOG", netLabel, netColor},
        {"SOURCES", srcBuf, theme::kTextPrimary},
        {"INSTALLED", instBuf, theme::kTextPrimary}
    };

    const int colW = 350;
    for (int i = 0; i < 5; ++i) {
        const int sx = 88 + i * colW;
        ctx.DrawText(stats[i].label, sx, 482, DrawContext::Size16, theme::kTextMuted, colW - 20);
        ctx.DrawText(stats[i].val, sx, 520, DrawContext::Size26, stats[i].color, colW - 20);
    }

    ctx.DrawText("Quick Actions", 48, 606, DrawContext::Size26, theme::kTextPrimary, 400);

    const int cardW = 438;
    const int cardH = 148;
    const int gapX = 24;
    const int gapY = 24;
    const int startY = 632;

    for (int i = 0; i < kHomeActionCount; ++i) {
        const int col = i % 4;
        const int row = i / 4;
        const int cx = 48 + col * (cardW + gapX);
        const int cy = startY + row * (cardH + gapY);
        const bool focused = (i == state.homeFocus);

        ctx.FillRoundedRect(cx, cy, cardW, cardH, 14, focused ? theme::kBgSurfaceAlt : theme::kBgSurface, 240);
        ctx.StrokeRoundedRect(cx, cy, cardW, cardH, 14, 1, theme::kBorderSubtle);
        if (focused) {
            ctx.DrawFocusRing(cx, cy, cardW, cardH, 14, state.focusAnimPhase);
        }

        ctx.DrawText(kHomeActions[i].title, cx + 26, cy + 62, DrawContext::Size26,
                     focused ? theme::kTextPrimary : theme::kTextSecondary, cardW - 52);
        ctx.DrawText(kHomeActions[i].subtitle, cx + 26, cy + 106, DrawContext::Size18,
                     focused ? theme::kAccentSoft : theme::kTextMuted, cardW - 52);
    }
}

bool HandleHomeInput(AppState& state, PadButton button, uint64_t nowUs) {
    (void)nowUs;
    if (button == PadButton::Left) {
        state.homeFocus = WrapIndex(state.homeFocus, -1, kHomeActionCount);
        state.dirty = true;
    } else if (button == PadButton::Right) {
        state.homeFocus = WrapIndex(state.homeFocus, +1, kHomeActionCount);
        state.dirty = true;
    } else if (button == PadButton::Up) {
        state.homeFocus = WrapIndex(state.homeFocus, -4, kHomeActionCount);
        state.dirty = true;
    } else if (button == PadButton::Down) {
        state.homeFocus = WrapIndex(state.homeFocus, +4, kHomeActionCount);
        state.dirty = true;
    } else if (button == PadButton::Cross) {
        const HomeAction& act = kHomeActions[state.homeFocus];
        if (act.useSpecial) {
            PushScreen(state, act.specialScreen);
        } else {
            state.backStack.push_back(ScreenId::Home);
            SwitchTab(state, act.targetTab);
        }
    }
    return true;
}

} // namespace smkd
