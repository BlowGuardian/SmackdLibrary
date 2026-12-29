// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_menu_ui.cpp
// C++17 / apex_menu_ui.cpp / PS4 Orbis PRX / #GetSmackd Apex Legends (Exact getsmackd_fn UI)

#include "apex_state.h"
#include "apex_notify.h"
#include "apex_pad_input.h"
#include "apex_render_bridge.h"
#include "apex_features.h"
#include "imgui/imgui.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

extern "C" uint64_t sceKernelGetProcessTime(void);

static const char* const kTabNames[APEX_TAB_COUNT] = {
    "Combat", "Visuals", "Players", "World", "FPS", "Settings"
};
static const char* const kThemeNames[APEX_THEME_COUNT] = {
    "Smackd Neon", "Midnight Blue", "Crimson", "Emerald", "Monochrome"
};
static const char* const kLayoutNames[APEX_LAYOUT_COUNT] = {
    "Standard", "Compact", "Wide"
};
static const char* const kFontNames[APEX_FONT_COUNT] = {
    "Satoshi Medium", "Tajawal", "Rajdhani", "Proggy Clean", "System Default"
};
static const char* const kAimModes[]   = { "Off", "Normal", "pSilent" };
static const char* const kAimBinds[]   = { "Keybind", "L2 or R2", "Always On" };
static const char* const kPriority[]   = { "Crosshair", "Distance", "Lowest HP", "Xhair + Dist" };
static const char* const kBones[]      = { "Head", "Neck", "Chest", "Stomach", "Pelvis" };
static const char* const kPredModes[]  = { "Off", "Linear", "Ballistic" };
static const char* const kBoxModes[]   = { "None", "2D", "Corners" };
static const char* const kChamsStyles[]= { "Solid Rig", "Bright Bloom", "Pulse Scan", "Soft Tint" };
static const char* const kXhairModes[] = { "Off", "Cross", "Circle", "Dot", "Rotate" };
static const char* const kHeirlooms[]  = {
    "Default", "Wraith", "Bloodhound", "Lifeline", "Pathfinder", "Octane", "Revenant", "Buster", "Hooksword"
};

enum ApexCfgFeedback {
    CFG_MSG_NONE   = 0,
    CFG_MSG_SAVED  = 1,
    CFG_MSG_LOADED = 2,
    CFG_MSG_RESET  = 3
};

enum RowKind {
    ROW_BOOL = 0,
    ROW_FLOAT,
    ROW_INT,
    ROW_CYCLE,
    ROW_COLOR,
    ROW_ACTION,
    ROW_BIND_CAPTURE,
    ROW_BIND_PRESET,
    ROW_AIM_BIND
};

typedef void (*RowActionFn)(void);

struct MenuRow {
    const char*  label;
    RowKind      kind;
    bool         risky;
    void*        ptr;
    float        fmin, fmax, fstep;
    int32_t      imin, imax, istep;
    const char* const* items;
    int32_t      item_count;
    const char*  fmt;
    RowActionFn  on_action;
    const char*  action_tag;
};

static uint64_t g_last_fps_us      = 0;
static float    g_smoothed_fps     = 60.0f;
static int32_t  g_cfg_feedback     = CFG_MSG_NONE;
static uint32_t g_prev_ui_held     = 0;
static int32_t  g_sel_col          = 0; // 0=left, 1=right
static int32_t  g_sel_row          = 0;
static int32_t  g_left_scroll      = 0;
static int32_t  g_right_scroll     = 0;
static int32_t  g_drag_row_col     = -1;
static int32_t  g_drag_row_idx     = -1;
static float    g_win_x            = -1.0f;
static float    g_win_y            = -1.0f;
static bool     g_win_dragging     = false;
static float    g_win_drag_ox      = 0.0f;
static float    g_win_drag_oy      = 0.0f;
static bool     g_picker_open      = false;
static const char* g_picker_title  = "Color Picker";
static float*   g_picker_rgb       = nullptr;
static bool     g_picker_is_theme  = false;
static int32_t  g_picker_drag_ch   = -1;
static int32_t  g_picker_sel_ch    = 0;
static int32_t  g_last_tab         = -1;
static bool     g_mouse_active     = false;
static uint32_t g_last_cursor_seq  = 0;
static bool     g_slider_edit      = false;
static uint32_t g_dpad_rep_btn     = 0;
static uint64_t g_dpad_rep_next_us = 0;
static int32_t  g_hud_drag_kind    = 0; // 0=none, 1=watermark, 2=fps_hud
static float    g_hud_drag_ox      = 0.0f;
static float    g_hud_drag_oy      = 0.0f;

static inline uint32_t abgr_with_alpha(uint32_t c, uint8_t a) {
    return (c & 0x00FFFFFFu) | ((uint32_t)a << 24);
}

static inline uint32_t float_rgb_to_abgr(const float c[4]) {
    uint32_t r = (uint32_t)(c[0] <= 0.0f ? 0.0f : (c[0] >= 1.0f ? 255.0f : c[0] * 255.0f));
    uint32_t g = (uint32_t)(c[1] <= 0.0f ? 0.0f : (c[1] >= 1.0f ? 255.0f : c[1] * 255.0f));
    uint32_t b = (uint32_t)(c[2] <= 0.0f ? 0.0f : (c[2] >= 1.0f ? 255.0f : c[2] * 255.0f));
    return 0xFF000000u | (b << 16) | (g << 8) | r;
}

static inline bool point_in_rect(float px, float py, float x0, float y0, float x1, float y1) {
    return px >= x0 && px <= x1 && py >= y0 && py <= y1;
}

static ImVec2 ui_calc_text_size(const char* text) {
    if (!text || !text[0]) return ImVec2(0.0f, 0.0f);
    ImVec2 im = ImGui::CalcTextSize(text);
    if (apex_bridge_backend() != APEX_BACKEND_VGUI_SURFACE) {
        return im;
    }

    float s = apex_bridge_dpi_scale();
    float vw = 0.0f;
    for (const unsigned char* p = (const unsigned char*)text; *p; ++p) {
        unsigned char c = *p;
        if (c == ' ' || c == '|' || c == '.' || c == ',' || c == ':' || c == ';' || c == '!' || c == 'i' || c == 'l' || c == 'I') {
            vw += 5.5f * s;
        } else if (c == 'm' || c == 'w' || c == 'M' || c == 'W' || c == '#' || c == '%' || c == '@') {
            vw += 11.8f * s;
        } else if ((c >= 'A' && c <= 'Z') || c == '&' || c == '+') {
            vw += 10.0f * s;
        } else {
            vw += 8.6f * s;
        }
    }
    float vh = fmaxf(im.y, 16.0f * s);
    return ImVec2(vw, vh);
}

static inline void ui_draw_text(ImDrawList* dl, float x, float y, ImU32 col, const char* text) {
    apex_ui_add_text(dl, x, y, (uint32_t)col, text);
}

static void draw_ui_rect_filled(ImDrawList* dl, float x0, float y0, float x1, float y1, ImU32 col, float rounding) {
    if (!dl || x1 <= x0 || y1 <= y0) return;
    apex_ui_add_rounded_filled(dl, x0, y0, x1, y1, (uint32_t)col, rounding);
}

static void draw_rect_outline(ImDrawList* dl, float x0, float y0, float x1, float y1, ImU32 col, float thickness, float rounding, bool force_flat) {
    if (!dl || x1 <= x0 || y1 <= y0) return;
    if (force_flat || rounding < 1.25f) {
        if (apex_bridge_backend() != APEX_BACKEND_VGUI_SURFACE && !force_flat) {
            dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), col, rounding, 0, thickness);
            return;
        }
        float t = (thickness >= 1.0f) ? thickness : 1.0f;
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + t), col);
        dl->AddRectFilled(ImVec2(x0, y1 - t), ImVec2(x1, y1), col);
        if (y1 - t > y0 + t) {
            dl->AddRectFilled(ImVec2(x0, y0 + t), ImVec2(x0 + t, y1 - t), col);
            dl->AddRectFilled(ImVec2(x1 - t, y0 + t), ImVec2(x1, y1 - t), col);
        }
        return;
    }
    apex_ui_add_rounded_outline(dl, x0, y0, x1, y1, (uint32_t)col, rounding, thickness);
}

static void on_act_save_cfg(void) {
    apex_config_save_profile(0);
    g_cfg_feedback = CFG_MSG_SAVED;
}
static void on_act_load_cfg(void) {
    apex_config_load_profile(0);
    apex_apply_scene_and_cosmetics_now();
    g_cfg_feedback = CFG_MSG_LOADED;
}
static void on_act_reset_cfg(void) {
    apex_config_reset_defaults();
    g_cfg_feedback = CFG_MSG_RESET;
}
static void on_act_bind_capture(void) {
    apex_pad_begin_bind_capture(sceKernelGetProcessTime());
}
static void on_act_bind_cycle(void) {
    apex_pad_cycle_bind_preset();
}
static void on_act_reprobe(void) {
    apex_features_probe_offsets();
    apex_toast_push(g_apex_colors.accent2, g_apex_telem.offsets_verified ? "Offsets verified" : "Offset probe pending");
}
static void on_act_restore_scene(void) {
    g_apex.fov_changer_enabled = 0;
    g_apex.scene_override_lod  = 0;
    g_apex.scene_lod_scale     = 1.0f;
    g_apex.scene_r_lod         = 0;
    g_apex.scene_cl_showfps    = 0;
    apex_apply_scene_and_cosmetics_now();
    apex_toast_push(g_apex_colors.accent2, "Scene ConVars restored");
}
static void on_act_test_notify(void) {
    apex_notify(apex_notify_stage_png_icon(g_apex_telem.title_id),
                "%s %s\nPurchase From %s", APEX_FULL_TITLE, APEX_VERSION_STR, APEX_PORTAL_HOST);
    apex_toast_push(g_apex_colors.accent2, "Dispatched PS4 Apex notify");
}
static void on_act_cycle_name(void) {
    static const char* const kNames[] = { "#GetSmackd", "ps4.smackd.xyz", "ApexPredator", "SmackdVIP" };
    static int idx = 0;
    idx = (idx + 1) % 4;
    snprintf(g_apex.name_spoof_text, sizeof(g_apex.name_spoof_text), "%s", kNames[idx]);
}
static void on_act_reset_hud(void) {
    g_apex.watermark_x = -1.0f;
    g_apex.watermark_y = -1.0f;
    g_apex.fps_hud_x   = -1.0f;
    g_apex.fps_hud_y   = -1.0f;
    apex_toast_push(g_apex_colors.accent2, "HUD positions reset");
}

// ---------------------------------------------------------------------------
// PlayStation Controller Button Badges, Watermark Pill, Startup Banner, Toasts
// ---------------------------------------------------------------------------

static void draw_ps_button_icon(ImDrawList* dl, float cx, float cy, float s, uint32_t btn_bit) {
    if (!dl || btn_bit == 0) return;

    if (apex_ui_draw_ps_icon(dl, cx, cy, s, btn_bit, 0xFFFFFFFFu)) {
        return;
    }

    if (btn_bit & 0x00F0u) {
        ImU32 bgArm = IM_COL32(52, 56, 62, 255);
        float r = 1.5f * s;
        draw_ui_rect_filled(dl, cx - 2.2f * s, cy - 6.5f * s, cx + 2.2f * s, cy + 6.5f * s, bgArm, r);
        draw_ui_rect_filled(dl, cx - 6.5f * s, cy - 2.2f * s, cx + 6.5f * s, cy + 2.2f * s, bgArm, r);
        ImU32 hi = g_apex_colors.accent;
        if (btn_bit == APX_PAD_UP)         draw_ui_rect_filled(dl, cx - 1.8f * s, cy - 6.5f * s, cx + 1.8f * s, cy - 1.2f * s, hi, r);
        else if (btn_bit == APX_PAD_DOWN)  draw_ui_rect_filled(dl, cx - 1.8f * s, cy + 1.2f * s, cx + 1.8f * s, cy + 6.5f * s, hi, r);
        else if (btn_bit == APX_PAD_RIGHT) draw_ui_rect_filled(dl, cx + 1.2f * s, cy - 1.8f * s, cx + 6.5f * s, cy + 1.8f * s, hi, r);
        else if (btn_bit == APX_PAD_LEFT)  draw_ui_rect_filled(dl, cx - 6.5f * s, cy - 1.8f * s, cx - 1.2f * s, cy + 1.8f * s, hi, r);
        return;
    }

    float r = 4.5f * s;
    ImU32 border = (btn_bit & 0x0006u) ? g_apex_colors.accent : g_apex_colors.accent2;
    draw_ui_rect_filled(dl, cx - 11.5f * s, cy - 6.5f * s, cx + 11.5f * s, cy + 6.5f * s, IM_COL32(32, 36, 40, 255), r);
    draw_rect_outline(dl, cx - 11.5f * s, cy - 6.5f * s, cx + 11.5f * s, cy + 6.5f * s, border, 1.2f, r, false);
    const char* lbl = apex_pad_button_short_label(btn_bit);
    ImVec2 ts = ui_calc_text_size(lbl);
    ui_draw_text(dl, cx - ts.x * 0.5f, cy - ts.y * 0.5f, IM_COL32(242, 244, 250, 255), lbl);
}

