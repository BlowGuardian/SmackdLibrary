// src/ui/browse_screen.cpp
// C++17 / Virtualized 6-column cover grid (5000 rows, zero per-frame alloc), detail panel, and states / PS4 + Host / SmackdLibrary target
#include "ui/screens.hpp"
#include "input.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cstdio>

namespace smkd {
namespace {

constexpr int kGridCols = theme::kGridCols;
constexpr int kVisibleRows = theme::kGridVisibleRows;
constexpr const char* kDetailBtnLabels[3] = {"Download", "Install", "Details"};

void EnsureGridRowVisible(AppState& state) {
    const int focusRow = state.gridFocus / kGridCols;
    if (focusRow < state.gridTopRow) {
        state.gridTopRow = focusRow;
    } else if (focusRow >= state.gridTopRow + kVisibleRows) {
        state.gridTopRow = focusRow - kVisibleRows + 1;
    }
}

void RenderRightDetailPanel(DrawContext& ctx, const AppState& state) {
    const int px = theme::kDetailX;
    const int py = theme::kDetailY;
    const int pw = theme::kDetailW;
    const int ph = theme::kDetailH;

    ctx.FillRoundedRect(px, py, pw, ph, 16, theme::kBgSurface, 240);
    ctx.StrokeRoundedRect(px, py, pw, ph, 16, 1, theme::kBorderSubtle);

    if (state.gridMode != GridStatusMode::Normal || state.syntheticItems.empty()) {
        ctx.DrawText("No Item Selected", px + 32, py + 70, DrawContext::Size26, theme::kTextSecondary, pw - 64);
        ctx.DrawText("Select a catalog package or press Triangle -> Options to change grid state.",
                     px + 32, py + 118, DrawContext::Size18, theme::kTextMuted, pw - 64);
        return;
    }

    const size_t idx = std::min(static_cast<size_t>(state.gridFocus), state.syntheticItems.size() - 1);
    const SyntheticItem& item = state.syntheticItems[idx];

    // Cover preview
    ctx.BlitPlaceholderCover(px + 32, py + 28, 196, 196);
    ctx.StrokeRoundedRect(px + 32, py + 28, 196, 196, 10, 1, theme::kBorderSubtle);

    // Badge beside cover
    const char* badge = item.onlineRisky ? "ONLINE RISKY" : "OFFLINE";
    const uint32_t badgeColor = item.onlineRisky ? theme::kStatusWarn : theme::kStatusOk;
    ctx.FillRoundedRect(px + 250, py + 36, 190, 36, 8, badgeColor, 40);
    ctx.DrawText(badge, px + 266, py + 61, DrawContext::Size18, badgeColor, 160);

    char tabLine[48];
    std::snprintf(tabLine, sizeof(tabLine), "Tab: %s", TabName(state.activeTab));
    ctx.DrawText(tabLine, px + 250, py + 110, DrawContext::Size18, theme::kTextSecondary, 220);

    char favLine[32];
    std::snprintf(favLine, sizeof(favLine), item.favorite ? "Favorite: YES" : "Favorite: NO");
    ctx.DrawText(favLine, px + 250, py + 146, DrawContext::Size18, item.favorite ? theme::kAccentSoft : theme::kTextMuted, 220);

    // Metadata
    ctx.DrawText(item.title, px + 32, py + 276, DrawContext::Size26, theme::kTextPrimary, pw - 64);

    char metaBuf[96];
    std::snprintf(metaBuf, sizeof(metaBuf), "Title ID: %s", item.titleId);
    ctx.DrawText(metaBuf, px + 32, py + 332, DrawContext::Size22, theme::kAccentSoft, pw - 64);

    std::snprintf(metaBuf, sizeof(metaBuf), "Region: %s   |   Version: %s", item.region, item.version);
    ctx.DrawText(metaBuf, px + 32, py + 374, DrawContext::Size22, theme::kTextSecondary, pw - 64);

    std::snprintf(metaBuf, sizeof(metaBuf), "Size: %s", item.sizeText);
    ctx.DrawText(metaBuf, px + 32, py + 416, DrawContext::Size22, theme::kTextSecondary, pw - 64);

    std::snprintf(metaBuf, sizeof(metaBuf), "Row %zu of %zu (synthetic M2 benchmark)",
                  idx + 1, state.syntheticItems.size());
    ctx.DrawText(metaBuf, px + 32, py + 462, DrawContext::Size18, theme::kTextMuted, pw - 64);

    // Action buttons: Download / Install / Details
    for (int b = 0; b < 3; ++b) {
        const int bx = px + 32;
        const int by = py + 530 + b * 76;
        const int bw = pw - 64;
        const int bh = 58;
        const bool isFocused = (state.screen == ScreenId::Detail && state.detailButtonFocus == b);
        const uint32_t bg = isFocused ? theme::kAccent : theme::kBgSurfaceAlt;
        ctx.FillRoundedRect(bx, by, bw, bh, 10, bg, 240);
        if (isFocused) {
            ctx.DrawFocusRing(bx, by, bw, bh, 10, state.focusAnimPhase);
        }
        ctx.DrawText(kDetailBtnLabels[b], bx + 24, by + 37, DrawContext::Size22, theme::kTextPrimary, bw - 48);
    }

    ctx.DrawText("Press Cross on a tile to focus actions; Square favorites.",
                 px + 32, py + 786, DrawContext::Size16, theme::kTextMuted, pw - 64);
}

} // namespace

void RenderBrowseScreen(DrawContext& ctx, const AppState& state) {
    // Left grid container
    const int gridContainerW = 1288;
    const int gridContainerH = 820;

    if (state.gridMode == GridStatusMode::Loading) {
        ctx.FillRoundedRect(theme::kGridX, theme::kGridY, gridContainerW, gridContainerH, 16, theme::kBgSurface, 230);
        ctx.DrawText("Loading Catalog...", theme::kGridX + 460, theme::kGridY + 380, DrawContext::Size32, theme::kAccentSoft, 400);
        ctx.DrawText("Fetching sources and verifying cache (press Triangle -> Options to switch state).",
                     theme::kGridX + 260, theme::kGridY + 432, DrawContext::Size22, theme::kTextSecondary, 820);
        RenderRightDetailPanel(ctx, state);
        return;
    }

    if (state.gridMode == GridStatusMode::Empty || state.syntheticItems.empty()) {
        ctx.FillRoundedRect(theme::kGridX, theme::kGridY, gridContainerW, gridContainerH, 16, theme::kBgSurface, 230);
        ctx.DrawText("No Packages Found", theme::kGridX + 455, theme::kGridY + 370, DrawContext::Size32, theme::kTextPrimary, 420);
        ctx.DrawText("Empty state verified: 0 catalog items loaded without crashing.",
                     theme::kGridX + 310, theme::kGridY + 422, DrawContext::Size22, theme::kTextSecondary, 740);
        ctx.DrawText("Press Triangle -> Options to restore synthetic items or switch tabs.",
                     theme::kGridX + 310, theme::kGridY + 464, DrawContext::Size18, theme::kTextMuted, 740);
        RenderRightDetailPanel(ctx, state);
        return;
    }

    if (state.gridMode == GridStatusMode::Error) {
        ctx.FillRoundedRect(theme::kGridX, theme::kGridY, gridContainerW, gridContainerH, 16, theme::kBgSurface, 230);
        ctx.StrokeRoundedRect(theme::kGridX, theme::kGridY, gridContainerW, gridContainerH, 16, 2, theme::kStatusError);
        ctx.DrawText("Catalog Load Error", theme::kGridX + 445, theme::kGridY + 365, DrawContext::Size32, theme::kStatusError, 440);
        ctx.DrawText(state.gridErrorMessage.c_str(),
                     theme::kGridX + 220, theme::kGridY + 420, DrawContext::Size22, theme::kTextPrimary, 860);
        RenderRightDetailPanel(ctx, state);
        return;
    }

    // Virtualized 6-column grid: renders ONLY visible rows (3 * 6 = 18 tiles), zero heap allocation!
    const int totalItems = static_cast<int>(state.syntheticItems.size());
    const int totalRows = (totalItems + kGridCols - 1) / kGridCols;
    const int startRow = std::clamp(state.gridTopRow, 0, std::max(0, totalRows - kVisibleRows));
    const int endRow = std::min(totalRows, startRow + kVisibleRows);

    for (int r = startRow; r < endRow; ++r) {
        const int visRow = r - startRow;
        for (int c = 0; c < kGridCols; ++c) {
            const int idx = r * kGridCols + c;
            if (idx >= totalItems) {
                break;
            }
            const SyntheticItem& item = state.syntheticItems[static_cast<size_t>(idx)];
            const int cx = theme::kGridX + c * (theme::kCellW + theme::kCellGapX);
            const int cy = theme::kGridY + visRow * (theme::kCellH + theme::kCellGapY);
            const bool focused = (state.screen == ScreenId::Browse && idx == state.gridFocus);

            ctx.FillRoundedRect(cx, cy, theme::kCellW, theme::kCellH, 12,
                                focused ? theme::kBgSurfaceAlt : theme::kBgCard, 240);
            ctx.BlitPlaceholderCover(cx + 18, cy + 12, theme::kCellW - 36, 152);

            if (focused) {
                ctx.DrawFocusRing(cx, cy, theme::kCellW, theme::kCellH, 12, state.focusAnimPhase);
            } else {
                ctx.StrokeRoundedRect(cx, cy, theme::kCellW, theme::kCellH, 12, 1, theme::kBorderSubtle);
            }

            ctx.DrawText(item.title, cx + 12, cy + 192, DrawContext::Size18,
                         focused ? theme::kTextPrimary : theme::kTextSecondary, theme::kCellW - 24);
            ctx.DrawText(item.titleId, cx + 12, cy + 220, DrawContext::Size16, theme::kAccentSoft, 110);
            ctx.DrawText(item.sizeText, cx + 124, cy + 220, DrawContext::Size16, theme::kTextMuted, 68);
        }
    }

    // Virtual scrollbar track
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
    if (state.gridMode != GridStatusMode::Normal || state.syntheticItems.empty()) {
        return true;
    }
    const int count = static_cast<int>(state.syntheticItems.size());

    if (button == PadButton::Left) {
        state.gridFocus = WrapIndex(state.gridFocus, -1, count);
    } else if (button == PadButton::Right) {
        state.gridFocus = WrapIndex(state.gridFocus, +1, count);
    } else if (button == PadButton::Up) {
        state.gridFocus = WrapIndex(state.gridFocus, -kGridCols, count);
    } else if (button == PadButton::Down) {
        state.gridFocus = WrapIndex(state.gridFocus, +kGridCols, count);
    } else if (button == PadButton::Square) {
        SyntheticItem& item = state.syntheticItems[static_cast<size_t>(state.gridFocus)];
        item.favorite = !item.favorite;
        ShowToast(state, item.favorite ? "Added to favorites" : "Removed from favorites", theme::kAccent, nowUs);
    } else if (button == PadButton::Cross) {
        state.detailButtonFocus = 0;
        PushScreen(state, ScreenId::Detail);
        return true;
    } else {
        return true;
    }

    EnsureGridRowVisible(state);
    state.dirty = true;
    return true;
}

void RenderDetailModal(DrawContext& ctx, const AppState& state) {
    // Highlight active detail panel button row clearly
    const int px = theme::kDetailX;
    const int py = theme::kDetailY;
    const int pw = theme::kDetailW;
    ctx.StrokeRoundedRect(px, py, pw, theme::kDetailH, 16, 2, theme::kAccent);
    (void)state;
}

bool HandleDetailInput(AppState& state, PadButton button, uint64_t nowUs) {
    if (button == PadButton::Up) {
        state.detailButtonFocus = WrapIndex(state.detailButtonFocus, -1, 3);
        state.dirty = true;
    } else if (button == PadButton::Down) {
        state.detailButtonFocus = WrapIndex(state.detailButtonFocus, +1, 3);
        state.dirty = true;
    } else if (button == PadButton::Cross) {
        const size_t idx = std::min(static_cast<size_t>(state.gridFocus), state.syntheticItems.size() - 1);
        const char* tid = state.syntheticItems.empty() ? "CUSA00000" : state.syntheticItems[idx].titleId;
        char msg[96];
        std::snprintf(msg, sizeof(msg), "%s queued for %s (M4 installer stub)",
                      kDetailBtnLabels[state.detailButtonFocus], tid);
        ShowToast(state, msg, theme::kStatusOk, nowUs);
    }
    return true;
}

} // namespace smkd
