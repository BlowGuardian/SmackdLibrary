// src/ui/installed_screen.cpp
// C++17 / Installed tab: /user/appmeta + param.sfo + AppInstUtil enumeration, launch, uninstall, updates, DLC, mods & cheats / PS4 + Host / SmackdLibrary target
#include "ui/screens.hpp"
#include "input.hpp"
#include "installer.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cstdio>

namespace smkd {
namespace {

constexpr const char* kInstalledActions[7] = {
    "Launch", "Find Updates", "Find DLC", "Find Mods", "Find Cheats", "Open Folder", "Uninstall"
};
constexpr int kInstalledActionCount = 7;
constexpr int kVisibleInstalledRows = 7;

void FormatSizeHuman(uint64_t bytes, char* out, size_t cap) {
    if (bytes == 0) {
        std::snprintf(out, cap, "-");
        return;
    }
    const double gb = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
    if (gb >= 1.0) std::snprintf(out, cap, "%.1f GB", gb);
    else std::snprintf(out, cap, "%.0f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
}

} // namespace

void RenderInstalledTab(DrawContext& ctx, const AppState& state) {
    ctx.FillRoundedRect(48, 168, 1824, 820, 16, theme::kBgSurface, 235);
    ctx.StrokeRoundedRect(48, 168, 1824, 820, 16, 1, theme::kBorderSubtle);

    char title[128];
    std::snprintf(title, sizeof(title), "Installed Titles (%zu scanned from /user/appmeta & param.sfo)",
                  state.installedTitles.size());
    ctx.DrawText(title, 88, 222, DrawContext::Size32, theme::kTextPrimary, 1300);

    int ax = 88;
    const int ay = 248;
    for (int a = 0; a < kInstalledActionCount; ++a) {
        const int aw = 236;
        const bool af = (a == state.installedActionFocus);
        ctx.FillRoundedRect(ax, ay, aw, 46, 8, af ? theme::kAccent : theme::kBgCard);
        if (af) ctx.DrawFocusRing(ax, ay, aw, 46, 8, state.focusAnimPhase);
        ctx.DrawText(kInstalledActions[a], ax + 16, ay + 30, DrawContext::Size18, theme::kTextPrimary, aw - 32);
        ax += aw + 12;
    }

    if (state.installedTitles.empty()) {
        ctx.DrawText("No installed titles found in /user/appmeta or /system_data/priv/appmeta.",
                     88, 390, DrawContext::Size26, theme::kTextSecondary, 1400);
        return;
    }

    const int total = static_cast<int>(state.installedTitles.size());
    const int start = std::clamp(state.installedScroll, 0, std::max(0, total - kVisibleInstalledRows));
    const int end = std::min(total, start + kVisibleInstalledRows);
    int y = 316;
    const int rowH = 92;
    for (int i = start; i < end; ++i) {
        const InstalledTitle& it = state.installedTitles[static_cast<size_t>(i)];
        const bool focused = (i == state.installedFocus);
        ctx.FillRoundedRect(88, y, 1744, rowH - 8, 10, focused ? theme::kBgSurfaceAlt : theme::kBgCard, 235);
        if (focused) ctx.DrawFocusRing(88, y, 1744, rowH - 8, 10, state.focusAnimPhase);

        ctx.DrawText(it.name.c_str(), 112, y + 34, DrawContext::Size22, theme::kTextPrimary, 860);
        char sub[128];
        char sz[24];
        FormatSizeHuman(it.sizeBytes, sz, sizeof(sz));
        std::snprintf(sub, sizeof(sub), "%s   |   v%s   |   %s", it.titleId.c_str(), it.version.c_str(), sz);
        ctx.DrawText(sub, 112, y + 62, DrawContext::Size16, theme::kTextSecondary, 860);

        char tags[128];
        std::snprintf(tags, sizeof(tags), "%s%s%s",
                      it.updateNeeded ? "[UPDATE AVAIL] " : "",
                      it.hasModInstalled ? "[MODDED] " : "",
                      it.hasCheatInstalled ? "[CHEATS]" : "");
        ctx.DrawText(tags[0] ? tags : it.folderPath.c_str(), 1180, y + 46, DrawContext::Size18,
                     it.updateNeeded ? theme::kAccentSoft : theme::kTextMuted, 620);
        y += rowH;
    }
}

bool HandleInstalledInput(AppState& state, PadButton button, uint64_t nowUs) {
    const int n = static_cast<int>(state.installedTitles.size());
    if (button == PadButton::Up && n > 0) {
        state.installedFocus = WrapIndex(state.installedFocus, -1, n);
        if (state.installedFocus < state.installedScroll) state.installedScroll = state.installedFocus;
        else if (state.installedFocus >= state.installedScroll + kVisibleInstalledRows) {
            state.installedScroll = state.installedFocus - kVisibleInstalledRows + 1;
        }
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Down && n > 0) {
        state.installedFocus = WrapIndex(state.installedFocus, +1, n);
        if (state.installedFocus < state.installedScroll) state.installedScroll = state.installedFocus;
        else if (state.installedFocus >= state.installedScroll + kVisibleInstalledRows) {
            state.installedScroll = state.installedFocus - kVisibleInstalledRows + 1;
        }
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Left) {
        state.installedActionFocus = WrapIndex(state.installedActionFocus, -1, kInstalledActionCount);
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Right) {
        state.installedActionFocus = WrapIndex(state.installedActionFocus, +1, kInstalledActionCount);
        state.dirty = true;
        return true;
    }
    if (button != PadButton::Cross || n == 0 || state.installedFocus >= n) return true;

    const InstalledTitle& it = state.installedTitles[static_cast<size_t>(state.installedFocus)];
    std::string err;
    switch (state.installedActionFocus) {
        case 0: // Launch
            if (InstallerLaunchTitle(it.titleId, err)) {
                ShowToast(state, "Launching " + it.titleId, theme::kStatusOk, nowUs);
            } else {
                ShowToast(state, err, theme::kStatusError, nowUs);
            }
            break;
        case 1: // Find Updates
            state.searchQuery = it.titleId;
            SwitchTab(state, TabId::Updates);
            break;
        case 2: // Find DLC
            state.searchQuery = it.titleId;
            SwitchTab(state, TabId::DLC);
            break;
        case 3: // Find Mods
            state.searchQuery = it.titleId;
            SwitchTab(state, TabId::Mods);
            break;
        case 4: // Find Cheats
            state.searchQuery = it.titleId;
            SwitchTab(state, TabId::Cheats);
            break;
        case 5: // Open Folder
            ShowToast(state, "App path: " + it.folderPath + " | Data: /user/appmeta/" + it.titleId, theme::kAccent, nowUs);
            break;
        case 6: // Uninstall
            if (InstallerUninstallTitle(it.titleId, err)) {
                state.installedTitles = ScanInstalledTitles(state.catalog.get(), "/user/appmeta", "/system_data/priv/appmeta", state.goldhenDir);
                state.status.installedCount = static_cast<int>(state.installedTitles.size());
                if (state.installedFocus >= static_cast<int>(state.installedTitles.size()) && state.installedFocus > 0) {
                    --state.installedFocus;
                }
                ShowToast(state, "Uninstalled " + it.titleId, theme::kStatusWarn, nowUs);
            } else {
                ShowToast(state, err, theme::kStatusError, nowUs);
            }
            break;
        default:
            break;
    }
    return true;
}

} // namespace smkd
