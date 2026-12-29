// src/ui/filters_screen.cpp
// C++17 / Per-tab Search, Filters, Sort screen and Online Play Risk info sheet / PS4 + Host / SmackdLibrary target
#include "ui/screens.hpp"
#include "ime.hpp"
#include "input.hpp"
#include "theme.hpp"

#include <cstdio>

namespace smkd {
namespace {

constexpr int kFilterRows = 9;
constexpr const char* kRegions[5] = {"ALL", "USA", "EUR", "JPN", "ASIA"};

const char* OnlineFilterLabel(OnlineFilterMode m) {
    switch (m) {
        case OnlineFilterMode::All: return "All";
        case OnlineFilterMode::OfflineOnly: return "Offline Only";
        case OnlineFilterMode::OnlineRisky: return "Online Risky";
        case OnlineFilterMode::UnknownOnly: return "Unknown (ONLINE ?)";
    }
    return "All";
}

const char* SizeFilterLabel(SizeFilterMode m) {
    switch (m) {
        case SizeFilterMode::All: return "All Sizes";
        case SizeFilterMode::Under5GB: return "< 5 GB";
        case SizeFilterMode::From5To25GB: return "5 - 25 GB";
        case SizeFilterMode::Over25GB: return "> 25 GB";
    }
    return "All Sizes";
}

const char* SortFieldLabel(SortField f) {
    switch (f) {
        case SortField::Name: return "Name";
        case SortField::Release: return "Release Date";
        case SortField::Size: return "File Size";
        case SortField::Version: return "Version";
    }
    return "Name";
}

} // namespace

void RenderFiltersScreen(DrawContext& ctx, const AppState& state) {
    ctx.FillRoundedRect(140, 172, 1640, 816, 16, theme::kBgSurface, 240);
    ctx.StrokeRoundedRect(140, 172, 1640, 816, 16, 1, theme::kBorderSubtle);

    char hdr[96];
    std::snprintf(hdr, sizeof(hdr), "Search, Filters & Sort — %s Tab", TabName(state.activeTab));
    ctx.DrawText(hdr, 184, 228, DrawContext::Size32, theme::kTextPrimary, 900);

    TabFilterConfig tf;
    auto it = state.config.tabFilters.find(TabCategoryKey(state.activeTab));
    if (it != state.config.tabFilters.end()) {
        tf = it->second;
    }

    const char* labels[kFilterRows] = {
        "Search Query (Name / Title ID)",
        "Region Filter",
        "Show Blocked Firmware (> Console FW)",
        "Backport Only",
        "Online Play Filter",
        "Hide Installed Titles",
        "Size Range",
        "Sort By",
        "Sort Direction"
    };

    const std::string values[kFilterRows] = {
        state.searchQuery.empty() ? "(tap Cross to type via sceImeDialog)" : state.searchQuery,
        tf.region,
        tf.showBlockedFw ? "YES (Show Blocked)" : "NO (Compatible Only)",
        tf.backportOnly ? "YES" : "NO",
        OnlineFilterLabel(tf.onlineMode),
        tf.hideInstalled ? "YES" : "NO",
        SizeFilterLabel(tf.sizeMode),
        SortFieldLabel(tf.sortField),
        tf.sortAscending ? "Ascending" : "Descending"
    };

    int y = 264;
    for (int i = 0; i < kFilterRows; ++i) {
        const bool focused = (i == state.filtersFocus);
        ctx.FillRoundedRect(184, y, 1552, 66, 10, focused ? theme::kBgSurfaceAlt : theme::kBgCard);
        if (focused) {
            ctx.DrawFocusRing(184, y, 1552, 66, 10, state.focusAnimPhase);
        }
        ctx.DrawText(labels[i], 212, y + 42, DrawContext::Size22, theme::kTextPrimary, 660);
        const int vw = std::min(720, ctx.MeasureText(values[i].c_str(), DrawContext::Size22));
        ctx.DrawText(values[i].c_str(), 1700 - vw, y + 42, DrawContext::Size22, theme::kAccentSoft, 720);
        y += 74;
    }

    ctx.DrawText("Square: Reset tab filters & search   |   Circle: Apply & Back",
                 184, 956, DrawContext::Size18, theme::kTextMuted, 900);
}

bool HandleFiltersInput(AppState& state, PadButton button, uint64_t nowUs) {
    if (button == PadButton::Up) {
        state.filtersFocus = WrapIndex(state.filtersFocus, -1, kFilterRows);
        state.dirty = true;
        return true;
    }
    if (button == PadButton::Down) {
        state.filtersFocus = WrapIndex(state.filtersFocus, +1, kFilterRows);
        state.dirty = true;
        return true;
    }

    const std::string catKey = TabCategoryKey(state.activeTab);
    TabFilterConfig& tf = GetTabFilter(state.config, catKey);

    if (button == PadButton::Square) {
        tf = TabFilterConfig{};
        state.searchQuery.clear();
        SaveAppConfig(state.dataDir + "/config.json", state.config);
        RefreshActiveQuery(state);
        ShowToast(state, "Filters & search cleared", theme::kAccent, nowUs);
        return true;
    }
    if (button != PadButton::Cross) {
        return true;
    }

    switch (state.filtersFocus) {
        case 0:
            state.oskTarget = OskTarget::SearchQuery;
            state.oskTitle = "Search Name or Title ID (accent-insensitive)";
            state.oskBuffer = state.searchQuery;
            state.oskTargetIdx = 0;
            state.oskRow = 0;
            state.oskCol = 0;
            state.oskNativeActive = ImeDialogBegin(state.oskTitle, state.oskBuffer, 128);
            state.overlay = OverlayId::Keyboard;
            state.dirty = true;
            return true;
        case 1: {
            int cur = 0;
            for (int r = 0; r < 5; ++r) {
                if (tf.region == kRegions[r]) cur = r;
            }
            tf.region = kRegions[(cur + 1) % 5];
            break;
        }
        case 2: tf.showBlockedFw = !tf.showBlockedFw; break;
        case 3: tf.backportOnly = !tf.backportOnly; break;
        case 4: tf.onlineMode = static_cast<OnlineFilterMode>((static_cast<int>(tf.onlineMode) + 1) % 4); break;
        case 5: tf.hideInstalled = !tf.hideInstalled; break;
        case 6: tf.sizeMode = static_cast<SizeFilterMode>((static_cast<int>(tf.sizeMode) + 1) % 4); break;
        case 7: tf.sortField = static_cast<SortField>((static_cast<int>(tf.sortField) + 1) % 4); break;
        case 8: tf.sortAscending = !tf.sortAscending; break;
        default: break;
    }
    SaveAppConfig(state.dataDir + "/config.json", state.config);
    RefreshActiveQuery(state);
    return true;
}

void RenderOnlineInfoScreen(DrawContext& ctx, const AppState& state) {
    (void)state;
    ctx.FillRoundedRect(140, 180, 1640, 780, 18, theme::kBgSurface, 245);
    ctx.StrokeRoundedRect(140, 180, 1640, 780, 18, 2, theme::kStatusWarn);

    ctx.DrawText("Online Play & Badge Guide", 200, 265, DrawContext::Size48, theme::kTextPrimary, 900);
    ctx.DrawText("Understanding OFFLINE, ONLINE RISKY, and ONLINE ? badges", 200, 316, DrawContext::Size26, theme::kStatusWarn, 1200);

    ctx.DrawText("1. PSN Access & Firmware Spoofing", 200, 402, DrawContext::Size26, theme::kAccentSoft, 800);
    ctx.DrawText("Online features on PS4 require live PSN authentication, a matching or spoofed system firmware,",
                 200, 444, DrawContext::Size22, theme::kTextSecondary, 1480);
    ctx.DrawText("and valid online entitlements. Jailbroken consoles cannot reliably access retail PSN.",
                 200, 480, DrawContext::Size22, theme::kTextSecondary, 1480);

    ctx.DrawText("2. Region-Matched CUSA & Account Flagging", 200, 554, DrawContext::Size26, theme::kAccentSoft, 800);
    ctx.DrawText("Multiplayer / leaderboard calls check exact Title ID region (e.g. CUSA USA vs EUR).",
                 200, 596, DrawContext::Size22, theme::kTextSecondary, 1480);
    ctx.DrawText("Running FPKGs online is unreliable and can flag your console or PSN account.",
                 200, 632, DrawContext::Size22, theme::kTextSecondary, 1480);

    ctx.DrawText("3. How Badges Work in SmackdLibrary", 200, 706, DrawContext::Size26, theme::kAccentSoft, 800);
    ctx.DrawText("OFFLINE: Single-player / local only.   ONLINE RISKY: Has online modes.   ONLINE ?: Unspecified in catalog.",
                 200, 748, DrawContext::Size22, theme::kTextPrimary, 1480);
    ctx.DrawText("Use Filters -> Online Play Filter to show Offline Only packages in one tap.",
                 200, 786, DrawContext::Size22, theme::kTextSecondary, 1480);

    ctx.DrawText("Press Circle (O) to return.", 200, 898, DrawContext::Size22, theme::kTextMuted, 500);
}

bool HandleOnlineInfoInput(AppState& state, PadButton button, uint64_t nowUs) {
    (void)state;
    (void)button;
    (void)nowUs;
    return true;
}

} // namespace smkd