static void draw_watermark_pill(uint64_t now_us, float mx, float my, bool mouse_down, bool mouse_just_clicked, bool* click_consumed) {
    (void)now_us;
    g_smoothed_fps = apex_get_real_fps();
    if (!g_apex.show_watermark) return;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    if (!dl) return;
    if (g_apex.menu_open) apex_ui_flush_text(dl);

    float s = apex_bridge_dpi_scale();
    char tail[64];
    if (g_apex_telem.spectated && g_apex.hud_spectators) {
        snprintf(tail, sizeof(tail), " | %d FPS | SPEC: %d", (int)(g_smoothed_fps + 0.5f), g_apex_telem.spectator_count);
    } else if (g_apex.show_fps) {
        snprintf(tail, sizeof(tail), " | %d FPS | %s", (int)(g_smoothed_fps + 0.5f), APEX_VERSION_STR);
    } else {
        snprintf(tail, sizeof(tail), " | Apex | %s", APEX_VERSION_STR);
    }

    ImVec2 sz_left  = ui_calc_text_size(APEX_BRAND_LEFT);
    ImVec2 sz_right = ui_calc_text_size(APEX_BRAND_RIGHT);
    ImVec2 sz_tail  = ui_calc_text_size(tail);
    float w_left  = sz_left.x;
    float w_right = sz_right.x;
    float w_tail  = sz_tail.x;
    float line_h  = fmaxf(sz_left.y, fmaxf(sz_right.y, sz_tail.y));

    float pad_x  = 18.0f * s;
    float pad_y  = 7.0f * s;
    float pill_w = w_left + w_right + w_tail + pad_x * 2.0f;
    float pill_h = line_h + pad_y * 2.0f;
    float x0     = (g_apex.watermark_x >= 2.0f) ? g_apex.watermark_x : ((g_apex_screen_w - pill_w) * 0.5f);
    float y0     = (g_apex.watermark_y >= 2.0f) ? g_apex.watermark_y : (12.0f * s);
    float round  = pill_h * 0.5f;

    if (x0 < 4.0f) x0 = 4.0f;
    if (y0 < 4.0f) y0 = 4.0f;
    if (x0 + pill_w > g_apex_screen_w - 4.0f) x0 = g_apex_screen_w - pill_w - 4.0f;
    if (y0 + pill_h > g_apex_screen_h - 4.0f) y0 = g_apex_screen_h - pill_h - 4.0f;

    bool hover = g_apex.menu_open && g_mouse_active && !g_picker_open && !g_win_dragging && g_drag_row_col < 0 &&
                 point_in_rect(mx, my, x0, y0, x0 + pill_w, y0 + pill_h);
    if (g_apex.menu_open && g_hud_drag_kind == 0 && hover && mouse_just_clicked && click_consumed && !*click_consumed) {
        g_hud_drag_kind = 1;
        g_hud_drag_ox   = mx - x0;
        g_hud_drag_oy   = my - y0;
        *click_consumed = true;
    }
    if (g_apex.menu_open && g_hud_drag_kind == 1 && mouse_down) {
        x0 = mx - g_hud_drag_ox;
        y0 = my - g_hud_drag_oy;
        if (x0 < 4.0f) x0 = 4.0f;
        if (y0 < 4.0f) y0 = 4.0f;
        if (x0 + pill_w > g_apex_screen_w - 4.0f) x0 = g_apex_screen_w - pill_w - 4.0f;
        if (y0 + pill_h > g_apex_screen_h - 4.0f) y0 = g_apex_screen_h - pill_h - 4.0f;
        g_apex.watermark_x = x0;
        g_apex.watermark_y = y0;
    }

    ImU32 border = (g_hud_drag_kind == 1 || hover) ? g_apex_colors.accent2
                 : ((g_apex_telem.spectated && g_apex.hud_spectators) ? IM_COL32(255, 72, 92, 255) : g_apex_colors.accent);
    draw_ui_rect_filled(dl, x0, y0, x0 + pill_w, y0 + pill_h, g_apex_colors.pill_bg, round);
    draw_rect_outline(dl, x0, y0, x0 + pill_w, y0 + pill_h, border, (hover || g_hud_drag_kind == 1) ? 2.0f * s : 1.5f * s, round, false);

    float tx = x0 + pad_x;
    float ty = y0 + pad_y;
    ui_draw_text(dl, tx, ty, g_apex_colors.accent, APEX_BRAND_LEFT);
    ui_draw_text(dl, tx + w_left, ty, g_apex_colors.accent2, APEX_BRAND_RIGHT);
    ui_draw_text(dl, tx + w_left + w_right, ty, g_apex_colors.text, tail);
}

static void draw_engine_fps_hud(float mx, float my, bool mouse_down, bool mouse_just_clicked, bool* click_consumed) {
    if (!g_apex.scene_cl_showfps) return;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    if (!dl) return;
    if (g_apex.menu_open) apex_ui_flush_text(dl);

    float s = apex_bridge_dpi_scale();
    float fps = (g_smoothed_fps > 1.0f) ? g_smoothed_fps : 60.0f;
    float ms  = 1000.0f / fps;
    char fbuf[48];
    snprintf(fbuf, sizeof(fbuf), "%d FPS  (%.1f ms)", (int)(fps + 0.5f), ms);

    ImVec2 ts = ui_calc_text_size(fbuf);
    float pad_x = 12.0f * s, pad_y = 6.0f * s;
    float bw = ts.x + pad_x * 2.0f;
    float bh = ts.y + pad_y * 2.0f;
    float x0 = (g_apex.fps_hud_x >= 2.0f) ? g_apex.fps_hud_x : (14.0f * s);
    float y0 = (g_apex.fps_hud_y >= 2.0f) ? g_apex.fps_hud_y : (14.0f * s);
    float r  = 8.0f * s;

    if (x0 < 4.0f) x0 = 4.0f;
    if (y0 < 4.0f) y0 = 4.0f;
    if (x0 + bw > g_apex_screen_w - 4.0f) x0 = g_apex_screen_w - bw - 4.0f;
    if (y0 + bh > g_apex_screen_h - 4.0f) y0 = g_apex_screen_h - bh - 4.0f;

    bool hover = g_apex.menu_open && g_mouse_active && !g_picker_open && !g_win_dragging && g_drag_row_col < 0 &&
                 point_in_rect(mx, my, x0, y0, x0 + bw, y0 + bh);
    if (g_apex.menu_open && g_hud_drag_kind == 0 && hover && mouse_just_clicked && click_consumed && !*click_consumed) {
        g_hud_drag_kind = 2;
        g_hud_drag_ox   = mx - x0;
        g_hud_drag_oy   = my - y0;
        *click_consumed = true;
    }
    if (g_apex.menu_open && g_hud_drag_kind == 2 && mouse_down) {
        x0 = mx - g_hud_drag_ox;
        y0 = my - g_hud_drag_oy;
        if (x0 < 4.0f) x0 = 4.0f;
        if (y0 < 4.0f) y0 = 4.0f;
        if (x0 + bw > g_apex_screen_w - 4.0f) x0 = g_apex_screen_w - bw - 4.0f;
        if (y0 + bh > g_apex_screen_h - 4.0f) y0 = g_apex_screen_h - bh - 4.0f;
        g_apex.fps_hud_x = x0;
        g_apex.fps_hud_y = y0;
    }

    ImU32 fcol = (fps >= 55.0f) ? IM_COL32(72, 232, 132, 255) : ((fps >= 35.0f) ? IM_COL32(255, 200, 72, 255) : IM_COL32(255, 76, 92, 255));
    ImU32 border = (g_hud_drag_kind == 2 || hover) ? g_apex_colors.accent2 : fcol;
    draw_ui_rect_filled(dl, x0, y0, x0 + bw, y0 + bh, IM_COL32(14, 16, 22, 232), r);
    draw_rect_outline(dl, x0, y0, x0 + bw, y0 + bh, border, (hover || g_hud_drag_kind == 2) ? 2.0f * s : 1.2f, r, false);
    ui_draw_text(dl, x0 + pad_x, y0 + pad_y, fcol, fbuf);
}

static void draw_startup_bind_banner(uint64_t now_us) {
    if (!g_apex.show_startup_hint || g_apex.menu_open) return;
    uint64_t t0 = apex_notify_get_boot_t0_us();
    uint64_t dur = (uint64_t)(g_apex.startup_hint_secs > 2 ? g_apex.startup_hint_secs : 12) * 1000000ULL;
    if (t0 == 0 || now_us < t0 || (now_us - t0) > dur) return;

    uint32_t a = 0, b = 0;
    int btn_cnt = apex_pad_split_combo(g_apex.menu_bind_mask, &a, &b);
    if (btn_cnt <= 0) return;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    if (!dl) return;

    float s = apex_bridge_dpi_scale();
    const char* prefix = "Open Menu With ";
    float w_lbl  = ui_calc_text_size(prefix).x;
    float wa     = apex_ui_ps_icon_width(s, a);
    float wb     = (btn_cnt >= 2) ? apex_ui_ps_icon_width(s, b) : 0.0f;
    float w_plus = (btn_cnt >= 2) ? (ui_calc_text_size("+").x + 8.0f * s) : 0.0f;
    float tot_w  = 24.0f * s + w_lbl + wa + (btn_cnt >= 2 ? (w_plus + wb) : 0.0f);
    float pill_h = 28.0f * s;
    float x0     = (g_apex_screen_w - tot_w) * 0.5f;
    float y0     = 48.0f * s;
    float round  = pill_h * 0.5f;

    draw_ui_rect_filled(dl, x0, y0, x0 + tot_w, y0 + pill_h, g_apex_colors.pill_bg, round);
    draw_rect_outline(dl, x0, y0, x0 + tot_w, y0 + pill_h, g_apex_colors.accent, 1.5f * s, round, false);

    float cur_x   = x0 + 12.0f * s;
    float text_y  = y0 + 5.0f * s;
    float icon_cy = y0 + 14.0f * s;

    ui_draw_text(dl, cur_x, text_y, g_apex_colors.text, prefix);
    cur_x += w_lbl;
    draw_ps_button_icon(dl, cur_x + wa * 0.5f, icon_cy, s, a);

    if (btn_cnt >= 2) {
        cur_x += wa + 4.0f * s;
        ui_draw_text(dl, cur_x, text_y, g_apex_colors.accent, "+");
        cur_x += w_plus - 4.0f * s;
        draw_ps_button_icon(dl, cur_x + wb * 0.5f, icon_cy, s, b);
    }
}

static void draw_overlay_toasts(uint64_t now_us) {
    if (!g_apex.show_toast_popups) return;
    ApexToastItem items[APEX_NOTIFY_TOAST_CAP];
    int n = apex_toast_collect_active(now_us, items, APEX_NOTIFY_TOAST_CAP);
    if (n <= 0) return;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    if (!dl) return;
    if (g_apex.menu_open) apex_ui_flush_text(dl);

    float s = apex_bridge_dpi_scale();
    float r = 8.0f * s;
    float y = 20.0f * s;
    for (int i = 0; i < n; ++i) {
        float box_w = fmaxf(270.0f * s, ui_calc_text_size(items[i].text).x + 28.0f * s);
        float box_h = 46.0f * s;
        float x0    = g_apex_screen_w - box_w - 20.0f * s;

        draw_ui_rect_filled(dl, x0, y, x0 + box_w, y + box_h, g_apex_colors.pill_bg, r);
        draw_rect_outline(dl, x0, y, x0 + box_w, y + box_h, items[i].accent_abgr, 1.5f, r, false);
        draw_ui_rect_filled(dl, x0 + 4.0f * s, y + 7.0f * s, x0 + 7.5f * s, y + box_h - 7.0f * s, items[i].accent_abgr, 2.0f * s);
        ui_draw_text(dl, x0 + 14.0f * s, y + 6.0f * s, items[i].accent_abgr, APEX_FULL_TITLE);
        ui_draw_text(dl, x0 + 14.0f * s, y + 23.0f * s, g_apex_colors.text, items[i].text);
        y += box_h + 8.0f * s;
    }
}

// ---------------------------------------------------------------------------
// Interactive Crosshair Mouse Cursor (driven by Left Stick + Cross to Click/Drag)
// ---------------------------------------------------------------------------

static void draw_crosshair_cursor(ImDrawList* dl, float mx, float my, bool down, float s) {
    if (!dl) return;
    apex_ui_flush_text(dl);
    dl->AddDrawCmd();
    float cx  = floorf(mx + 0.5f);
    float cy  = floorf(my + 0.5f);
    float arm = floorf(((down ? 7.0f : 9.0f) * s) + 0.5f);
    float gap = floorf(((down ? 2.0f : 3.0f) * s) + 0.5f);
    float th  = 2.0f;
    ImU32 col_outer = IM_COL32(10, 12, 16, 235);
    ImU32 col_inner = down ? g_apex_colors.accent : g_apex_colors.accent2;

    // Dark outline ticks
    dl->AddRectFilled(ImVec2(cx - arm - 1.0f, cy - 2.0f), ImVec2(cx - gap + 1.0f, cy + 2.0f), col_outer);
    dl->AddRectFilled(ImVec2(cx + gap - 1.0f, cy - 2.0f), ImVec2(cx + arm + 1.0f, cy + 2.0f), col_outer);
    dl->AddRectFilled(ImVec2(cx - 2.0f, cy - arm - 1.0f), ImVec2(cx + 2.0f, cy - gap + 1.0f), col_outer);
    dl->AddRectFilled(ImVec2(cx - 2.0f, cy + gap - 1.0f), ImVec2(cx + 2.0f, cy + arm + 1.0f), col_outer);

    // Colored crosshair ticks + exact 2x2 center pixel dot at (cx, cy)
    dl->AddRectFilled(ImVec2(cx - arm, cy - th * 0.5f), ImVec2(cx - gap, cy + th * 0.5f), col_inner);
    dl->AddRectFilled(ImVec2(cx + gap, cy - th * 0.5f), ImVec2(cx + arm, cy + th * 0.5f), col_inner);
    dl->AddRectFilled(ImVec2(cx - th * 0.5f, cy - arm), ImVec2(cx + th * 0.5f, cy - gap), col_inner);
    dl->AddRectFilled(ImVec2(cx - th * 0.5f, cy + gap), ImVec2(cx + th * 0.5f, cy + arm), col_inner);
    dl->AddRectFilled(ImVec2(cx - 1.0f, cy - 1.0f), ImVec2(cx + 1.0f, cy + 1.0f), IM_COL32(255, 255, 255, 255));
}

