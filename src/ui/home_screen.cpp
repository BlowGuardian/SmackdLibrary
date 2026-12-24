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
    bool openAbout;
};

constexpr HomeAction kHomeActions[] = {
    {"Browse Games", "5,000-row virtualized grid", TabId::Games, false},
    {"Updates", "FW-checked title patches", TabId::Updates, false},
    {"DLC", "Add-on packages & status", TabId::DLC, false},
    {"Mods", "GoldHEN XML game patches", TabId::Mods, false},
    {"Cheats", "JSON / SHN / MC4 cheat drops", TabId::Cheats, false},
    {"Installed", "Local titles & launch tools", TabId::Installed, false},
    {"Settings", "Sources, paths & OSK", TabId::Settings, false},
    {"About", "Build info & disclaimers", TabId::Games, true}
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
    // Large #Get Smackd watermark across the hero area
    bool showWatermark = true;
    for (const auto& r : state.settingsRows) {
        if (r.kind == SettingRowKind::Toggle && std::string(r.label) == "Show #Get Smackd Watermark") {
            showWatermark = r.boolVal;
            break;
        }
    }
    if (showWatermark) {
        ctx.DrawText("#Get Smackd", 1060, 415, DrawContext::Size72, 0x1A2136u, 820);
    }

    // Hero card
    ctx.FillRoundedRect(48, 176, 1824, 240, 18, theme::kBgSurface, 235);
    ctx.StrokeRoundedRect(48, 176, 1824, 240, 18, 2, theme::kBorderSubtle);

    ctx.DrawText("SmackdLibrary", 88, 260, DrawContext::Size48, theme::kTextPrimary, 700);
    ctx.DrawText("#Get Smackd — Native PS4 FPKG Catalog, Mods & Cheats", 88, 312, DrawContext::Size26, theme::kAccentSoft, 1100);
    ctx.DrawText("Navigate with D-Pad/Stick, press Cross to open any section, or Triangle for Options.", 88, 366, DrawContext::Size22, theme::kTextSecondary, 1400);

    // Status strip (firmware, free space, network state, source count, installed count)
    ctx.FillRoundedRect(48, 444, 1824, 104, 14, theme::kBgCard, 235);
    ctx.StrokeRoundedRect(48, 444, 1824, 104, 14, 1, theme::kBorderSubtle);

    char freeBuf[32];
    FormatBytes(state.status.freeBytes, freeBuf, sizeof(freeBuf));
    char srcBuf[32];
    std::snprintf(srcBuf, sizeof(srcBuf), "%d active", state.status.sourceCount);
    char instBuf[32];
    std::snprintf(instBuf, sizeof(instBuf), "%d titles", state.status.installedCount);

    struct StatCol {
        const char* label;
        const char* val;
        uint32_t color;
    };
    const StatCol stats[5] = {
        {"FIRMWARE", state.status.firmware.c_str(), theme::kTextPrimary},
        {"FREE SPACE", freeBuf, theme::kTextPrimary},
        {"NETWORK", state.status.networkUp ? "Online" : "Offline (M2 Shell)", state.status.networkUp ? theme::kStatusOk : theme::kStatusWarn},
        {"SOURCES", srcBuf, theme::kTextPrimary},
        {"INSTALLED", instBuf, theme::kTextPrimary}
    };

    const int colW = 350;
    for (int i = 0; i < 5; ++i) {
        const int sx = 88 + i * colW;
        ctx.DrawText(stats[i].label, sx, 482, DrawContext::Size16, theme::kTextMuted, colW - 20);
        ctx.DrawText(stats[i].val, sx, 520, DrawContext::Size26, stats[i].color, colW - 20);
    }

    // Quick actions row (2 rows of 4 cards)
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
        return true;
    }
    if (button == PadButton::Right) {
        state.homeFocus = WrapIndex(state.homeFocus, +1, kHomeActionCount);
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Up) {
        state.homeFocus = WrapIndex(state.homeFocus, -4, kHomeActionCount);
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Down) {
        state.homeFocus = WrapIndex(state.homeFocus, +4, kHomeActionCount);
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Cross) {
        const HomeAction& act = kHomeActions[state.homeFocus];
        if (act.openAbout) {
            PushScreen(state, ScreenId::About);
        } else {
            state.backStack.push_back(ScreenId::Home);
            SwitchTab(state, act.targetTab);
        }
        return true;
    }
    return true;
}

} // namespace smkd
