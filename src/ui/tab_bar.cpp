// src/ui/tab_bar.cpp
// C++17 / Top header, OFFLINE CACHE banner, scrollable 14-tab bar, and footer / PS4 + Host / SmackdLibrary target
#include "ui/screens.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cstdio>

namespace smkd {

void RenderChrome(DrawContext& ctx, const AppState& state) {
    ctx.FillRect(0, 0, theme::kScreenW, theme::kHeaderH, theme::kBgSurface, 240);
    ctx.FillRect(0, theme::kHeaderH - 2, theme::kScreenW, 2, theme::kBorderSubtle);

    ctx.DrawText("SmackdLibrary", 48, 50, DrawContext::Size32, theme::kTextPrimary, 320);

    // #Get Smackd hot accent pill
    ctx.FillRoundedRect(298, 22, 166, 36, 10, theme::kAccent, 255);
    ctx.DrawText("#Get Smackd", 316, 47, DrawContext::Size18, theme::kTextPrimary, 140);

    if (state.offlineCacheBanner) {
        ctx.FillRoundedRect(482, 22, 190, 36, 10, theme::kStatusWarn, 45);
        ctx.DrawText("OFFLINE CACHE", 500, 47, DrawContext::Size18, theme::kStatusWarn, 160);
    } else if (!state.bgftAvailable) {
        ctx.FillRoundedRect(482, 22, 230, 36, 10, theme::kStatusError, 45);
        ctx.DrawText("NO GOLDHEN / BGFT", 496, 47, DrawContext::Size18, theme::kStatusError, 200);
    }

    char rightHud[160];
    const double frameMs = static_cast<double>(state.lastFrameUs) / 1000.0;
    if (state.screen == ScreenId::Browse && state.catalog) {
        std::snprintf(rightHud, sizeof(rightHud), "Matches: %zu (cap 200)  |  FW %s  |  %.2f ms",
                      state.activeQuery.totalMatches, state.status.firmware.c_str(), frameMs);
    } else {
        std::snprintf(rightHud, sizeof(rightHud), "Screen: %s  |  FW %s  |  Frame %.2f ms",
                      ScreenName(state.screen), state.status.firmware.c_str(), frameMs);
    }
    const int hudW = ctx.MeasureText(rightHud, DrawContext::Size18);
    ctx.DrawText(rightHud, theme::kScreenW - 48 - hudW, 47, DrawContext::Size18, theme::kTextSecondary, 860);

    // Horizontally scrollable 14-tab bar
    ctx.FillRect(0, theme::kTabBarY, theme::kScreenW, theme::kTabBarH, theme::kBgBase, 220);
    ctx.FillRect(0, theme::kTabBarY + theme::kTabBarH - 1, theme::kScreenW, 1, theme::kBorderSubtle);

    constexpr int kVisibleTabs = 8;
    const int totalTabs = static_cast<int>(TabId::Count);
    const int startTab = std::clamp(state.tabScrollOffset, 0, std::max(0, totalTabs - kVisibleTabs));
    const int endTab = std::min(totalTabs, startTab + kVisibleTabs);

    ctx.DrawText("L1", 48, theme::kTabBarY + 36, DrawContext::Size16,
                 startTab > 0 ? theme::kAccentSoft : theme::kTextMuted, 40);

    int x = 96;
    const int slotW = 212;
    for (int i = startTab; i < endTab; ++i) {
        const bool isActive = (i == static_cast<int>(state.activeTab));
        const char* name = TabName(static_cast<TabId>(i));
        if (isActive) {
            ctx.FillRoundedRect(x, theme::kTabBarY + 6, slotW - 10, theme::kTabBarH - 12, 10, theme::kAccent, 255);
            ctx.DrawText(name, x + 16, theme::kTabBarY + 36, DrawContext::Size22, theme::kTextPrimary, slotW - 42);
        } else {
            ctx.FillRoundedRect(x, theme::kTabBarY + 6, slotW - 10, theme::kTabBarH - 12, 10, theme::kBgSurface, 200);
            ctx.DrawText(name, x + 16, theme::kTabBarY + 36, DrawContext::Size22, theme::kTextSecondary, slotW - 42);
        }
        x += slotW;
    }

    ctx.DrawText("R1", theme::kScreenW - 84, theme::kTabBarY + 36, DrawContext::Size16,
                 endTab < totalTabs ? theme::kAccentSoft : theme::kTextMuted, 40);

    // Footer bar with controller legend
    ctx.FillRect(0, theme::kFooterY, theme::kScreenW, theme::kFooterH, theme::kBgSurface, 245);
    ctx.FillRect(0, theme::kFooterY, theme::kScreenW, 2, theme::kBorderSubtle);

    const char* footer =
        "D-Pad / Stick: Move   |   Cross: Select   |   Circle: Back   |   Triangle: Options & Search   |   L1/R1: Tab   |   L2/R2: Jump 5";
    ctx.DrawText(footer, 48, theme::kFooterY + 42, DrawContext::Size18, theme::kTextSecondary, 1824);
}

} // namespace smkd
