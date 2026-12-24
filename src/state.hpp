// src/state.hpp
// C++17 / Application state, screens, tabs, synthetic grid items, and settings / PS4 + Host / SmackdLibrary target
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace smkd {

enum class ScreenId {
    Home,
    Browse,
    Detail,
    Settings,
    About
};

enum class OverlayId {
    None,
    Options,
    Keyboard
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

struct SyntheticItem {
    char title[64]{};
    char titleId[16]{};
    char region[8]{};
    char version[12]{};
    char sizeText[16]{};
    uint64_t sizeBytes = 0;
    TabId tab = TabId::Games;
    bool onlineRisky = false;
    bool favorite = false;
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

struct AppState {
    static constexpr size_t kSyntheticCount = 5000;

    ScreenId screen = ScreenId::Home;
    std::vector<ScreenId> backStack;
    OverlayId overlay = OverlayId::None;

    TabId activeTab = TabId::Games;
    int tabScrollOffset = 0;

    // Focus indices per screen/overlay
    int homeFocus = 0;
    int gridFocus = 0;
    int gridTopRow = 0;
    int detailButtonFocus = 0; // 0=Download, 1=Install, 2=Details
    int settingsFocus = 1;     // skips section header 0
    int settingsScroll = 0;
    int optionsFocus = 0;

    // Fallback OSK cursor state (when sceImeDialog is unavailable)
    int oskRow = 0;
    int oskCol = 0;
    std::string oskTitle;
    std::string oskBuffer;
    int oskTargetSettingRow = -1;
    bool oskNativeActive = false;

    GridStatusMode gridMode = GridStatusMode::Normal;
    std::string gridErrorMessage = "Simulated catalog offline / unreachable (press Triangle -> Normal to restore)";

    // Animation & performance telemetry
    float focusAnimPhase = 0.0f;
    uint64_t lastFrameUs = 0;
    uint64_t maxFrameUs = 0;
    uint64_t frameCounter = 0;
    bool dirty = true;

    StatusStripInfo status;
    ToastState toast;

    std::vector<SyntheticItem> syntheticItems;
    std::vector<SettingRow> settingsRows;
};

const char* TabName(TabId tab);
const char* ScreenName(ScreenId screen);
void InitAppState(AppState& state, const std::string& fw, uint64_t freeBytes);
void PushScreen(AppState& state, ScreenId next);
bool PopScreen(AppState& state);
void SwitchTab(AppState& state, TabId next);
void ShowToast(AppState& state, const std::string& msg, uint32_t color, uint64_t nowUs, uint64_t durationUs = 2500000ull);

} // namespace smkd
