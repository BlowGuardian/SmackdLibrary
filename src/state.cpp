// src/state.cpp
// C++17 / State initialization, 5000 synthetic grid rows, and navigation stack / PS4 + Host / SmackdLibrary target
#include "state.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace smkd {
namespace {

constexpr const char* kTabNames[static_cast<int>(TabId::Count)] = {
    "Games", "Updates", "DLC", "PS1", "PS2", "PSP", "Apps",
    "Themes", "Demos", "Homebrew", "Mods", "Cheats", "Installed", "Settings"
};

constexpr const char* kSampleTitles[] = {
    "Bloodborne", "God of War", "Horizon Zero Dawn", "Ghost of Tsushima",
    "Elden Ring", "Spider-Man", "The Last of Us Part II", "Uncharted 4",
    "Gran Turismo 7", "Persona 5 Royal", "Red Dead Redemption 2", "Cyberpunk 2077",
    "Dark Souls III", "Sekiro Shadows Die Twice", "Final Fantasy VII Remake", "Monster Hunter World"
};

constexpr const char* kRegions[] = {"USA", "EUR", "JPN", "ASIA"};

void InitSyntheticItems(std::vector<SyntheticItem>& out) {
    out.resize(AppState::kSyntheticCount);
    const size_t titleCount = sizeof(kSampleTitles) / sizeof(kSampleTitles[0]);
    for (size_t i = 0; i < AppState::kSyntheticCount; ++i) {
        SyntheticItem& item = out[i];
        const char* base = kSampleTitles[i % titleCount];
        const unsigned num = static_cast<unsigned>(i + 1);
        std::snprintf(item.title, sizeof(item.title), "%s #%04u", base, num);
        std::snprintf(item.titleId, sizeof(item.titleId), "CUSA%05u", 10000u + static_cast<unsigned>(i));
        std::snprintf(item.region, sizeof(item.region), "%s", kRegions[i % 4]);
        std::snprintf(item.version, sizeof(item.version), "01.%02u", static_cast<unsigned>(i % 25));
        const uint64_t mb = 512ull + ((i * 389ull) % 48000ull);
        item.sizeBytes = mb * 1024ull * 1024ull;
        if (mb >= 1024ull) {
            std::snprintf(item.sizeText, sizeof(item.sizeText), "%.1f GB", static_cast<double>(mb) / 1024.0);
        } else {
            std::snprintf(item.sizeText, sizeof(item.sizeText), "%llu MB", static_cast<unsigned long long>(mb));
        }
        item.tab = TabId::Games;
        item.onlineRisky = (i % 5) == 0;
        item.favorite = false;
    }
}

void InitSettingsRows(std::vector<SettingRow>& rows) {
    rows.clear();

    // Sources
    rows.push_back({SettingGroup::Sources, SettingRowKind::SectionHeader, "Sources", "Catalog, cheat, and patch endpoints", false, 0, {}, ""});
    rows.push_back({SettingGroup::Sources, SettingRowKind::Text, "Games Catalog URL", "Default: Dinos17 FPKGi-Catalog-Hub", false, 0, {}, "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/main/ps4/games.json"});
    rows.push_back({SettingGroup::Sources, SettingRowKind::Toggle, "Enable Alternate Catalogs", "Pegasus + custom FPKGi endpoints", false, 0, {}, ""});
    rows.push_back({SettingGroup::Sources, SettingRowKind::Toggle, "PS Store Metadata API", "Optional descriptions & screenshots", true, 0, {}, ""});

    // Downloads
    rows.push_back({SettingGroup::Downloads, SettingRowKind::SectionHeader, "Downloads", "Parallel transfer & destination paths", false, 0, {}, ""});
    rows.push_back({SettingGroup::Downloads, SettingRowKind::Cycle, "Download Destination", "Internal HDD or external USB0", false, 0, {"/user/data/SmackdLibrary/", "/mnt/usb0/SmackdLibrary/"}, ""});
    rows.push_back({SettingGroup::Downloads, SettingRowKind::Cycle, "Max Parallel Connections", "Adaptive per-host cap (1..16)", false, 3, {"4", "8", "12", "16"}, ""});
    rows.push_back({SettingGroup::Downloads, SettingRowKind::Toggle, "Direct-Download Fallback", "Auto-recover BGFT 80990033 redirects", true, 0, {}, ""});
    rows.push_back({SettingGroup::Downloads, SettingRowKind::Toggle, "Offline-Only Filter Default", "Hide ONLINE RISKY packages by default", false, 0, {}, ""});

    // Appearance
    rows.push_back({SettingGroup::Appearance, SettingRowKind::SectionHeader, "Appearance", "Display & controller preferences", false, 0, {}, ""});
    rows.push_back({SettingGroup::Appearance, SettingRowKind::Toggle, "Animate Focus Ring", "Pulse 3px #Get Smackd accent ring", true, 0, {}, ""});
    rows.push_back({SettingGroup::Appearance, SettingRowKind::Toggle, "Show #Get Smackd Watermark", "Render backdrop branding watermark", true, 0, {}, ""});

    // About
    rows.push_back({SettingGroup::About, SettingRowKind::SectionHeader, "About", "Version, build info & disclaimers", false, 0, {}, ""});
    rows.push_back({SettingGroup::About, SettingRowKind::Action, "Open About SmackdLibrary", "Build commit, credits & legal notice", false, 0, {}, ""});
}

} // namespace

