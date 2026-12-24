// src/ui/overlays.cpp
// C++17 / Triangle Options, Bundle Select (Game / +Update / +Update+DLC), OSK, and Toast / PS4 + Host / SmackdLibrary target
#include "ui/screens.hpp"
#include "ime.hpp"
#include "input.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cstdio>

namespace smkd {
namespace {

constexpr const char* kOptionsLabels[] = {
    "Download & Install Queue",
    "Search & Filters",
    "Online Play Risk Info",
    "Sources & Diagnostics",
    "Refresh All Catalogs",
    "Go to Home",
    "Open Settings",
    "Open About"
};
constexpr int kOptionsCount = static_cast<int>(sizeof(kOptionsLabels) / sizeof(kOptionsLabels[0]));

constexpr const char* kBundleLabels[3] = {
    "Game Only",
    "Game + Needed Update",
    "Game + Needed Update + Uninstalled DLC"
};

constexpr const char* kOskRows[4] = {
    "1234567890-/:.",
    "qwertyuiopasdf",
    "ghjklzxcvbnm_?",
    " !@#$%&+=<OK> "
};
constexpr int kOskCols = 14;
constexpr int kOskRowCount = 4;

void EnqueueBundleChoice(AppState& state, int choice, uint64_t nowUs) {
    if (!state.catalog || state.activeQuery.indices.empty() || !state.queueMgr) {
        return;
    }
    const size_t qIdx = std::min(static_cast<size_t>(state.gridFocus), state.activeQuery.indices.size() - 1);
    const CatalogEntry& base = state.catalog->entries[state.activeQuery.indices[qIdx]];
    const QueueDest dest = (state.config.downloadPath.find("/mnt/usb0") != std::string::npos)
                               ? QueueDest::Usb0
                               : QueueDest::Internal;

    size_t count = 1;
    state.queueMgr->Enqueue(*state.catalog, base, state.catalog->interner.Get(base.categoryId), dest, true, false);

    if (choice >= 1) {
        for (const auto& u : state.detailGroup.updates) {
            if (u.verdict == UpdateVerdict::Needed || u.verdict == UpdateVerdict::Backport) {
                state.queueMgr->Enqueue(*state.catalog, state.catalog->entries[u.entryIndex], "updates", dest, true, false);
                ++count;
                break;
            }
        }
    }
    if (choice >= 2) {
        for (size_t i = 0; i < state.detailGroup.dlcs.size(); ++i) {
            const bool installed = (i < state.detailGroup.dlcInstalled.size()) && state.detailGroup.dlcInstalled[i];
            if (!installed) {
                state.queueMgr->Enqueue(*state.catalog, state.catalog->entries[state.detailGroup.dlcs[i]], "dlc", dest, true, false);
                ++count;
            }
        }
    }

    char msg[96];
    std::snprintf(msg, sizeof(msg), "Queued %zu package(s) for %s", count, base.titleId.CStr());
    ShowToast(state, msg, theme::kStatusOk, nowUs);
    state.overlay = OverlayId::None;
    PushScreen(state, ScreenId::Queue);
}

void ApplyOskText(AppState& state, const std::string& confirmedText, uint64_t nowUs) {
    if (state.oskTarget == OskTarget::SettingRow &&
        state.oskTargetIdx >= 0 &&
        state.oskTargetIdx < static_cast<int>(state.settingsRows.size())) {
        SettingRow& row = state.settingsRows[static_cast<size_t>(state.oskTargetIdx)];
        row.textVal = confirmedText;
        state.settingsFocus = state.oskTargetIdx;
        SyncConfigFromSettings(state);
        ShowToast(state, std::string("Updated ") + row.label, theme::kStatusOk, nowUs);
    } else if (state.oskTarget == OskTarget::SearchQuery) {
        state.searchQuery = confirmedText;
        state.searchDirty = true;
        state.searchDebounceAtUs = nowUs + 120000ull;
        ShowToast(state, confirmedText.empty() ? "Search cleared" : ("Searching: " + confirmedText), theme::kAccent, nowUs);
    } else if (state.oskTarget == OskTarget::SourceEditUrl &&
               state.oskTargetIdx >= 0 &&
               state.oskTargetIdx < static_cast<int>(state.sources.size())) {
        state.sources[static_cast<size_t>(state.oskTargetIdx)].url = confirmedText;
        SaveSources(state.dataDir + "/sources.json", state.sources);
        state.refreshRequested = true;
        ShowToast(state, "Updated source URL", theme::kStatusOk, nowUs);
    } else if (state.oskTarget == OskTarget::SourceAddUrl && !confirmedText.empty()) {
        CatalogSource s;
        s.id = "custom-" + std::to_string(state.sources.size() + 1);
        s.url = confirmedText;
        s.category = "games";
        s.enabled = true;
        s.priority = 70;
        s.isDefault = false;
        state.sources.push_back(std::move(s));
        SaveSources(state.dataDir + "/sources.json", state.sources);
        state.refreshRequested = true;
        ShowToast(state, "Added custom source", theme::kStatusOk, nowUs);
    }

    state.oskTarget = OskTarget::None;
    state.oskTargetIdx = -1;
    state.oskNativeActive = false;
    state.overlay = OverlayId::None;
    state.dirty = true;
}

void CancelOsk(AppState& state, uint64_t nowUs) {
    if (state.oskTarget == OskTarget::SettingRow &&
        state.oskTargetIdx >= 0 &&
        state.oskTargetIdx < static_cast<int>(state.settingsRows.size())) {
        state.settingsFocus = state.oskTargetIdx;
    }
    state.oskTarget = OskTarget::None;
    state.oskTargetIdx = -1;
    state.oskNativeActive = false;
    state.overlay = OverlayId::None;
    ShowToast(state, "Edit cancelled", theme::kTextSecondary, nowUs);
}

} // namespace

void RenderActiveOverlay(DrawContext& ctx, const AppState& state) {
    ctx.FillRect(0, 0, theme::kScreenW, theme::kScreenH, theme::kBgOverlay, 185);

    if (state.overlay == OverlayId::Options) {
        const int mw = 640;
        const int mh = 610;
        const int mx = (theme::kScreenW - mw) / 2;
        const int my = (theme::kScreenH - mh) / 2;

        ctx.FillRoundedRect(mx, my, mw, mh, 18, theme::kBgSurface, 250);
        ctx.StrokeRoundedRect(mx, my, mw, mh, 18, 2, theme::kAccent);
        ctx.DrawText("Options", mx + 36, my + 58, DrawContext::Size32, theme::kTextPrimary, 300);

        for (int i = 0; i < kOptionsCount; ++i) {
            const int rx = mx + 36;
            const int ry = my + 90 + i * 60;
            const int rw = mw - 72;
            const int rh = 50;
            const bool focused = (i == state.optionsFocus);
            ctx.FillRoundedRect(rx, ry, rw, rh, 10, focused ? theme::kBgSurfaceAlt : theme::kBgCard, 240);
            if (focused) {
                ctx.DrawFocusRing(rx, ry, rw, rh, 10, state.focusAnimPhase);
            }
            ctx.DrawText(kOptionsLabels[i], rx + 20, ry + 33, DrawContext::Size22,
                         focused ? theme::kTextPrimary : theme::kTextSecondary, rw - 40);
        }
        return;
    }

    if (state.overlay == OverlayId::BundleSelect) {
        const int mw = 680;
        const int mh = 340;
        const int mx = (theme::kScreenW - mw) / 2;
        const int my = (theme::kScreenH - mh) / 2;

        ctx.FillRoundedRect(mx, my, mw, mh, 18, theme::kBgSurface, 250);
        ctx.StrokeRoundedRect(mx, my, mw, mh, 18, 2, theme::kAccent);
        ctx.DrawText("Select Install Bundle", mx + 36, my + 58, DrawContext::Size32, theme::kTextPrimary, 500);

        for (int i = 0; i < 3; ++i) {
            const int rx = mx + 36;
            const int ry = my + 94 + i * 68;
            const int rw = mw - 72;
            const int rh = 54;
            const bool focused = (i == state.bundleChoiceFocus);
            ctx.FillRoundedRect(rx, ry, rw, rh, 10, focused ? theme::kBgSurfaceAlt : theme::kBgCard, 240);
            if (focused) {
                ctx.DrawFocusRing(rx, ry, rw, rh, 10, state.focusAnimPhase);
            }
            ctx.DrawText(kBundleLabels[i], rx + 20, ry + 35, DrawContext::Size22, theme::kTextPrimary, rw - 40);
        }
        return;
    }

    if (state.overlay == OverlayId::Keyboard) {
        const int kw = 1040;
        const int kh = 520;
        const int kx = (theme::kScreenW - kw) / 2;
        const int ky = (theme::kScreenH - kh) / 2;

        ctx.FillRoundedRect(kx, ky, kw, kh, 18, theme::kBgSurface, 250);
        ctx.StrokeRoundedRect(kx, ky, kw, kh, 18, 2, theme::kAccent);

        ctx.DrawText(state.oskTitle.empty() ? "On-Screen Keyboard" : state.oskTitle.c_str(),
                     kx + 36, ky + 56, DrawContext::Size26, theme::kAccentSoft, kw - 72);

        ctx.FillRoundedRect(kx + 36, ky + 82, kw - 72, 54, 10, theme::kBgCard);
        ctx.DrawText(state.oskBuffer.c_str(), kx + 54, ky + 118, DrawContext::Size22, theme::kTextPrimary, kw - 108);

        if (state.oskNativeActive) {
            ctx.DrawText("PS4 sceImeDialog active...", kx + 36, ky + 220, DrawContext::Size26, theme::kTextSecondary, 600);
            return;
        }

        const int cellW = 64;
        const int cellH = 58;
        const int startX = kx + 48;
        const int startY = ky + 166;
        for (int r = 0; r < kOskRowCount; ++r) {
            for (int c = 0; c < kOskCols; ++c) {
                const int cx = startX + c * (cellW + 4);
                const int cy = startY + r * (cellH + 8);
                const bool focused = (r == state.oskRow && c == state.oskCol);
                ctx.FillRoundedRect(cx, cy, cellW, cellH, 8, focused ? theme::kAccent : theme::kBgCard);
                if (focused) {
                    ctx.DrawFocusRing(cx, cy, cellW, cellH, 8, state.focusAnimPhase);
                }
                char keyTxt[2] = {kOskRows[r][c], '\0'};
                ctx.DrawText(keyTxt, cx + 24, cy + 38, DrawContext::Size22, theme::kTextPrimary, cellW - 8);
            }
        }
        ctx.DrawText("Cross: Type / <OK>   |   Options: Confirm   |   Square: Backspace   |   Circle: Cancel",
                     kx + 36, ky + kh - 32, DrawContext::Size18, theme::kTextSecondary, kw - 72);
    }
}

bool HandleOverlayInput(AppState& state, PadButton button, uint64_t nowUs) {
    if (state.overlay == OverlayId::BundleSelect) {
        if (button == PadButton::Up) {
            state.bundleChoiceFocus = WrapIndex(state.bundleChoiceFocus, -1, 3);
            state.dirty = true;
        } else if (button == PadButton::Down) {
            state.bundleChoiceFocus = WrapIndex(state.bundleChoiceFocus, +1, 3);
            state.dirty = true;
        } else if (button == PadButton::Circle) {
            state.overlay = OverlayId::None;
            state.dirty = true;
        } else if (button == PadButton::Cross) {
            EnqueueBundleChoice(state, state.bundleChoiceFocus, nowUs);
        }
        return true;
    }

    if (state.overlay == OverlayId::Options) {
        if (button == PadButton::Up) {
            state.optionsFocus = WrapIndex(state.optionsFocus, -1, kOptionsCount);
            state.dirty = true;
            return true;
        }
        if (button == PadButton::Down) {
            state.optionsFocus = WrapIndex(state.optionsFocus, +1, kOptionsCount);
            state.dirty = true;
            return true;
        }
        if (button == PadButton::Circle || button == PadButton::Triangle) {
            state.overlay = OverlayId::None;
            state.dirty = true;
            return true;
        }
        if (button == PadButton::Cross) {
            state.overlay = OverlayId::None;
            switch (state.optionsFocus) {
                case 0:
                    if (state.queueMgr) state.queueSnapshot = state.queueMgr->Snapshot();
                    PushScreen(state, ScreenId::Queue);
                    break;
                case 1: PushScreen(state, ScreenId::Filters); break;
                case 2: PushScreen(state, ScreenId::OnlineInfo); break;
                case 3: PushScreen(state, ScreenId::Sources); break;
                case 4:
                    state.refreshRequested = true;
                    ShowToast(state, "Refreshing catalog sources...", theme::kAccent, nowUs);
                    break;
                case 5:
                    state.backStack.clear();
                    state.screen = ScreenId::Home;
                    break;
                case 6:
                    PushScreen(state, ScreenId::Settings);
                    state.activeTab = TabId::Settings;
                    break;
                case 7:
                    PushScreen(state, ScreenId::About);
                    break;
                default: break;
            }
            state.dirty = true;
            return true;
        }
        return true;
    }

    if (state.overlay == OverlayId::Keyboard) {
        if (state.oskNativeActive) return true;
        if (button == PadButton::Circle) {
            CancelOsk(state, nowUs);
            return true;
        }
        if (button == PadButton::Square && !state.oskBuffer.empty()) {
            state.oskBuffer.pop_back();
            state.dirty = true;
            return true;
        }
        if (button == PadButton::Left) {
            state.oskCol = WrapIndex(state.oskCol, -1, kOskCols);
            state.dirty = true;
        } else if (button == PadButton::Right) {
            state.oskCol = WrapIndex(state.oskCol, +1, kOskCols);
            state.dirty = true;
        } else if (button == PadButton::Up) {
            state.oskRow = WrapIndex(state.oskRow, -1, kOskRowCount);
            state.dirty = true;
        } else if (button == PadButton::Down) {
            state.oskRow = WrapIndex(state.oskRow, +1, kOskRowCount);
            state.dirty = true;
        } else if (button == PadButton::Options) {
            ApplyOskText(state, state.oskBuffer, nowUs);
        } else if (button == PadButton::Cross) {
            const char ch = kOskRows[state.oskRow][state.oskCol];
            if (state.oskRow == 3 && state.oskCol >= 9 && state.oskCol <= 12) {
                ApplyOskText(state, state.oskBuffer, nowUs);
            } else if (state.oskBuffer.size() < 255) {
                state.oskBuffer.push_back(ch);
                state.dirty = true;
            }
        }
        return true;
    }
    return true;
}

void RenderToast(DrawContext& ctx, const ToastState& toast) {
    const int tw = std::min(960, std::max(320, ctx.MeasureText(toast.message.c_str(), DrawContext::Size22) + 64));
    const int th = 54;
    const int tx = (theme::kScreenW - tw) / 2;
    const int ty = 936;
    ctx.FillRoundedRect(tx, ty, tw, th, 12, theme::kBgSurfaceAlt, 245);
    ctx.StrokeRoundedRect(tx, ty, tw, th, 12, 2, toast.color);
    ctx.DrawText(toast.message.c_str(), tx + 32, ty + 35, DrawContext::Size22, theme::kTextPrimary, tw - 64);
}

} // namespace smkd