// ---------------------------------------------------------------------------
// VGUI-Safe Segmented Line & Remade 1:1 ESP Preview (Matches Every Visual Toggle)
// ---------------------------------------------------------------------------

static void draw_vgui_line(ImDrawList* dl, float x0, float y0, float x1, float y1, ImU32 col, float thick) {
    if (!dl) return;
    apex_ui_add_line(dl, x0, y0, x1, y1, (uint32_t)col, thick);
}

static void draw_esp_preview(ImDrawList* dl, float x0, float y0, float x1, float y1, float s) {
    static float s_phase = 0.0f;
    s_phase += 0.04f;
    if (s_phase > 62.83185f) s_phase -= 62.83185f;
    float s_pad = 0.0f;
    (void)s_pad;

    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(17, 19, 25, 255));
    draw_rect_outline(dl, x0, y0, x1, y1, IM_COL32(46, 52, 68, 255), 1.0f, 0.0f, true);

    ImU32 esp_col = g_apex.esp_rainbow
        ? IM_COL32((int)((sinf(s_phase) * 0.5f + 0.5f) * 255.0f),
                   (int)((sinf(s_phase + 2.094f) * 0.5f + 0.5f) * 255.0f),
                   (int)((sinf(s_phase + 4.188f) * 0.5f + 0.5f) * 255.0f), 255)
        : float_rgb_to_abgr(g_apex.col_glow_vis);

    float cx  = floorf((x0 + x1) * 0.5f);
    float cy  = floorf((y0 + y1) * 0.5f);
    float bw  = 96.0f * s;
    float bh  = 186.0f * s;
    float bx0 = floorf(cx - bw * 0.5f);
    float by0 = floorf(cy - bh * 0.5f);
    float bx1 = bx0 + floorf(bw);
    float by1 = by0 + floorf(bh);

    if (!g_apex.esp_enabled && !g_apex.glow_enabled && !g_apex.chams_enabled && g_apex.crosshair_mode == 0) {
        ImVec2 ds = ui_calc_text_size("ESP OFF");
        ui_draw_text(dl, cx - ds.x * 0.5f, cy - ds.y * 0.5f, g_apex_colors.muted, "ESP OFF");
        return;
    }

    // 1. Subtle mannequin dummy silhouette (or 3D Rig Chams fill) + Highlight Glow rim if ON
    ImU32 body_fill = g_apex.chams_enabled ? float_rgb_to_abgr(g_apex.col_chams_vis) : IM_COL32(34, 38, 48, 255);
    ImU32 glow_col  = esp_col;
    float head_x0 = cx - 12.0f * s, head_y0 = by0 + 10.0f * s, head_x1 = cx + 12.0f * s, head_y1 = by0 + 34.0f * s;
    float torso_x0 = cx - 22.0f * s, torso_y0 = by0 + 38.0f * s, torso_x1 = cx + 22.0f * s, torso_y1 = by0 + 108.0f * s;
    float armL_x0  = torso_x0 - 11.0f * s, armL_y0 = torso_y0 + 2.0f * s, armL_x1 = torso_x0 - 2.0f * s, armL_y1 = by0 + 102.0f * s;
    float armR_x0  = torso_x1 + 2.0f * s,  armR_y0 = torso_y0 + 2.0f * s, armR_x1 = torso_x1 + 11.0f * s, armR_y1 = by0 + 102.0f * s;
    float legL_x0  = cx - 19.0f * s, legL_y0 = torso_y1 + 2.0f * s, legL_x1 = cx - 3.0f * s,  legL_y1 = by1 - 6.0f * s;
    float legR_x0  = cx + 3.0f * s,  legR_y0 = torso_y1 + 2.0f * s, legR_x1 = cx + 19.0f * s, legR_y1 = by1 - 6.0f * s;

    if (g_apex.glow_enabled) {
        float gp = 1.5f;
        dl->AddRectFilled(ImVec2(head_x0 - gp, head_y0 - gp), ImVec2(head_x1 + gp, head_y1 + gp), glow_col);
        dl->AddRectFilled(ImVec2(torso_x0 - gp, torso_y0 - gp), ImVec2(torso_x1 + gp, torso_y1 + gp), glow_col);
        dl->AddRectFilled(ImVec2(armL_x0 - gp, armL_y0 - gp), ImVec2(armL_x1 + gp, armL_y1 + gp), glow_col);
        dl->AddRectFilled(ImVec2(armR_x0 - gp, armR_y0 - gp), ImVec2(armR_x1 + gp, armR_y1 + gp), glow_col);
        dl->AddRectFilled(ImVec2(legL_x0 - gp, legL_y0 - gp), ImVec2(legL_x1 + gp, legL_y1 + gp), glow_col);
        dl->AddRectFilled(ImVec2(legR_x0 - gp, legR_y0 - gp), ImVec2(legR_x1 + gp, legR_y1 + gp), glow_col);
    }

    dl->AddRectFilled(ImVec2(head_x0, head_y0), ImVec2(head_x1, head_y1), body_fill);
    dl->AddRectFilled(ImVec2(torso_x0, torso_y0), ImVec2(torso_x1, torso_y1), body_fill);
    dl->AddRectFilled(ImVec2(armL_x0, armL_y0), ImVec2(armL_x1, armL_y1), body_fill);
    dl->AddRectFilled(ImVec2(armR_x0, armR_y0), ImVec2(armR_x1, armR_y1), body_fill);
    dl->AddRectFilled(ImVec2(legL_x0, legL_y0), ImVec2(legL_x1, legL_y1), body_fill);
    dl->AddRectFilled(ImVec2(legR_x0, legR_y0), ImVec2(legR_x1, legR_y1), body_fill);

    if (g_apex.esp_enabled) {
        // 2. Full Box Fill (respects esp_full_box independently of box style)
        if (g_apex.esp_full_box) {
            dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx1, by1), (esp_col & 0x00FFFFFFu) | 0x2E000000u);
        }

        // 3. Box Style (0=None, 1=2D, 2=Corners) + Box Outlines on BOTH styles!
        if (g_apex.esp_box_mode == 1) {
            if (g_apex.esp_outlines) {
                draw_rect_outline(dl, bx0 - 1.0f, by0 - 1.0f, bx1 + 1.0f, by1 + 1.0f, IM_COL32(0, 0, 0, 235), 1.0f, 0.0f, true);
                draw_rect_outline(dl, bx0 + 2.0f, by0 + 2.0f, bx1 - 2.0f, by1 - 2.0f, IM_COL32(0, 0, 0, 235), 1.0f, 0.0f, true);
            }
            draw_rect_outline(dl, bx0, by0, bx1, by1, esp_col, 2.0f, 0.0f, true);
        } else if (g_apex.esp_box_mode == 2) {
            float cl = floorf(20.0f * s);
            float t  = 2.0f;
            auto draw_corner_set = [&](float pad, ImU32 c, float th) {
                dl->AddRectFilled(ImVec2(bx0 - pad, by0 - pad), ImVec2(bx0 + cl + pad, by0 + th + pad), c);
                dl->AddRectFilled(ImVec2(bx0 - pad, by0 - pad), ImVec2(bx0 + th + pad, by0 + cl + pad), c);
                dl->AddRectFilled(ImVec2(bx1 - cl - pad, by0 - pad), ImVec2(bx1 + pad, by0 + th + pad), c);
                dl->AddRectFilled(ImVec2(bx1 - th - pad, by0 - pad), ImVec2(bx1 + pad, by0 + cl + pad), c);
                dl->AddRectFilled(ImVec2(bx0 - pad, by1 - th - pad), ImVec2(bx0 + cl + pad, by1 + pad), c);
                dl->AddRectFilled(ImVec2(bx0 - pad, by1 - cl - pad), ImVec2(bx0 + th + pad, by1 + pad), c);
                dl->AddRectFilled(ImVec2(bx1 - cl - pad, by1 - th - pad), ImVec2(bx1 + pad, by1 + pad), c);
                dl->AddRectFilled(ImVec2(bx1 - th - pad, by1 - cl - pad), ImVec2(bx1 + pad, by1 + pad), c);
            };
            if (g_apex.esp_outlines) {
                draw_corner_set(1.0f, IM_COL32(0, 0, 0, 235), t);
            }
            draw_corner_set(0.0f, esp_col, t);
        }

        // 4. Anatomical Skeleton (ONLY when esp_skeleton is ON)
        if (g_apex.esp_skeleton) {
            ImU32 sk_col = esp_col;
            float head_cy = by0 + 22.0f * s;
            float neck_y  = by0 + 38.0f * s;
            float sh_y    = by0 + 48.0f * s;
            float pel_y   = by0 + 106.0f * s;
            auto pv_line = [&](float ax, float ay, float bx2, float by2) {
                if (g_apex.esp_skeleton_outline) draw_vgui_line(dl, ax, ay, bx2, by2, IM_COL32(0, 0, 0, 235), 3.0f);
                draw_vgui_line(dl, ax, ay, bx2, by2, sk_col, 1.5f * s);
            };
            if (g_apex.esp_skeleton_outline) {
                draw_rect_outline(dl, cx - 8.0f * s, head_cy - 8.0f * s, cx + 8.0f * s, head_cy + 8.0f * s, IM_COL32(0, 0, 0, 235), 2.5f, 0.0f, true);
            }
            draw_rect_outline(dl, cx - 7.0f * s, head_cy - 7.0f * s, cx + 7.0f * s, head_cy + 7.0f * s, sk_col, 1.5f, 0.0f, true);
            pv_line(cx, neck_y, cx, pel_y);
            pv_line(cx - 22.0f * s, sh_y, cx + 22.0f * s, sh_y);
            pv_line(cx - 22.0f * s, sh_y, cx - 27.0f * s, by0 + 96.0f * s);
            pv_line(cx + 22.0f * s, sh_y, cx + 27.0f * s, by0 + 96.0f * s);
            pv_line(cx - 12.0f * s, pel_y, cx + 12.0f * s, pel_y);
            pv_line(cx - 12.0f * s, pel_y, cx - 14.0f * s, by1 - 8.0f * s);
            pv_line(cx + 12.0f * s, pel_y, cx + 14.0f * s, by1 - 8.0f * s);
        }

        // 5. Health Bar & Shield Bar (flush cleanly beside box without gaps)
        float bar_right = bx0 - 4.0f * s;
        float bar_w     = floorf(4.0f * s); if (bar_w < 3.0f) bar_w = 3.0f;
        if (g_apex.esp_health_bar) {
            float hx0 = bar_right - bar_w;
            float h_top = by0 + floorf((by1 - by0) * 0.22f);
            if (g_apex.esp_outlines) {
                dl->AddRectFilled(ImVec2(hx0 - 1.0f, by0 - 1.0f), ImVec2(bar_right + 1.0f, by1 + 1.0f), IM_COL32(0, 0, 0, 235));
            }
            dl->AddRectFilled(ImVec2(hx0, by0), ImVec2(bar_right, by1), IM_COL32(18, 20, 26, 230));
            dl->AddRectFilled(ImVec2(hx0, h_top), ImVec2(bar_right, by1), IM_COL32(72, 226, 122, 255));
            bar_right = hx0 - 3.0f * s;
        }
        if (g_apex.esp_shield_bar) {
            float sx0 = bar_right - bar_w;
            float s_top = by0 + floorf((by1 - by0) * 0.32f);
            if (g_apex.esp_outlines) {
                dl->AddRectFilled(ImVec2(sx0 - 1.0f, by0 - 1.0f), ImVec2(bar_right + 1.0f, by1 + 1.0f), IM_COL32(0, 0, 0, 235));
            }
            dl->AddRectFilled(ImVec2(sx0, by0), ImVec2(bar_right, by1), IM_COL32(18, 20, 26, 230));
            dl->AddRectFilled(ImVec2(sx0, s_top), ImVec2(bar_right, by1), IM_COL32(64, 192, 255, 255));
        }

        // 6. Names / Distance / Snaplines
        if (g_apex.esp_name_tag) {
            ImVec2 ns = ui_calc_text_size("Wraith");
            float nx = cx - ns.x * 0.5f, ny = by0 - ns.y - 3.0f * s;
            if (g_apex.esp_text_outline) ui_draw_text(dl, nx + 1.0f, ny + 1.0f, IM_COL32(0, 0, 0, 235), "Wraith");
            ui_draw_text(dl, nx, ny, IM_COL32(242, 244, 250, 255), "Wraith");
        }
        if (g_apex.esp_dist_tag) {
            ImVec2 ds = ui_calc_text_size("38m");
            float dx = cx - ds.x * 0.5f, dy = by1 + 4.0f * s;
            if (g_apex.esp_text_outline) ui_draw_text(dl, dx + 1.0f, dy + 1.0f, IM_COL32(0, 0, 0, 235), "38m");
            ui_draw_text(dl, dx, dy, g_apex_colors.accent2, "38m");
        }
        if (g_apex.esp_snaplines) {
            draw_vgui_line(dl, cx, y1 - 3.0f * s, cx, by1 + 1.0f, esp_col, 2.0f);
        }
    }

    // 7. Live Crosshair Mode Preview (centered cleanly when crosshair_mode > 0)
    if (g_apex.crosshair_mode > 0) {
        float csz = apex_clamp_f32(g_apex.crosshair_size, 3.0f, 16.0f) * s;
        ImU32 xcol = g_apex_colors.accent;
        if (g_apex.crosshair_mode == 3) { // Dot
            dl->AddRectFilled(ImVec2(cx - 2.0f, cy - 2.0f), ImVec2(cx + 2.0f, cy + 2.0f), xcol);
        } else if (g_apex.crosshair_mode == 2) { // Circle (octa/rect ring VGUI-safe)
            draw_rect_outline(dl, cx - csz, cy - csz, cx + csz, cy + csz, xcol, 1.5f, 0.0f, true);
        } else { // Cross or Rotate
            float gap = 3.0f * s;
            dl->AddRectFilled(ImVec2(cx - csz, cy - 1.0f), ImVec2(cx - gap, cy + 1.0f), xcol);
            dl->AddRectFilled(ImVec2(cx + gap, cy - 1.0f), ImVec2(cx + csz, cy + 1.0f), xcol);
            dl->AddRectFilled(ImVec2(cx - 1.0f, cy - csz), ImVec2(cx + 1.0f, cy - gap), xcol);
            dl->AddRectFilled(ImVec2(cx - 1.0f, cy + gap), ImVec2(cx + 1.0f, cy + csz), xcol);
        }
    }
}

