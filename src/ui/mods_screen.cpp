// src/ui/mods_screen.cpp
// C++17 / Mods tab: browse GoldHEN XML patches, inspect patch actions (60fps/res/aspect), install & remove / PS4 + Host / SmackdLibrary target
#include "ui/screens.hpp"
#include "input.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cstdio>

namespace smkd {
namespace {

constexpr const char* kModActions[4] = {
    "Install XML", "Inspect Patch", "Delete XML", "Refresh Index"
};
constexpr int kModActionCount = 4;
constexpr int kVisibleModRows = 7;

} // namespace

void RenderModsTab(DrawContext& ctx, const AppState& state) {
    ctx.FillRoundedRect(48, 168, 1180, 820, 16, theme::kBgSurface, 235);
    ctx.StrokeRoundedRect(48, 168, 1180, 820, 16, 1, theme::kBorderSubtle);

    ctx.FillRoundedRect(1252, 168, 620, 820, 16, theme::kBgSurface, 235);
    ctx.StrokeRoundedRect(1252, 168, 620, 820, 16, 1, theme::kBorderSubtle);

    ctx.DrawText("Mods & Game Patches (GoldHEN XML)", 84, 218, DrawContext::Size32, theme::kTextPrimary, 720);
    ctx.FillRoundedRect(84, 234, 1108, 42, 8, theme::kStatusWarn, 42);
    ctx.DrawText("NOTE: GoldHEN must be running with Game Patches Plugin enabled. Installs to /data/GoldHEN/patches/json|xml/<TITLEID>.xml",
                 100, 261, DrawContext::Size16, theme::kStatusWarn, 1076);

    // Action bar
    int ax = 84;
    const int ay = 288;
    for (int a = 0; a < kModActionCount; ++a) {
        const int aw = 266;
        const bool af = (a == state.modsActionFocus);
        ctx.FillRoundedRect(ax, ay, aw, 46, 8, af ? theme::kAccent : theme::kBgCard);
        if (af) ctx.DrawFocusRing(ax, ay, aw, 46, 8, state.focusAnimPhase);
        ctx.DrawText(kModActions[a], ax + 18, ay + 30, DrawContext::Size18, theme::kTextPrimary, aw - 36);
        ax += aw + 14;
    }

    if (state.modsSnapshot.empty()) {
        ctx.DrawText(state.modsMgr && state.modsMgr->IsLoading()
                         ? "Fetching illusionyy/PS-Game-Patch tree from GitHub..."
                         : "No patch XMLs loaded yet. Press Cross on 'Refresh Index' or verify network.",
                     84, 410, DrawContext::Size22, theme::kTextSecondary, 1080);
    } else {
        const int total = static_cast<int>(state.modsSnapshot.size());
        const int start = std::clamp(state.modsScroll, 0, std::max(0, total - kVisibleModRows));
        const int end = std::min(total, start + kVisibleModRows);
        int y = 352;
        const int rowH = 88;
        for (int i = start; i < end; ++i) {
            const ModPatchEntry& m = state.modsSnapshot[static_cast<size_t>(i)];
            const bool focused = (i == state.modsFocus);
            ctx.FillRoundedRect(84, y, 1108, rowH - 8, 10, focused ? theme::kBgSurfaceAlt : theme::kBgCard, 235);
            if (focused) ctx.DrawFocusRing(84, y, 1108, rowH - 8, 10, state.focusAnimPhase);

            char head[128];
            std::snprintf(head, sizeof(head), "%s%s", m.title.c_str(), m.installed ? "  [PATCHED]" : "");
            ctx.DrawText(head, 108, y + 32, DrawContext::Size22, m.installed ? theme::kStatusOk : theme::kTextPrimary, 780);
            ctx.DrawText(m.xmlFileName.c_str(), 108, y + 60, DrawContext::Size16, theme::kTextMuted, 780);

            if (!m.titleId.empty()) {
                ctx.DrawText(m.titleId.c_str(), 950, y + 44, DrawContext::Size18, theme::kAccentSoft, 220);
            }
            y += rowH;
        }
    }

    // Right inspector panel
    const int px = 1284;
    ctx.DrawText("Patch Inspector", px, 222, DrawContext::Size26, theme::kTextPrimary, 540);
    if (!state.modsSnapshot.empty() && state.modsFocus < static_cast<int>(state.modsSnapshot.size())) {
        const ModPatchEntry& sel = (state.activeModDetail.xmlFileName == state.modsSnapshot[static_cast<size_t>(state.modsFocus)].xmlFileName)
                                       ? state.activeModDetail
                                       : state.modsSnapshot[static_cast<size_t>(state.modsFocus)];
        ctx.DrawText(sel.title.c_str(), px, 272, DrawContext::Size22, theme::kAccentSoft, 556);
        char meta[160];
        std::snprintf(meta, sizeof(meta), "TitleID: %s  |  AppVer: %s  |  Patch: %s",
                      sel.titleId.empty() ? "(Inspect XML)" : sel.titleId.c_str(),
                      sel.appVer.empty() ? "All" : sel.appVer.c_str(),
                      sel.patchVer.empty() ? "-" : sel.patchVer.c_str());
        ctx.DrawText(meta, px, 312, DrawContext::Size18, theme::kTextSecondary, 556);
        ctx.DrawText(sel.installed ? "Status: INSTALLED on /data/GoldHEN/patches/" : "Status: Not Installed",
                     px, 346, DrawContext::Size18, sel.installed ? theme::kStatusOk : theme::kTextMuted, 556);

        ctx.FillRect(px, 370, 556, 1, theme::kBorderSubtle);
        ctx.DrawText("Available Patch Toggles (e.g. 60fps / Resolution / Aspect):", px, 404, DrawContext::Size18, theme::kTextPrimary, 556);

        int py = 442;
        if (sel.patchNames.empty()) {
            ctx.DrawText("Press 'Inspect Patch' or 'Install XML' to fetch details from XML.", px, py, DrawContext::Size16, theme::kTextSecondary, 556);
        } else {
            for (size_t i = 0; i < sel.patchNames.size() && i < 12; ++i) {
                char line[160];
                std::snprintf(line, sizeof(line), "• %s", sel.patchNames[i].c_str());
                ctx.DrawText(line, px + 8, py, DrawContext::Size18, theme::kTextSecondary, 548);
                py += 34;
            }
        }
    }
}

bool HandleModsInput(AppState& state, PadButton button, uint64_t nowUs) {
    const int n = static_cast<int>(state.modsSnapshot.size());
    if (button == PadButton::Up && n > 0) {
        state.modsFocus = WrapIndex(state.modsFocus, -1, n);
        if (state.modsFocus < state.modsScroll) state.modsScroll = state.modsFocus;
        else if (state.modsFocus >= state.modsScroll + kVisibleModRows) state.modsScroll = state.modsFocus - kVisibleModRows + 1;
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Down && n > 0) {
        state.modsFocus = WrapIndex(state.modsFocus, +1, n);
        if (state.modsFocus < state.modsScroll) state.modsScroll = state.modsFocus;
        else if (state.modsFocus >= state.modsScroll + kVisibleModRows) state.modsScroll = state.modsFocus - kVisibleModRows + 1;
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Left) {
        state.modsActionFocus = WrapIndex(state.modsActionFocus, -1, kModActionCount);
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Right) {
        state.modsActionFocus = WrapIndex(state.modsActionFocus, +1, kModActionCount);
        state.dirty = true;
        return true;
    }
    if (button != PadButton::Cross || !state.modsMgr) return true;

    if (state.modsActionFocus == 3) {
        std::string patchUrl;
        for (const auto& s : state.sources) {
            if (s.category == "patches" && s.enabled) { patchUrl = s.url; break; }
        }
        state.modsMgr->StartRefresh(patchUrl, state.cacheDir, state.caFile, state.goldhenDir);
        ShowToast(state, "Refreshing GoldHEN XML patch index...", theme::kAccent, nowUs);
        return true;
    }
    if (n == 0 || state.modsFocus < 0 || state.modsFocus >= n) return true;

    const ModPatchEntry& cur = state.modsSnapshot[static_cast<size_t>(state.modsFocus)];
    if (state.modsActionFocus == 0) {
        std::string err;
        if (state.modsMgr->InstallByFile(cur, state.cacheDir, state.caFile, state.goldhenDir, err)) {
            state.modsSnapshot = state.modsMgr->Snapshot(state.searchQuery);
            if (state.modsFocus < static_cast<int>(state.modsSnapshot.size())) {
                state.activeModDetail = state.modsSnapshot[static_cast<size_t>(state.modsFocus)];
            }
            ShowToast(state, "Installed patch XML to GoldHEN/patches/", theme::kStatusOk, nowUs);
        } else {
            ShowToast(state, err, theme::kStatusError, nowUs);
        }
    } else if (state.modsActionFocus == 1) {
        ModPatchEntry det;
        if (state.modsMgr->EnsureDetailLoaded(static_cast<size_t>(state.modsFocus), state.cacheDir, state.caFile, det)) {
            state.activeModDetail = det;
            state.modsSnapshot = state.modsMgr->Snapshot(state.searchQuery);
            ShowToast(state, "Loaded XML metadata", theme::kAccent, nowUs);
        } else {
            ShowToast(state, "Failed fetching XML details", theme::kStatusError, nowUs);
        }
    } else if (state.modsActionFocus == 2) {
        state.modsMgr->UninstallEntry(cur, state.goldhenDir);
        state.modsSnapshot = state.modsMgr->Snapshot(state.searchQuery);
        ShowToast(state, "Removed patch XML", theme::kStatusWarn, nowUs);
    }
    return true;
}

} // namespace smkd
