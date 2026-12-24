// src/ui/settings_screen.cpp
// C++17 / Grouped Settings screen (Sources, Downloads, Appearance, About) / PS4 + Host / SmackdLibrary target
#include "ui/screens.hpp"
#include "ime.hpp"
#include "input.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cstdio>

namespace smkd {
namespace {

constexpr int kVisibleSettingRows = 10;

int NextInteractiveRow(const std::vector<SettingRow>& rows, int current, int dir) {
    const int n = static_cast<int>(rows.size());
    if (n <= 0) return 0;
    int idx = current;
    for (int step = 0; step < n; ++step) {
        idx = WrapIndex(idx, dir, n);
        if (rows[static_cast<size_t>(idx)].kind != SettingRowKind::SectionHeader) {
            return idx;
        }
    }
    return current;
}

void EnsureSettingsVisible(AppState& state) {
    if (state.settingsFocus < state.settingsScroll) {
        state.settingsScroll = state.settingsFocus;
    } else if (state.settingsFocus >= state.settingsScroll + kVisibleSettingRows) {
        state.settingsScroll = state.settingsFocus - kVisibleSettingRows + 1;
    }
}

} // namespace

void RenderSettingsScreen(DrawContext& ctx, const AppState& state) {
    ctx.FillRoundedRect(48, 168, 1824, 820, 16, theme::kBgSurface, 235);
    ctx.StrokeRoundedRect(48, 168, 1824, 820, 16, 1, theme::kBorderSubtle);

    ctx.DrawText("Settings", 88, 224, DrawContext::Size32, theme::kTextPrimary, 400);
    ctx.DrawText("Persisted in /data/SmackdLibrary/config.json and sources.json.",
                 310, 222, DrawContext::Size22, theme::kTextSecondary, 1100);

    const int total = static_cast<int>(state.settingsRows.size());
    const int start = std::clamp(state.settingsScroll, 0, std::max(0, total - kVisibleSettingRows));
    const int end = std::min(total, start + kVisibleSettingRows);

    int y = 256;
    const int rowH = 68;
    for (int i = start; i < end; ++i) {
        const SettingRow& row = state.settingsRows[static_cast<size_t>(i)];
        if (row.kind == SettingRowKind::SectionHeader) {
            ctx.DrawText(row.label, 88, y + 40, DrawContext::Size26, theme::kAccentSoft, 360);
            ctx.DrawText(row.hint, 400, y + 38, DrawContext::Size18, theme::kTextMuted, 900);
            ctx.FillRect(88, y + 54, 1744, 1, theme::kBorderSubtle);
            y += rowH;
            continue;
        }

        const bool focused = (i == state.settingsFocus);
        ctx.FillRoundedRect(88, y + 4, 1744, rowH - 8, 10,
                            focused ? theme::kBgSurfaceAlt : theme::kBgCard, 230);
        if (focused) {
            ctx.DrawFocusRing(88, y + 4, 1744, rowH - 8, 10, state.focusAnimPhase);
        }

        ctx.DrawText(row.label, 114, y + 36, DrawContext::Size22, theme::kTextPrimary, 520);
        ctx.DrawText(row.hint, 114, y + 56, DrawContext::Size16, theme::kTextMuted, 640);

        const char* valStr = "";
        uint32_t valColor = theme::kTextSecondary;
        if (row.kind == SettingRowKind::Toggle) {
            valStr = row.boolVal ? "ON" : "OFF";
            valColor = row.boolVal ? theme::kStatusOk : theme::kTextMuted;
        } else if (row.kind == SettingRowKind::Cycle && !row.cycleOptions.empty()) {
            const int cIdx = std::clamp(row.cycleIdx, 0, static_cast<int>(row.cycleOptions.size()) - 1);
            valStr = row.cycleOptions[static_cast<size_t>(cIdx)];
            valColor = theme::kAccentSoft;
        } else if (row.kind == SettingRowKind::Text) {
            valStr = row.textVal.empty() ? "(empty)" : row.textVal.c_str();
            valColor = theme::kTextPrimary;
        } else if (row.kind == SettingRowKind::Action) {
            valStr = "Open ->";
            valColor = theme::kAccentSoft;
        }

        const int vw = std::min(720, ctx.MeasureText(valStr, DrawContext::Size22));
        ctx.DrawText(valStr, 1800 - vw, y + 40, DrawContext::Size22, valColor, 720);
        y += rowH;
    }
}

bool HandleSettingsInput(AppState& state, PadButton button, uint64_t nowUs) {
    if (state.settingsRows.empty()) {
        return true;
    }
    if (button == PadButton::Up) {
        state.settingsFocus = NextInteractiveRow(state.settingsRows, state.settingsFocus, -1);
        EnsureSettingsVisible(state);
        state.dirty = true;
    } else if (button == PadButton::Down) {
        state.settingsFocus = NextInteractiveRow(state.settingsRows, state.settingsFocus, +1);
        EnsureSettingsVisible(state);
        state.dirty = true;
    } else if (button == PadButton::Cross) {
        SettingRow& row = state.settingsRows[static_cast<size_t>(state.settingsFocus)];
        const std::string lbl(row.label);
        if (row.kind == SettingRowKind::Toggle) {
            row.boolVal = !row.boolVal;
            SyncConfigFromSettings(state);
            ShowToast(state, std::string(row.label) + (row.boolVal ? ": ON" : ": OFF"), theme::kAccent, nowUs);
        } else if (row.kind == SettingRowKind::Cycle && !row.cycleOptions.empty()) {
            row.cycleIdx = (row.cycleIdx + 1) % static_cast<int>(row.cycleOptions.size());
            SyncConfigFromSettings(state);
            ShowToast(state, std::string(row.label) + ": " + row.cycleOptions[static_cast<size_t>(row.cycleIdx)],
                      theme::kAccent, nowUs);
        } else if (row.kind == SettingRowKind::Text) {
            state.oskTarget = OskTarget::SettingRow;
            state.oskTitle = row.label;
            state.oskBuffer = row.textVal;
            state.oskTargetIdx = state.settingsFocus;
            state.oskRow = 0;
            state.oskCol = 0;
            state.oskNativeActive = ImeDialogBegin(row.label, row.textVal, 255);
            state.overlay = OverlayId::Keyboard;
            state.dirty = true;
        } else if (row.kind == SettingRowKind::Action) {
            if (lbl == "Manage Catalog Sources") {
                PushScreen(state, ScreenId::Sources);
            } else if (lbl == "Refresh All Catalogs") {
                state.refreshRequested = true;
                ShowToast(state, "Refreshing catalog sources...", theme::kAccent, nowUs);
            } else if (lbl == "Online Play Risk Info") {
                PushScreen(state, ScreenId::OnlineInfo);
            } else if (lbl == "Open About SmackdLibrary") {
                PushScreen(state, ScreenId::About);
            }
        }
    }
    return true;
}

} // namespace smkd
