// src/state.hpp
// C++17 / Application state, screens, 14 tabs, catalog snapshot, filters, and settings / PS4 + Host / SmackdLibrary target
#pragma once

#include "catalog.hpp"
#include "cheats.hpp"
#include "config.hpp"
#include "covers.hpp"
#include "installed.hpp"
#include "mods.hpp"
#include "queue.hpp"
#include "sources.hpp"
#include "updates_eval.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace smkd {

enum class ScreenId {
    Home,
    Browse,
    Detail,
    Settings,
    Sources,
    Filters,
    OnlineInfo,
    Queue,
    About
};

enum class OverlayId {
    None,
    Options,
    Keyboard,
    BundleSelect
};

enum class OskTarget {
    None,
    SettingRow,
    SearchQuery,
    SourceEditUrl,
    SourceAddUrl
};

enum class TabId : int {
    Games = 0,
    Updates,
    DLC,
    PS1,
    PS2,
    PSP,
    Apps,
    Themes,
    Demos,
    Homebrew,
    Mods,
    Cheats,
    Installed,
    Settings,
    Count
};

enum class GridStatusMode {
    Normal,
    Loading,
    Empty,
    Error
};

enum class SettingRowKind {
    SectionHeader,
    Toggle,
    Cycle,
    Text,
    Action
};

enum class SettingGroup {
    Sources,
    Downloads,
    Appearance,
    About
};

struct SettingRow {
    SettingGroup group = SettingGroup::Sources;
    SettingRowKind kind = SettingRowKind::Toggle;
    const char* label = "";
    const char* hint = "";
    bool boolVal = false;
    int cycleIdx = 0;
    std::vector<const char*> cycleOptions;
    std::string textVal;
};

struct StatusStripInfo {
    std::string firmware = "11.00";
    uint64_t freeBytes = 0;
    bool networkUp = false;
    int sourceCount = 12;
    int installedCount = 0;
};

struct ToastState {
    std::string message;
    uint32_t color = 0xFF2E63u;
    uint64_t expiresAtUs = 0;
};

struct DetailGroupData {
    std::string titleId;
    std::string installedVersion;
    std::vector<UpdateEvaluation> updates;
    std::vector<size_t> dlcs;
    std::vector<bool> dlcInstalled;
};

struct AppState {
    ScreenId screen = ScreenId::Home;
    std::vector<ScreenId> backStack;
    OverlayId overlay = OverlayId::None;

    TabId activeTab = TabId::Games;
    int tabScrollOffset = 0;

    // Focus indices per screen/overlay
    int homeFocus = 0;
    int gridFocus = 0;
    int gridTopRow = 0;
    int detailButtonFocus = 0; // 0=Queue Game+Update+DLC, 1=Install Needed Updates, 2=Download, 3=Online Info
    int settingsFocus = 1;
    int settingsScroll = 0;
    int sourcesFocus = 0;
    int sourcesActionFocus = 0; // 0=Toggle, 1=Edit URL, 2=Up, 3=Down, 4=Delete, 5=Retry, 6=ClearCache, 7=Add, 8=Restore
    int filtersFocus = 0;
    int queueFocus = 0;
    int queueActionFocus = 0;
    int modsFocus = 0;
    int modsScroll = 0;
    int modsActionFocus = 0;
    int cheatsFocus = 0;
    int cheatsScroll = 0;
    int cheatsActionFocus = 0;
    bool cheatsInstalledOnly = false;
    int installedFocus = 0;
    int installedScroll = 0;
    int installedActionFocus = 0;
    int bundleChoiceFocus = 0;
    int optionsFocus = 0;

    // Search + 120ms debounce
    std::string searchQuery;
    bool searchDirty = false;
    uint64_t searchDebounceAtUs = 0;

    // OSK state
    OskTarget oskTarget = OskTarget::None;
    int oskRow = 0;
    int oskCol = 0;
    std::string oskTitle;
    std::string oskBuffer;
    int oskTargetIdx = -1;
    bool oskNativeActive = false;

    GridStatusMode gridMode = GridStatusMode::Loading;
    std::string gridErrorMessage;
    bool offlineCacheBanner = false;

    // Catalog, config, and sources
    std::string dataDir = "/data/SmackdLibrary";
    std::string cacheDir = "/data/SmackdLibrary/cache";
    std::string caFile = "/data/SmackdLibrary/cacert.pem";
    double consoleFw = 11.00;
    AppConfig config;
    std::vector<CatalogSource> sources;
    std::shared_ptr<const CatalogSnapshot> catalog;
    uint64_t catalogVersionSeen = 0;
    QueryResult activeQuery;
    DetailGroupData detailGroup;
    TitleSidecar detailSidecar;
    bool refreshRequested = false;

    // Covers, Queue & BGFT installer status
    CoverCache* coverCache = nullptr;
    QueueManager* queueMgr = nullptr;
    std::vector<QueueItem> queueSnapshot;
    uint64_t queueThroughputBps = 0;
    bool bgftAvailable = true;
    std::string bgftBanner;

    // Mods, Cheats & Installed tab state (Milestone 5)
    std::string goldhenDir = "/data/GoldHEN";
    ModsManager* modsMgr = nullptr;
    std::vector<ModPatchEntry> modsSnapshot;
    ModPatchEntry activeModDetail;
    CheatsManager* cheatsMgr = nullptr;
    std::vector<CheatEntry> cheatsSnapshot;
    std::vector<std::string> activeCheatModNames;
    std::string activeCheatFile;
    std::vector<InstalledTitle> installedTitles;

    // Animation & performance telemetry
    float focusAnimPhase = 0.0f;
    uint64_t lastFrameUs = 0;
    uint64_t maxFrameUs = 0;
    uint64_t dlMaxFrameUs = 0;
    uint64_t instMaxFrameUs = 0;
    uint64_t frameCounter = 0;
    bool dirty = true;

    StatusStripInfo status;
    ToastState toast;
    std::vector<SettingRow> settingsRows;
};

const char* TabName(TabId tab);
const char* TabCategoryKey(TabId tab);
const char* ScreenName(ScreenId screen);

void InitAppState(AppState& state, const std::string& fw, double consoleFw, uint64_t freeBytes,
                  const std::string& dataDir = "/data/SmackdLibrary");
void RefreshActiveQuery(AppState& state);
void RebuildDetailGroup(AppState& state, bool loadSidecar = false);
void SyncSettingsFromConfig(AppState& state);
void SyncConfigFromSettings(AppState& state);

void PushScreen(AppState& state, ScreenId next);
bool PopScreen(AppState& state);
void SwitchTab(AppState& state, TabId next);
void ShowToast(AppState& state, const std::string& msg, uint32_t color, uint64_t nowUs, uint64_t durationUs = 2500000ull);

} // namespace smkd
