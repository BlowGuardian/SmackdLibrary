// WE DO IT BETTER/bridge.h - #GetSmackd 2.0 (WeDoItBetterFN Reconstructed Source)
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WDB_NBONES 16
#define WDB_MAX_PLR 48
#define WDB_MAX_WORLD 64

typedef struct {
    int valid;
    int bot, bot_known, dbno, vis, vis_ok, kills, kills_ok, hpk, local;
    float hp, hpmax, sh, shmax, dist_m;
    double wx, wy, wz;              // world pos for 3D box & radar
    double yaw_deg;                 // for radar heading & 3D box orientation
    double x, y, w, h, sx, sy;      // 2D projected box
    double box3d[8][2];             // 3D wireframe cube corners
    int box3d_ok;
    double b2d[WDB_NBONES][2];      // 16-bone Follow-Rig
    unsigned bn_mask;
    int on_screen;
    double off_ux, off_uy;
    char name[28];
    char wpn_nm[24];
} WdbPlr;

typedef struct {
    int kind;   // 0=chest, 1=vehicle, 2=cannon
    int opened;
    double wx, wy, wz;
    double sx, sy, top_x, top_y;
    int has_top;
    int dist_m;
    char nm[28];
} WdbWorldItem;

typedef struct {
    const char *version_str;
    int ingame, cam_ok, live_fps;
    double cam_fov, cb_k, cam_x, cam_y, cam_z, cam_yaw;
    uint32_t chests_opened, clover_rewards;

    // Navigation & UI
    int menu_open, active_tab, pad_buttons;
    int open_bind;          // 0=Multi (Touch+Opts / R1+Sq / L1+Opts), 1=Touchpad, 2=R1+Square, 3=L1+Options
    int theme;              // 0=#GetSmackd 2.0, 1=Cyber, 2=Crimson, 3=Emerald, 4=Violet
    int menu_scale, menu_bg_op;
    int wm_on, fps_show, open_radar, radar_size;
    int cfg_autoload;
    char cfg_status[32];

    // Tab 1: AIMBOT
    int memory_aim;
    int silent_aim;
    int magic_bullet;
    int bullet_tp;
    int visibility_check;
    int allies_check;
    int aim_key;            // 0=L2, 1=R2, 2=L1, 3=R1, 4=L3, 5=R3, 6=ALWAYS
    int aim_bone;           // 0=Head, 1=Neck, 2=Chest, 3=Pelvis, 4=RightArm, 5=LeftArm, 6=RightLeg, 7=LeftLeg, 8=Random, 9=Closest
    int smoothing;          // 0..10
    int aim_fov;            // 1..180 deg
    int show_fov_circle;

    // Tab 2: VISUALS
    int esp_enabled;
    int box_style;          // 0=None, 1=2D, 2=3D, 3=Corners, 4=Full Box
    int outlines;
    int skeleton;
    int names;
    int health_bars;
    int distance;
    int snaplines;
    int rgb_esp;
    int esp_r, esp_g, esp_b;
    int esp_font;           // 0=Default, 1=Smooth, 2=Pixel, 3=Rajdhani, 4=Tajawal
    int crosshair;          // 0=Off, 1=Cross, 2=Circle, 3=Nazi
    int crosshair_outline;

    // Tab 3: WORLD & FARM
    int chest_esp;
    int vehicle_esp;
    int veh_r, veh_g, veh_b;
    int scan_range_m;
    int auto_nearby_chests;
    int open_radius_m;
    int chest_exploit;
    int farm_jump_m;
    int farm_hit_speed;
    int tp_delay_ms;
    int hold_time_ms;
    int static_hold;
    int build_protection;

    // Tab 4: EXPLOITS & MISC
    int no_recoil;
    int no_spread;
    int no_camera_shake;
    int rapid_fire;
    int rapid_fire_pct;     // 100..500
    int instant_reload;
    int fov_changer;
    int fov_degrees;        // 60..140
    int speedhack;
    int movement_speed;     // 100..500 (%)
    int fast_pickaxe;
    int harvest_tool_speed; // 10..50 (1.0x .. 5.0x)
    int pickaxe_reach;
    int melee_reach_cm;     // 150..1500
    int melee_cone_deg;     // 30..180
    int vehicle_fly;
    int flight_speed_cms;   // 1000..8000
    int insta_revive;
    int instant_auto_use;
    int pilgrim_autoplay;
    int pilgrim_overdrive;
} WdbState;

// Engine callbacks provided by engine.c
void wdb_pull(WdbState *s);
void wdb_push(const WdbState *s);
void wdb_action(const char *cmd);
int  wdb_cfg_save(void);
int  wdb_cfg_load(void);
void wdb_cfg_reset(void);

// UE bridge primitives provided by engine.c
void wdb_call_pe2(uint64_t obj, uint64_t fn, void *params);
int  wdb_readable(uint64_t addr, uint64_t sz);
int  wdb_fn_matches(uint64_t fn, uint64_t obj);
uint64_t wdb_find_object(const char *name, const char *cls);
uint64_t wdb_get_pc(void);
void wdb_get_cv_size(uint64_t cv, int *sw, int *sh);
void wdb_log(const char *msg);
int  wdb_collect_players(uint64_t cv, int sw, int sh, WdbPlr *out, int max_n);
int  wdb_collect_world(uint64_t cv, int sw, int sh, WdbWorldItem *out, int max_n);
int  wdb_project(double wx, double wy, double wz, int sw, int sh, double *sx, double *sy);

// ImGui UI entrypoints provided by menu_ui.cpp
int  wdb_ui_render(uint64_t canvas);
uint32_t wdb_pop_menu_pulse(void);
void wdb_ui_menu_key(uint32_t pulse, uint32_t buttons);
int  wdb_ui_ready(void);
void wdb_crash_snap(const char *tag);

#ifdef __cplusplus
}
#endif
