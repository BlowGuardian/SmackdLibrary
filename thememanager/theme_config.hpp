// thememanager/theme_config.hpp
// C++17 / Theme presets, config persistence, PS4 accounts & trophy->Gamerscore, GoldHEN plugin installer / PS4 + Host
#pragma once

#include "theme_ipc.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace smkd::tm {

struct ThemePaths {
    std::string themeDir        = SMKD_THEME_DIR;
    std::string logsDir         = SMKD_THEME_LOGS_DIR;
    std::string profilesDir     = SMKD_THEME_PROFILES_DIR;
    std::string assetsDir       = SMKD_THEME_ASSETS_DIR;
    std::string cfgPath         = SMKD_THEME_CFG_PATH;
    std::string queuePath       = SMKD_THEME_QUEUE_PATH;
    std::string alivePath       = SMKD_THEME_ALIVE_PATH;
    std::string togglePath      = SMKD_THEME_TOGGLE_PATH;
    std::string gamesPath       = SMKD_THEME_GAMES_PATH;
    std::string accountsPath    = SMKD_THEME_ACCOUNTS_PATH;
    std::string pluginsDir      = SMKD_PLUGINS_DIR;
    std::string pluginsIni      = SMKD_PLUGINS_INI_PATH;
    std::string usbExport       = "/mnt/usb0/SmackdThemes_DebugLog.txt";
    std::string localExport     = "/user/data/SmackdThemes/SmackdThemes_DebugLog.txt";
    std::string appRoot         = "/app0";
    std::string appmetaRoot     = "/user/appmeta";
    std::string privAppmetaRoot = "/system_data/priv/appmeta";
    std::string appRootDir      = "/user/app";
    std::string homeRoot        = "/user/home";
};

struct ColorSwatch {
    const char* name;
    uint32_t argb;
};

struct ThemeConfig {
    uint32_t revision = 1;
    std::string presetName = "360 NXE";

    // Notification
    int notifStyle   = SMKD_NOTIF_XBOX360_PILL;
    int notifPos     = SMKD_POS_BOTTOM_CENTER;
    int notifDurMs   = 4500;
    int notifW       = 620;
    int notifH       = 94;
    int notifBorderW = 2;
    float notifOpacity = 0.96f;
    bool notifSuppress = true;
    uint32_t notifBg     = 0xF50E1418u;
    uint32_t notifBorder = 0xFF28B828u;
    uint32_t notifAccent = 0xFF7FBA00u;
    uint32_t notifTitleC = 0xFFFFFFFFu;
    uint32_t notifBodyC  = 0xFFD4E6D4u;
    std::string notifBadge  = "360";
    std::string notifPrefix = "Achievement Unlocked";

    // Status Bar
    int barMode     = SMKD_BAR_TOP;
    int barH        = 48;
    float barOpacity = 0.94f;
    bool barShowClock = true;
    bool barShowTag   = true;
    uint32_t barBg     = 0xF20D1418u;
    uint32_t barAccent = 0xFF107C10u;
    uint32_t barText   = 0xFFFFFFFFu;
    std::string barLeft  = "XBOX LIVE CONNECTED  |  STOCK RETAIL HUD";
    std::string barRight = "Player (0G)";

    // Guide / Stealth Blade Overlay
    int guideMode = SMKD_GUIDE_COMBO_TOGGLE;
    int guideSide = 0; // 0 = left, 1 = right
    int guideW    = 480;
    uint32_t guideBg     = 0xF60D1418u;
    uint32_t guideBorder = 0xFF28B828u;
    uint32_t guideAccent = 0xFF107C10u;
    uint32_t guideText   = 0xFFFFFFFFu;
    std::string guideTitle    = "Xbox 360 Guide";
    std::string guideSubtitle = "Player  |  0G  |  360";

    // Screen Frame & Tint
    int frameMode   = SMKD_FRAME_TOP_BOT;
    int frameThick  = 3;
    uint32_t frameColor = 0xFF107C10u;
    uint32_t tintColor  = 0xFF0D1418u;
    float tintOpacity   = 0.08f;

    // Home Dashboard (TopMenu) Skin & Floating Stealth Card
    int dashCard        = 1;
    uint32_t dashBg     = 0xF20D1418u;
    uint32_t dashAccent = 0xFF107C10u;
    float dashOpacity   = 0.88f;

    // Xbox 360 1:1 Home Replacement + Stock Retail / NiNJA Stealth + PS4 Identity
    int x360Style        = SMKD_X360_NXE;
    int stealthServer    = SMKD_STEALTH_RETAIL;
    uint32_t activeUserId = 0;
    std::string gamertag = "Player";
    int gamerscore       = 0;
    int trophyPlatinum   = 0;
    int trophyGold       = 0;
    int trophySilver     = 0;
    int trophyBronze     = 0;
    int trophyGames      = 0;

