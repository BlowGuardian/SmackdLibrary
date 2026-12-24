// src/ui/browse_screen.cpp
// C++17 / Virtualized 6-column catalog grid, grouping (updates + DLC), online badges, and detail actions / PS4 + Host / SmackdLibrary target
#include "ui/screens.hpp"
#include "input.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cstdio>

namespace smkd {
namespace {

constexpr int kGridCols = theme::kGridCols;
constexpr int kVisibleRows = theme::kGridVisibleRows;
constexpr const char* kDetailBtnLabels[4] = {
    "Queue Game + Update + DLC",
    "Install Needed Updates",
    "Download Package",
    "Online Play Risk Info"
};

void EnsureGridRowVisible(AppState& state) {
    const int focusRow = state.gridFocus / kGridCols;
    if (focusRow < state.gridTopRow) {
        state.gridTopRow = focusRow;
    } else if (focusRow >= state.gridTopRow + kVisibleRows) {
        state.gridTopRow = focusRow - kVisibleRows + 1;
    }
}

uint32_t BadgeColor(OnlineState s) {
    switch (s) {
        case OnlineState::Offline: return theme::kStatusOk;
        case OnlineState::Risky: return theme::kStatusWarn;
        case OnlineState::Unknown: return theme::kTextSecondary;
    }
    return theme::kTextSecondary;
}

void RenderRightDetailPanel(DrawContext& ctx, const AppState& state) {
    const int px = theme::kDetailX;
    const int py = theme::kDetailY;
    const int pw = theme::kDetailW;
    const int ph = theme::kDetailH;

    ctx.FillRoundedRect(px, py, pw, ph, 16, theme::kBgSurface, 240);
    ctx.StrokeRoundedRect(px, py, pw, ph, 16, 1, theme::kBorderSubtle);

    if (state.gridMode != GridStatusMode::Normal || !state.catalog || state.activeQuery.indices.empty()) {
        ctx.DrawText("No Title Selected", px + 32, py + 70, DrawContext::Size26, theme::kTextSecondary, pw - 64);
        ctx.DrawText("Switch tabs with L1/R1 or press Triangle for Search, Filters & Sources.",
                     px + 32, py + 118, DrawContext::Size18, theme::kTextMuted, pw - 64);
        return;
    }

    const size_t qIdx = std::min(static_cast<size_t>(state.gridFocus), state.activeQuery.indices.size() - 1);
    const CatalogEntry& item = state.catalog->entries[state.activeQuery.indices[qIdx]];

    ctx.BlitPlaceholderCover(px + 32, py + 24, 156, 156);
    ctx.StrokeRoundedRect(px + 32, py + 24, 156, 156, 10, 1, theme::kBorderSubtle);

    // Online badge
    const char* badge = OnlineBadgeText(item.online);
    const uint32_t bCol = BadgeColor(item.online);
    ctx.FillRoundedRect(px + 208, py + 28, 178, 34, 8, bCol, 40);
    ctx.DrawText(badge, px + 220, py + 52, DrawContext::Size18, bCol, 160);

    char line[96];
    std::snprintf(line, sizeof(line), "Region: %s  |  FW: %.2f%s",
                  state.catalog->interner.CStr(item.regionId), item.minFw, item.backport ? " BP" : "");
    ctx.DrawText(line, px + 208, py + 94, DrawContext::Size18, theme::kTextSecondary, 276);

    std::snprintf(line, sizeof(line), "Ver: %s  |  Size: %s", item.version.c_str(), item.sizeText.c_str());
    ctx.DrawText(line, px + 208, py + 128, DrawContext::Size18, theme::kTextSecondary, 276);

    std::snprintf(line, sizeof(line), "Sources: %zu  |  %s",
                  item.sourceIds.size(), item.favorite ? "Favorite" : "Press Square: Fav");
    ctx.DrawText(line, px + 208, py + 162, DrawContext::Size16, item.favorite ? theme::kAccentSoft : theme::kTextMuted, 276);

    ctx.DrawText(item.name.c_str(), px + 32, py + 222, DrawContext::Size26, theme::kTextPrimary, pw - 64);

    std::snprintf(line, sizeof(line), "Title ID: %s%s", item.titleId.CStr(), item.installed ? "  [INSTALLED]" : "");
    ctx.DrawText(line, px + 32, py + 258, DrawContext::Size18, item.installed ? theme::kStatusOk : theme::kAccentSoft, pw - 64);

    // Linked Updates + DLC summary (expanded grouping)
    int y = py + 296;
    ctx.FillRect(px + 32, y, pw - 64, 1, theme::kBorderSubtle);
    y += 26;
    std::snprintf(line, sizeof(line), "Linked Updates (%zu)  &  DLC (%zu):",
                  state.detailGroup.updates.size(), state.detailGroup.dlcs.size());
    ctx.DrawText(line, px + 32, y, DrawContext::Size18, theme::kTextPrimary, pw - 64);
    y += 28;

    int shownLinks = 0;
    for (size_t i = 0; i < state.detailGroup.updates.size() && shownLinks < 3; ++i, ++shownLinks) {
        const auto& ev = state.detailGroup.updates[i];
        const CatalogEntry& u = state.catalog->entries[ev.entryIndex];
        std::snprintf(line, sizeof(line), "UPD v%s [%s] (%s)",
                      u.version.c_str(), UpdateVerdictLabel(ev.verdict), u.sizeText.c_str());
        uint32_t col = (ev.verdict == UpdateVerdict::Needed || ev.verdict == UpdateVerdict::Backport)
                           ? theme::kAccentSoft
                           : (ev.verdict == UpdateVerdict::Blocked ? theme::kStatusError : theme::kTextMuted);
        ctx.DrawText(line, px + 36, y, DrawContext::Size16, col, pw - 72);
        y += 24;
    }
    for (size_t i = 0; i < state.detailGroup.dlcs.size() && shownLinks < 5; ++i, ++shownLinks) {
        const CatalogEntry& d = state.catalog->entries[state.detailGroup.dlcs[i]];
        const bool inst = (i < state.detailGroup.dlcInstalled.size()) && state.detailGroup.dlcInstalled[i];
        std::snprintf(line, sizeof(line), "DLC: %s%s", d.name.c_str(), inst ? " [Installed]" : "");
        ctx.DrawText(line, px + 36, y, DrawContext::Size16, inst ? theme::kTextMuted : theme::kTextSecondary, pw - 72);
        y += 24;
    }
    if (shownLinks == 0) {
        ctx.DrawText("No linked updates or DLC in enabled sources.", px + 36, y, DrawContext::Size16, theme::kTextMuted, pw - 72);
    }

    // Action buttons
    for (int b = 0; b < 4; ++b) {
        const int bx = px + 32;
        const int by = py + 528 + b * 68;
        const int bw = pw - 64;
        const int bh = 54;
        const bool isFocused = (state.screen == ScreenId::Detail && state.detailButtonFocus == b);
        const uint32_t bg = isFocused ? theme::kAccent : theme::kBgSurfaceAlt;
        ctx.FillRoundedRect(bx, by, bw, bh, 10, bg, 240);
        if (isFocused) {
            ctx.DrawFocusRing(bx, by, bw, bh, 10, state.focusAnimPhase);
        }
        ctx.DrawText(kDetailBtnLabels[b], bx + 20, by + 35, DrawContext::Size18, theme::kTextPrimary, bw - 40);
    }
}

} // namespace

void RenderBrowseScreen(DrawContext& ctx, const AppState& state) {
    const int gridContainerW = 1288;
    const int gridContainerH = 820;

    if (state.gridMode == GridStatusMode::Loading) {
        ctx.FillRoundedRect(theme::kGridX, theme::kGridY, gridContainerW, gridContainerH, 16, theme::kBgSurface, 230);
        ctx.DrawText("Loading Catalog...", theme::kGridX + 460, theme::kGridY + 380, DrawContext::Size32, theme::kAccentSoft, 400);
        ctx.DrawText("Fetching enabled JSON sources on worker thread (serving cache on offline).",
                     theme::kGridX + 260, theme::kGridY + 432, DrawContext::Size22, theme::kTextSecondary, 820);
        RenderRightDetailPanel(ctx, state);
        return;
    }

    if (state.gridMode == GridStatusMode::Error) {
        ctx.FillRoundedRect(theme::kGridX, theme::kGridY, gridContainerW, gridContainerH, 16, theme::kBgSurface, 230);
        ctx.StrokeRoundedRect(theme::kGridX, theme::kGridY, gridContainerW, gridContainerH, 16, 2, theme::kStatusError);
        ctx.DrawText("Catalog Unavailable", theme::kGridX + 445, theme::kGridY + 350, DrawContext::Size32, theme::kStatusError, 440);
        ctx.DrawText(state.gridErrorMessage.c_str(), theme::kGridX + 180, theme::kGridY + 408, DrawContext::Size22, theme::kTextPrimary, 940);
        ctx.DrawText("Press Cross to retry fetching sources, or Triangle -> Sources to inspect.",
                     theme::kGridX + 260, theme::kGridY + 462, DrawContext::Size22, theme::kTextSecondary, 840);
        RenderRightDetailPanel(ctx, state);
        return;
    }

    if (state.gridMode == GridStatusMode::Empty || !state.catalog || state.activeQuery.indices.empty()) {
        ctx.FillRoundedRect(theme::kGridX, theme::kGridY, gridContainerW, gridContainerH, 16, theme::kBgSurface, 230);
        ctx.DrawText("No Matching Packages", theme::kGridX + 440, theme::kGridY + 370, DrawContext::Size32, theme::kTextPrimary, 460);
        ctx.DrawText("No entries match this tab/search/filter. Press Triangle to adjust filters or clear search.",
                     theme::kGridX + 240, theme::kGridY + 424, DrawContext::Size22, theme::kTextSecondary, 840);
        RenderRightDetailPanel(ctx, state);
        return;
    }

    // Virtualized 6-column grid over capped query results (max 200 rendered, zero per-frame allocations).
    const int totalItems = static_cast<int>(state.activeQuery.indices.size());
    const int totalRows = (totalItems + kGridCols - 1) / kGridCols;
    const int startRow = std::clamp(state.gridTopRow, 0, std::max(0, totalRows - kVisibleRows));
    const int endRow = std::min(totalRows, startRow + kVisibleRows);

    for (int r = startRow; r < endRow; ++r) {
        const int visRow = r - startRow;
        for (int c = 0; c < kGridCols; ++c) {
            const int qIdx = r * kGridCols + c;
            if (qIdx >= totalItems) {
                break;
            }
            const CatalogEntry& item = state.catalog->entries[state.activeQuery.indices[static_cast<size_t>(qIdx)]];
            const int cx = theme::kGridX + c * (theme::kCellW + theme::kCellGapX);
            const int cy = theme::kGridY + visRow * (theme::kCellH + theme::kCellGapY);
            const bool focused = (state.screen == ScreenId::Browse && qIdx == state.gridFocus);

            ctx.FillRoundedRect(cx, cy, theme::kCellW, theme::kCellH, 12,
                                focused ? theme::kBgSurfaceAlt : theme::kBgCard, 240);
            ctx.BlitPlaceholderCover(cx + 18, cy + 12, theme::kCellW - 36, 146);

            // Compact online badge pill on top-right of card
            const uint32_t bCol = BadgeColor(item.online);
            ctx.FillRoundedRect(cx + 114, cy + 16, 74, 22, 6, bCol, 220);
            const char* shortBadge = item.online == OnlineState::Offline ? "OFFLINE"
                                     : (item.online == OnlineState::Risky ? "RISKY" : "ON ?");
            ctx.DrawText(shortBadge, cx + 120, cy + 32, DrawContext::Size16, 0x090C14u, 66);

            if (focused) {
                ctx.DrawFocusRing(cx, cy, theme::kCellW, theme::kCellH, 12, state.focusAnimPhase);
            } else {
                ctx.StrokeRoundedRect(cx, cy, theme::kCellW, theme::kCellH, 12, 1, theme::kBorderSubtle);
            }

            ctx.DrawText(item.name.c_str(), cx + 12, cy + 186, DrawContext::Size18,
                         focused ? theme::kTextPrimary : theme::kTextSecondary, theme::kCellW - 24);
            ctx.DrawText(item.titleId.CStr(), cx + 12, cy + 216, DrawContext::Size16, theme::kAccentSoft, 110);
            ctx.DrawText(item.sizeText.c_str(), cx + 124, cy + 216, DrawContext::Size16, theme::kTextMuted, 68);
        }
    }

    // Virtual scrollbar
    const int sbX = theme::kGridX + gridContainerW + 10;
    const int sbH = gridContainerH;
    ctx.FillRoundedRect(sbX, theme::kGridY, 8, sbH, 4, theme::kBgSurfaceAlt);
    if (totalRows > kVisibleRows) {
        const int thumbH = std::max(36, (sbH * kVisibleRows) / totalRows);
        const int thumbY = theme::kGridY + ((sbH - thumbH) * startRow) / (totalRows - kVisibleRows);
        ctx.FillRoundedRect(sbX, thumbY, 8, thumbH, 4, theme::kAccent);
    }

    RenderRightDetailPanel(ctx, state);
}

bool HandleBrowseInput(AppState& state, PadButton button, uint64_t nowUs) {
    if (state.gridMode == GridStatusMode::Error && button == PadButton::Cross) {
        state.refreshRequested = true;
        state.gridMode = GridStatusMode::Loading;
        ShowToast(state, "Retrying catalog sources...", theme::kAccent, nowUs);
        return true;
    }
    if (state.gridMode != GridStatusMode::Normal || !state.catalog || state.activeQuery.indices.empty()) {
        return true;
    }
    const int count = static_cast<int>(state.activeQuery.indices.size());

    if (button == PadButton::Left) {
        state.gridFocus = WrapIndex(state.gridFocus, -1, count);
    } else if (button == PadButton::Right) {
        state.gridFocus = WrapIndex(state.gridFocus, +1, count);
    } else if (button == PadButton::Up) {
        state.gridFocus = WrapIndex(state.gridFocus, -kGridCols, count);
    } else if (button == PadButton::Down) {
        state.gridFocus = WrapIndex(state.gridFocus, +kGridCols, count);
    } else if (button == PadButton::Square) {
        const CatalogEntry& item = state.catalog->entries[state.activeQuery.indices[static_cast<size_t>(state.gridFocus)]];
        auto it = std::find(state.config.favorites.begin(), state.config.favorites.end(), item.titleId.CStr());
        if (it == state.config.favorites.end()) {
            state.config.favorites.emplace_back(item.titleId.CStr());
            ShowToast(state, std::string("Favorited ") + item.titleId.CStr(), theme::kAccent, nowUs);
        } else {
            state.config.favorites.erase(it);
            ShowToast(state, std::string("Unfavorited ") + item.titleId.CStr(), theme::kTextSecondary, nowUs);
        }
        SaveAppConfig(state.dataDir + "/config.json", state.config);
        RefreshActiveQuery(state);
    } else if (button == PadButton::Cross) {
        RebuildDetailGroup(state);
        state.detailButtonFocus = 0;
        PushScreen(state, ScreenId::Detail);
        return true;
    } else {
        return true;
    }

    EnsureGridRowVisible(state);
    RebuildDetailGroup(state);
    state.dirty = true;
    return true;
}

void RenderDetailModal(DrawContext& ctx, const AppState& state) {
    ctx.StrokeRoundedRect(theme::kDetailX, theme::kDetailY, theme::kDetailW, theme::kDetailH, 16, 2, theme::kAccent);
    (void)state;
}

bool HandleDetailInput(AppState& state, PadButton button, uint64_t nowUs) {
    if (button == PadButton::Up) {
        state.detailButtonFocus = WrapIndex(state.detailButtonFocus, -1, 4);
        state.dirty = true;
    } else if (button == PadButton::Down) {
        state.detailButtonFocus = WrapIndex(state.detailButtonFocus, +1, 4);
        state.dirty = true;
    } else if (button == PadButton::Cross) {
        if (state.detailButtonFocus == 3) {
            PushScreen(state, ScreenId::OnlineInfo);
            return true;
        }
        if (state.detailButtonFocus == 0) {
            size_t neededUpd = 0;
            for (const auto& u : state.detailGroup.updates) {
                if (u.verdict == UpdateVerdict::Needed || u.verdict == UpdateVerdict::Backport) ++neededUpd;
            }
            size_t missingDlc = 0;
            for (bool inst : state.detailGroup.dlcInstalled) {
                if (!inst) ++missingDlc;
            }
            char msg[128];
            std::snprintf(msg, sizeof(msg), "Bundle queued (M4): %s + %zu update(s) + %zu DLC",
                          state.detailGroup.titleId.c_str(), neededUpd, missingDlc);
            ShowToast(state, msg, theme::kStatusOk, nowUs);
        } else if (state.detailButtonFocus == 1) {
            size_t neededUpd = 0;
            for (const auto& u : state.detailGroup.updates) {
                if (u.verdict == UpdateVerdict::Needed || u.verdict == UpdateVerdict::Backport) ++neededUpd;
            }
            char msg[128];
            std::snprintf(msg, sizeof(msg), "%zu needed update(s) ready for %s (M4 installer)",
                          neededUpd, state.detailGroup.titleId.c_str());
            ShowToast(state, msg, neededUpd ? theme::kStatusOk : theme::kTextSecondary, nowUs);
        } else {
            ShowToast(state, std::string("Download queued (M4): ") + state.detailGroup.titleId, theme::kStatusOk, nowUs);
        }
    }
    return true;
}

} // namespace smkd
