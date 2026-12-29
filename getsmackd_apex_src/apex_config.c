// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_config.c
// C11 / apex_config.c / PS4 Orbis PRX / #GetSmackd Apex Legends

#include "apex_state.h"
#include "apex_notify.h"
#include "apex_pad_input.h"
#include <stdio.h>
#include <string.h>
#include <Common.h>

ApexTemplateState    g_apex;
ApexPackedColors     g_apex_colors;
ApexRuntimeTelemetry g_apex_telem;
float                g_apex_screen_w = 1920.0f;
float                g_apex_screen_h = 1080.0f;
uint64_t             g_apex_frame_count = 0;

typedef struct ApexThemePreset {
    float accent[4];
    float accent2[4];
    float bg[4];
    float card[4];
    float text[4];
    float border[4];
} ApexThemePreset;

#define APEX_AUTOLOAD_MAGIC_V2 0x41504132u // 'APA2'

typedef struct ApexAutoloadRecord {
    uint32_t magic;
    int32_t  enabled;
} ApexAutoloadRecord;

typedef struct ApexLootBlob {
    char     magic[4];
    uint32_t tier_mask;
    uint32_t category_mask;
    uint32_t crc32;
} ApexLootBlob;

static const ApexThemePreset kApexThemes[APEX_THEME_COUNT] = {
    { // 0: Smackd Neon (#Get Hot Pink + Electric Blue on Dark Grey, matching getsmackd_fn.prx)
        { 255.0f/255.0f,  62.0f/255.0f, 166.0f/255.0f, 1.00f },
        {  56.0f/255.0f, 168.0f/255.0f, 255.0f/255.0f, 1.00f },
        {  21.0f/255.0f,  23.0f/255.0f,  30.0f/255.0f, 0.94f },
        {  28.0f/255.0f,  31.0f/255.0f,  40.0f/255.0f, 1.00f },
        { 242.0f/255.0f, 244.0f/255.0f, 250.0f/255.0f, 1.00f },
        {  59.0f/255.0f, 130.0f/255.0f, 246.0f/255.0f, 1.00f },
    },
    { // 1: Midnight Blue
        {  59.0f/255.0f, 130.0f/255.0f, 246.0f/255.0f, 1.00f },
        { 125.0f/255.0f, 211.0f/255.0f, 252.0f/255.0f, 1.00f },
        {  15.0f/255.0f,  20.0f/255.0f,  32.0f/255.0f, 0.94f },
        {  22.0f/255.0f,  29.0f/255.0f,  46.0f/255.0f, 1.00f },
        { 238.0f/255.0f, 244.0f/255.0f, 255.0f/255.0f, 1.00f },
        {  56.0f/255.0f, 168.0f/255.0f, 255.0f/255.0f, 1.00f },
    },
    { // 2: Crimson
        { 244.0f/255.0f,  63.0f/255.0f,  94.0f/255.0f, 1.00f },
        { 251.0f/255.0f, 146.0f/255.0f,  60.0f/255.0f, 1.00f },
        {  24.0f/255.0f,  17.0f/255.0f,  22.0f/255.0f, 0.94f },
        {  33.0f/255.0f,  23.0f/255.0f,  30.0f/255.0f, 1.00f },
        { 248.0f/255.0f, 240.0f/255.0f, 242.0f/255.0f, 1.00f },
        { 225.0f/255.0f,  29.0f/255.0f,  72.0f/255.0f, 1.00f },
    },
    { // 3: Emerald
        {  16.0f/255.0f, 185.0f/255.0f, 129.0f/255.0f, 1.00f },
        {  52.0f/255.0f, 211.0f/255.0f, 153.0f/255.0f, 1.00f },
        {  16.0f/255.0f,  24.0f/255.0f,  21.0f/255.0f, 0.94f },
        {  22.0f/255.0f,  34.0f/255.0f,  29.0f/255.0f, 1.00f },
        { 238.0f/255.0f, 250.0f/255.0f, 244.0f/255.0f, 1.00f },
        {  16.0f/255.0f, 185.0f/255.0f, 129.0f/255.0f, 1.00f },
    },
    { // 4: Monochrome
        { 228.0f/255.0f, 228.0f/255.0f, 231.0f/255.0f, 1.00f },
        { 161.0f/255.0f, 161.0f/255.0f, 170.0f/255.0f, 1.00f },
        {  18.0f/255.0f,  18.0f/255.0f,  20.0f/255.0f, 0.94f },
        {  27.0f/255.0f,  27.0f/255.0f,  30.0f/255.0f, 1.00f },
        { 244.0f/255.0f, 244.0f/255.0f, 245.0f/255.0f, 1.00f },
        { 113.0f/255.0f, 113.0f/255.0f, 122.0f/255.0f, 1.00f },
    },
};