    std::string sceneTarget = "auto";
    bool autoUpdate = true;
};

struct InstalledGameEntry {
    std::string titleId;
    std::string title;
    std::string iconPath;
};

struct Ps4AccountStats {
    uint32_t userId = 0;
    std::string userHex;
    std::string userName;
    bool isForeground = false;
    int platinum      = 0;
    int gold          = 0;
    int silver        = 0;
    int bronze        = 0;
    int totalTrophies = 0;
    int trophyGames   = 0;
    int gamerscore    = 0; // P*300 + G*90 + S*30 + B*15
};

struct StealthServerMeta {
    int id;
    const char* name;
    const char* shortTag;
    const char* kvText;
    const char* bgAsset;
    const char* crestAsset;
    const char* orbAsset;
    uint32_t primaryAccent;
    uint32_t secondaryAccent;
    uint32_t dashBg;
};

struct PresetInfo {
    const char* id;
    const char* name;
    const char* subtitle;
    uint32_t previewAccent;
    uint32_t previewBg;
};

struct ShellStatus {
    bool aliveFilePresent = false;
    bool recentlyActive   = false;
    int  pid = 0;
    bool monoOk = false;
    bool widgetsOk = false;
    bool detourOk = false;
    std::string scene = "none";
    uint32_t rev = 0;
    std::string preset;
    uint64_t heartbeat = 0;
};

const std::vector<PresetInfo>& GetBuiltInPresets();
ThemeConfig MakePreset(int index);
ThemeConfig MakeXbox360Config(int x360Style, int stealthServer, const std::string& gamertag = "Player", int gamerscore = 0);
const StealthServerMeta& GetStealthServerMeta(int stealthServer);
const char* X360StyleName(int style);
const char* StealthServerName(int server);

const std::vector<ColorSwatch>& GetColorSwatches();
int FindNearestSwatch(uint32_t argb);
uint32_t CycleSwatch(uint32_t current, int delta);

const char* NotifStyleName(int style);
const char* NotifPosName(int pos);
const char* BarModeName(int mode);
const char* GuideModeName(int mode);
const char* FrameModeName(int mode);
const char* DashCardName(int mode);

void ClampThemeConfig(ThemeConfig& cfg);
std::string SerializeThemeConfig(const ThemeConfig& cfg);
bool DeserializeThemeConfig(const std::string& text, ThemeConfig& out);

bool SaveThemeConfig(const ThemePaths& paths, ThemeConfig& cfg, std::string& outErr);
bool LoadThemeConfig(const ThemePaths& paths, ThemeConfig& out);

// Profiles in /user/data/SmackdThemes/profiles/*.cfg
std::vector<std::string> ListProfiles(const ThemePaths& paths);
bool SaveProfile(const ThemePaths& paths, const std::string& name, const ThemeConfig& cfg, std::string& outErr);
bool LoadProfile(const ThemePaths& paths, const std::string& name, ThemeConfig& out, std::string& outErr);
bool DeleteProfile(const ThemePaths& paths, const std::string& name);

// Live IPC notifications & toggle
bool PushCustomNotification(const ThemePaths& paths, const std::string& title,
                            const std::string& body, const std::string& badge, std::string& outErr);
bool TriggerGuideToggle(const ThemePaths& paths);
ShellStatus ReadShellStatus(const ThemePaths& paths);

// Preloaded assets, installed PS4 games, and local PS4 accounts/trophy stats
struct NamedAssetBytes {
    std::string name;
    std::string bytes;
};
void SetBundledPluginBytes(const std::string& shellPrxBytes, const std::string& hookPrxBytes);
void SetBundledAssets(const std::vector<NamedAssetBytes>& assets);
bool StageX360Assets(const ThemePaths& paths);

std::string ExtractParamSfoTitle(const std::string& sfoBytes, const std::string& fallbackTid);
std::vector<InstalledGameEntry> ScanInstalledGames(const ThemePaths& paths, bool writeIndexFile = true);

bool ReadTrophyDbStats(const std::string& dbPath, Ps4AccountStats& out);
std::vector<Ps4AccountStats> ScanLocalPs4Accounts(const ThemePaths& paths, bool writeIndexFile = true);

bool IsDefaultHookEnabled(const ThemePaths& paths);
bool SetDefaultHookEnabled(const ThemePaths& paths, bool enable, std::string& outErr);
bool InstallAndActivateShellPlugin(const ThemePaths& paths, std::string& outStatus, std::string& outErr);

// Crash & debug diagnostics
bool HasAnyCrashLogs(const ThemePaths& paths, std::string& outSummary);
std::vector<std::string> ReadCombinedLogTail(const ThemePaths& paths, size_t maxLines = 120);
bool ExportDebugBundle(const ThemePaths& paths, std::string& outWrittenPath, std::string& outErr);
void ClearAllLogs(const ThemePaths& paths);

} // namespace smkd::tm
