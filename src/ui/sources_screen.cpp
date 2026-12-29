// src/ui/sources_screen.cpp
// C++17 / Sources editor (add, edit, toggle, reorder, delete, restore) and per-source diagnostics / PS4 + Host / SmackdLibrary target
#include "ui/screens.hpp"
#include "http.hpp"
#include "ime.hpp"
#include "input.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cstdio>

namespace smkd {
namespace {

constexpr const char* kSourceActions[9] = {
    "Toggle", "Edit URL", "Move Up", "Move Down", "Delete", "Retry All", "Clear Cache", "Add Source", "Restore Defaults"
};
constexpr int kSourceActionCount = 9;
constexpr int kVisibleSourceRows = 7;

void RecomputeSourcePriorities(std::vector<CatalogSource>& sources, const std::string& sourcesPath, AppState& state) {
    int prio = 100;
    int enabledCount = 0;
    for (auto& s : sources) {
        s.priority = prio;
        prio -= 1;
        if (s.enabled) ++enabledCount;
    }
    state.status.sourceCount = enabledCount;
    SaveSources(sourcesPath, sources);
}

} // namespace

void RenderSourcesScreen(DrawContext& ctx, const AppState& state) {
    ctx.FillRoundedRect(48, 168, 1824, 820, 16, theme::kBgSurface, 235);
    ctx.StrokeRoundedRect(48, 168, 1824, 820, 16, 1, theme::kBorderSubtle);

    ctx.DrawText("Sources & Diagnostics", 88, 222, DrawContext::Size32, theme::kTextPrimary, 460);
    ctx.DrawText("Up/Down: Pick source   |   Left/Right: Pick action   |   Cross: Execute",
                 560, 220, DrawContext::Size22, theme::kTextSecondary, 1200);

    // Action bar
    int ax = 88;
    const int ay = 248;
    for (int a = 0; a < kSourceActionCount; ++a) {
        const int aw = 186;
        const bool af = (a == state.sourcesActionFocus);
        ctx.FillRoundedRect(ax, ay, aw, 46, 8, af ? theme::kAccent : theme::kBgCard);
        if (af) {
            ctx.DrawFocusRing(ax, ay, aw, 46, 8, state.focusAnimPhase);
        }
        ctx.DrawText(kSourceActions[a], ax + 14, ay + 30, DrawContext::Size18, theme::kTextPrimary, aw - 28);
        ax += aw + 10;
    }

    // Source list + diagnostics
    const int total = static_cast<int>(state.sources.size());
    int start = 0;
    if (state.sourcesFocus >= kVisibleSourceRows) {
        start = std::min(total - kVisibleSourceRows, state.sourcesFocus - kVisibleSourceRows + 1);
    }
    if (start < 0) start = 0;
    const int end = std::min(total, start + kVisibleSourceRows);

    int y = 316;
    const int rowH = 92;
    for (int i = start; i < end; ++i) {
        const CatalogSource& s = state.sources[static_cast<size_t>(i)];
        const bool focused = (i == state.sourcesFocus);
        ctx.FillRoundedRect(88, y, 1744, rowH - 8, 10, focused ? theme::kBgSurfaceAlt : theme::kBgCard, 235);
        if (focused) {
            ctx.DrawFocusRing(88, y, 1744, rowH - 8, 10, state.focusAnimPhase);
        }

        char head[128];
        std::snprintf(head, sizeof(head), "[%s] %s  (%s, prio %d)",
                      s.enabled ? "ON " : "OFF", s.id.c_str(), s.category.c_str(), s.priority);
        ctx.DrawText(head, 112, y + 32, DrawContext::Size22,
                     s.enabled ? theme::kTextPrimary : theme::kTextMuted, 820);

        ctx.DrawText(s.url.c_str(), 112, y + 58, DrawContext::Size16, theme::kTextSecondary, 1120);

        // Live diagnostics from snapshot if available
        SourceDiagnostics diag = s.diag;
        if (state.catalog) {
            for (const auto& cs : state.catalog->sources) {
                if (cs.id == s.id && cs.url == s.url) {
                    diag = cs.diag;
                    break;
                }
            }
        }
        char diagLine[160];
        std::snprintf(diagLine, sizeof(diagLine), "HTTP %ld | %zu ok / %zu skip | %zu KB | %s",
                      diag.httpStatus, diag.entryCount, diag.skippedCount, diag.bytes / 1024,
                      diag.lastError.empty() ? (diag.staleCache ? "STALE CACHE" : (diag.fromCache ? "CACHE 304" : "OK"))
                                             : diag.lastError.c_str());
        const uint32_t dCol = !diag.lastError.empty() ? theme::kStatusError
                              : (diag.staleCache ? theme::kStatusWarn : theme::kStatusOk);
        ctx.DrawText(diagLine, 1120, y + 40, DrawContext::Size18, dCol, 690);
        y += rowH;
    }
}

bool HandleSourcesInput(AppState& state, PadButton button, uint64_t nowUs) {
    const int n = static_cast<int>(state.sources.size());
    if (button == PadButton::Up && n > 0) {
        state.sourcesFocus = WrapIndex(state.sourcesFocus, -1, n);
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Down && n > 0) {
        state.sourcesFocus = WrapIndex(state.sourcesFocus, +1, n);
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Left) {
        state.sourcesActionFocus = WrapIndex(state.sourcesActionFocus, -1, kSourceActionCount);
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Right) {
        state.sourcesActionFocus = WrapIndex(state.sourcesActionFocus, +1, kSourceActionCount);
        state.dirty = true;
        return true;
    }
    if (button != PadButton::Cross) {
        return true;
    }

    const std::string srcPath = state.dataDir + "/sources.json";
    if (state.sourcesActionFocus == 7) { // Add Source
        state.oskTarget = OskTarget::SourceAddUrl;
        state.oskTitle = "New Games Catalog URL (https://...)";
        state.oskBuffer = "https://";
        state.oskTargetIdx = -1;
        state.oskRow = 0;
        state.oskCol = 0;
        state.oskNativeActive = ImeDialogBegin(state.oskTitle, state.oskBuffer, 255);
        state.overlay = OverlayId::Keyboard;
        state.dirty = true;
        return true;
    }
    if (state.sourcesActionFocus == 8) { // Restore Defaults
        RestoreDefaultSources(srcPath, state.sources);
        RecomputeSourcePriorities(state.sources, srcPath, state);
        SyncSettingsFromConfig(state);
        state.sourcesFocus = 0;
        state.refreshRequested = true;
        ShowToast(state, "Default sources restored & refreshing", theme::kStatusOk, nowUs);
        return true;
    }
    if (state.sourcesActionFocus == 5) { // Retry All
        state.refreshRequested = true;
        ShowToast(state, "Retrying all enabled sources...", theme::kAccent, nowUs);
        return true;
    }
    if (n == 0 || state.sourcesFocus < 0 || state.sourcesFocus >= n) {
        return true;
    }

    CatalogSource& cur = state.sources[static_cast<size_t>(state.sourcesFocus)];
    switch (state.sourcesActionFocus) {
        case 0: // Toggle
            cur.enabled = !cur.enabled;
            RecomputeSourcePriorities(state.sources, srcPath, state);
            SyncSettingsFromConfig(state);
            state.refreshRequested = true;
            ShowToast(state, cur.id + (cur.enabled ? " enabled" : " disabled"), theme::kAccent, nowUs);
            break;
        case 1: // Edit URL
            state.oskTarget = OskTarget::SourceEditUrl;
            state.oskTitle = "Edit URL: " + cur.id;
            state.oskBuffer = cur.url;
            state.oskTargetIdx = state.sourcesFocus;
            state.oskRow = 0;
            state.oskCol = 0;
            state.oskNativeActive = ImeDialogBegin(state.oskTitle, state.oskBuffer, 255);
            state.overlay = OverlayId::Keyboard;
            state.dirty = true;
            break;
        case 2: // Move Up
            if (state.sourcesFocus > 0) {
                std::swap(state.sources[static_cast<size_t>(state.sourcesFocus)],
                          state.sources[static_cast<size_t>(state.sourcesFocus - 1)]);
                --state.sourcesFocus;
                RecomputeSourcePriorities(state.sources, srcPath, state);
                ShowToast(state, "Moved source priority up", theme::kAccent, nowUs);
            }
            break;
        case 3: // Move Down
            if (state.sourcesFocus + 1 < n) {
                std::swap(state.sources[static_cast<size_t>(state.sourcesFocus)],
                          state.sources[static_cast<size_t>(state.sourcesFocus + 1)]);
                ++state.sourcesFocus;
                RecomputeSourcePriorities(state.sources, srcPath, state);
                ShowToast(state, "Moved source priority down", theme::kAccent, nowUs);
            }
            break;
        case 4: // Delete
            state.sources.erase(state.sources.begin() + state.sourcesFocus);
            if (state.sourcesFocus >= static_cast<int>(state.sources.size()) && state.sourcesFocus > 0) {
                --state.sourcesFocus;
            }
            RecomputeSourcePriorities(state.sources, srcPath, state);
            SyncSettingsFromConfig(state);
            state.refreshRequested = true;
            ShowToast(state, "Source deleted", theme::kStatusWarn, nowUs);
            break;
        case 6: // Clear Cache
            ClearSourceCache(state.cacheDir, cur);
            ShowToast(state, "Cleared cache for " + cur.id, theme::kAccent, nowUs);
            break;
        default:
            break;
    }
    return true;
}

} // namespace smkd