static uint32_t pack_rgba_to_abgr(const float c[4]) {
    uint32_t r = (uint32_t)(c[0] <= 0.0f ? 0.0f : (c[0] >= 1.0f ? 255.0f : c[0] * 255.0f));
    uint32_t g = (uint32_t)(c[1] <= 0.0f ? 0.0f : (c[1] >= 1.0f ? 255.0f : c[1] * 255.0f));
    uint32_t b = (uint32_t)(c[2] <= 0.0f ? 0.0f : (c[2] >= 1.0f ? 255.0f : c[2] * 255.0f));
    uint32_t a = (uint32_t)(c[3] <= 0.0f ? 0.0f : (c[3] >= 1.0f ? 255.0f : c[3] * 255.0f));
    return (a << 24) | (b << 16) | (g << 8) | r;
}

static void build_profile_path(int32_t profile_idx, char* out, size_t out_sz) {
    (void)profile_idx;
    snprintf(out, out_sz, "%s/config.bin", APEX_DATA_DIR);
}

static void build_legacy_profile_path(char* out, size_t out_sz) {
    snprintf(out, out_sz, "%s/config_p0.bin", APEX_DATA_DIR);
}

static int atomic_write_blob(const char* path, const void* data, size_t len) {
    char tmp[280];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE* f = fopen(tmp, "wb");
    if (!f) {
        return -1;
    }
    size_t wrote = fwrite(data, 1, len, f);
    if (fflush(f) != 0 || wrote != len) {
        fclose(f);
        remove(tmp);
        return -1;
    }
    fclose(f);
    remove(path);
    return (rename(tmp, path) == 0) ? 0 : -1;
}

