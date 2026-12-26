// fn_chests-ps4-main/fn_bridge.h
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FN_NBONES 16
#define FN_MAX_ESP_PLR 48
#define FN_MAX_ESP_WORLD 48

typedef struct {
    int valid;
    int local, bot, bot_known, dbno, vis, vis_ok, kills, kills_ok, hpk, simp;
    float hp, hpmax, sh, shmax, dist_m;
    double x, y, w, h, sx, sy;
    double b2d[FN_NBONES][2];
    unsigned bn_mask;
    int on_screen;
    double off_ux, off_uy;
    char name[28];
    char wpn_nm[22];
} FnEspPlr;

typedef struct {
    int kind;   // 0=chest, 1=ammo, 2=drop, 3=loot, 4=veh, 5=cannon
    int opened;
    uint8_t rar;
    double x, y, top_x, top_y;
    int has_top;
    int dist_m;
    char nm[28];
} FnEspWorld;

typedef struct {
    // Version & Runtime status
    const char *build_ver;
    int ingame, cam_ok, live_fps;
    double cam_fov, cb_k;
    int hitmarker_active, hit_crit, hit_shield;
    float hit_dmg;
    uint64_t hit_age_ms;

    // UI & Navigation
    int menu_open, active_tab, menu_lvl, pad_nav_pulse, pad_buttons;
    int open_bind;      // 0=Share+Options / Touchpad, 1=Touchpad Only, 2=R1+Square, 3=L1+Options
    int theme;          // 0=Smackd Pink/Blue, 1=Cyber Blue, 2=Neon Rose, 3=Violet, 4=Mint
    int menu_scale, text_scale, menu_bg_op;
    int wm_on, fps_show, feat_list, enemy_hud, esp_preview, streamer;
    int cfg_autoload, cfg_slot;
    char cfg_status[28];

    // Combat & Silent Aim
    int aim, aim_mode, bullet_tp, aim_key, aim_part, aim_bone_off, aim_fov, silent_fov;
    int aim_smooth, aim_prio, aim_vis, team_check, skip_bot, skip_dbno;
    int triggerbot, trig_mode, spinbot, spinbot_spd;
    int no_recoil, no_spread, wpn_rate, no_overheat, autofire, ads_air;

    // Player ESP & Reticles
    int esp_plr, esp_box, esp_fill, esp_skel, esp_head, esp_name, esp_dist_lbl;
    int esp_hp, esp_wpn, esp_kills, arrow_esp, esp_snap, clean_lbl;
    int rainbow, esp_thick, snap_thk, vis_col, nvis_col, esp_chams, rgb_chams, stencil_id;
    int esp_plr_dist, skel_dist, name_dist, wpn_dist, arrow_dist, simp_dist;
    int fov_circle, fov_thick, fov_col, crosshair, ch_sz, ch_gap, ch_thk, ch_col;
    int hitmarker, dmg_nums;

    // World & Loot
    int esp_chest, show_opened, esp_ammo, esp_drop, esp_loot, esp_veh, esp_cannon, esp_filter;
    int esp_world_dist, loot_dist, loot_heal, loot_wpn, loot_min_rar, autopick, autopick_r;
    int autodoor, aura, aura_r;
    int tour_running, tour_ti, tour_tn, tour_topen, tour_tskip, instant_tour, tstep_ms, visited_cnt;

    // Player, Pickaxe & Exploits
    int player_fly, fly_spd, veh_fly, marker_fly, marker_spd, size_pct, self_hidden, fast_build, turn_pct;
    int fov_chg, inst_revive, pk_mod, pk_mult, autopk;
    int need_cannon, kickguard, waterguard, seatlock, freecam, move_style, hold_move;
    int tower_running, tower_h, cannon_paused;

    // Cosmetics & Graphics
    int skin_count, skin_sel, skin_swapped;
    char skin_name[32];
    int fps_unlock, fps_boost, fps_shadows, fps_foliage, gfx_res, gfx_view, console_sel;
} FnUiState;

// Engine functions provided by main.c for ui_imgui.cpp
void fn_bridge_pull(FnUiState *s);
void fn_bridge_push(const FnUiState *s);
void fn_action(const char *name);
int  fn_cfg_save_slot(int slot);
int  fn_cfg_load_slot(int slot);
void fn_cfg_reset(void);
void fn_sync_mods(void);

// Canvas & Engine helpers for Dear ImGui Unreal Triangle Backend
void fn_call_pe2(uint64_t obj, uint64_t fn, void *params);
int  fn_readable(uint64_t addr, uint64_t sz);
int  fn_obj_matches(uint64_t fn, uint64_t obj);
uint64_t fn_find_object(const char *name, const char *cls);
uint64_t fn_get_pc(void);
uint64_t fn_get_eng(void);
uint64_t fn_get_font(void);
uint64_t fn_get_cfn_text(void);
void fn_get_cv_size(uint64_t cv, int *sw, int *sh);
void fn_log(const char *msg);
int  fn_collect_esp_players(uint64_t cv, int sw, int sh, FnEspPlr *out, int max_n);
int  fn_collect_esp_world(uint64_t cv, int sw, int sh, FnEspWorld *out, int max_n);
void fn_enemy_hud_stats(int *near_cnt, int *vis_cnt, int *closest_m);

// Input bridge from libScePad + UE5 IsInputKeyDown
int  fn_check_share_options(void);
void fn_set_pad_ui(uint32_t buttons, float lx, float ly);

// ImGui frontend entrypoint called from ui_draw_on inside AHUD::PostRender
int  im_ue_render(uint64_t canvas);
void im_ue_menu_key(uint32_t pulse, uint32_t buttons);
int  im_ue_ready(void);

#ifdef __cplusplus
}
#endif
