// src/ui/browse_screen.cpp
// C++17 / Virtualized 6-column catalog grid with async CoverCache, grouping, and real Queue/Install actions / PS4 + Host / SmackdLibrary target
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
    "Install (Game / +Upd / +DLC)",
    "Install Needed Updates",
    "Download Package Only",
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

QueueDest DefaultDestFromConfig(const AppState& state) {
    return (state.config.downloadPath.find("/mnt/usb0") != std::string::npos) ? QueueDest::Usb0 : QueueDest::Internal;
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
        ctx.DrawText("Switch tabs with L1/R1 or press Triangle for Search, Filters & Queue.",
                     px + 32, py + 118, DrawContext::Size18, theme::kTextMuted, pw - 64);
        return;
    }

    const size_t qIdx = std::min(static_cast<size_t>(state.gridFocus), state.activeQuery.indices.size() - 1);
    const CatalogEntry& item = state.catalog->entries[state.activeQuery.indices[qIdx]];

    std::shared_ptr<const CoverImages> cov;
    const std::string coverUrl = state.catalog->EntryCoverUrl(item);
    if (state.coverCache && (!coverUrl.empty() || !item.titleId.Empty())) {
        cov = state.coverCache->RequestOrGet(coverUrl, state.gridFocus, state.gridFocus, item.titleId.CStr());
    }
    if (cov && !cov->detail.pixels.empty()) {
        ctx.BlitImageBuffer(cov->detail, px + 32, py + 24, 156, 156);
    } else {
        ctx.BlitPlaceholderCover(px + 32, py + 24, 156, 156);
    }
    ctx.StrokeRoundedRect(px + 32, py + 24, 156, 156, 10, 1, theme::kBorderSubtle);

    const char* badge = OnlineBadgeText(item.online);
    const uint32_t bCol = BadgeColor(item.online);
    ctx.FillRoundedRect(px + 208, py + 28, 178, 34, 8, bCol, 40);
    ctx.DrawText(badge, px + 220, py + 52, DrawContext::Size18, bCol, 160);

    char line[96];
    std::snprintf(line, sizeof(line), "Region: %s  |  FW: %.2f%s",
                  state.catalog->interner.CStr(item.regionId), item.MinFw(), item.Backport() ? " BP" : "");
    ctx.DrawText(line, px + 208, py + 94, DrawContext::Size18, theme::kTextSecondary, 276);

    std::snprintf(line, sizeof(line), "Ver: %s  |  Size: %s", item.version, item.sizeText);
    ctx.DrawText(line, px + 208, py + 128, DrawContext::Size18, theme::kTextSecondary, 276);

    std::snprintf(line, sizeof(line), "Sources: %u  |  %s",
                  static_cast<unsigned>(item.sourceCount), item.Favorite() ? "Favorite" : "Square: Fav");
    ctx.DrawText(line, px + 208, py + 162, DrawContext::Size16, item.Favorite() ? theme::kAccentSoft : theme::kTextMuted, 276);

    ctx.DrawText(state.catalog->EntryNameCStr(item), px + 32, py + 222, DrawContext::Size26, theme::kTextPrimary, pw - 64);

    std::snprintf(line, sizeof(line), "Title ID: %s%s", item.titleId.CStr(), item.Installed() ? "  [INSTALLED]" : "");
    ctx.DrawText(line, px + 32, py + 258, DrawContext::Size18, item.Installed() ? theme::kStatusOk : theme::kAccentSoft, pw - 64);

    if (!state.bgftAvailable) {
        ctx.DrawText(state.bgftBanner.c_str(), px + 32, py + 286, DrawContext::Size16, theme::kStatusError, pw - 64);
    } else if (state.screen == ScreenId::Detail && !state.detailSidecar.description.empty()) {
        ctx.DrawText(state.detailSidecar.description.c_str(), px + 32, py + 286, DrawContext::Size16, theme::kTextMuted, pw - 64);
    }

    int y = py + 306;
    ctx.FillRect(px + 32, y, pw - 64, 1, theme::kBorderSubtle);
    y += 24;
    if (state.screen == ScreenId::Detail && !state.detailSidecar.screenshots.empty()) {
        std::snprintf(line, sizeof(line), "Links: %zu upd, %zu dlc  |  Screenshots: %zu",
                      state.detailGroup.updates.size(), state.detailGroup.dlcs.size(),
                      state.detailSidecar.screenshots.size());
    } else {
        std::snprintf(line, sizeof(line), "Linked Updates (%zu)  &  DLC (%zu):",
                      state.detailGroup.updates.size(), state.detailGroup.dlcs.size());
    }
    ctx.DrawText(line, px + 32, y, DrawContext::Size18, theme::kTextPrimary, pw - 64);
    y += 26;

    int shownLinks = 0;
    for (size_t i = 0; i < state.detailGroup.updates.size() && shownLinks < 3; ++i, ++shownLinks) {
        const auto& ev = state.detailGroup.updates[i];
        const CatalogEntry& u = state.catalog->entries[ev.entryIndex];
        std::snprintf(line, sizeof(line), "UPD v%s [%s] (%s)",
                      u.version, UpdateVerdictLabel(ev.verdict), u.sizeText);
        uint32_t col = (ev.verdict == UpdateVerdict::Needed || ev.verdict == UpdateVerdict::Backport)
                           ? theme::kAccentSoft
                           : (ev.verdict == UpdateVerdict::Blocked ? theme::kStatusError : theme::kTextMuted);
        ctx.DrawText(line, px + 36, y, DrawContext::Size16, col, pw - 72);
        y += 22;
    }
    for (size_t i = 0; i < state.detailGroup.dlcs.size() && shownLinks < 5; ++i, ++shownLinks) {
        const CatalogEntry& d = state.catalog->entries[state.detailGroup.dlcs[i]];
        const bool inst = (i < state.detailGroup.dlcInstalled.size()) && state.detailGroup.dlcInstalled[i];
        std::snprintf(line, sizeof(line), "DLC: %s%s", state.catalog->EntryNameCStr(d), inst ? " [Installed]" : "");
        ctx.DrawText(line, px + 36, y, DrawContext::Size16, inst ? theme::kTextMuted : theme::kTextSecondary, pw - 72);
        y += 22;
    }
    if (shownLinks == 0) {
        ctx.DrawText("No linked updates or DLC in enabled sources.", px + 36, y, DrawContext::Size16, theme::kTextMuted, pw - 72);
    }

    for (int b = 0; b < 4; ++b) {
        const int bx = px + 32;
        const int by = py + 528 + b * 68;
        const int bw = pw - 64;
        const int bh = 54;
        const bool isFocused = (state.screen == ScreenId::Detail && state.detailButtonFocus == b);
        const bool disabled = (!state.bgftAvailable && (b == 0 || b == 1));
        const uint32_t bg = disabled ? theme::kBgCard : (isFocused ? theme::kAccent : theme::kBgSurfaceAlt);
        ctx.FillRoundedRect(bx, by, bw, bh, 10, bg, 240);
        if (isFocused) {
            ctx.DrawFocusRing(bx, by, bw, bh, 10, state.focusAnimPhase);
        }
        ctx.DrawText(kDetailBtnLabels[b], bx + 20, by + 35, DrawContext::Size18,
                     disabled ? theme::kTextMuted : theme::kTextPrimary, bw - 40);
    }
}

} // namespace

