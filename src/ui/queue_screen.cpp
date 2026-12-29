// src/ui/queue_screen.cpp
// C++17 / Queue screen: separate download & install progress bars, throughput, pause/resume/cancel/retry/reorder, launch & uninstall / PS4 + Host / SmackdLibrary target
#include "ui/screens.hpp"
#include "input.hpp"
#include "installer.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cstdio>

namespace smkd {
namespace {

constexpr const char* kQueueActions[8] = {
    "Pause/Resume", "Retry", "Cancel", "Move Up", "Move Down", "Dest (Int/USB)", "Launch", "Uninstall"
};
constexpr int kQueueActionCount = 8;
constexpr int kVisibleQueueRows = 5;

void FormatSpeed(uint64_t bps, char* out, size_t cap) {
    const double mb = static_cast<double>(bps) / (1024.0 * 1024.0);
    std::snprintf(out, cap, "%.2f MB/s", mb);
}

} // namespace

void RenderQueueScreen(DrawContext& ctx, const AppState& state) {
    ctx.FillRoundedRect(48, 168, 1824, 820, 16, theme::kBgSurface, 235);
    ctx.StrokeRoundedRect(48, 168, 1824, 820, 16, 1, theme::kBorderSubtle);

    char hdr[192];
    char speedBuf[32];
    FormatSpeed(state.queueThroughputBps, speedBuf, sizeof(speedBuf));
    std::snprintf(hdr, sizeof(hdr),
                  "Download & Install Queue (%zu)  |  %s  |  DL max %.2fms / BGFT max %.2fms",
                  state.queueSnapshot.size(), speedBuf,
                  static_cast<double>(state.dlMaxFrameUs) / 1000.0,
                  static_cast<double>(state.instMaxFrameUs) / 1000.0);
    ctx.DrawText(hdr, 88, 222, DrawContext::Size26, theme::kTextPrimary, 1744);

    if (!state.bgftAvailable) {
        ctx.FillRoundedRect(88, 244, 1744, 42, 8, theme::kStatusError, 45);
        ctx.DrawText(state.bgftBanner.c_str(), 108, 272, DrawContext::Size18, theme::kStatusError, 1700);
    }

    // Action bar
    int ax = 88;
    const int ay = state.bgftAvailable ? 250 : 298;
    for (int a = 0; a < kQueueActionCount; ++a) {
        const int aw = 208;
        const bool focused = (a == state.queueActionFocus);
        ctx.FillRoundedRect(ax, ay, aw, 46, 8, focused ? theme::kAccent : theme::kBgCard);
        if (focused) {
            ctx.DrawFocusRing(ax, ay, aw, 46, 8, state.focusAnimPhase);
        }
        ctx.DrawText(kQueueActions[a], ax + 14, ay + 30, DrawContext::Size18, theme::kTextPrimary, aw - 28);
        ax += aw + 11;
    }

    if (state.queueSnapshot.empty()) {
        ctx.DrawText("Queue is empty. Select any title in Browse and press Cross to queue Game, Update, or DLC.",
                     88, 420, DrawContext::Size26, theme::kTextSecondary, 1400);
        return;
    }

    const int total = static_cast<int>(state.queueSnapshot.size());
    int start = 0;
    if (state.queueFocus >= kVisibleQueueRows) {
        start = std::min(total - kVisibleQueueRows, state.queueFocus - kVisibleQueueRows + 1);
    }
    if (start < 0) start = 0;
    const int end = std::min(total, start + kVisibleQueueRows);

    int y = ay + 66;
    const int rowH = 114;
    for (int i = start; i < end; ++i) {
        const QueueItem& qi = state.queueSnapshot[static_cast<size_t>(i)];
        const bool focused = (i == state.queueFocus);

        ctx.FillRoundedRect(88, y, 1744, rowH - 10, 12, focused ? theme::kBgSurfaceAlt : theme::kBgCard, 235);
        if (focused) {
            ctx.DrawFocusRing(88, y, 1744, rowH - 10, 12, state.focusAnimPhase);
        }

        char titleLine[160];
        std::snprintf(titleLine, sizeof(titleLine), "[%s] %s (%s) — %s",
                      QueuePhaseLabel(qi.phase), qi.name.c_str(), qi.titleId.c_str(), QueueDestLabel(qi.dest));
        ctx.DrawText(titleLine, 112, y + 32, DrawContext::Size22, theme::kTextPrimary, 1080);

        // Error taxonomy / status line
        char statusLine[192];
        if (qi.errorCat != ErrorCategory::None) {
            std::snprintf(statusLine, sizeof(statusLine), "[%s] %s",
                          ErrorCategoryLabel(qi.errorCat), qi.statusText.c_str());
        } else {
            std::snprintf(statusLine, sizeof(statusLine), "%s", qi.statusText.c_str());
        }
        const uint32_t stCol = (qi.phase == QueuePhase::Failed) ? theme::kStatusError
                               : (qi.phase == QueuePhase::Completed ? theme::kStatusOk : theme::kTextSecondary);
        ctx.DrawText(statusLine, 1200, y + 32, DrawContext::Size18, stCol, 610);

        // Separate Download Progress Bar (left) and Install Progress Bar (right)
        const int dlPct = (qi.dlTotal > 0) ? static_cast<int>((qi.dlBytes * 100ull) / qi.dlTotal) : 0;
        ctx.FillRoundedRect(112, y + 54, 780, 22, 6, theme::kBgBase);
        if (dlPct > 0) {
            ctx.FillRoundedRect(112, y + 54, (780 * std::clamp(dlPct, 0, 100)) / 100, 22, 6, theme::kAccentSoft);
        }
        char dlTxt[96];
        char spBuf[24];
        FormatSpeed(qi.dlSpeedBps, spBuf, sizeof(spBuf));
        std::snprintf(dlTxt, sizeof(dlTxt), "Download: %d%% (%s, ETA %us)", dlPct, spBuf, qi.dlEtaSec);
        ctx.DrawText(dlTxt, 124, y + 71, DrawContext::Size16, theme::kTextPrimary, 750);

        ctx.FillRoundedRect(940, y + 54, 860, 22, 6, theme::kBgBase);
        if (qi.installPercent > 0) {
            ctx.FillRoundedRect(940, y + 54, (860 * std::clamp(qi.installPercent, 0, 100)) / 100, 22, 6, theme::kStatusOk);
        }
        char instTxt[96];
        std::snprintf(instTxt, sizeof(instTxt), "Install (BGFT): %d%%", qi.installPercent);
        ctx.DrawText(instTxt, 952, y + 71, DrawContext::Size16, theme::kTextPrimary, 830);

        y += rowH;
    }
}

bool HandleQueueInput(AppState& state, PadButton button, uint64_t nowUs) {
    const int n = static_cast<int>(state.queueSnapshot.size());
    if (button == PadButton::Up && n > 0) {
        state.queueFocus = WrapIndex(state.queueFocus, -1, n);
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Down && n > 0) {
        state.queueFocus = WrapIndex(state.queueFocus, +1, n);
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Left) {
        state.queueActionFocus = WrapIndex(state.queueActionFocus, -1, kQueueActionCount);
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Right) {
        state.queueActionFocus = WrapIndex(state.queueActionFocus, +1, kQueueActionCount);
        state.dirty = true;
        return true;
    }
    if (button != PadButton::Cross || n == 0 || state.queueFocus >= n || !state.queueMgr) {
        return true;
    }

    const QueueItem& qi = state.queueSnapshot[static_cast<size_t>(state.queueFocus)];
    switch (state.queueActionFocus) {
        case 0: // Pause / Resume
            if (qi.phase == QueuePhase::Paused) {
                state.queueMgr->ResumeItem(qi.id);
                ShowToast(state, "Resumed " + qi.name, theme::kStatusOk, nowUs);
            } else {
                state.queueMgr->PauseItem(qi.id);
                ShowToast(state, "Paused " + qi.name + " (.part kept)", theme::kStatusWarn, nowUs);
            }
            break;
        case 1: // Retry
            state.queueMgr->RetryItem(qi.id);
            ShowToast(state, "Retrying " + qi.name, theme::kAccent, nowUs);
            break;
        case 2: // Cancel
            state.queueMgr->CancelItem(qi.id);
            ShowToast(state, "Cancelled " + qi.name, theme::kStatusWarn, nowUs);
            break;
        case 3: // Move Up
            if (state.queueMgr->MoveItem(qi.id, -1) && state.queueFocus > 0) --state.queueFocus;
            break;
        case 4: // Move Down
            if (state.queueMgr->MoveItem(qi.id, +1) && state.queueFocus + 1 < n) ++state.queueFocus;
            break;
        case 5: // Toggle Dest
            if (state.queueMgr->ToggleItemDest(qi.id)) {
                ShowToast(state, "Toggled destination (Internal / USB0)", theme::kAccent, nowUs);
            }
            break;
        case 6: { // Launch
            std::string err;
            if (InstallerLaunchTitle(qi.titleId, err)) {
                ShowToast(state, "Launching " + qi.titleId, theme::kStatusOk, nowUs);
            } else {
                ShowToast(state, err, theme::kStatusError, nowUs);
            }
            break;
        }
        case 7: { // Uninstall
            std::string err;
            if (InstallerUninstallTitle(qi.titleId, err)) {
                ShowToast(state, "Uninstalled " + qi.titleId, theme::kStatusWarn, nowUs);
            } else {
                ShowToast(state, err, theme::kStatusError, nowUs);
            }
            break;
        }
        default:
            break;
    }
    state.queueSnapshot = state.queueMgr->Snapshot();
    state.dirty = true;
    return true;
}

} // namespace smkd
