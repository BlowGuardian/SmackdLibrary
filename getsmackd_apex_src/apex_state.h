// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_state.h
// C11 / apex_state.h / PS4 Orbis PRX / #GetSmackd Apex Legends

#ifndef APEX_STATE_H
#define APEX_STATE_H

#include <stdint.h>
#include <stdbool.h>
#include "apex_offsets.h"

#ifdef __cplusplus
extern "C" {
#endif

// ---------------------------------------------------------------------------
// Apex Legends #GetSmackd Product Identity & Persistence Constants
// ---------------------------------------------------------------------------

#define APEX_BRAND_LEFT         "#Get"
#define APEX_BRAND_RIGHT        "Smackd"
#define APEX_FULL_TITLE         "#GetSmackd Apex"
#define APEX_GAME_NAME          "Apex Legends"
#define APEX_VERSION_STR        "v2.33"
#define APEX_PORTAL_HOST        "ps4.smackd.xyz"
#ifdef APEX_PS5
#define APEX_DATA_DIR           "/data/GetSmackdPS5/GetSmackdApex"
#define APEX_FALLBACK_DATA_DIR  "/data/GetSmackdApex"
#ifndef GOLDHEN_PATH
#define GOLDHEN_PATH            "/data/GetSmackdPS5"
#endif
#define APX_PROT_RW             3
#else
#define APEX_DATA_DIR           "/data/GoldHEN/GetSmackdApex"
#define APEX_FALLBACK_DATA_DIR  "/data/GetSmackdApex"
#ifndef GOLDHEN_PATH
#define GOLDHEN_PATH            "/data/GoldHEN"
#endif
#define APX_PROT_RW             7
#endif
#define APEX_LOOT_BIN_PATH      APEX_DATA_DIR "/loot-settings.bin"
#define APEX_WEAPON_BIN_PATH    APEX_DATA_DIR "/weapon-settings.bin"
#define APEX_ICON_STAGE_PATH    APEX_DATA_DIR "/apex_logo.png"

#define APEX_CFG_MAGIC          0x41505831u // 'APX1'
#define APEX_CFG_VERSION        4u
#define APEX_AUTOLOAD_MAGIC     0x4150414Cu // 'APAL'

#define APEX_NUM_PROFILES       3
#define APEX_CONFIG_EXT_WORDS   32

typedef enum ApexTabId {
    APEX_TAB_COMBAT   = 0,
    APEX_TAB_VISUALS  = 1,
    APEX_TAB_PLAYERS  = 2,
    APEX_TAB_WORLD    = 3,
    APEX_TAB_FPS      = 4,
    APEX_TAB_SETTINGS = 5,
    APEX_TAB_COUNT    = 6
} ApexTabId;

typedef enum ApexThemeId {
    APEX_THEME_SMACKD_NEON   = 0,
    APEX_THEME_MIDNIGHT_BLUE = 1,
    APEX_THEME_CRIMSON       = 2,
    APEX_THEME_EMERALD       = 3,
    APEX_THEME_MONOCHROME    = 4,
    APEX_THEME_COUNT         = 5
} ApexThemeId;

typedef enum ApexLayoutId {
    APEX_LAYOUT_STANDARD = 0,
    APEX_LAYOUT_COMPACT  = 1,
    APEX_LAYOUT_WIDE     = 2,
    APEX_LAYOUT_COUNT    = 3
} ApexLayoutId;

typedef enum ApexFontId {
    APEX_FONT_SATOSHI  = 0,
    APEX_FONT_TAJAWAL  = 1,
    APEX_FONT_RAJDHANI = 2,
    APEX_FONT_PROGGY   = 3,
    APEX_FONT_SYSTEM   = 4,
    APEX_FONT_COUNT    = 5
} ApexFontId;

typedef enum ApexCrosshairId {
    APEX_XHAIR_OFF     = 0,
    APEX_XHAIR_CROSS   = 1,
    APEX_XHAIR_CIRCLE  = 2,
    APEX_XHAIR_DOT     = 3,
    APEX_XHAIR_ROTATE  = 4,
    APEX_XHAIR_COUNT   = 5
} ApexCrosshairId;

// ---------------------------------------------------------------------------
// Complete Config & Runtime State (Persisted per-profile 0..2)
// ---------------------------------------------------------------------------

typedef struct ApexTemplateState {
    uint32_t magic;
    uint32_t version;

    // Navigation & Shell State
    int32_t menu_open;
    int32_t active_tab;          // ApexTabId
    int32_t active_profile;      // 0..2
    int32_t auto_load_config;

    // Controller Bind (1 or 2 DS4 buttons bitmask)
    uint32_t menu_bind_mask;     // Default L1 | R1 (0x0C00)
    int32_t  menu_bind_preset;
    int32_t  controller_nav;

    // Appearance & Watermark
    int32_t theme_id;
    int32_t layout_id;
    int32_t font_id;
    float   font_scale;
    int32_t show_watermark;
    int32_t border_enabled;
    int32_t show_fps;
    int32_t show_startup_hint;
    int32_t startup_hint_secs;
    int32_t show_toast_popups;
    int32_t ps4_notifications_enabled;
    int32_t esp_full_box;
    int32_t esp_outlines;
    int32_t esp_rainbow;

    // Live RGBA Palette
    float col_accent[4];
    float col_accent2[4];
    float col_bg[4];
    float col_card[4];
    float col_text[4];
    float col_border[4];
    float col_glow_vis[4];
    float col_glow_hid[4];
    float col_glow_knock[4];

    // --- 01 Aimbot, Ballistics, Triggerbot & 02 Weapon / RCS ---
    int32_t aim_enabled;
    int32_t aim_mode;            // 0=Off, 1=Normal, 2=pSilent
    int32_t aim_auto_legit_spec; // force Normal when spectated
    int32_t aim_priority;        // 0=Crosshair, 1=WorldDist, 2=LowestHP, 3=Blend
    int32_t aim_bone_id;         // 0=Head..5=Pelvis
    int32_t aim_force_head_vis;
    float   aim_fov_deg;
    int32_t show_fov_circle;
    float   aim_smooth;
    float   aim_max_step_deg;
    float   aim_sway_amp;
    float   aim_max_dist_m;
    int32_t aim_vis_lof_check;
    int32_t aim_predict_mode;    // 0=Off, 1=Vel, 2=Vel+Grav+Drag
    float   aim_drag_coeff;

    int32_t trig_enabled;
    int32_t trig_team_check;
    int32_t trig_require_ads;
    float   trig_max_dist_m;
    float   trig_hitbox_px;
    int32_t trig_delay_ms;

    int32_t rcs_enabled;
    float   rcs_pitch_pct;       // 0..100
    float   rcs_yaw_pct;         // 0..100

    // --- 03 Player ESP & Highlight Glow ---
    int32_t esp_enabled;
    int32_t esp_box_mode;        // 0=Off, 1=2D, 2=Corner
    int32_t esp_health_bar;
    int32_t esp_shield_bar;
    int32_t esp_skeleton;
    int32_t esp_snaplines;
    int32_t esp_name_tag;
    int32_t esp_dist_tag;
    int32_t esp_pred_marker;
    int32_t esp_ignore_knocked;
    int32_t esp_teammates;
    float   esp_max_dist_m;

    int32_t glow_enabled;
    int32_t glow_context_id;
    int32_t glow_inside_fn;
    int32_t glow_outline_fn;
    int32_t glow_outline_radius;

    // --- 04 Loot & World ESP ---
    int32_t  loot_esp_enabled;
    int32_t  loot_glow_no_los;
    uint32_t loot_tier_mask;     // bits 0..4 (Common..Heirloom)
    uint32_t loot_cat_mask;      // bits 0..9 (Weapon..Survival)
    float    loot_max_dist_m;
    int32_t  rampart_wall_track;

    // --- 05 Awareness, Radar & HUD ---
    int32_t radar_enabled;
    int32_t radar_circular;
    float   radar_pos_x;
    float   radar_pos_y;
    float   radar_radius_px;
    float   radar_range_units;
    int32_t radar_rui_overlay;

    int32_t hud_spectators;
    int32_t hud_world_coords;
    int32_t crosshair_mode;      // ApexCrosshairId
    int32_t crosshair_outline;
    float   crosshair_size;
    float   crosshair_gap;

    // --- 06 Movement & Automation ---
    int32_t move_mantle_boost;
    int32_t auto_armor_swap;
    int32_t auto_armor_only_dmg;
    int32_t auto_armor_min_def;
    int32_t auto_backpack_swap;

    // --- 07 Camera, Cosmetics & Scene ---
    int32_t thirdperson_enabled;
    int32_t thirdperson_no_ads;
    float   thirdperson_dist;
    float   thirdperson_shoulder;

    int32_t heirloom_enabled;
    int32_t heirloom_id;         // 0..8 (incl. Hooksword)
    int32_t skin_changer_enabled;
    int32_t weapon_skin_idx;

    int32_t scene_override_lod;
    float   scene_lod_scale;
    int32_t scene_r_lod;
    int32_t scene_cl_showfps;

    int32_t name_spoof_enabled;
    char    name_spoof_text[64];

    // --- 09 HTTP Telemetry & Web Bridge ---
    int32_t http_server_enabled;
    int32_t http_port_pref;      // 9080..9087
    int32_t bridge_relay_enabled;
    char    bridge_pair_code[16];

    // 07 Camera FOV Changer (uses cl_fovScale ConVar)
    int32_t fov_changer_enabled;
    float   fov_changer_deg;

    // Draggable HUD Positions (-1.0f = default anchor)
    float   watermark_x;
    float   watermark_y;
    float   fps_hud_x;
    float   fps_hud_y;

    // Outlines, NPC Training & Aimbot Keybind State
    int32_t  esp_text_outline;
    int32_t  esp_skeleton_outline;
    int32_t  aim_bind_mode;      // 0=Keybind Required, 1=L2 or R2 (ADS/Fire), 2=Always On
    uint32_t aim_bind_mask;      // Single button or 2-button combo (default L2)
    int32_t  esp_npcs;           // Draw NPC / Firing Range Dummies
    int32_t  aim_npcs;           // Lock Aimbot onto NPC / Firing Range Dummies

    // 3D Rig Chams, Detailed Loot ESP, Radar Filters & FPS Controls (v2.19)
    int32_t  chams_enabled;
    int32_t  chams_style;        // 0=Solid Rig, 1=Bright Bloom, 2=Pulse Scan, 3=Soft Tint
    float    col_chams_vis[4];
    float    col_chams_hid[4];
    int32_t  loot_show_rarity;
    int32_t  loot_show_dist;
    int32_t  loot_outline;
    int32_t  radar_show_loot;
    int32_t  radar_show_npcs;
    int32_t  fps_unlock_enabled;
    int32_t  fps_boost_enabled;

    // Aimbot Visibility, Sticky Lock, Hit Chance & Integrated Recoil Comp (v2.20)
    int32_t  aim_visible_only;
    int32_t  aim_hitchance_pct;  // 1..100%
    int32_t  aim_sticky_lock;    // Expand retention FOV while firing/locked
    int32_t  aim_rcs_enabled;    // Integrated 1:1 recoil comp while locked
    float    aim_rcs_pct;        // 0..100%
    uint32_t cfg_mig_flags;      // Bit 0: v2.20 aim defaults initialized

    // Chams Through Walls toggle + Reserved slot (v2.25)
    int32_t  chams_through_walls; // 1 = Render Chams through walls (No-LOS)
    int32_t  reserved[1];
} ApexTemplateState;

typedef struct ApexPackedColors {
    uint32_t accent;
    uint32_t accent2;
    uint32_t tab_dim;
    uint32_t bg;
    uint32_t card;
    uint32_t text;
    uint32_t muted;
    uint32_t border;
    uint32_t pill_bg;
} ApexPackedColors;

typedef struct ApexRuntimeTelemetry {
    uintptr_t eboot_base;
    char      title_id[16];
    uint8_t   offsets_verified;
    uint8_t   mag_bias_active;
    uint8_t   in_game;
    uint8_t   spectated;
    int32_t   spectator_count;
    char      spectator_names[8][32];
    int32_t   tracked_players;
    int32_t   tracked_loot;
    int32_t   rampart_walls;
    int32_t   active_weapon_class;
    char      active_weapon_name[64];
    float     active_proj_speed;
    ApexVec3  local_origin;
    int32_t   local_armor_tier;
    int32_t   http_bound_port;
    uint64_t  hook_frames;
} ApexRuntimeTelemetry;

// Globals
extern ApexTemplateState    g_apex;
extern ApexPackedColors     g_apex_colors;
extern ApexRuntimeTelemetry g_apex_telem;
extern float                g_apex_screen_w;
extern float                g_apex_screen_h;
extern uint64_t             g_apex_frame_count;

// Config API (apex_config.c)
void apex_config_write_defaults(ApexTemplateState* out);
void apex_config_apply_colors(void);
void apex_config_apply_theme_preset(int32_t theme_id);
void apex_config_boot_load(void);
int  apex_config_load(int32_t profile_idx);
int  apex_config_save(int32_t profile_idx);
int  apex_config_save_profile(int32_t profile_idx);
int  apex_config_load_profile(int32_t profile_idx);
void apex_config_save_autoload(void);
void apex_config_reset_defaults(void);
int  apex_config_save_loot_blob(void);
int  apex_config_load_loot_blob(void);
uint32_t apex_crc32(const void* data, size_t len);

#ifdef __cplusplus
}
#endif

#endif // APEX_STATE_H