const char* TabName(TabId tab) {
    const int idx = static_cast<int>(tab);
    if (idx < 0 || idx >= static_cast<int>(TabId::Count)) {
        return "?";
    }
    return kTabNames[idx];
}

const char* ScreenName(ScreenId screen) {
    switch (screen) {
        case ScreenId::Home: return "Home";
        case ScreenId::Browse: return "Browse";
        case ScreenId::Detail: return "Detail";
        case ScreenId::Settings: return "Settings";
        case ScreenId::About: return "About";
    }
    return "Home";
}

void InitAppState(AppState& state, const std::string& fw, uint64_t freeBytes) {
    state.screen = ScreenId::Home;
    state.backStack.clear();
    state.overlay = OverlayId::None;
    state.activeTab = TabId::Games;
    state.tabScrollOffset = 0;
    state.homeFocus = 0;
    state.gridFocus = 0;
    state.gridTopRow = 0;
    state.detailButtonFocus = 0;
    state.settingsFocus = 1;
    state.settingsScroll = 0;
    state.optionsFocus = 0;
    state.gridMode = GridStatusMode::Normal;
    state.status.firmware = fw;
    state.status.freeBytes = freeBytes;
    state.status.networkUp = false;
    state.status.sourceCount = 12;
    state.status.installedCount = 0;
    state.dirty = true;

    InitSyntheticItems(state.syntheticItems);
    InitSettingsRows(state.settingsRows);
}

void PushScreen(AppState& state, ScreenId next) {
    if (state.screen != next) {
        state.backStack.push_back(state.screen);
        state.screen = next;
        state.dirty = true;
    }
}

bool PopScreen(AppState& state) {
    if (state.backStack.empty()) {
        return false;
    }
    state.screen = state.backStack.back();
    state.backStack.pop_back();
    if (state.screen == ScreenId::Settings) {
        state.activeTab = TabId::Settings;
    }
    state.dirty = true;
    return true;
}

void SwitchTab(AppState& state, TabId next) {
    const int n = static_cast<int>(TabId::Count);
    const int idx = ((static_cast<int>(next) % n) + n) % n;
    state.activeTab = static_cast<TabId>(idx);

    // Keep active tab visible in scrollable tab strip (8 tabs visible at once)
    constexpr int kVisibleTabs = 8;
    if (idx < state.tabScrollOffset) {
        state.tabScrollOffset = idx;
    } else if (idx >= state.tabScrollOffset + kVisibleTabs) {
        state.tabScrollOffset = idx - kVisibleTabs + 1;
    }

    if (state.activeTab == TabId::Settings) {
        state.screen = ScreenId::Settings;
    } else {
        state.screen = ScreenId::Browse;
        state.gridFocus = 0;
        state.gridTopRow = 0;
    }
    state.dirty = true;
}

void ShowToast(AppState& state, const std::string& msg, uint32_t color, uint64_t nowUs, uint64_t durationUs) {
    state.toast.message = msg;
    state.toast.color = color;
    state.toast.expiresAtUs = nowUs + durationUs;
    state.dirty = true;
}

} // namespace smkd
