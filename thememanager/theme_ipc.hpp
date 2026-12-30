// thememanager/theme_ipc.hpp
// C/C++ shared ABI / Theme config, IPC notification queue, and status paths / PS4 + Host / SmackdThemes
#pragma once

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Inside SceShellUI's sandbox only /user/data is accessible; apps with jailbreak
// can also read/write /user/data (which mirrors /data over FTP on PS4).
#define SMKD_THEME_DIR          "/user/data/SmackdThemes"
#define SMKD_THEME_LOGS_DIR     "/user/data/SmackdThemes/logs"
#define SMKD_THEME_PROFILES_DIR "/user/data/SmackdThemes/profiles"
#define SMKD_THEME_CFG_PATH     "/user/data/SmackdThemes/theme.cfg"
#define SMKD_THEME_QUEUE_PATH   "/user/data/SmackdThemes/notify_queue.bin"
#define SMKD_THEME_ALIVE_PATH   "/user/data/SmackdThemes/shell_alive.txt"
#define SMKD_THEME_TOGGLE_PATH  "/user/data/SmackdThemes/toggle_guide.txt"
#define SMKD_SHELL_LOCK_PATH    "/user/data/SmackdThemes/shell_lock.bin"
#define SMKD_THEME_ASSETS_DIR   "/user/data/SmackdThemes/assets"
#define SMKD_THEME_GAMES_PATH   "/user/data/SmackdThemes/games_index.txt"

#define SMKD_SHELL_BOOT_LOG     "/user/data/SmackdThemes/logs/shell_boot.log"
#define SMKD_SHELL_CRASH_LOG    "/user/data/SmackdThemes/logs/shell_crash.log"
#define SMKD_SHELL_EVENTS_LOG   "/user/data/SmackdThemes/logs/ipc_events.log"
#define SMKD_HOOK_LOG           "/user/data/SmackdThemes/logs/hook.log"
#define SMKD_HOOK_CRASH_LOG     "/user/data/SmackdThemes/logs/hook_crash.log"
#define SMKD_APP_LOG            "/user/data/SmackdThemes/logs/app.log"
#define SMKD_APP_CRASH_LOG      "/user/data/SmackdThemes/logs/app_crash.log"

#define SMKD_PLUGINS_DIR        "/user/data/GoldHEN/plugins"
#define SMKD_SHELL_PRX_NAME     "SmackdThemeShell.prx"
#define SMKD_HOOK_PRX_NAME      "SmackdThemeHook.prx"
#define SMKD_SHELL_PRX_PATH     "/user/data/GoldHEN/plugins/SmackdThemeShell.prx"
#define SMKD_HOOK_PRX_PATH      "/user/data/GoldHEN/plugins/SmackdThemeHook.prx"
#define SMKD_PLUGINS_INI_PATH   "/data/GoldHEN/plugins.ini"

// Notification style presets
enum SmkdNotifStyle {
    SMKD_NOTIF_XBOX360_PILL = 0, // Classic 360 dark pill + bright ring/badge
    SMKD_NOTIF_STEALTH_BAR  = 1, // Sleek stealth server neon bar + side stripe
    SMKD_NOTIF_PS4_GLASS    = 2, // Frosted PS4 glass card with accent border
    SMKD_NOTIF_MINIMAL      = 3  // Slim compact cyber bar
};

// Notification anchor positions
enum SmkdNotifPos {
    SMKD_POS_TOP_LEFT      = 0,
    SMKD_POS_TOP_CENTER    = 1,
    SMKD_POS_TOP_RIGHT     = 2,
    SMKD_POS_BOTTOM_LEFT   = 3,
    SMKD_POS_BOTTOM_CENTER = 4,
    SMKD_POS_BOTTOM_RIGHT  = 5
};

// Status bar modes
enum SmkdBarMode {
    SMKD_BAR_OFF    = 0,
    SMKD_BAR_TOP    = 1,
    SMKD_BAR_BOTTOM = 2
};

// Guide / Stealth overlay modes
enum SmkdGuideMode {
    SMKD_GUIDE_OFF          = 0,
    SMKD_GUIDE_COMBO_TOGGLE = 1, // L1 + R1 + Options toggles visibility
    SMKD_GUIDE_ALWAYS_ON    = 2
};

// Screen frame border styles
enum SmkdFrameMode {
    SMKD_FRAME_NONE      = 0,
    SMKD_FRAME_TOP_BOT   = 1,
    SMKD_FRAME_FULL      = 2
};

// Full 1:1 Xbox 360 PS4 Home Replacement Mode
enum SmkdX360Style {
    SMKD_X360_OVERLAY_ONLY = 0, // Keep Sony PS4 icons + Xbox/Stealth overlay
    SMKD_X360_NXE          = 1, // 1:1 Xbox 360 NXE (Channels + Horizontal Cards + Wave)
    SMKD_X360_BLADES       = 2, // 1:1 Xbox 360 Classic 2005 Curved Blades
    SMKD_X360_METRO        = 3  // 1:1 Xbox 360 Metro Dashboard Tiles
};

// Selectable 1:1 Stealth Server Persona
enum SmkdStealthServer {
    SMKD_STEALTH_RETAIL   = 0, // Classic Xbox 360 Emerald Green
    SMKD_STEALTH_NINJA    = 1, // NiNJA Stealth (XBLS Royal Purple + Cyan)
    SMKD_STEALTH_TEAPOT   = 2, // Teapot Live (Matte Carbon + Gold + Crimson)
    SMKD_STEALTH_PROTO    = 3, // Proto (Minimal Stock + Clean Emerald)
    SMKD_STEALTH_XBGUARD  = 4, // xbGuard (Cobalt Blue + Ice Cyan)
    SMKD_STEALTH_TETHERED = 5  // Tethered Live (Crimson + Brushed Silver)
};

#define SMKD_QUEUE_MAGIC   0x534D4B54u /* 'SMKT' */
#define SMKD_QUEUE_VERSION 1u
#define SMKD_QUEUE_CAP     16u

typedef struct SmkdNotifySlot {
    uint32_t seq;
    uint32_t flags;        // bit 0: force custom title
    char title[64];
    char body[256];
    char badge[16];
} SmkdNotifySlot;

typedef struct SmkdNotifyQueue {
    uint32_t magic;
    uint32_t version;
    uint32_t write_idx;    // monotonically increasing slot index
    uint32_t reserved;
    SmkdNotifySlot slots[SMKD_QUEUE_CAP];
} SmkdNotifyQueue;

#define SMKD_SHELL_LOCK_MAGIC 0x534B4C4Bu /* 'SKLK' */

typedef struct SmkdShellLock {
    uint32_t magic;
    int32_t  pid;
    int64_t  unix_sec;
    uint32_t want_reload;
    uint32_t instance_gen;
} SmkdShellLock;

#ifdef __cplusplus
}
#endif
