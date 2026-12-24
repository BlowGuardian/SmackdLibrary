// src/state.cpp
// C++17 / State initialization, catalog query sync, grouping, and persistence helpers / PS4 + Host / SmackdLibrary target
#include "state.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cstdio>

namespace smkd {
namespace {

constexpr const char* kTabNames[static_cast<int>(TabId::Count)] = {
    "Games", "Updates", "DLC", "PS1", "PS2", "PSP", "Apps",
    "Themes", "Demos", "Homebrew", "Mods", "Cheats", "Installed", "Settings"
};

constexpr const char* kTabCategories[static_cast<int>(TabId::Count)] = {
    "games", "updates", "dlc", "ps1", "ps2", "psp", "apps",
    "themes", "demos", "homebrew", "mods", "cheats", "installed", "settings"
};

bool IsSourceEnabled(const std::vector<CatalogSource>& sources, const char* id) {
    for (const auto& s : sources) {
        if (s.id == id) return s.enabled;
    }
    return false;
}

bool SetSourceEnabled(std::vector<CatalogSource>& sources, const char* id, bool enabled) {
    for (auto& s : sources) {
        if (s.id == id) {
            if (s.enabled == enabled) return false;
            s.enabled = enabled;
            return true;
        }
    }
    return false;
}

void InitSettingsRows(std::vector<SettingRow>& rows, const AppConfig& cfg, const std::vector<CatalogSource>& sources) {
    rows.clear();

    rows.push_back({SettingGroup::Sources, SettingRowKind::SectionHeader, "Sources", "Catalog, cheat, and patch endpoints", false, 0, {}, ""});
    rows.push_back({SettingGroup::Sources, SettingRowKind::Action, "Manage Catalog Sources", "Add, edit, toggle, reorder, retry & clear cache", false, 0, {}, ""});
    rows.push_back({SettingGroup::Sources, SettingRowKind::Action, "Refresh All Catalogs", "Fetch latest JSONs and update cache", false, 0, {}, ""});
    rows.push_back({SettingGroup::Sources, SettingRowKind::Toggle, "Alt Source: Pegasus Catalog",
                    "WARNING: Opt-in coverage (866+ pkgs); slow hoster/archive links, extra RAM",
                    IsSourceEnabled(sources, "alt-pegasus"), 0, {}, ""});
    rows.push_back({SettingGroup::Sources, SettingRowKind::Toggle, "Alt Source: HuggingFace DB",
                    "WARNING: Opt-in coverage (6k+ pkgs); third-party filehosts, links can rot",
                    IsSourceEnabled(sources, "alt-hf-db"), 0, {}, ""});
    rows.push_back({SettingGroup::Sources, SettingRowKind::Toggle, "Alt Source: Local/e1z0 Server",
                    "WARNING: Opt-in LAN server endpoint (192.168.1.10:3000); edit in Sources",
                    IsSourceEnabled(sources, "alt-custom"), 0, {}, ""});
    rows.push_back({SettingGroup::Sources, SettingRowKind::Toggle, "PS Store Metadata API", "Optional descriptions & screenshots", cfg.psStoreMetadata, 0, {}, ""});

    rows.push_back({SettingGroup::Downloads, SettingRowKind::SectionHeader, "Downloads", "Parallel transfer & destination paths", false, 0, {}, ""});
    rows.push_back({SettingGroup::Downloads, SettingRowKind::Cycle, "Download Destination", "Internal HDD or external USB0", false,
                    cfg.downloadPath.find("/mnt/usb0") != std::string::npos ? 1 : 0,
                    {"/user/data/SmackdLibrary/", "/mnt/usb0/SmackdLibrary/"}, ""});
    int connIdx = 3;
    if (cfg.maxConnections <= 4) connIdx = 0;
    else if (cfg.maxConnections <= 8) connIdx = 1;
    else if (cfg.maxConnections <= 12) connIdx = 2;
    rows.push_back({SettingGroup::Downloads, SettingRowKind::Cycle, "Max Parallel Connections", "Adaptive per-host cap (1..16)", false, connIdx, {"4", "8", "12", "16"}, ""});
    rows.push_back({SettingGroup::Downloads, SettingRowKind::Toggle, "Direct-Download Fallback", "Auto-recover BGFT 80990033 redirects", cfg.directFallback, 0, {}, ""});
    rows.push_back({SettingGroup::Downloads, SettingRowKind::Action, "Online Play Risk Info", "PSN, FW spoof & region-matched CUSA notes", false, 0, {}, ""});

    rows.push_back({SettingGroup::Appearance, SettingRowKind::SectionHeader, "Appearance", "Display & controller preferences", false, 0, {}, ""});
    int safeIdx = 1;
    if (cfg.safeAreaPercent == 90) safeIdx = 0;
    else if (cfg.safeAreaPercent == 100) safeIdx = 2;
    rows.push_back({SettingGroup::Appearance, SettingRowKind::Cycle, "Display Safe Area", "Adjust TV overscan without stretching 16:9", false, safeIdx, {"90%", "94%", "100%"}, ""});
    rows.push_back({SettingGroup::Appearance, SettingRowKind::Toggle, "Animate Focus Ring", "Pulse 3px #Get Smackd accent ring", cfg.animateFocus, 0, {}, ""});
    rows.push_back({SettingGroup::Appearance, SettingRowKind::Toggle, "Show #Get Smackd Watermark", "Render backdrop branding watermark", cfg.showWatermark, 0, {}, ""});

    rows.push_back({SettingGroup::About, SettingRowKind::SectionHeader, "About", "Version, build info & disclaimers", false, 0, {}, ""});
    rows.push_back({SettingGroup::About, SettingRowKind::Action, "Open About SmackdLibrary", "Build commit, credits & legal notice", false, 0, {}, ""});
}

} // namespace

const char* TabName(TabId tab) {
    const int idx = static_cast<int>(tab);
    return (idx >= 0 && idx < static_cast<int>(TabId::Count)) ? kTabNames[idx] : "?";
}

const char* TabCategoryKey(TabId tab) {
    const int idx = static_cast<int>(tab);
    return (idx >= 0 && idx < static_cast<int>(TabId::Count)) ? kTabCategories[idx] : "games";
}

const char* ScreenName(ScreenId screen) {
    switch (screen) {
        case ScreenId::Home: return "Home";
        case ScreenId::Browse: return "Browse";
        case ScreenId::Detail: return "Detail";
        case ScreenId::Settings: return "Settings";
        case ScreenId::Sources: return "Sources";
        case ScreenId::Filters: return "Filters";
        case ScreenId::OnlineInfo: return "Online Info";
        case ScreenId::Queue: return "Queue";
        case ScreenId::About: return "About";
    }
    return "Home";
}

void InitAppState(AppState& state, const std::string& fw, double consoleFw, uint64_t freeBytes, const std::string& dataDir) {
    state.dataDir = dataDir;
    state.cacheDir = dataDir + "/cache";
    state.caFile = dataDir + "/cacert.pem";
    state.consoleFw = consoleFw;

    LoadAppConfig(state.dataDir + "/config.json", state.config);
    LoadOrCreateSources(state.dataDir + "/sources.json", state.sources);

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
    state.sourcesFocus = 0;
    state.sourcesActionFocus = 0;
    state.filtersFocus = 0;
    state.optionsFocus = 0;
    state.gridMode = GridStatusMode::Loading;
    state.status.firmware = fw;
    state.status.freeBytes = freeBytes;
    state.status.networkUp = false;
    state.status.installedCount = 0;

    int enabledCount = 0;
    for (const auto& s : state.sources) {
        if (s.enabled) ++enabledCount;
    }
    state.status.sourceCount = enabledCount;
    InitSettingsRows(state.settingsRows, state.config, state.sources);
    state.dirty = true;
}

void SyncSettingsFromConfig(AppState& state) {
    InitSettingsRows(state.settingsRows, state.config, state.sources);
}

void SyncConfigFromSettings(AppState& state) {
    bool sourcesChanged = false;
    for (const auto& row : state.settingsRows) {
        const std::string lbl(row.label);
        if (lbl == "PS Store Metadata API") state.config.psStoreMetadata = row.boolVal;
        else if (lbl == "Alt Source: Pegasus Catalog") sourcesChanged |= SetSourceEnabled(state.sources, "alt-pegasus", row.boolVal);
        else if (lbl == "Alt Source: HuggingFace DB") sourcesChanged |= SetSourceEnabled(state.sources, "alt-hf-db", row.boolVal);
        else if (lbl == "Alt Source: Local/e1z0 Server") sourcesChanged |= SetSourceEnabled(state.sources, "alt-custom", row.boolVal);
        else if (lbl == "Download Destination" && !row.cycleOptions.empty()) {
            state.config.downloadPath = row.cycleOptions[static_cast<size_t>(std::clamp(row.cycleIdx, 0, 1))];
        } else if (lbl == "Max Parallel Connections") {
            const int caps[4] = {4, 8, 12, 16};
            state.config.maxConnections = caps[std::clamp(row.cycleIdx, 0, 3)];
        } else if (lbl == "Direct-Download Fallback") {
            state.config.directFallback = row.boolVal;
        } else if (lbl == "Animate Focus Ring") {
            state.config.animateFocus = row.boolVal;
        } else if (lbl == "Display Safe Area") {
            const int pcts[3] = {90, 94, 100};
            state.config.safeAreaPercent = pcts[std::clamp(row.cycleIdx, 0, 2)];
        } else if (lbl == "Show #Get Smackd Watermark") {
            state.config.showWatermark = row.boolVal;
        }
    }
    if (sourcesChanged) {
        int enabledCount = 0;
        for (const auto& s : state.sources) {
            if (s.enabled) ++enabledCount;
        }
        state.status.sourceCount = enabledCount;
        SaveSources(state.dataDir + "/sources.json", state.sources);
        state.refreshRequested = true;
    }
    SaveAppConfig(state.dataDir + "/config.json", state.config);
}

void RefreshActiveQuery(AppState& state) {
    if (state.activeTab == TabId::Mods && state.modsMgr) {
        state.modsSnapshot = state.modsMgr->Snapshot(state.searchQuery);
        state.modsFocus = 0;
        state.modsScroll = 0;
        state.dirty = true;
        return;
    }
    if (state.activeTab == TabId::Cheats && state.cheatsMgr) {
        state.cheatsSnapshot = state.cheatsMgr->Snapshot(state.searchQuery, state.cheatsInstalledOnly);
        state.cheatsFocus = 0;
        state.cheatsScroll = 0;
        state.dirty = true;
        return;
    }
    if (state.activeTab == TabId::Installed) {
        state.installedTitles = ScanInstalledTitles(state.catalog.get(), "/user/appmeta", "/system_data/priv/appmeta", state.goldhenDir);
        state.status.installedCount = static_cast<int>(state.installedTitles.size());
        state.installedFocus = 0;
        state.installedScroll = 0;
        state.dirty = true;
        return;
    }
    if (!state.catalog) {
        state.activeQuery = QueryResult{};
        state.gridMode = GridStatusMode::Loading;
        return;
    }

    state.offlineCacheBanner = state.catalog->anyStaleCache;
    state.status.networkUp = !state.catalog->allFailed;

    if (state.catalog->allFailed) {
        state.activeQuery = QueryResult{};
        state.gridMode = GridStatusMode::Error;
        state.gridErrorMessage = state.catalog->errorBanner;
        return;
    }

    const std::string catKey = TabCategoryKey(state.activeTab);
    const TabFilterConfig& tf = GetTabFilter(state.config, catKey);
    state.activeQuery = QueryCatalog(*state.catalog, catKey, tf, state.searchQuery, state.consoleFw);

    if (state.activeQuery.indices.empty()) {
        state.gridMode = GridStatusMode::Empty;
        state.gridFocus = 0;
        state.gridTopRow = 0;
    } else {
        state.gridMode = GridStatusMode::Normal;
        if (state.gridFocus >= static_cast<int>(state.activeQuery.indices.size())) {
            state.gridFocus = 0;
            state.gridTopRow = 0;
        }
    }
    state.dirty = true;
}

void RebuildDetailGroup(AppState& state, bool loadSidecar) {
    state.detailGroup = DetailGroupData{};
    state.detailSidecar = TitleSidecar{};
    if (!state.catalog || state.activeQuery.indices.empty()) {
        return;
    }
    const size_t clamped = std::min(static_cast<size_t>(state.gridFocus), state.activeQuery.indices.size() - 1);
    const CatalogEntry& base = state.catalog->entries[state.activeQuery.indices[clamped]];

    state.detailGroup.titleId = base.titleId.CStr();
    state.detailGroup.installedVersion = ReadInstalledTitleVersion(state.detailGroup.titleId);

    const auto updIndices = GetLinkedIndicesByCategory(*state.catalog, state.detailGroup.titleId, "updates");
    std::vector<UpdateCandidate> cands;
    cands.reserve(updIndices.size());
    for (size_t idx : updIndices) {
        const CatalogEntry& u = state.catalog->entries[idx];
        cands.push_back({idx, u.version, u.MinFw(), u.Backport()});
    }
    state.detailGroup.updates = EvaluateUpdatesForTitle(cands, state.consoleFw, base.version, state.detailGroup.installedVersion);

    state.detailGroup.dlcs = GetLinkedIndicesByCategory(*state.catalog, state.detailGroup.titleId, "dlc");
    state.detailGroup.dlcInstalled.reserve(state.detailGroup.dlcs.size());
    for (size_t idx : state.detailGroup.dlcs) {
        const CatalogEntry& d = state.catalog->entries[idx];
        const std::string cid = state.catalog->EntryContentId(d);
        std::string label = cid.size() >= 20 ? cid.substr(20) : "";
        state.detailGroup.dlcInstalled.push_back(IsDlcInstalledOnDisk(state.detailGroup.titleId, label));
    }

    if (loadSidecar && base.HasSidecar()) {
        LoadTitleSidecar(state.cacheDir + "/meta", state.catalog->interner, base, state.detailSidecar);
    }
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
    } else if (state.screen == ScreenId::Browse) {
        RefreshActiveQuery(state);
    }
    state.dirty = true;
    return true;
}

void SwitchTab(AppState& state, TabId next) {
    const int n = static_cast<int>(TabId::Count);
    const int idx = ((static_cast<int>(next) % n) + n) % n;
    state.activeTab = static_cast<TabId>(idx);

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
        RefreshActiveQuery(state);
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