// ---------------------------------------------------------------------------
// 6-Tab Row Definitions (Matched 1:1 to getsmackd_fn.prx VA_CAVE_PC_MENU)
// ---------------------------------------------------------------------------

static int build_tab_rows(int tab, int col, MenuRow* out, int cap, const char** out_title) {
    int n = 0;
    auto push = [&](const MenuRow& r) { if (n < cap) out[n++] = r; };

    if (tab == APEX_TAB_COMBAT) {
        if (col == 0) {
            *out_title = "Aimbot & Targeting";
            push({"Enable Aimbot",     ROW_BOOL,     false, &g_apex.aim_enabled,        0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Visible Only",      ROW_BOOL,     false, &g_apex.aim_visible_only,   0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Sticky Target Lock",ROW_BOOL,     false, &g_apex.aim_sticky_lock,    0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Target NPCs",       ROW_BOOL,     false, &g_apex.aim_npcs,           0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Aim Mode",          ROW_CYCLE,    (g_apex.aim_mode == 2), &g_apex.aim_mode, 0,0,0, 0,0,0, kAimModes, 3, nullptr, nullptr, nullptr});
            push({"Hit Chance",        ROW_INT,      false, &g_apex.aim_hitchance_pct,  0,0,0, 1,100,5, nullptr, 0, "%d%%", nullptr, nullptr});
            push({"Aim Activation",    ROW_CYCLE,    false, &g_apex.aim_bind_mode,      0,0,0, 0,0,0, kAimBinds, 3, nullptr, nullptr, nullptr});
            push({"Aim Keybind",       ROW_AIM_BIND, false, &g_apex.aim_bind_mask,      0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Auto-Legit Spec",   ROW_BOOL,     false, &g_apex.aim_auto_legit_spec,0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Target Priority",   ROW_CYCLE,    false, &g_apex.aim_priority,       0,0,0, 0,0,0, kPriority, 4, nullptr, nullptr, nullptr});
            push({"Target Bone",       ROW_CYCLE,    false, &g_apex.aim_bone_id,        0,0,0, 0,0,0, kBones,    5, nullptr, nullptr, nullptr});
            push({"Force Head Vis",    ROW_BOOL,     false, &g_apex.aim_force_head_vis, 0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Show FOV Circle",   ROW_BOOL,     false, &g_apex.show_fov_circle,    0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Aim FOV",           ROW_FLOAT,    false, &g_apex.aim_fov_deg,        1.0f,180.0f,2.0f, 0,0,0, nullptr,0,"%.0f", nullptr, nullptr});
            push({"Aim Max Distance",  ROW_FLOAT,    false, &g_apex.aim_max_dist_m,     25.0f,500.0f,25.0f,0,0,0,nullptr,0,"%.0fm",nullptr, nullptr});
            push({"Smoothing (1=Snap)",ROW_FLOAT,    false, &g_apex.aim_smooth,         1.0f,20.0f,0.5f,  0,0,0, nullptr,0,"%.1f", nullptr, nullptr});
            push({"Max Step Deg",      ROW_FLOAT,    false, &g_apex.aim_max_step_deg,   1.0f,35.0f,1.0f,  0,0,0, nullptr,0,"%.0f", nullptr, nullptr});
            push({"Prediction",        ROW_CYCLE,    false, &g_apex.aim_predict_mode,   0,0,0, 0,0,0, kPredModes, 3, nullptr, nullptr, nullptr});
            push({"LOF Obstruction",   ROW_BOOL,     false, &g_apex.aim_vis_lof_check,  0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
        } else {
            *out_title = "Weapon, Trigger & RCS";
            push({"Triggerbot",        ROW_BOOL,  false, &g_apex.trig_enabled,       0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Trigger Team Chk",  ROW_BOOL,  false, &g_apex.trig_team_check,    0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Require ADS (L2)",  ROW_BOOL,  false, &g_apex.trig_require_ads,   0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Trigger Max Dist",  ROW_FLOAT, false, &g_apex.trig_max_dist_m,    10.0f,300.0f,10.0f,0,0,0,nullptr,0,"%.0fm",nullptr,nullptr});
            push({"Hitbox Tol (px)",   ROW_FLOAT, false, &g_apex.trig_hitbox_px,     2.0f,40.0f,1.0f,  0,0,0,nullptr,0,"%.1f",nullptr,nullptr});
            push({"Pre-Fire (ms)",     ROW_INT,   false, &g_apex.trig_delay_ms,      0,0,0, 0,250,10, nullptr,0,"%d", nullptr, nullptr});
            push({"Aimbot Recoil Comp",ROW_BOOL,  false, &g_apex.aim_rcs_enabled,    0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Aim RCS",           ROW_FLOAT, false, &g_apex.aim_rcs_pct,        0.0f,100.0f,5.0f,0,0,0, nullptr,0,"%.0f%%",nullptr,nullptr});
            push({"Standalone RCS",    ROW_BOOL,  false, &g_apex.rcs_enabled,        0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"RCS Pitch %%",      ROW_FLOAT, false, &g_apex.rcs_pitch_pct,      0.0f,100.0f,5.0f,0,0,0, nullptr,0,"%.0f%%",nullptr,nullptr});
            push({"RCS Yaw %%",        ROW_FLOAT, false, &g_apex.rcs_yaw_pct,        0.0f,100.0f,5.0f,0,0,0, nullptr,0,"%.0f%%",nullptr,nullptr});
        }
    } else if (tab == APEX_TAB_VISUALS) {
        if (col == 0) {
            *out_title = "Player ESP & Crosshair";
            push({"ESP",               ROW_BOOL,  false, &g_apex.esp_enabled,        0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Draw NPCs",         ROW_BOOL,  false, &g_apex.esp_npcs,           0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Box Style",         ROW_CYCLE, false, &g_apex.esp_box_mode,       0,0,0, 0,0,0, kBoxModes, 3, nullptr, nullptr, nullptr});
            push({"Box Fill",          ROW_BOOL,  false, &g_apex.esp_full_box,       0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Box Outline",       ROW_BOOL,  false, &g_apex.esp_outlines,       0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Skel Outline",      ROW_BOOL,  false, &g_apex.esp_skeleton_outline,0,0,0,0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Text Outline",      ROW_BOOL,  false, &g_apex.esp_text_outline,   0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Health Bar",        ROW_BOOL,  false, &g_apex.esp_health_bar,     0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Shield Bar",        ROW_BOOL,  false, &g_apex.esp_shield_bar,     0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Skeleton",          ROW_BOOL,  false, &g_apex.esp_skeleton,       0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Snaplines",         ROW_BOOL,  false, &g_apex.esp_snaplines,      0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Names",             ROW_BOOL,  false, &g_apex.esp_name_tag,       0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Distance",          ROW_BOOL,  false, &g_apex.esp_dist_tag,       0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Skip Knocked",      ROW_BOOL,  false, &g_apex.esp_ignore_knocked, 0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Teammates",         ROW_BOOL,  false, &g_apex.esp_teammates,      0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Rainbow ESP",       ROW_BOOL,  false, &g_apex.esp_rainbow,        0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Max Dist",          ROW_FLOAT, false, &g_apex.esp_max_dist_m,     25.0f,600.0f,25.0f,0,0,0,nullptr,0,"%.0fm",nullptr,nullptr});
            push({"Player Glow",       ROW_BOOL,  true,  &g_apex.glow_enabled,       0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Player Rig Chams",  ROW_BOOL,  true,  &g_apex.chams_enabled,       0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Chams Style",       ROW_CYCLE, false, &g_apex.chams_style,         0,0,0, 0,0,0, kChamsStyles, 4, nullptr, nullptr, nullptr});
            push({"Chams Thru Walls",  ROW_BOOL,  true,  &g_apex.chams_through_walls, 0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Crosshair",         ROW_CYCLE, false, &g_apex.crosshair_mode,     0,0,0, 0,0,0, kXhairModes, 5, nullptr, nullptr, nullptr});
            push({"Xhair Size",        ROW_FLOAT, false, &g_apex.crosshair_size,     3.0f,20.0f,1.0f, 0,0,0, nullptr,0,"%.0f", nullptr, nullptr});
            push({"2D Radar",          ROW_BOOL,  false, &g_apex.radar_enabled,      0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Radar Circular",    ROW_BOOL,  false, &g_apex.radar_circular,     0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Radar Show NPCs",   ROW_BOOL,  false, &g_apex.radar_show_npcs,    0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
            push({"Radar Show Loot",   ROW_BOOL,  false, &g_apex.radar_show_loot,    0,0,0, 0,0,0, nullptr, 0, nullptr, nullptr, nullptr});
        } else {
            *out_title = "ESP Preview";
        }
    } else if (tab == APEX_TAB_PLAYERS) {
        if (col == 0) {
            *out_title = "Camera & Movement";
            push({"FOV Changer",       ROW_BOOL,  true,  &g_apex.fov_changer_enabled,  0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Camera FOV",        ROW_FLOAT, false, &g_apex.fov_changer_deg,      70.0f,140.0f,2.0f,0,0,0,nullptr,0,"%.0f",nullptr,nullptr});
            push({"Thirdperson View",  ROW_BOOL,  true,  &g_apex.thirdperson_enabled,  0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"No TP During ADS",  ROW_BOOL,  false, &g_apex.thirdperson_no_ads,   0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"TP Ideal Dist",     ROW_FLOAT, false, &g_apex.thirdperson_dist,     60.0f,260.0f,10.0f,0,0,0,nullptr,0,"%.0f",nullptr,nullptr});
            push({"TP Shoulder Off",   ROW_FLOAT, false, &g_apex.thirdperson_shoulder, -40.0f,60.0f,4.0f,0,0,0,nullptr,0,"%.0f",nullptr,nullptr});
            push({"Mantle Superglide", ROW_BOOL,  true,  &g_apex.move_mantle_boost,    0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Name Spoofer",      ROW_BOOL,  true,  &g_apex.name_spoof_enabled,   0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Cycle Spoof Name",  ROW_ACTION,false, nullptr,                      0,0,0, 0,0,0, nullptr,0,nullptr,on_act_cycle_name, g_apex.name_spoof_text});
        } else {
            *out_title = "Cosmetics & Auto-Swap";
            push({"Heirloom Changer",  ROW_BOOL,  true,  &g_apex.heirloom_enabled,    0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Heirloom Model",    ROW_CYCLE, false, &g_apex.heirloom_id,         0,0,0, 0,0,0, kHeirlooms, 9, nullptr,nullptr,nullptr});
            push({"Skin Changer",      ROW_BOOL,  true,  &g_apex.skin_changer_enabled,0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Skin Index",        ROW_INT,   false, &g_apex.weapon_skin_idx,     0,0,0, 0,25,1, nullptr,0,"%d",nullptr,nullptr});
            push({"Auto Armor Swap",   ROW_BOOL,  false, &g_apex.auto_armor_swap,     0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Only When Damaged", ROW_BOOL,  false, &g_apex.auto_armor_only_dmg, 0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Min Shield Diff",   ROW_INT,   false, &g_apex.auto_armor_min_def,  0,0,0, 5,100,5, nullptr,0,"%d",nullptr,nullptr});
            push({"Auto Backpack",     ROW_BOOL,  false, &g_apex.auto_backpack_swap,  0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Spectator HUD",     ROW_BOOL,  false, &g_apex.hud_spectators,      0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"World Coords HUD",  ROW_BOOL,  false, &g_apex.hud_world_coords,    0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
        }
    } else if (tab == APEX_TAB_WORLD) {
        if (col == 0) {
            *out_title = "Loot ESP & World";
            push({"Loot ESP",          ROW_BOOL,  false, &g_apex.loot_esp_enabled,    0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Loot Max Dist",     ROW_FLOAT, false, &g_apex.loot_max_dist_m,     15.0f,300.0f,10.0f,0,0,0,nullptr,0,"%.0fm",nullptr,nullptr});
            push({"Item Glow (No LOS)",ROW_BOOL,  true,  &g_apex.loot_glow_no_los,    0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Loot Rarity Tag",   ROW_BOOL,  false, &g_apex.loot_show_rarity,    0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Loot Distance",     ROW_BOOL,  false, &g_apex.loot_show_dist,      0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Loot Text Shadow",  ROW_BOOL,  false, &g_apex.loot_outline,        0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Rampart Wall Track",ROW_BOOL,  false, &g_apex.rampart_wall_track,  0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
        } else {
            *out_title = "Telemetry & Offsets";
            push({"Local HTTP Server", ROW_BOOL,  false, &g_apex.http_server_enabled, 0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Re-Probe Offsets",  ROW_ACTION,false, nullptr,                     0,0,0, 0,0,0, nullptr,0,nullptr,on_act_reprobe, g_apex_telem.offsets_verified ? "VERIFIED" : "PROBE"});
        }
    } else if (tab == APEX_TAB_FPS) {
        if (col == 0) {
            *out_title = "Performance & Frame";
            push({"FPS Unlocker",      ROW_BOOL,  false, &g_apex.fps_unlock_enabled,  0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"FPS Boost",         ROW_BOOL,  false, &g_apex.fps_boost_enabled,   0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Show Engine FPS",   ROW_BOOL,  false, &g_apex.scene_cl_showfps,    0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Watermark Pill",    ROW_BOOL,  false, &g_apex.show_watermark,      0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Live FPS Counter",  ROW_BOOL,  false, &g_apex.show_fps,            0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"Reset HUD Pos",     ROW_ACTION,false, nullptr,                     0,0,0, 0,0,0, nullptr,0,nullptr,on_act_reset_hud,"RESET"});
            push({"Overlay Toasts",    ROW_BOOL,  false, &g_apex.show_toast_popups,   0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"PS4 Notifications", ROW_BOOL,  false, &g_apex.ps4_notifications_enabled,0,0,0,0,0,0,nullptr,0,nullptr,nullptr,nullptr});
            push({"Startup Bind Pill", ROW_BOOL,  false, &g_apex.show_startup_hint,   0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
        } else {
            *out_title = "Graphics & Scene LOD";
            push({"Override Scene LOD",ROW_BOOL,  true,  &g_apex.scene_override_lod,  0,0,0, 0,0,0, nullptr,0,nullptr,nullptr,nullptr});
            push({"LOD Switch Scale",  ROW_FLOAT, false, &g_apex.scene_lod_scale,     0.1f,5.0f,0.1f,0,0,0,nullptr,0,"%.2fx",nullptr,nullptr});
            push({"r_lod Level",       ROW_INT,   false, &g_apex.scene_r_lod,         0,0,0, -1,4,1, nullptr,0,"%d",nullptr,nullptr});
            push({"Restore Scene",     ROW_ACTION,false, nullptr,                     0,0,0, 0,0,0, nullptr,0,nullptr,on_act_restore_scene,"RESET"});
        }
    } else {
        if (col == 0) {
            *out_title = "Config, Keybind & UI";
            push({"Save Config",       ROW_ACTION,false, nullptr,                    0,0,0, 0,0,0, nullptr,0,nullptr, on_act_save_cfg,  (g_cfg_feedback == CFG_MSG_SAVED) ? "SAVED!" : "SAVE"});
            push({"Load Config",       ROW_ACTION,false, nullptr,                    0,0,0, 0,0,0, nullptr,0,nullptr, on_act_load_cfg,  (g_cfg_feedback == CFG_MSG_LOADED) ? "LOADED!" : "LOAD"});
            push({"Reset Config",      ROW_ACTION,false, nullptr,                    0,0,0, 0,0,0, nullptr,0,nullptr, on_act_reset_cfg, (g_cfg_feedback == CFG_MSG_RESET) ? "RESET!" : "RESET"});
            push({"Load Config on Boot",ROW_BOOL,        false, &g_apex.auto_load_config,   0,0,0, 0,0,0, nullptr,0,nullptr, nullptr, nullptr});
            push({"Open Menu Bind",    ROW_BIND_CAPTURE, false, &g_apex.menu_bind_mask,     0,0,0, 0,0,0, nullptr,0,nullptr, on_act_bind_capture, nullptr});
            push({"Cycle Bind Preset", ROW_BIND_PRESET,  false, &g_apex.menu_bind_mask,     0,0,0, 0,0,0, nullptr,0,nullptr, on_act_bind_cycle, nullptr});
            push({"Watermark Pill",    ROW_BOOL,         false, &g_apex.show_watermark,     0,0,0, 0,0,0, nullptr,0,nullptr, nullptr, nullptr});
            push({"Menu Theme",        ROW_CYCLE, false, &g_apex.theme_id,           0,0,0, 0,0,0, kThemeNames, APEX_THEME_COUNT, nullptr, nullptr, nullptr});
            push({"Menu Layout",       ROW_CYCLE, false, &g_apex.layout_id,          0,0,0, 0,0,0, kLayoutNames, APEX_LAYOUT_COUNT, nullptr, nullptr, nullptr});
            push({"Menu Border",       ROW_BOOL,  false, &g_apex.border_enabled,     0,0,0, 0,0,0, nullptr,0,nullptr, nullptr, nullptr});
        } else {
            *out_title = "Colors (All)";
            push({"Menu Accent Col",   ROW_COLOR, false, g_apex.col_accent,          0,0,0, 0,0,0, nullptr,0,nullptr, nullptr, nullptr});
            push({"Menu Secondary Col",ROW_COLOR, false, g_apex.col_accent2,         0,0,0, 0,0,0, nullptr,0,nullptr, nullptr, nullptr});
            push({"Menu BG Color",     ROW_COLOR, false, g_apex.col_bg,              0,0,0, 0,0,0, nullptr,0,nullptr, nullptr, nullptr});
            push({"Menu Card Color",   ROW_COLOR, false, g_apex.col_card,            0,0,0, 0,0,0, nullptr,0,nullptr, nullptr, nullptr});
            push({"Menu Text Color",   ROW_COLOR, false, g_apex.col_text,            0,0,0, 0,0,0, nullptr,0,nullptr, nullptr, nullptr});
            push({"Menu Border Color", ROW_COLOR, false, g_apex.col_border,          0,0,0, 0,0,0, nullptr,0,nullptr, nullptr, nullptr});
            push({"ESP / Glow Vis",    ROW_COLOR, false, g_apex.col_glow_vis,        0,0,0, 0,0,0, nullptr,0,nullptr, nullptr, nullptr});
            push({"Glow Hidden Col",   ROW_COLOR, false, g_apex.col_glow_hid,        0,0,0, 0,0,0, nullptr,0,nullptr, nullptr, nullptr});
            push({"Glow Knocked Col",  ROW_COLOR, false, g_apex.col_glow_knock,      0,0,0, 0,0,0, nullptr,0,nullptr, nullptr, nullptr});
            push({"Chams Vis Col",     ROW_COLOR, false, g_apex.col_chams_vis,       0,0,0, 0,0,0, nullptr,0,nullptr, nullptr, nullptr});
            push({"Chams Hid Col",     ROW_COLOR, false, g_apex.col_chams_hid,       0,0,0, 0,0,0, nullptr,0,nullptr, nullptr, nullptr});
            push({"UI Font",           ROW_CYCLE, false, &g_apex.font_id,            0,0,0, 0,0,0, kFontNames, APEX_FONT_COUNT, nullptr, nullptr, nullptr});
            push({"Send Test Notify",  ROW_ACTION,false, nullptr,                    0,0,0, 0,0,0, nullptr,0,nullptr, on_act_test_notify, "TEST"});
        }
    }
    return n;
}

// ---------------------------------------------------------------------------
// VA_FN_DRAW_ROW Exact Port + Full Crosshair Click/Drag + D-Pad Interaction
// ---------------------------------------------------------------------------

static void apply_row_step(const MenuRow& r, int dir) {
    if (r.kind == ROW_BOOL) {
        int32_t* p = (int32_t*)r.ptr;
        *p = (*p != 0) ? 0 : 1;
        if (p == &g_apex.auto_load_config) apex_config_save_autoload();
        if (p == &g_apex.fps_unlock_enabled || p == &g_apex.fps_boost_enabled) {
            apex_apply_scene_and_cosmetics_now();
        }
        if (p == &g_apex.loot_esp_enabled || p == &g_apex.loot_show_rarity ||
            p == &g_apex.loot_show_dist || p == &g_apex.loot_outline || p == &g_apex.loot_glow_no_los) {
            apex_features_invalidate_loot_cache();
        }
    } else if (r.kind == ROW_FLOAT) {
        float* p = (float*)r.ptr;
        *p += (float)dir * r.fstep;
        if (*p < r.fmin) *p = r.fmin;
        if (*p > r.fmax) *p = r.fmax;
        if (p == &g_apex.loot_max_dist_m) apex_features_invalidate_loot_cache();
    } else if (r.kind == ROW_INT) {
        int32_t* p = (int32_t*)r.ptr;
        *p += dir * r.istep;
        if (*p < r.imin) *p = r.imin;
        if (*p > r.imax) *p = r.imax;
    } else if (r.kind == ROW_CYCLE) {
        int32_t* p = (int32_t*)r.ptr;
        *p = (*p + dir + r.item_count) % r.item_count;
        if (p == &g_apex.theme_id) apex_config_apply_theme_preset(*p);
    } else if (r.kind == ROW_COLOR) {
        g_picker_open     = true;
        g_picker_sel_ch   = 0;
        g_picker_drag_ch  = -1;
        g_picker_title    = r.label;
        g_picker_rgb      = (float*)r.ptr;
        g_picker_is_theme = (r.ptr == g_apex.col_accent || r.ptr == g_apex.col_accent2 ||
                             r.ptr == g_apex.col_bg || r.ptr == g_apex.col_card ||
                             r.ptr == g_apex.col_text || r.ptr == g_apex.col_border);
    } else if (r.kind == ROW_ACTION && r.on_action) {
        r.on_action();
    } else if (r.kind == ROW_BIND_CAPTURE) {
        apex_pad_begin_target_capture(sceKernelGetProcessTime(), 0);
    } else if (r.kind == ROW_AIM_BIND) {
        apex_pad_begin_target_capture(sceKernelGetProcessTime(), 1);
    } else if (r.kind == ROW_BIND_PRESET) {
        apex_pad_step_bind_preset(dir >= 0 ? 1 : -1);
    }
}

static void draw_custom_row(
    ImDrawList* dl, const MenuRow& r,
    float rx, float ry, float rw, float s,
    bool selected, bool dragging, bool editing_slider, float mx, bool act_click, bool mouse_down) {
    float rh = 24.0f * s;

    // 1. Selected / Hovered highlight strip + 3px accent left bar (flat single quad to preserve VGUI batch budget)
    if (selected) {
        ImU32 bar_col = editing_slider ? g_apex_colors.accent2 : g_apex_colors.accent;
        dl->AddRectFilled(ImVec2(rx, ry), ImVec2(rx + rw, ry + rh), abgr_with_alpha(bar_col, editing_slider ? 0x3A : 0x29));
        dl->AddRectFilled(ImVec2(rx + 1.0f, ry + 4.0f * s), ImVec2(rx + 4.0f * s, ry + 20.0f * s), bar_col);
    }

    // 2. Label text + optional RISKY pill badge
    float tx = rx + 8.0f * s;
    float ty = ry + 4.0f * s;
    ImU32 label_col = selected ? (editing_slider ? g_apex_colors.accent2 : g_apex_colors.accent) : g_apex_colors.text;
    ui_draw_text(dl, tx, ty, label_col, r.label);

    if (r.risky) {
        float tw = ui_calc_text_size(r.label).x;
        float bx0 = tx + tw + 6.0f * s;
        float by0 = ry + 4.0f * s;
        float bx1 = bx0 + ui_calc_text_size("RISKY").x + 10.0f * s;
        float by1 = by0 + 16.0f * s;
        draw_ui_rect_filled(dl, bx0, by0, bx1, by1, IM_COL32(255, 56, 72, 238), 6.0f * s);
        ui_draw_text(dl, bx0 + 5.0f * s, by0 + 1.0f * s, IM_COL32(255, 255, 255, 255), "RISKY");
    }

    // 3. Right-aligned interactive widget
    float pad_r = 6.0f * s;
    if (r.kind == ROW_BOOL) {
        int32_t on = (*(int32_t*)r.ptr != 0) ? 1 : 0;
        float sw_w = 34.0f * s, sw_h = 16.0f * s;
        float x1 = rx + rw - pad_r;
        float x0 = x1 - sw_w;
        float y0 = ry + 4.0f * s;
        float y1 = y0 + sw_h;
        draw_ui_rect_filled(dl, x0, y0, x1, y1, on ? g_apex_colors.accent2 : IM_COL32(32, 36, 46, 255), 8.0f * s);
        if (!on) {
            draw_rect_outline(dl, x0, y0, x1, y1, IM_COL32(66, 72, 88, 255), 1.0f, 0.0f, true);
        }
        float m = 2.0f * s;
        float knob = 12.0f * s;
        float kx0 = on ? (x1 - m - knob) : (x0 + m);
        draw_ui_rect_filled(dl, kx0, y0 + m, kx0 + knob, y1 - m,
                            on ? IM_COL32(255, 255, 255, 255) : IM_COL32(148, 154, 170, 255), 6.0f * s);
        if (act_click && selected) apply_row_step(r, 1);
    } else if (r.kind == ROW_FLOAT || r.kind == ROW_INT) {
        float val_space = 52.0f * s;
        float bar_w = 70.0f * s;
        float bx1 = rx + rw - val_space;
        float bx0 = bx1 - bar_w;
        float by0 = ry + 10.0f * s;
        float by1 = by0 + 5.0f * s;
        float t = 0.0f;
        char num_buf[24];
        char vbuf[32];
        if (r.kind == ROW_FLOAT) {
            float* p = (float*)r.ptr;
            if (dragging && mouse_down && r.fmax > r.fmin) {
                float u = (mx - bx0) / bar_w;
                if (u < 0.0f) u = 0.0f;
                if (u > 1.0f) u = 1.0f;
                *p = r.fmin + u * (r.fmax - r.fmin);
                if (p == &g_apex.loot_max_dist_m) apex_features_invalidate_loot_cache();
            }
            t = (r.fmax > r.fmin) ? ((*p - r.fmin) / (r.fmax - r.fmin)) : 0.0f;
            snprintf(num_buf, sizeof(num_buf), r.fmt ? r.fmt : "%.1f", *p);
        } else {
            int32_t* p = (int32_t*)r.ptr;
            if (dragging && mouse_down && r.imax > r.imin) {
                float u = (mx - bx0) / bar_w;
                if (u < 0.0f) u = 0.0f;
                if (u > 1.0f) u = 1.0f;
                *p = r.imin + (int32_t)(u * (float)(r.imax - r.imin) + 0.5f);
            }
            t = (r.imax > r.imin) ? ((float)(*p - r.imin) / (float)(r.imax - r.imin)) : 0.0f;
            snprintf(num_buf, sizeof(num_buf), r.fmt ? r.fmt : "%d", (int)*p);
        }
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        float fill_x = bx0 + bar_w * t;
        draw_ui_rect_filled(dl, bx0, by0, bx1, by1, IM_COL32(39, 43, 54, 255), 2.5f * s);
        if (fill_x > bx0 + 1.0f) {
            draw_ui_rect_filled(dl, bx0, by0, fill_x, by1,
                                editing_slider ? g_apex_colors.accent2 : g_apex_colors.accent,
                                2.5f * s);
        }
        draw_ui_rect_filled(dl, fill_x - 3.5f * s, by0 - 3.5f * s, fill_x + 3.5f * s, by1 + 3.5f * s,
                            editing_slider ? g_apex_colors.accent2 : g_apex_colors.text, 3.5f * s);
        if (editing_slider) {
            snprintf(vbuf, sizeof(vbuf), "<%s>", num_buf);
        } else {
            snprintf(vbuf, sizeof(vbuf), "%s", num_buf);
        }
        ui_draw_text(dl, bx1 + 6.0f * s, ty, editing_slider ? g_apex_colors.accent2 : g_apex_colors.text, vbuf);
    } else if (r.kind == ROW_CYCLE) {
        int32_t idx = *(int32_t*)r.ptr;
        if (idx < 0 || idx >= r.item_count) idx = 0;
        char cbuf[64];
        snprintf(cbuf, sizeof(cbuf), "< %s >", r.items[idx]);
        float cw = ui_calc_text_size(cbuf).x;
        float cx0 = rx + rw - pad_r - cw;
        ui_draw_text(dl, cx0, ty, g_apex_colors.accent2, cbuf);
        if (act_click && selected) {
            int dir = (g_mouse_active && mx < (cx0 + cw * 0.5f)) ? -1 : 1;
            apply_row_step(r, dir);
        }
    } else if (r.kind == ROW_COLOR) {
        const float* fc = (const float*)r.ptr;
        float sw_w = 26.0f * s, sw_h = 16.0f * s;
        float x1 = rx + rw - pad_r;
        float x0 = x1 - sw_w;
        float y0 = ry + 4.0f * s;
        float y1 = y0 + sw_h;
        draw_ui_rect_filled(dl, x0, y0, x1, y1, float_rgb_to_abgr(fc), 4.5f * s);
        draw_rect_outline(dl, x0, y0, x1, y1, g_apex_colors.border, 1.0f, 4.5f * s, false);
        if (act_click && selected) apply_row_step(r, 1);
    } else if (r.kind == ROW_ACTION) {
        const char* tag = (r.action_tag && r.action_tag[0]) ? r.action_tag : "RUN";
        float tw = ui_calc_text_size(tag).x;
        float bw = tw + 14.0f * s;
        float x1 = rx + rw - pad_r;
        float x0 = x1 - bw;
        float y0 = ry + 3.0f * s;
        float y1 = y0 + 18.0f * s;
        draw_ui_rect_filled(dl, x0, y0, x1, y1, abgr_with_alpha(g_apex_colors.accent2, 0x38), 5.0f * s);
        draw_rect_outline(dl, x0, y0, x1, y1, g_apex_colors.accent2, 1.0f, 5.0f * s, false);
        ui_draw_text(dl, x0 + 7.0f * s, y0 + 1.0f * s, g_apex_colors.text, tag);
        if (act_click && selected) apply_row_step(r, 1);
    } else if (r.kind == ROW_BIND_CAPTURE || r.kind == ROW_BIND_PRESET || r.kind == ROW_AIM_BIND) {
        uint64_t now_us = sceKernelGetProcessTime();
        int cap_target = (r.kind == ROW_AIM_BIND) ? 1 : 0;
        int cap_st = (r.kind == ROW_BIND_PRESET) ? 0 : apex_pad_capture_target_state(now_us, cap_target);
        uint32_t mask_to_show = (r.kind == ROW_AIM_BIND) ? g_apex.aim_bind_mask : g_apex.menu_bind_mask;
        float x1 = rx + rw - pad_r;
        float icon_cy = ry + 12.0f * s;
        if (cap_st > 0) {
            const char* msg = (cap_st == 3) ? "HOLD 2ND / REL" : "PRESS BTN...";
            float tw = ui_calc_text_size(msg).x;
            float bx0 = x1 - tw - 12.0f * s;
            dl->AddRectFilled(ImVec2(bx0, ry + 3.0f * s), ImVec2(x1, ry + 21.0f * s), abgr_with_alpha(g_apex_colors.accent, 0x48));
            ui_draw_text(dl, bx0 + 6.0f * s, ry + 4.0f * s, g_apex_colors.accent, msg);
        } else {
            uint32_t a = 0, b = 0;
            int cnt = apex_pad_split_combo(mask_to_show, &a, &b);
            float wa = (cnt >= 1) ? apex_ui_ps_icon_width(s, a) : 18.0f * s;
            float wb = (cnt >= 2) ? apex_ui_ps_icon_width(s, b) : 0.0f;
            float plus_w = (cnt >= 2) ? (ui_calc_text_size("+").x + 6.0f * s) : 0.0f;
            float arr_w  = (r.kind == ROW_BIND_PRESET) ? (ui_calc_text_size("<").x + 5.0f * s) : 0.0f;
            float inner_w = arr_w * 2.0f + wa + (cnt >= 2 ? (plus_w + wb) : 0.0f);
            float bx0 = x1 - inner_w - 10.0f * s;
            dl->AddRectFilled(ImVec2(bx0, ry + 2.0f * s), ImVec2(x1, ry + 22.0f * s),
                              abgr_with_alpha(selected ? g_apex_colors.accent2 : IM_COL32(36, 40, 52, 255), selected ? 0x38 : 0xD8));
            float cx = bx0 + 5.0f * s;
            if (r.kind == ROW_BIND_PRESET) {
                ui_draw_text(dl, cx, ty, g_apex_colors.accent2, "<");
                cx += arr_w;
            }
            if (cnt >= 1) {
                draw_ps_button_icon(dl, cx + wa * 0.5f, icon_cy, s, a);
                cx += wa;
                if (cnt >= 2) {
                    ui_draw_text(dl, cx + 3.0f * s, ty, g_apex_colors.accent, "+");
                    cx += plus_w;
                    draw_ps_button_icon(dl, cx + wb * 0.5f, icon_cy, s, b);
                    cx += wb;
                }
            }
            if (r.kind == ROW_BIND_PRESET) {
                ui_draw_text(dl, x1 - arr_w, ty, g_apex_colors.accent2, ">");
            }
            if (act_click && selected) {
                if (r.kind == ROW_BIND_PRESET) {
                    int dir = (g_mouse_active && mx < (bx0 + (x1 - bx0) * 0.5f)) ? -1 : 1;
                    apply_row_step(r, dir);
                } else {
                    apply_row_step(r, 1);
                }
            }
        }
    }
}

static void draw_color_picker_popup(
    ImDrawList* dl, float cx, float cy, float s,
    float mx, float my, bool mouse_down, bool mouse_just_clicked,
    uint32_t rising, uint32_t dpad_trig) {
    if (!g_picker_open || !g_picker_rgb) return;
    float pw = 280.0f * s, ph = 186.0f * s;
    float x0 = cx - pw * 0.5f, y0 = cy - ph * 0.5f;
    float x1 = x0 + pw, y1 = y0 + ph;

    // D-Pad + L1/R1 RGB Picker Navigation (VA_CAVE_PICKER_INPUT)
    if (dpad_trig & APX_PAD_UP)   g_picker_sel_ch = (g_picker_sel_ch + 2) % 3;
    if (dpad_trig & APX_PAD_DOWN) g_picker_sel_ch = (g_picker_sel_ch + 1) % 3;
    int delta255 = 0;
    if (dpad_trig & APX_PAD_LEFT)  delta255 -= 5;
    if (dpad_trig & APX_PAD_RIGHT) delta255 += 5;
    if (rising & APX_PAD_L1)       delta255 -= 25;
    if (rising & APX_PAD_R1)       delta255 += 25;
    if (delta255 != 0) {
        int val = (int)(g_picker_rgb[g_picker_sel_ch] * 255.0f + 0.5f) + delta255;
        if (val < 0) val = 0;
        if (val > 255) val = 255;
        g_picker_rgb[g_picker_sel_ch] = (float)val / 255.0f;
        if (g_picker_is_theme) apex_config_apply_colors();
    }

    apex_ui_flush_text(dl);
    draw_ui_rect_filled(dl, x0, y0, x1, y1, IM_COL32(20, 22, 30, 250), 10.0f * s);
    draw_rect_outline(dl, x0, y0, x1, y1, g_apex_colors.accent, 1.5f, 10.0f * s, false);
    ui_draw_text(dl, x0 + 14.0f * s, y0 + 12.0f * s, g_apex_colors.accent, g_picker_title);
    draw_ui_rect_filled(dl, x1 - 44.0f * s, y0 + 10.0f * s, x1 - 14.0f * s, y0 + 28.0f * s, float_rgb_to_abgr(g_picker_rgb), 4.5f * s);

    static const char* const kChNames[3] = { "R", "G", "B" };
    static const ImU32 kChCols[3] = { IM_COL32(255, 72, 92, 255), IM_COL32(72, 232, 132, 255), IM_COL32(72, 168, 255, 255) };

    if (!mouse_down) g_picker_drag_ch = -1;
    for (int ch = 0; ch < 3; ++ch) {
        float ry = y0 + 46.0f * s + (float)ch * 32.0f * s;
        float bx0 = x0 + 36.0f * s;
        float bw  = pw - 86.0f * s;
        float bx1 = bx0 + bw;
        bool  ch_sel = (g_picker_sel_ch == ch);
        if (ch_sel) {
            draw_ui_rect_filled(dl, x0 + 6.0f * s, ry - 2.0f * s, x1 - 6.0f * s, ry + 22.0f * s,
                                abgr_with_alpha(g_apex_colors.accent, 0x22), 5.0f * s);
            draw_ui_rect_filled(dl, x0 + 6.0f * s, ry + 1.0f * s, x0 + 9.0f * s, ry + 19.0f * s, g_apex_colors.accent, 1.5f * s);
        }
        ui_draw_text(dl, x0 + 14.0f * s, ry + 2.0f * s, ch_sel ? g_apex_colors.accent : g_apex_colors.text, kChNames[ch]);
        draw_ui_rect_filled(dl, bx0, ry + 6.0f * s, bx1, ry + 14.0f * s, IM_COL32(39, 43, 54, 255), 3.0f * s);
        if (mouse_just_clicked && point_in_rect(mx, my, bx0 - 8.0f, ry, bx1 + 8.0f, ry + 24.0f * s)) {
            g_picker_drag_ch = ch;
            g_picker_sel_ch  = ch;
        }
        if (g_picker_drag_ch == ch && mouse_down) {
            float u = (mx - bx0) / bw;
            if (u < 0.0f) u = 0.0f;
            if (u > 1.0f) u = 1.0f;
            g_picker_rgb[ch] = u;
            if (g_picker_is_theme) apex_config_apply_colors();
        }
        float fx = bx0 + bw * g_picker_rgb[ch];
        draw_ui_rect_filled(dl, bx0, ry + 6.0f * s, fx, ry + 14.0f * s, kChCols[ch], 3.0f * s);
        draw_ui_rect_filled(dl, fx - 3.5f * s, ry + 3.0f * s, fx + 3.5f * s, ry + 17.0f * s, g_apex_colors.text, 3.0f * s);
        char vbuf[16];
        snprintf(vbuf, sizeof(vbuf), "%d", (int)(g_picker_rgb[ch] * 255.0f + 0.5f));
        ui_draw_text(dl, bx1 + 8.0f * s, ry + 2.0f * s, g_apex_colors.text, vbuf);
    }

    float dx0 = x0 + 80.0f * s, dy0 = y1 - 36.0f * s, dx1 = x1 - 80.0f * s, dy1 = y1 - 12.0f * s;
    bool hover_done = g_mouse_active && point_in_rect(mx, my, dx0, dy0, dx1, dy1);
    draw_ui_rect_filled(dl, dx0, dy0, dx1, dy1, hover_done ? g_apex_colors.accent : abgr_with_alpha(g_apex_colors.accent, 0x44), 6.0f * s);
    ImVec2 dts = ui_calc_text_size("Done");
    ui_draw_text(dl, (dx0 + dx1 - dts.x) * 0.5f, dy0 + 3.0f * s, g_apex_colors.text, "Done");
    bool close_pad = ((rising & APX_PAD_CIRCLE) != 0) || (!g_mouse_active && ((rising & APX_PAD_CROSS) != 0));
    if (close_pad || (mouse_just_clicked && (hover_done || !point_in_rect(mx, my, x0, y0, x1, y1)))) {
        g_picker_open    = false;
        g_picker_drag_ch = -1;
    }
}

// ---------------------------------------------------------------------------
// Main Menu Render Entry (VA_CAVE_PC_MENU Pixel-Matched + D-Pad & Crosshair)
// ---------------------------------------------------------------------------

extern "C" void apex_menu_render_frame(uint64_t now_us) {
    if (!apex_bridge_is_ready()) return;

    uint32_t held   = apex_pad_get_held_mask();
    uint32_t rising = held & ~g_prev_ui_held;
    g_prev_ui_held  = held;

    if (!g_apex.menu_open) {
        g_win_dragging  = false;
        g_hud_drag_kind = 0;
        g_drag_row_col  = -1;
        g_drag_row_idx  = -1;
        g_picker_open   = false;
        g_slider_edit   = false;
        g_dpad_rep_btn  = 0;
        draw_startup_bind_banner(now_us);
        draw_watermark_pill(now_us, 0.0f, 0.0f, false, false, nullptr);
        draw_engine_fps_hud(0.0f, 0.0f, false, false, nullptr);
        draw_overlay_toasts(now_us);
        return;
    }

    // D-Pad auto-repeat (320ms initial delay, 85ms hold repeat)
    const uint32_t kDpadMask = APX_PAD_UP | APX_PAD_DOWN | APX_PAD_LEFT | APX_PAD_RIGHT;
    uint32_t dpad_trig = rising & kDpadMask;
    if (dpad_trig != 0u) {
        g_dpad_rep_btn     = dpad_trig;
        g_dpad_rep_next_us = now_us + 320000ULL;
    } else if (g_dpad_rep_btn != 0u && (held & g_dpad_rep_btn) == g_dpad_rep_btn) {
        if (now_us >= g_dpad_rep_next_us) {
            dpad_trig          = g_dpad_rep_btn;
            g_dpad_rep_next_us = now_us + 85000ULL;
        }
    } else {
        g_dpad_rep_btn = 0u;
    }

    // Arbitration between Left-Stick Mouse Cursor and D-Pad:
    // Moving stick activates mouse cursor; pressing D-Pad returns control cleanly to D-Pad
    uint32_t cseq = apex_pad_cursor_move_seq();
    if (cseq != g_last_cursor_seq || g_win_dragging || g_hud_drag_kind != 0 || g_drag_row_col >= 0 || g_picker_drag_ch >= 0) {
        g_last_cursor_seq = cseq;
        g_mouse_active    = true;
        g_slider_edit     = false;
    }
    if (dpad_trig != 0u) {
        g_mouse_active = false;
    }

    bool mouse_down         = g_mouse_active && ((held & (APX_PAD_CROSS | APX_PAD_R2)) != 0);
    bool mouse_just_clicked = g_mouse_active && ((rising & (APX_PAD_CROSS | APX_PAD_R2)) != 0);
    if (!mouse_down) {
        g_win_dragging  = false;
        g_hud_drag_kind = 0;
        g_drag_row_col  = -1;
        g_drag_row_idx  = -1;
    }

    bool capturing_bind = (apex_pad_is_capturing_bind(now_us) != 0);

    // L1 / R1 Tab Switching (VA_CAVE_L1R1_6), disabled during keybind capture, Color Picker, or bind combo
    uint32_t bind = g_apex.menu_bind_mask & APX_PAD_ALLOWED_MASK;
    if (bind == 0u) bind = APX_PAD_L1 | APX_PAD_R1;
    if (!capturing_bind && !g_picker_open && (held & bind) != bind && (held & (APX_PAD_L1 | APX_PAD_R1)) != (APX_PAD_L1 | APX_PAD_R1)) {
        if (rising & APX_PAD_L1) {
            g_apex.active_tab = (g_apex.active_tab + APEX_TAB_COUNT - 1) % APEX_TAB_COUNT;
        }
        if (rising & APX_PAD_R1) {
            g_apex.active_tab = (g_apex.active_tab + 1) % APEX_TAB_COUNT;
        }
    }

    if (g_apex.active_tab < 0 || g_apex.active_tab >= APEX_TAB_COUNT) {
        g_apex.active_tab = 0;
    }
    if (g_apex.active_tab != g_last_tab) {
        g_last_tab      = g_apex.active_tab;
        g_sel_col       = 0;
        g_sel_row       = 0;
        g_left_scroll   = 0;
        g_right_scroll  = 0;
        g_drag_row_col  = -1;
        g_drag_row_idx  = -1;
        g_slider_edit   = false;
    }

    float s = apex_bridge_dpi_scale();
    float win_w = 660.0f * s;
    if (g_apex.layout_id == APEX_LAYOUT_COMPACT) win_w = 600.0f * s;
    else if (g_apex.layout_id == APEX_LAYOUT_WIDE) win_w = 740.0f * s;
    float win_h = 446.0f * s;

    if (g_win_x < 0.0f || g_win_y < 0.0f) {
        g_win_x = (g_apex_screen_w - win_w) * 0.5f;
        g_win_y = (g_apex_screen_h - win_h) * 0.5f;
    }

    float mx = apex_pad_cursor_x();
    float my = apex_pad_cursor_y();
    bool  click_consumed = false;

    // Handle draggable Watermark & FPS HUD first if clicking on their bounds
    if (mouse_just_clicked && !g_picker_open && g_hud_drag_kind == 0) {
        // Check HUD hit boxes before window header drag
        if (g_apex.scene_cl_showfps) {
            float fps = (g_smoothed_fps > 1.0f) ? g_smoothed_fps : 60.0f;
            char fbuf[48];
            snprintf(fbuf, sizeof(fbuf), "%d FPS  (%.1f ms)", (int)(fps + 0.5f), 1000.0f / fps);
            ImVec2 ts = ui_calc_text_size(fbuf);
            float bw = ts.x + 24.0f * s, bh = ts.y + 12.0f * s;
            float fx = (g_apex.fps_hud_x >= 2.0f) ? g_apex.fps_hud_x : (14.0f * s);
            float fy = (g_apex.fps_hud_y >= 2.0f) ? g_apex.fps_hud_y : (14.0f * s);
            if (point_in_rect(mx, my, fx, fy, fx + bw, fy + bh)) {
                g_hud_drag_kind = 2;
                g_hud_drag_ox   = mx - fx;
                g_hud_drag_oy   = my - fy;
                click_consumed  = true;
            }
        }
        if (!click_consumed && g_apex.show_watermark) {
            char tail[64];
            if (g_apex_telem.spectated && g_apex.hud_spectators) snprintf(tail, sizeof(tail), " | %d FPS | SPEC: %d", (int)(g_smoothed_fps + 0.5f), g_apex_telem.spectator_count);
            else if (g_apex.show_fps) snprintf(tail, sizeof(tail), " | %d FPS | %s", (int)(g_smoothed_fps + 0.5f), APEX_VERSION_STR);
            else snprintf(tail, sizeof(tail), " | Apex | %s", APEX_VERSION_STR);
            float pw = ui_calc_text_size(APEX_BRAND_LEFT).x + ui_calc_text_size(APEX_BRAND_RIGHT).x + ui_calc_text_size(tail).x + 36.0f * s;
            float ph = ui_calc_text_size(APEX_BRAND_LEFT).y + 14.0f * s;
            float wx = (g_apex.watermark_x >= 2.0f) ? g_apex.watermark_x : ((g_apex_screen_w - pw) * 0.5f);
            float wy = (g_apex.watermark_y >= 2.0f) ? g_apex.watermark_y : (12.0f * s);
            if (point_in_rect(mx, my, wx, wy, wx + pw, wy + ph)) {
                g_hud_drag_kind = 1;
                g_hud_drag_ox   = mx - wx;
                g_hud_drag_oy   = my - wy;
                click_consumed  = true;
            }
        }
    }

    // Drag window by top brand header strip (left of tabs)
    if (mouse_just_clicked && !click_consumed && !g_picker_open &&
        point_in_rect(mx, my, g_win_x, g_win_y, g_win_x + 128.0f * s, g_win_y + 46.0f * s)) {
        g_win_dragging = true;
        g_win_drag_ox = mx - g_win_x;
        g_win_drag_oy = my - g_win_y;
        click_consumed = true;
    }
    if (g_win_dragging && mouse_down) {
        g_win_x = mx - g_win_drag_ox;
        g_win_y = my - g_win_drag_oy;
    }
    if (g_win_x < 4.0f) g_win_x = 4.0f;
    if (g_win_y < 4.0f) g_win_y = 4.0f;
    if (g_win_x + win_w > g_apex_screen_w - 4.0f) g_win_x = g_apex_screen_w - win_w - 4.0f;
    if (g_win_y + win_h > g_apex_screen_h - 4.0f) g_win_y = g_apex_screen_h - win_h - 4.0f;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    if (!dl) return;
    float wr = 12.0f * s;
    float cr = 8.0f * s;

    // 1. Main Window Dark Grey Backdrop + Optional Border (VA_CAVE_PC_MENU)
    ImU32 bg_col = g_apex_colors.bg;
    if ((bg_col >> 24) < 0xD8u) {
        bg_col = (bg_col & 0x00FFFFFFu) | 0xEF000000u;
    }
    draw_ui_rect_filled(dl, g_win_x, g_win_y, g_win_x + win_w, g_win_y + win_h, bg_col, wr);
    if (g_apex.border_enabled) {
        draw_rect_outline(dl, g_win_x, g_win_y, g_win_x + win_w, g_win_y + win_h, g_apex_colors.border, 1.5f, wr, false);
    }

    // 2. Top-Left Two-Color Brand: #Get (Hot Pink) + Smackd (Electric Blue)
    float w_left = ui_calc_text_size(APEX_BRAND_LEFT).x;
    ui_draw_text(dl, g_win_x + 18.0f * s, g_win_y + 13.0f * s, g_apex_colors.accent, APEX_BRAND_LEFT);
    ui_draw_text(dl, g_win_x + 18.0f * s + w_left, g_win_y + 13.0f * s, g_apex_colors.accent2, APEX_BRAND_RIGHT);

    // 3. Six Tabs (Combat / Visuals / Players / World / FPS / Settings) + Clickable via Crosshair
    float tab_start = g_win_x + 134.0f * s;
    float tab_avail = (g_win_x + win_w - 14.0f * s) - tab_start;
    float tab_step  = tab_avail / (float)APEX_TAB_COUNT;
    float tab_w     = tab_step - 4.0f * s;
    for (int t = 0; t < APEX_TAB_COUNT; ++t) {
        float tx0 = tab_start + (float)t * tab_step;
        float ty0 = g_win_y + 8.0f * s;
        float tx1 = tx0 + tab_w;
        float ty1 = ty0 + 28.0f * s;
        bool hover_tab = g_mouse_active && !g_picker_open && g_hud_drag_kind == 0 && point_in_rect(mx, my, tx0, ty0, tx1, ty1);
        if (hover_tab && mouse_just_clicked && !click_consumed) {
            click_consumed = true;
            if (g_apex.active_tab != t) {
                g_apex.active_tab = t;
                g_last_tab        = t;
                g_sel_col         = 0;
                g_sel_row         = 0;
                g_left_scroll     = 0;
                g_right_scroll    = 0;
                g_drag_row_col    = -1;
                g_drag_row_idx    = -1;
                g_slider_edit     = false;
            }
        }
        bool active = (g_apex.active_tab == t);
        if (active) {
            draw_ui_rect_filled(dl, tx0, ty0, tx1, ty1, abgr_with_alpha(g_apex_colors.accent, 0x26), 6.0f * s);
            draw_ui_rect_filled(dl, tx0, g_win_y + 44.0f * s, tx1, g_win_y + 46.0f * s, g_apex_colors.accent, 1.0f);
        } else if (hover_tab) {
            draw_ui_rect_filled(dl, tx0, ty0, tx1, ty1, abgr_with_alpha(g_apex_colors.accent, 0x16), 6.0f * s);
        }
        ImU32 tcol = (active || hover_tab) ? g_apex_colors.accent : g_apex_colors.tab_dim;
        ImVec2 tts = ui_calc_text_size(kTabNames[t]);
        ui_draw_text(dl, (tx0 + tx1 - tts.x) * 0.5f, g_win_y + 14.0f * s, tcol, kTabNames[t]);
    }

    // 4. Full-Width 2px Electric Blue Horizontal Splitter Bar
    dl->AddRectFilled(ImVec2(g_win_x + 14.0f * s, g_win_y + 46.0f * s),
                      ImVec2(g_win_x + win_w - 14.0f * s, g_win_y + 48.0f * s), g_apex_colors.accent2);

    // 5. Two Dark Grey Cards (Left & Right)
    float card_w  = (win_w - 38.0f * s) * 0.5f;
    float card_y0 = g_win_y + 58.0f * s;
    float card_y1 = g_win_y + win_h - 14.0f * s;
    float lc_x0   = g_win_x + 14.0f * s;
    float lc_x1   = lc_x0 + card_w;
    float rc_x0   = lc_x1 + 10.0f * s;
    float rc_x1   = rc_x0 + card_w;

    draw_ui_rect_filled(dl, lc_x0, card_y0, lc_x1, card_y1, g_apex_colors.card, cr);
    draw_ui_rect_filled(dl, rc_x0, card_y0, rc_x1, card_y1, g_apex_colors.card, cr);
    if (g_apex.border_enabled) {
        draw_rect_outline(dl, lc_x0, card_y0, lc_x1, card_y1, g_apex_colors.border, 1.0f, cr, false);
        draw_rect_outline(dl, rc_x0, card_y0, rc_x1, card_y1, g_apex_colors.border, 1.0f, cr, false);
    }

    MenuRow left_rows[24];
    MenuRow right_rows[24];
    const char* left_title  = "Controls";
    const char* right_title = "Options";
    int n_left  = build_tab_rows(g_apex.active_tab, 0, left_rows, 24, &left_title);
    int n_right = build_tab_rows(g_apex.active_tab, 1, right_rows, 24, &right_title);

    // Section headers + 1.5px Electric Blue underline
    ui_draw_text(dl, lc_x0 + 12.0f * s, card_y0 + 10.0f * s, g_apex_colors.text, left_title);
    dl->AddRectFilled(ImVec2(lc_x0 + 12.0f * s, card_y0 + 29.0f * s), ImVec2(lc_x1 - 12.0f * s, card_y0 + 30.5f * s), g_apex_colors.accent2);

    ui_draw_text(dl, rc_x0 + 12.0f * s, card_y0 + 10.0f * s, g_apex_colors.text, right_title);
    dl->AddRectFilled(ImVec2(rc_x0 + 12.0f * s, card_y0 + 29.0f * s), ImVec2(rc_x1 - 12.0f * s, card_y0 + 30.5f * s), g_apex_colors.accent2);

    float row_step = 32.0f * s;
    float row_top  = card_y0 + 38.0f * s;
    int   vis_cap  = (int)((card_y1 - row_top - 8.0f * s) / row_step);
    if (vis_cap < 8) vis_cap = 8;
    if (vis_cap > 10) vis_cap = 10;

    // D-Pad navigation + Left/Right Section Switch + Cross/Square/L2/R2 + Circle close (paused during bind capture)
    if (!g_picker_open && !capturing_bind) {
        if (g_sel_col == 1 && n_right <= 0) g_sel_col = 0;
        int cur_max = (g_sel_col == 0) ? n_left : n_right;
        if (cur_max <= 0) { g_sel_col = 0; cur_max = n_left; }
        if (g_sel_row >= cur_max) g_sel_row = cur_max > 0 ? cur_max - 1 : 0;
        if (g_sel_row < 0) g_sel_row = 0;

        const MenuRow* cur_arr = (g_sel_col == 0) ? left_rows : right_rows;
        bool cur_is_num = (cur_max > 0 && (cur_arr[g_sel_row].kind == ROW_FLOAT || cur_arr[g_sel_row].kind == ROW_INT));
        if (!cur_is_num) g_slider_edit = false;

        if (g_slider_edit && cur_is_num) {
            if (dpad_trig & APX_PAD_LEFT)  apply_row_step(cur_arr[g_sel_row], -1);
            if (dpad_trig & APX_PAD_RIGHT) apply_row_step(cur_arr[g_sel_row], 1);
            if ((rising & (APX_PAD_CROSS | APX_PAD_CIRCLE | APX_PAD_SQUARE)) != 0u) {
                g_slider_edit = false;
            } else if (dpad_trig & (APX_PAD_UP | APX_PAD_DOWN)) {
                g_slider_edit = false;
                if (dpad_trig & APX_PAD_UP)   g_sel_row = (g_sel_row - 1 + cur_max) % cur_max;
                if (dpad_trig & APX_PAD_DOWN) g_sel_row = (g_sel_row + 1) % cur_max;
            }
        } else {
            if (dpad_trig & APX_PAD_UP) {
                if (cur_max > 0) g_sel_row = (g_sel_row - 1 + cur_max) % cur_max;
            }
            if (dpad_trig & APX_PAD_DOWN) {
                if (cur_max > 0) g_sel_row = (g_sel_row + 1) % cur_max;
            }
            // D-Pad Left / Right switches cleanly between Left Card and Right Card sections!
            if ((dpad_trig & APX_PAD_LEFT) && g_sel_col == 1 && n_left > 0) {
                g_sel_col = 0;
                if (g_sel_row >= n_left) g_sel_row = n_left - 1;
            }
            if ((dpad_trig & APX_PAD_RIGHT) && g_sel_col == 0 && n_right > 0) {
                g_sel_col = 1;
                if (g_sel_row >= n_right) g_sel_row = n_right - 1;
            }

            // Update pointer after D-Pad moves
            cur_max = (g_sel_col == 0) ? n_left : n_right;
            cur_arr = (g_sel_col == 0) ? left_rows : right_rows;
            if (!g_mouse_active && cur_max > 0) {
                const MenuRow& sel_r = cur_arr[g_sel_row];
                if ((rising & APX_PAD_CROSS) && (held & bind) != bind) {
                    if (sel_r.kind == ROW_FLOAT || sel_r.kind == ROW_INT) {
                        g_slider_edit = true;
                    } else {
                        apply_row_step(sel_r, 1);
                    }
                }
                if ((rising & APX_PAD_SQUARE) && (held & bind) != bind) {
                    apply_row_step(sel_r, 1);
                }
                if ((held & bind) != bind) {
                    if (rising & APX_PAD_L2) apply_row_step(sel_r, -1);
                    if (rising & APX_PAD_R2) apply_row_step(sel_r, 1);
                }
            }

            if ((rising & APX_PAD_CIRCLE) && (held & bind) != bind) {
                g_apex.menu_open = 0;
                apex_pad_notify_menu_closed(now_us);
            }
        }
    }

    // Card row renderer: mouse hover steers selection ONLY while g_mouse_active is true
    auto process_card_rows = [&](int col_idx, float cx0, float cx1, MenuRow* rows, int cnt, int32_t& scroll) {
        if (cnt <= vis_cap) scroll = 0;
        else {
            if (g_sel_col == col_idx) {
                if (g_sel_row < scroll) scroll = g_sel_row;
                if (g_sel_row >= scroll + vis_cap) scroll = g_sel_row - vis_cap + 1;
            }
            if (scroll < 0) scroll = 0;
            if (scroll > cnt - vis_cap) scroll = cnt - vis_cap;
        }

        float row_x = cx0 + 8.0f * s;
        float row_w = (cx1 - cx0) - 16.0f * s;
        float slider_x0 = row_x + row_w - 46.0f * s - 76.0f * s - 10.0f * s;
        int drawn = 0;
        for (int i = scroll; i < cnt && drawn < vis_cap; ++i, ++drawn) {
            float ry = row_top + (float)drawn * row_step;
            bool hover = g_mouse_active && !g_picker_open && !g_win_dragging && g_hud_drag_kind == 0 &&
                         point_in_rect(mx, my, row_x, ry, row_x + row_w, ry + row_step - 1.0f);
            if (hover) {
                g_sel_col = col_idx;
                g_sel_row = i;
                if (mouse_just_clicked && !click_consumed) {
                    if ((rows[i].kind != ROW_FLOAT && rows[i].kind != ROW_INT) || mx >= slider_x0) {
                        g_drag_row_col = col_idx;
                        g_drag_row_idx = i;
                    }
                }
            }
            bool is_sel  = (g_sel_col == col_idx && g_sel_row == i);
            bool is_drag = g_mouse_active && (g_drag_row_col == col_idx && g_drag_row_idx == i);
            bool is_edit = is_sel && g_slider_edit && (rows[i].kind == ROW_FLOAT || rows[i].kind == ROW_INT);
            bool act_click = hover && mouse_just_clicked && !click_consumed;
            draw_custom_row(dl, rows[i], row_x, ry, row_w, s, is_sel, is_drag, is_edit, mx, act_click, mouse_down);
        }

        if (cnt > vis_cap) {
            float sb_x0 = cx1 - 8.0f * s, sb_x1 = cx1 - 2.0f * s;
            float sb_y0 = row_top, sb_y1 = row_top + (float)vis_cap * row_step - 4.0f * s;
            if (g_mouse_active && !g_picker_open && !g_win_dragging && g_hud_drag_kind == 0 && mouse_down &&
                point_in_rect(mx, my, sb_x0 - 8.0f * s, sb_y0, sb_x1 + 4.0f * s, sb_y1)) {
                float u = (my - sb_y0) / (sb_y1 - sb_y0);
                if (u < 0.0f) u = 0.0f;
                if (u > 1.0f) u = 1.0f;
                scroll = (int32_t)(u * (float)(cnt - vis_cap) + 0.5f);
                g_sel_col = col_idx;
                if (g_sel_row < scroll) g_sel_row = scroll;
                if (g_sel_row >= scroll + vis_cap) g_sel_row = scroll + vis_cap - 1;
            }
            dl->AddRectFilled(ImVec2(sb_x0 + 2.0f * s, sb_y0), ImVec2(sb_x1, sb_y1), IM_COL32(39, 43, 54, 180));
            float th = (sb_y1 - sb_y0) * ((float)vis_cap / (float)cnt);
            float ty0 = sb_y0 + (sb_y1 - sb_y0 - th) * ((float)scroll / (float)(cnt - vis_cap));
            dl->AddRectFilled(ImVec2(sb_x0 + 2.0f * s, ty0), ImVec2(sb_x1, ty0 + th), g_apex_colors.accent);
        }
    };

    process_card_rows(0, lc_x0, lc_x1, left_rows, n_left, g_left_scroll);

    if (g_apex.active_tab == APEX_TAB_VISUALS) {
        draw_esp_preview(dl, rc_x0 + 10.0f * s, row_top, rc_x1 - 10.0f * s, card_y1 - 10.0f * s, s);
    } else {
        process_card_rows(1, rc_x0, rc_x1, right_rows, n_right, g_right_scroll);
        if (g_apex.active_tab == APEX_TAB_WORLD) {
            float ty = row_top + (float)(n_right + 1) * row_step;
            ui_draw_text(dl, rc_x0 + 12.0f * s, ty, g_apex_colors.muted,
                         g_apex_telem.http_bound_port > 0 ? "HTTP: Listening" : "HTTP: Stopped");
            char tbuf[64];
            snprintf(tbuf, sizeof(tbuf), "eboot: 0x%llX | Players: %d | Loot: %d",
                     (unsigned long long)g_apex_telem.eboot_base,
                     g_apex_telem.tracked_players, g_apex_telem.tracked_loot);
            ui_draw_text(dl, rc_x0 + 12.0f * s, ty + 22.0f * s, g_apex_colors.text, tbuf);
        }
    }

    apex_ui_flush_text(dl);

    // 6. Optional Color Picker Overlay (VA_FN_DRAW_PICKER)
    if (g_picker_open) {
        draw_color_picker_popup(dl, g_win_x + win_w * 0.5f, g_win_y + win_h * 0.5f, s,
                                mx, my, mouse_down, mouse_just_clicked, rising, dpad_trig);
    }

    // 7. Draggable Watermark Pill & FPS HUD (always rendered above menu so interactive dragging never clips behind)
    draw_watermark_pill(now_us, mx, my, mouse_down, mouse_just_clicked, &click_consumed);
    draw_engine_fps_hud(mx, my, mouse_down, mouse_just_clicked, &click_consumed);

    // 8. Toast popups after menu so stacked toasts never starve menu tabs/rows
    draw_overlay_toasts(now_us);

    apex_ui_flush_text(dl);

    // 9. Render Crosshair Mouse Cursor on screen while menu is open
    draw_crosshair_cursor(dl, mx, my, mouse_down, s);
}