uint32_t apex_crc32(const void* data, size_t len) {
    const uint8_t* p = (const uint8_t*)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= p[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

void apex_config_apply_colors(void) {
    if (g_apex.theme_id < 0 || g_apex.theme_id >= APEX_THEME_COUNT) {
        apex_config_apply_theme_preset(APEX_THEME_SMACKD_NEON);
        return;
    }
    if ((g_apex.col_accent[0] + g_apex.col_accent[1] + g_apex.col_accent[2]) < 0.08f) {
        memcpy(g_apex.col_accent, kApexThemes[g_apex.theme_id].accent, sizeof(g_apex.col_accent));
    }
    if ((g_apex.col_accent2[0] + g_apex.col_accent2[1] + g_apex.col_accent2[2]) < 0.08f) {
        memcpy(g_apex.col_accent2, kApexThemes[g_apex.theme_id].accent2, sizeof(g_apex.col_accent2));
    }
    g_apex.col_accent[3]  = 1.0f;
    g_apex.col_accent2[3] = 1.0f;
    g_apex.col_card[3]    = 1.0f;
    g_apex.col_text[3]    = 1.0f;
    g_apex.col_border[3]  = 1.0f;
    if (g_apex.col_bg[3] < 0.90f) g_apex.col_bg[3] = 0.94f;

    float dim_rgba[4] = {
        0.5f * (g_apex.col_accent[0] + g_apex.col_text[0]),
        0.5f * (g_apex.col_accent[1] + g_apex.col_text[1]),
        0.5f * (g_apex.col_accent[2] + g_apex.col_text[2]),
        1.0f
    };
    g_apex_colors.accent  = pack_rgba_to_abgr(g_apex.col_accent);
    g_apex_colors.accent2 = pack_rgba_to_abgr(g_apex.col_accent2);
    g_apex_colors.tab_dim = pack_rgba_to_abgr(dim_rgba);
    g_apex_colors.bg      = pack_rgba_to_abgr(g_apex.col_bg);
    if ((g_apex_colors.bg >> 24) < 0xD8u) {
        g_apex_colors.bg = (g_apex_colors.bg & 0x00FFFFFFu) | 0xEF000000u;
    }
    g_apex_colors.card    = pack_rgba_to_abgr(g_apex.col_card);
    g_apex_colors.text    = pack_rgba_to_abgr(g_apex.col_text);
    g_apex_colors.border  = pack_rgba_to_abgr(g_apex.col_border);
    g_apex_colors.muted   = 0xFFA4A8B8u;
    g_apex_colors.pill_bg = (g_apex_colors.bg & 0x00FFFFFFu) | 0xEC000000u;
}

void apex_config_apply_theme_preset(int32_t theme_id) {
    int32_t id = (theme_id >= 0 && theme_id < APEX_THEME_COUNT) ? theme_id : 0;
    const ApexThemePreset* t = &kApexThemes[id];
    g_apex.theme_id = id;
    memcpy(g_apex.col_accent,  t->accent,  sizeof(t->accent));
    memcpy(g_apex.col_accent2, t->accent2, sizeof(t->accent2));
    memcpy(g_apex.col_bg,      t->bg,      sizeof(t->bg));
    memcpy(g_apex.col_card,    t->card,    sizeof(t->card));
    memcpy(g_apex.col_text,    t->text,    sizeof(t->text));
    memcpy(g_apex.col_border,  t->border,  sizeof(t->border));
    apex_config_apply_colors();
}

void apex_config_write_defaults(ApexTemplateState* out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->magic                     = APEX_CFG_MAGIC;
    out->version                   = APEX_CFG_VERSION;
    out->menu_open                 = 0;
    out->active_tab                = APEX_TAB_COMBAT;
    out->active_profile            = 0;
    out->auto_load_config          = 1;

    out->menu_bind_mask            = APX_PAD_L1 | APX_PAD_R1;
    out->menu_bind_preset          = 0;
    out->controller_nav            = 1;

    out->theme_id                  = APEX_THEME_SMACKD_NEON;
    out->layout_id                 = APEX_LAYOUT_STANDARD;
    out->font_id                   = APEX_FONT_SYSTEM;
    out->font_scale                = 1.0f;
    out->show_watermark            = 1;
    out->border_enabled            = 1;
    out->show_fps                  = 1;
    out->show_startup_hint         = 1;
    out->startup_hint_secs         = 12;
    out->show_toast_popups         = 1;
    out->ps4_notifications_enabled = 1;
    out->esp_full_box              = 0;
    out->esp_outlines              = 1;
    out->esp_text_outline          = 1;
    out->esp_skeleton_outline      = 1;
    out->esp_rainbow               = 0;
    out->esp_npcs                  = 1;
    out->aim_npcs                  = 1;

    memcpy(out->col_accent,     kApexThemes[0].accent,  sizeof(out->col_accent));
    memcpy(out->col_accent2,    kApexThemes[0].accent2, sizeof(out->col_accent2));
    memcpy(out->col_bg,         kApexThemes[0].bg,      sizeof(out->col_bg));
    memcpy(out->col_card,       kApexThemes[0].card,    sizeof(out->col_card));
    memcpy(out->col_text,       kApexThemes[0].text,    sizeof(out->col_text));
    memcpy(out->col_border,     kApexThemes[0].border,  sizeof(out->col_border));
    out->col_glow_vis[0]   = 0.10f; out->col_glow_vis[1]   = 1.00f; out->col_glow_vis[2]   = 0.35f; out->col_glow_vis[3]   = 1.0f;
    out->col_glow_hid[0]   = 1.00f; out->col_glow_hid[1]   = 0.18f; out->col_glow_hid[2]   = 0.25f; out->col_glow_hid[3]   = 1.0f;
    out->col_glow_knock[0] = 1.00f; out->col_glow_knock[1] = 0.72f; out->col_glow_knock[2] = 0.12f; out->col_glow_knock[3] = 1.0f;
    out->col_chams_vis[0]  = 0.05f; out->col_chams_vis[1]  = 0.92f; out->col_chams_vis[2]  = 1.00f; out->col_chams_vis[3]  = 1.0f;
    out->col_chams_hid[0]  = 1.00f; out->col_chams_hid[1]  = 0.24f; out->col_chams_hid[2]  = 0.65f; out->col_chams_hid[3]  = 1.0f;

    // 01 Combat Defaults (safe balanced starter profile)
    out->aim_enabled               = 0;
    out->aim_mode                  = 1;    // Normal
    out->aim_auto_legit_spec       = 1;
    out->aim_priority              = 0;    // Closest crosshair
    out->aim_bone_id               = 1;    // Neck
    out->aim_force_head_vis        = 0;
    out->aim_fov_deg               = 24.0f;
    out->show_fov_circle           = 1;
    out->aim_smooth                = 2.8f;
    out->aim_max_step_deg          = 25.0f;
    out->aim_sway_amp              = 0.0f;
    out->aim_max_dist_m            = 250.0f;
    out->aim_vis_lof_check         = 0;
    out->aim_predict_mode          = 2;    // Vel + Gravity + Drag
    out->aim_drag_coeff            = 0.08f;
    out->aim_bind_mode             = 1;    // L2 or R2 (ADS/Fire)
    out->aim_bind_mask             = APX_PAD_L2;

    out->trig_enabled              = 0;
    out->trig_team_check           = 1;
    out->trig_require_ads          = 1;
    out->trig_max_dist_m           = 120.0f;
    out->trig_hitbox_px            = 12.0f;
    out->trig_delay_ms             = 45;

    out->rcs_enabled               = 1;
    out->rcs_pitch_pct             = 90.0f;
    out->rcs_yaw_pct               = 85.0f;

    out->aim_visible_only          = 0;
    out->aim_hitchance_pct         = 100;
    out->aim_sticky_lock           = 1;
    out->aim_rcs_enabled           = 1;
    out->aim_rcs_pct               = 100.0f;
    out->cfg_mig_flags             = 0x01u;

    // 03 Visuals & Glow Defaults
    out->esp_enabled               = 1;
    out->esp_box_mode              = 2;    // Corner box
    out->esp_health_bar            = 1;
    out->esp_shield_bar            = 1;
    out->esp_skeleton              = 0;
    out->esp_snaplines             = 0;
    out->esp_name_tag              = 1;
    out->esp_dist_tag              = 1;
    out->esp_pred_marker           = 1;
    out->esp_ignore_knocked        = 1;
    out->esp_teammates             = 0;
    out->esp_max_dist_m            = 300.0f;

    out->glow_enabled              = 0;
    out->glow_context_id           = 60;
    out->glow_inside_fn            = 0;
    out->glow_outline_fn           = 6;
    out->glow_outline_radius       = 64;
    out->chams_enabled             = 0;
    out->chams_style               = 0;
    out->chams_through_walls       = 0;

    // 04 Loot & World Defaults
    out->loot_esp_enabled          = 0;
    out->loot_glow_no_los          = 0;
    out->loot_tier_mask            = 0x1Fu; // All rarities by default (Common..Heirloom)
    out->loot_cat_mask             = 0x3FFu;
    out->loot_max_dist_m           = 90.0f;
    out->loot_show_rarity          = 1;
    out->loot_show_dist            = 1;
    out->loot_outline              = 0;
    out->rampart_wall_track        = 1;

    // 05 Radar & HUD Defaults
    out->radar_enabled             = 0;
    out->radar_circular            = 1;
    out->radar_pos_x               = 130.0f;
    out->radar_pos_y               = 175.0f;
    out->radar_radius_px           = 90.0f;
    out->radar_range_units         = 6000.0f;
    out->radar_rui_overlay         = 0;
    out->radar_show_loot           = 1;
    out->radar_show_npcs           = 1;

    out->hud_spectators            = 1;
    out->hud_world_coords          = 0;
    out->crosshair_mode            = APEX_XHAIR_CROSS;
    out->crosshair_outline         = 1;
    out->crosshair_size            = 7.0f;
    out->crosshair_gap             = 3.0f;

    // 06 Movement & Auto-Swap
    out->move_mantle_boost         = 0;
    out->auto_armor_swap           = 0;
    out->auto_armor_only_dmg       = 1;
    out->auto_armor_min_def        = 25;
    out->auto_backpack_swap        = 0;

    // 07 Camera, Cosmetics & Scene
    out->thirdperson_enabled       = 0;
    out->thirdperson_no_ads        = 1;
    out->thirdperson_dist          = 125.0f;
    out->thirdperson_shoulder      = 24.0f;
    out->fov_changer_enabled       = 0;
    out->fov_changer_deg           = 110.0f;

    // HUD Drag Positions (-1.0f = default anchored layout)
    out->watermark_x               = -1.0f;
    out->watermark_y               = -1.0f;
    out->fps_hud_x                 = -1.0f;
    out->fps_hud_y                 = -1.0f;

    out->heirloom_enabled          = 0;
    out->heirloom_id               = 0;
    out->skin_changer_enabled      = 0;
    out->weapon_skin_idx           = 0;

    out->scene_override_lod        = 0;
    out->scene_lod_scale           = 1.0f;
    out->scene_r_lod               = 0;
    out->scene_cl_showfps          = 0;
    out->fps_unlock_enabled        = 0;
    out->fps_boost_enabled         = 0;

    out->name_spoof_enabled        = 0;
    snprintf(out->name_spoof_text, sizeof(out->name_spoof_text), "#GetSmackd");

    // 09 HTTP & Bridge
    out->http_server_enabled       = 0;
    out->http_port_pref            = 9080;
    out->bridge_relay_enabled      = 0;
    out->bridge_pair_code[0]       = '\0';
}

void apex_config_save_autoload(void) {
    sceKernelMkdir(GOLDHEN_PATH, 0777);
    sceKernelMkdir(APEX_DATA_DIR, 0777);
    ApexAutoloadRecord rec;
    rec.magic   = APEX_AUTOLOAD_MAGIC_V2;
    rec.enabled = g_apex.auto_load_config ? 1 : 0;
    atomic_write_blob(APEX_DATA_DIR "/autoload.bin", &rec, sizeof(rec));
}

static int32_t load_autoload_enabled(void) {
    FILE* f = fopen(APEX_DATA_DIR "/autoload.bin", "rb");
    if (!f) return 1;
    ApexAutoloadRecord rec;
    size_t n = fread(&rec, 1, sizeof(rec), f);
    fclose(f);
    if (n == sizeof(rec) && rec.magic == APEX_AUTOLOAD_MAGIC_V2) {
        return rec.enabled ? 1 : 0;
    }
    return 1; // Legacy 'APAL' defaults to enabled
}

int apex_config_save(int32_t profile_idx) {
    (void)profile_idx;
    g_apex.active_profile = 0;
    g_apex.magic   = APEX_CFG_MAGIC;
    g_apex.version = APEX_CFG_VERSION;
    g_apex.cfg_mig_flags |= 0x01u;

    sceKernelMkdir(GOLDHEN_PATH, 0777);
    sceKernelMkdir(APEX_DATA_DIR, 0777);

    char path[260], legacy[260];
    build_profile_path(0, path, sizeof(path));
    build_legacy_profile_path(legacy, sizeof(legacy));
    int rc = atomic_write_blob(path, &g_apex, sizeof(g_apex));
    if (rc == 0) {
        atomic_write_blob(legacy, &g_apex, sizeof(g_apex));
    }
    apex_config_save_autoload();
    apex_config_save_loot_blob();
    return rc;
}

static int load_config_blob_from_disk(ApexTemplateState* out) {
    char path[260], legacy[260];
    build_profile_path(0, path, sizeof(path));
    build_legacy_profile_path(legacy, sizeof(legacy));

    const char* tries[2] = { path, legacy };
    for (int t = 0; t < 2; ++t) {
        FILE* f = fopen(tries[t], "rb");
        if (!f) continue;
        ApexTemplateState tmp;
        size_t n = fread(&tmp, 1, sizeof(tmp), f);
        fclose(f);
        if (n == sizeof(tmp) && tmp.magic == APEX_CFG_MAGIC && tmp.version == APEX_CFG_VERSION) {
            *out = tmp;
            return 0;
        }
    }
    return -1;
}

static void apply_loaded_config_state(const ApexTemplateState* loaded) {
    int32_t keep_open = g_apex.menu_open;
    memcpy(&g_apex, loaded, sizeof(g_apex));
    g_apex.menu_open      = keep_open;
    g_apex.active_profile = 0;
    if (g_apex.col_bg[3] < 0.80f) {
        g_apex.col_bg[3] = 0.94f;
    }
    if ((g_apex.menu_bind_mask & APX_PAD_ALLOWED_MASK) == 0u) {
        g_apex.menu_bind_mask = APX_PAD_L1 | APX_PAD_R1;
    }
    if (g_apex.fov_changer_deg < 60.0f || g_apex.fov_changer_deg > 140.0f) {
        g_apex.fov_changer_deg = 110.0f;
    }
    if (g_apex.watermark_x <= 0.0f || g_apex.watermark_x > 4000.0f) g_apex.watermark_x = -1.0f;
    if (g_apex.watermark_y <= 0.0f || g_apex.watermark_y > 4000.0f) g_apex.watermark_y = -1.0f;
    if (g_apex.fps_hud_x <= 0.0f   || g_apex.fps_hud_x > 4000.0f)   g_apex.fps_hud_x   = -1.0f;
    if (g_apex.fps_hud_y <= 0.0f   || g_apex.fps_hud_y > 4000.0f)   g_apex.fps_hud_y   = -1.0f;
    if (g_apex.aim_bind_mask == 0u) {
        g_apex.aim_bind_mask        = APX_PAD_L2;
        g_apex.aim_bind_mode        = 1;
        g_apex.esp_text_outline     = 1;
        g_apex.esp_skeleton_outline = 1;
        g_apex.esp_outlines         = 1;
        if (g_apex.aim_max_step_deg < 8.0f) g_apex.aim_max_step_deg = 25.0f;
        if (g_apex.aim_smooth > 4.5f)       g_apex.aim_smooth = 2.8f;
        g_apex.aim_vis_lof_check    = 0;
    }
    if ((g_apex.cfg_mig_flags & 0x01u) == 0u) {
        g_apex.aim_visible_only  = 0;
        g_apex.aim_hitchance_pct = 100;
        g_apex.aim_sticky_lock   = 1;
        g_apex.aim_rcs_enabled   = 1;
        g_apex.aim_rcs_pct       = 100.0f;
        g_apex.cfg_mig_flags    |= 0x01u;
    }
    if (g_apex.aim_hitchance_pct < 1 || g_apex.aim_hitchance_pct > 100) {
        g_apex.aim_hitchance_pct = 100;
    }
    if (g_apex.aim_rcs_pct < 0.0f || g_apex.aim_rcs_pct > 100.0f) {
        g_apex.aim_rcs_pct = 100.0f;
    }
    apex_config_load_loot_blob();
    apex_config_apply_colors();
}

void apex_config_boot_load(void) {
    apex_config_write_defaults(&g_apex);
    int32_t boot_enabled = load_autoload_enabled();
    if (!boot_enabled) {
        g_apex.auto_load_config = 0;
        apex_config_apply_colors();
        return;
    }
    ApexTemplateState loaded;
    if (load_config_blob_from_disk(&loaded) == 0 && loaded.auto_load_config != 0) {
        apply_loaded_config_state(&loaded);
    } else {
        g_apex.auto_load_config = boot_enabled;
        apex_config_apply_colors();
    }
}

int apex_config_load(int32_t profile_idx) {
    (void)profile_idx;
    ApexTemplateState loaded;
    if (load_config_blob_from_disk(&loaded) == 0) {
        int32_t keep_autoload = g_apex.auto_load_config;
        apply_loaded_config_state(&loaded);
        g_apex.auto_load_config = keep_autoload ? 1 : (loaded.auto_load_config ? 1 : 0);
        return 0;
    }
    apex_config_write_defaults(&g_apex);
    g_apex.active_profile = 0;
    apex_config_apply_colors();
    return -1;
}

int apex_config_save_profile(int32_t profile_idx) {
    int rc = apex_config_save(profile_idx);
    apex_toast_push(g_apex_colors.accent, (rc == 0) ? "Config saved" : "Config save failed");
    return rc;
}

int apex_config_load_profile(int32_t profile_idx) {
    int rc = apex_config_load(profile_idx);
    apex_toast_push(g_apex_colors.accent2, (rc == 0) ? "Config loaded" : "No saved config (defaults)");
    return rc;
}

void apex_config_reset_defaults(void) {
    int32_t keep_open = g_apex.menu_open;
    int32_t keep_prof = g_apex.active_profile;
    apex_config_write_defaults(&g_apex);
    g_apex.menu_open      = keep_open;
    g_apex.active_profile = keep_prof;
    apex_config_apply_colors();
    apex_toast_push(g_apex_colors.accent, "Apex config reset to defaults");
}

int apex_config_save_loot_blob(void) {
    ApexLootBlob blob;
    memcpy(blob.magic, "SLT6", 4);
    blob.tier_mask     = g_apex.loot_tier_mask;
    blob.category_mask = g_apex.loot_cat_mask;
    blob.crc32         = apex_crc32(&blob, offsetof(ApexLootBlob, crc32));
    return atomic_write_blob(APEX_LOOT_BIN_PATH, &blob, sizeof(blob));
}

int apex_config_load_loot_blob(void) {
    FILE* f = fopen(APEX_LOOT_BIN_PATH, "rb");
    if (!f) return -1;
    ApexLootBlob blob;
    size_t n = fread(&blob, 1, sizeof(blob), f);
    fclose(f);
    if (n != sizeof(blob) || memcmp(blob.magic, "SLT6", 4) != 0) return -1;
    if (apex_crc32(&blob, offsetof(ApexLootBlob, crc32)) != blob.crc32) return -1;
    g_apex.loot_tier_mask = blob.tier_mask;
    g_apex.loot_cat_mask  = blob.category_mask;
    return 0;
}
