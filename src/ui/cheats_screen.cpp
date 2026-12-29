// src/ui/cheats_screen.cpp
// C++17 / Cheats tab: GoldHEN JSON/SHN/MC4 cheat index matched to installed titles, inspect cheat names & install/delete / PS4 + Host / SmackdLibrary target
#include "ui/screens.hpp"
#include "input.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cstdio>

namespace smkd {
namespace {

constexpr const char* kCheatActions[5] = {
    "Install Cheat", "View Cheats", "Delete Cheat", "Toggle Installed", "Refresh Index"
};
constexpr int kCheatActionCount = 5;
constexpr int kVisibleCheatRows = 7;

} // namespace

void RenderCheatsTab(DrawContext& ctx, const AppState& state) {
    ctx.FillRoundedRect(48, 168, 1180, 820, 16, theme::kBgSurface, 235);
    ctx.StrokeRoundedRect(48, 168, 1180, 820, 16, 1, theme::kBorderSubtle);

    ctx.FillRoundedRect(1252, 168, 620, 820, 16, theme::kBgSurface, 235);
    ctx.StrokeRoundedRect(1252, 168, 620, 820, 16, 1, theme::kBorderSubtle);

    ctx.DrawText("GoldHEN Cheats (JSON / SHN / MC4)", 84, 218, DrawContext::Size32, theme::kTextPrimary, 720);
    ctx.FillRoundedRect(84, 234, 1108, 42, 8, theme::kAccent, 40);
    ctx.DrawText("NOTE: Open GoldHEN's in-game Cheat Menu (hold SHARE) while playing to toggle installed cheats.",
                 100, 261, DrawContext::Size16, theme::kAccentSoft, 1076);

    int ax = 84;
    const int ay = 288;
    for (int a = 0; a < kCheatActionCount; ++a) {
        const int aw = 212;
        const bool af = (a == state.cheatsActionFocus);
        ctx.FillRoundedRect(ax, ay, aw, 46, 8, af ? theme::kAccent : theme::kBgCard);
        if (af) ctx.DrawFocusRing(ax, ay, aw, 46, 8, state.focusAnimPhase);
        const char* lbl = (a == 3 && state.cheatsInstalledOnly) ? "Filter: INSTALLED" : kCheatActions[a];
        ctx.DrawText(lbl, ax + 12, ay + 30, DrawContext::Size18, theme::kTextPrimary, aw - 24);
        ax += aw + 12;
    }

    if (state.cheatsSnapshot.empty()) {
        ctx.DrawText(state.cheatsMgr && state.cheatsMgr->IsLoading()
                         ? "Fetching GoldHEN Cheat Repository indexes..."
                         : "No cheat entries matched filter. Press 'Toggle Installed' or 'Refresh Index'.",
                     84, 410, DrawContext::Size22, theme::kTextSecondary, 1080);
    } else {
        const int total = static_cast<int>(state.cheatsSnapshot.size());
        const int start = std::clamp(state.cheatsScroll, 0, std::max(0, total - kVisibleCheatRows));
        const int end = std::min(total, start + kVisibleCheatRows);
        int y = 352;
        const int rowH = 88;
        for (int i = start; i < end; ++i) {
            const CheatEntry& c = state.cheatsSnapshot[static_cast<size_t>(i)];
            const bool focused = (i == state.cheatsFocus);
            ctx.FillRoundedRect(84, y, 1108, rowH - 8, 10, focused ? theme::kBgSurfaceAlt : theme::kBgCard, 235);
            if (focused) ctx.DrawFocusRing(84, y, 1108, rowH - 8, 10, state.focusAnimPhase);

            char head[192];
            std::snprintf(head, sizeof(head), "%s%s%s",
                          c.gameName.c_str(),
                          c.isGameInstalled ? "  [GAME ON PS4]" : "",
                          c.isCheatInstalled ? "  [CHEAT READY]" : "");
            const uint32_t col = c.isCheatInstalled ? theme::kStatusOk
                                                    : (c.isGameInstalled ? theme::kAccentSoft : theme::kTextPrimary);
            ctx.DrawText(head, 108, y + 32, DrawContext::Size22, col, 840);
            ctx.DrawText(c.fileName.c_str(), 108, y + 60, DrawContext::Size16, theme::kTextMuted, 700);

            char badge[48];
            std::snprintf(badge, sizeof(badge), "%s  v%s", CheatFormatLabel(c.format), c.version.c_str());
            ctx.DrawText(badge, 980, y + 44, DrawContext::Size18, theme::kTextSecondary, 190);
            y += rowH;
        }
    }

    // Right inspector: Cheat names inside selected file
    const int px = 1284;
    ctx.DrawText("Cheat Toggles Preview", px, 222, DrawContext::Size26, theme::kTextPrimary, 540);
    if (!state.cheatsSnapshot.empty() && state.cheatsFocus < static_cast<int>(state.cheatsSnapshot.size())) {
        const CheatEntry& sel = state.cheatsSnapshot[static_cast<size_t>(state.cheatsFocus)];
        ctx.DrawText(sel.gameName.c_str(), px, 272, DrawContext::Size22, theme::kAccentSoft, 556);
        char meta[160];
        std::snprintf(meta, sizeof(meta), "%s  |  Ver %s  |  Format: %s",
                      sel.titleId.c_str(), sel.version.c_str(), CheatFormatLabel(sel.format));
        ctx.DrawText(meta, px, 312, DrawContext::Size18, theme::kTextSecondary, 556);
        ctx.DrawText(sel.isCheatInstalled ? "Installed in /data/GoldHEN/cheats/" : "Not installed yet",
                     px, 346, DrawContext::Size18, sel.isCheatInstalled ? theme::kStatusOk : theme::kTextMuted, 556);

        ctx.FillRect(px, 370, 556, 1, theme::kBorderSubtle);
        int py = 410;
        if (state.activeCheatFile == sel.fileName && !state.activeCheatModNames.empty()) {
            for (size_t i = 0; i < state.activeCheatModNames.size() && i < 13; ++i) {
                char line[160];
                std::snprintf(line, sizeof(line), "• %s", state.activeCheatModNames[i].c_str());
                ctx.DrawText(line, px + 8, py, DrawContext::Size18, theme::kTextSecondary, 548);
                py += 34;
            }
        } else {
            ctx.DrawText("Select 'View Cheats' or 'Install Cheat' to inspect mod list.",
                         px, py, DrawContext::Size16, theme::kTextMuted, 556);
        }
    }
}

bool HandleCheatsInput(AppState& state, PadButton button, uint64_t nowUs) {
    const int n = static_cast<int>(state.cheatsSnapshot.size());
    if (button == PadButton::Up && n > 0) {
        state.cheatsFocus = WrapIndex(state.cheatsFocus, -1, n);
        if (state.cheatsFocus < state.cheatsScroll) state.cheatsScroll = state.cheatsFocus;
        else if (state.cheatsFocus >= state.cheatsScroll + kVisibleCheatRows) state.cheatsScroll = state.cheatsFocus - kVisibleCheatRows + 1;
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Down && n > 0) {
        state.cheatsFocus = WrapIndex(state.cheatsFocus, +1, n);
        if (state.cheatsFocus < state.cheatsScroll) state.cheatsScroll = state.cheatsFocus;
        else if (state.cheatsFocus >= state.cheatsScroll + kVisibleCheatRows) state.cheatsScroll = state.cheatsFocus - kVisibleCheatRows + 1;
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Left) {
        state.cheatsActionFocus = WrapIndex(state.cheatsActionFocus, -1, kCheatActionCount);
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Right) {
        state.cheatsActionFocus = WrapIndex(state.cheatsActionFocus, +1, kCheatActionCount);
        state.dirty = true;
        return true;
    }
    if (button != PadButton::Cross || !state.cheatsMgr) return true;

    if (state.cheatsActionFocus == 3) {
        state.cheatsInstalledOnly = !state.cheatsInstalledOnly;
        state.cheatsSnapshot = state.cheatsMgr->Snapshot(state.searchQuery, state.cheatsInstalledOnly);
        state.cheatsFocus = 0;
        state.cheatsScroll = 0;
        ShowToast(state, state.cheatsInstalledOnly ? "Showing installed PS4 titles only" : "Showing all cheat entries",
                  theme::kAccent, nowUs);
        return true;
    }
    if (state.cheatsActionFocus == 4) {
        std::string cheatUrl;
        for (const auto& s : state.sources) {
            if (s.category == "cheats" && s.enabled) { cheatUrl = s.url; break; }
        }
        state.cheatsMgr->StartRefresh(cheatUrl, state.cacheDir, state.caFile, state.goldhenDir);
        ShowToast(state, "Refreshing GoldHEN cheats repository...", theme::kAccent, nowUs);
        return true;
    }
    if (n == 0 || state.cheatsFocus < 0 || state.cheatsFocus >= n) return true;

    const CheatEntry& cur = state.cheatsSnapshot[static_cast<size_t>(state.cheatsFocus)];
    if (state.cheatsActionFocus == 0) {
        std::string err;
        if (state.cheatsMgr->Install(cur, state.cacheDir, state.caFile, state.goldhenDir, err)) {
            state.cheatsSnapshot = state.cheatsMgr->Snapshot(state.searchQuery, state.cheatsInstalledOnly);
            if (state.cheatsFocus < static_cast<int>(state.cheatsSnapshot.size())) {
                state.activeCheatFile = state.cheatsSnapshot[static_cast<size_t>(state.cheatsFocus)].fileName;
                state.activeCheatModNames = state.cheatsSnapshot[static_cast<size_t>(state.cheatsFocus)].cheatNames;
            }
            ShowToast(state, "Installed cheat to GoldHEN/cheats/", theme::kStatusOk, nowUs);
        } else {
            ShowToast(state, err, theme::kStatusError, nowUs);
        }
    } else if (state.cheatsActionFocus == 1) {
        std::vector<std::string> names;
        if (state.cheatsMgr->LoadModNames(cur, state.cacheDir, state.caFile, names)) {
            state.activeCheatFile = cur.fileName;
            state.activeCheatModNames = std::move(names);
            ShowToast(state, "Loaded " + std::to_string(state.activeCheatModNames.size()) + " cheat names", theme::kAccent, nowUs);
        } else {
            ShowToast(state, "Failed reading cheat payload", theme::kStatusError, nowUs);
        }
    } else if (state.cheatsActionFocus == 2) {
        state.cheatsMgr->Delete(cur, state.goldhenDir);
        state.cheatsSnapshot = state.cheatsMgr->Snapshot(state.searchQuery, state.cheatsInstalledOnly);
        ShowToast(state, "Deleted cheat file", theme::kStatusWarn, nowUs);
    }
    return true;
}

} // namespace smkd