void RenderBrowseScreen(DrawContext& ctx, const AppState& state) {
    if (state.activeTab == TabId::Mods) {
        RenderModsTab(ctx, state);
        return;
    }
    if (state.activeTab == TabId::Cheats) {
        RenderCheatsTab(ctx, state);
        return;
    }
    if (state.activeTab == TabId::Installed) {
        RenderInstalledTab(ctx, state);
        return;
    }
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

    const int totalItems = static_cast<int>(state.activeQuery.indices.size());
    const int totalRows = (totalItems + kGridCols - 1) / kGridCols;
    const int startRow = std::clamp(state.gridTopRow, 0, std::max(0, totalRows - kVisibleRows));
    const int endRow = std::min(totalRows, startRow + kVisibleRows);

    for (int r = startRow; r < endRow; ++r) {
        const int visRow = r - startRow;
        for (int c = 0; c < kGridCols; ++c) {
            const int qIdx = r * kGridCols + c;
            if (qIdx >= totalItems) break;

            const CatalogEntry& item = state.catalog->entries[state.activeQuery.indices[static_cast<size_t>(qIdx)]];
            const int cx = theme::kGridX + c * (theme::kCellW + theme::kCellGapX);
            const int cy = theme::kGridY + visRow * (theme::kCellH + theme::kCellGapY);
            const bool focused = (state.screen == ScreenId::Browse && qIdx == state.gridFocus);

            ctx.FillRoundedRect(cx, cy, theme::kCellW, theme::kCellH, 12,
                                focused ? theme::kBgSurfaceAlt : theme::kBgCard, 240);

            std::shared_ptr<const CoverImages> cov;
            const std::string coverUrl = state.catalog->EntryCoverUrl(item);
            if (state.coverCache && (!coverUrl.empty() || !item.titleId.Empty())) {
                cov = state.coverCache->RequestOrGet(coverUrl, qIdx, state.gridFocus, item.titleId.CStr());
            }
            if (cov && !cov->tile.pixels.empty()) {
                ctx.BlitImageBuffer(cov->tile, cx + 18, cy + 12, CoverCache::kTileW, CoverCache::kTileH);
            } else {
                ctx.BlitPlaceholderCover(cx + 18, cy + 12, CoverCache::kTileW, CoverCache::kTileH);
            }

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

            ctx.DrawText(state.catalog->EntryNameCStr(item), cx + 12, cy + 186, DrawContext::Size18,
                         focused ? theme::kTextPrimary : theme::kTextSecondary, theme::kCellW - 24);
            ctx.DrawText(item.titleId.CStr(), cx + 12, cy + 216, DrawContext::Size16, theme::kAccentSoft, 110);
            ctx.DrawText(item.sizeText, cx + 124, cy + 216, DrawContext::Size16, theme::kTextMuted, 68);
        }
    }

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
    if (state.activeTab == TabId::Mods) {
        return HandleModsInput(state, button, nowUs);
    }
    if (state.activeTab == TabId::Cheats) {
        return HandleCheatsInput(state, button, nowUs);
    }
    if (state.activeTab == TabId::Installed) {
        return HandleInstalledInput(state, button, nowUs);
    }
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
        RebuildDetailGroup(state, true);
        state.detailButtonFocus = 0;
        PushScreen(state, ScreenId::Detail);
        return true;
    } else {
        return true;
    }

    EnsureGridRowVisible(state);
    if (state.coverCache) state.coverCache->UpdateFocus(state.gridFocus);
    RebuildDetailGroup(state, false);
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
        return true;
    }
    if (button == PadButton::Down) {
        state.detailButtonFocus = WrapIndex(state.detailButtonFocus, +1, 4);
        state.dirty = true;
        return true;
    }
    if (button != PadButton::Cross) {
        return true;
    }

    if (state.detailButtonFocus == 3) {
        PushScreen(state, ScreenId::OnlineInfo);
        return true;
    }
    if (!state.catalog || state.activeQuery.indices.empty() || !state.queueMgr) {
        return true;
    }
    const size_t qIdx = std::min(static_cast<size_t>(state.gridFocus), state.activeQuery.indices.size() - 1);
    const CatalogEntry& base = state.catalog->entries[state.activeQuery.indices[qIdx]];
    const QueueDest dest = DefaultDestFromConfig(state);

    if (state.detailButtonFocus == 0) {
        if (!state.bgftAvailable) {
            ShowToast(state, state.bgftBanner, theme::kStatusError, nowUs);
            return true;
        }
        state.bundleChoiceFocus = 0;
        state.overlay = OverlayId::BundleSelect;
        state.dirty = true;
    } else if (state.detailButtonFocus == 1) {
        if (!state.bgftAvailable) {
            ShowToast(state, state.bgftBanner, theme::kStatusError, nowUs);
            return true;
        }
        size_t queued = 0;
        for (const auto& u : state.detailGroup.updates) {
            if (u.verdict == UpdateVerdict::Needed || u.verdict == UpdateVerdict::Backport) {
                const CatalogEntry& ue = state.catalog->entries[u.entryIndex];
                state.queueMgr->Enqueue(*state.catalog, ue, "updates", dest, true, false);
                ++queued;
            }
        }
        char msg[128];
        if (queued > 0) {
            std::snprintf(msg, sizeof(msg), "Queued %zu needed update(s) for %s", queued, base.titleId.CStr());
        } else {
            std::snprintf(msg, sizeof(msg), "No needed updates for %s", base.titleId.CStr());
        }
        ShowToast(state, msg, queued ? theme::kStatusOk : theme::kTextSecondary, nowUs);
        if (queued > 0) PushScreen(state, ScreenId::Queue);
    } else if (state.detailButtonFocus == 2) {
        state.queueMgr->Enqueue(*state.catalog, base, state.catalog->interner.Get(base.categoryId), dest, false, true);
        ShowToast(state, std::string("Download queued: ") + state.catalog->EntryName(base), theme::kStatusOk, nowUs);
        PushScreen(state, ScreenId::Queue);
    }
    return true;
}

} // namespace smkd
