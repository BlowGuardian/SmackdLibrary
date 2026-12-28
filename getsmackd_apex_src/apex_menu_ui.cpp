// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_menu_ui.cpp
// C++17 / apex_menu_ui.cpp / PS4 Orbis PRX / #GetSmackd Apex Legends (getsmackd_fn UI)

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
static const char* const kPriority[]   = { "Closest Crosshair", "Closest World Dist", "Lowest Health", "Crosshair + Dist Blend" };
static const char* const kBones[]      = { "Head", "Neck", "Upper Chest", "Lower Chest", "Stomach", "Pelvis" };
static const char* const kPredModes[]  = { "Off", "Linear Velocity", "Gravity + Drag Solver" };
static const char* const kBoxModes[]   = { "Off", "2D Box", "Corner Box" };
static const char* const kXhairModes[] = { "Off", "Cross", "Circle", "Dot", "Rotating" };
static const char* const kHeirlooms[]  = {
    "None (Default)", "Wraith Kunai", "Bloodhound Axe", "Lifeline Shock Sticks",
    "Pathfinder Gloves", "Octane Butterfly", "Revenant Scythe", "Universal Buster", "Universal Hooksword"
};

enum ApexCfgFeedback {
    CFG_MSG_NONE   = 0,
    CFG_MSG_SAVED  = 1,
    CFG_MSG_LOADED = 2,
    CFG_MSG_RESET  = 3
};

static uint64_t g_last_fps_us  = 0;
static float    g_smoothed_fps = 60.0f;
static int32_t  g_cfg_feedback = CFG_MSG_NONE;

static inline ImVec4 abgr_to_vec4(uint32_t c) {
    return ImVec4(
        (float)(c & 0xFFu) / 255.0f,
        (float)((c >> 8) & 0xFFu) / 255.0f,
        (float)((c >> 16) & 0xFFu) / 255.0f,
        (float)((c >> 24) & 0xFFu) / 255.0f);
}

static inline uint32_t abgr_with_alpha(uint32_t c, uint8_t a) {
    return (c & 0x00FFFFFFu) | ((uint32_t)a << 24);
}

// ---------------------------------------------------------------------------
// PlayStation Controller Button Icon Badges (matches getsmackd_fn.prx)
// ---------------------------------------------------------------------------

static void draw_ps_button_icon(ImDrawList* dl, float cx, float cy, float s, uint32_t btn_bit) {
    if (!dl || btn_bit == 0) return;
    bool flat_vgui = (apex_bridge_backend() == APEX_BACKEND_VGUI_SURFACE);

    if (btn_bit & 0x00F0u) {
        ImU32 bgArm = IM_COL32(52, 56, 62, 255);
        float r = flat_vgui ? 0.0f : (1.2f * s);
        dl->AddRectFilled(ImVec2(cx - 2.2f * s, cy - 6.5f * s), ImVec2(cx + 2.2f * s, cy + 6.5f * s), bgArm, r);
        dl->AddRectFilled(ImVec2(cx - 6.5f * s, cy - 2.2f * s), ImVec2(cx + 6.5f * s, cy + 2.2f * s), bgArm, r);
        ImU32 hi = g_apex_colors.accent;
        if (btn_bit == APX_PAD_UP)         dl->AddRectFilled(ImVec2(cx - 1.8f * s, cy - 6.5f * s), ImVec2(cx + 1.8f * s, cy - 1.2f * s), hi, r);
        else if (btn_bit == APX_PAD_DOWN)  dl->AddRectFilled(ImVec2(cx - 1.8f * s, cy + 1.2f * s), ImVec2(cx + 1.8f * s, cy + 6.5f * s), hi, r);
        else if (btn_bit == APX_PAD_RIGHT) dl->AddRectFilled(ImVec2(cx + 1.2f * s, cy - 1.8f * s), ImVec2(cx + 6.5f * s, cy + 1.8f * s), hi, r);
        else if (btn_bit == APX_PAD_LEFT)  dl->AddRectFilled(ImVec2(cx - 6.5f * s, cy - 1.8f * s), ImVec2(cx - 1.2f * s, cy + 1.8f * s), hi, r);
        return;
    }

    if (!flat_vgui && (btn_bit & 0xF000u)) {
        dl->AddCircleFilled(ImVec2(cx, cy), 7.2f * s, IM_COL32(32, 36, 40, 255), 18);
        dl->AddCircle(ImVec2(cx, cy), 7.2f * s, IM_COL32(84, 90, 96, 255), 18, 1.2f * s);
        if (btn_bit == APX_PAD_CROSS) {
            ImU32 c = IM_COL32(77, 168, 255, 255);
            dl->AddLine(ImVec2(cx - 3.2f * s, cy - 3.2f * s), ImVec2(cx + 3.2f * s, cy + 3.2f * s), c, 1.6f * s);
            dl->AddLine(ImVec2(cx + 3.2f * s, cy - 3.2f * s), ImVec2(cx - 3.2f * s, cy + 3.2f * s), c, 1.6f * s);
        } else if (btn_bit == APX_PAD_CIRCLE) {
            dl->AddCircle(ImVec2(cx, cy), 3.6f * s, IM_COL32(255, 92, 92, 255), 16, 1.6f * s);
        } else if (btn_bit == APX_PAD_TRIANGLE) {
            ImU32 c = IM_COL32(80, 224, 144, 255);
            dl->AddTriangle(ImVec2(cx, cy - 3.6f * s), ImVec2(cx + 3.6f * s, cy + 2.8f * s), ImVec2(cx - 3.6f * s, cy + 2.8f * s), c, 1.6f * s);
        } else if (btn_bit == APX_PAD_SQUARE) {
            dl->AddRect(ImVec2(cx - 3.2f * s, cy - 3.2f * s), ImVec2(cx + 3.2f * s, cy + 3.2f * s), IM_COL32(255, 112, 192, 255), 0.0f, 0, 1.6f * s);
        }
        return;
    }

    float r = flat_vgui ? 0.0f : (3.6f * s);
    ImU32 border = (btn_bit & 0x0006u) ? g_apex_colors.accent : g_apex_colors.accent2;
    dl->AddRectFilled(ImVec2(cx - 11.5f * s, cy - 6.5f * s), ImVec2(cx + 11.5f * s, cy + 6.5f * s), IM_COL32(32, 36, 40, 255), r);
    dl->AddRect(ImVec2(cx - 11.5f * s, cy - 6.5f * s), ImVec2(cx + 11.5f * s, cy + 6.5f * s), border, r, 0, 1.2f * s);

    const char* lbl = apex_pad_button_short_label(btn_bit);
    ImVec2 ts = ImGui::CalcTextSize(lbl);
    dl->AddText(ImVec2(cx - ts.x * 0.5f, cy - ts.y * 0.5f), IM_COL32(242, 244, 250, 255), lbl);
}

// ---------------------------------------------------------------------------
// Top-Center Two-Tone Brand Watermark Pill + 12s Startup Bind Banner + Toasts
// ---------------------------------------------------------------------------

static void draw_watermark_pill(uint64_t now_us) {
    if (g_last_fps_us != 0 && now_us > g_last_fps_us) {
        float dt = (float)(now_us - g_last_fps_us) * 1e-6f;
        if (dt > 0.0005f && dt < 0.5f) {
            float inst = 1.0f / dt;
            if (inst > 1000.0f) inst = 1000.0f;
            g_smoothed_fps = g_smoothed_fps * 0.90f + inst * 0.10f;
        }
    }
    g_last_fps_us = now_us;
    if (!g_apex.show_watermark) return;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    if (!dl) return;

    float s = apex_bridge_dpi_scale();
    char tail[64];
    if (g_apex_telem.spectated && g_apex.hud_spectators) {
        snprintf(tail, sizeof(tail), " | %d FPS | SPEC: %d", (int)(g_smoothed_fps + 0.5f), g_apex_telem.spectator_count);
    } else if (g_apex.show_fps) {
        snprintf(tail, sizeof(tail), " | %d FPS | %s", (int)(g_smoothed_fps + 0.5f), APEX_VERSION_STR);
    } else {
        snprintf(tail, sizeof(tail), " | Apex | %s", APEX_VERSION_STR);
    }

    float w_left  = ImGui::CalcTextSize(APEX_BRAND_LEFT).x;
    float w_right = ImGui::CalcTextSize(APEX_BRAND_RIGHT).x;
    float w_tail  = ImGui::CalcTextSize(tail).x;

    float pad_x  = 14.0f * s;
    float pad_y  = 6.0f * s;
    float line_h = ImGui::CalcTextSize(APEX_BRAND_LEFT).y;
    float pill_w = w_left + w_right + w_tail + pad_x * 2.0f;
    float pill_h = line_h + pad_y * 2.0f;
    float x0     = (g_apex_screen_w - pill_w) * 0.5f;
    float y0     = 12.0f * s;
    float round  = (apex_bridge_backend() == APEX_BACKEND_VGUI_SURFACE) ? 0.0f : (pill_h * 0.5f);

    ImU32 border = (g_apex_telem.spectated && g_apex.hud_spectators) ? IM_COL32(255, 72, 92, 255) : g_apex_colors.accent;
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + pill_w, y0 + pill_h), g_apex_colors.pill_bg, round);
    dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + pill_w, y0 + pill_h), border, round, 0, 1.5f);

    float tx = x0 + pad_x;
    float ty = y0 + pad_y;
    dl->AddText(ImVec2(tx, ty), g_apex_colors.accent, APEX_BRAND_LEFT);
    dl->AddText(ImVec2(tx + w_left, ty), g_apex_colors.accent2, APEX_BRAND_RIGHT);
    dl->AddText(ImVec2(tx + w_left + w_right, ty), g_apex_colors.text, tail);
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
    float w_lbl  = ImGui::CalcTextSize(prefix).x;
    float w_plus = (btn_cnt >= 2) ? (ImGui::CalcTextSize("+").x + 6.0f * s) : 0.0f;
    float icon_w = 24.0f * s;
    float tot_w  = 24.0f * s + w_lbl + icon_w + (btn_cnt >= 2 ? (w_plus + icon_w) : 0.0f);
    float pill_h = 26.0f * s;
    float x0     = (g_apex_screen_w - tot_w) * 0.5f;
    float y0     = 44.0f * s;
    float round  = (apex_bridge_backend() == APEX_BACKEND_VGUI_SURFACE) ? 0.0f : (pill_h * 0.5f);

    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + tot_w, y0 + pill_h), g_apex_colors.pill_bg, round);
    dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + tot_w, y0 + pill_h), g_apex_colors.accent, round, 0, 1.5f);

    float cur_x  = x0 + 12.0f * s;
    float text_y = y0 + 5.0f * s;
    float icon_cy = y0 + 13.0f * s;

    dl->AddText(ImVec2(cur_x, text_y), g_apex_colors.text, prefix);
    cur_x += w_lbl;
    draw_ps_button_icon(dl, cur_x + 12.0f * s, icon_cy, s, a);

    if (btn_cnt >= 2) {
        cur_x += 24.0f * s + 3.0f * s;
        dl->AddText(ImVec2(cur_x, text_y), g_apex_colors.accent, "+");
        cur_x += w_plus + 6.0f * s;
        draw_ps_button_icon(dl, cur_x, icon_cy, s, b);
    }
}

static void draw_overlay_toasts(uint64_t now_us) {
    if (!g_apex.show_toast_popups) return;
    ApexToastItem items[APEX_NOTIFY_TOAST_CAP];
    int n = apex_toast_collect_active(now_us, items, APEX_NOTIFY_TOAST_CAP);
    if (n <= 0) return;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    if (!dl) return;

    float s = apex_bridge_dpi_scale();
    float r = (apex_bridge_backend() == APEX_BACKEND_VGUI_SURFACE) ? 0.0f : (7.0f * s);
    float y = 20.0f * s;
    for (int i = 0; i < n; ++i) {
        float box_w = 270.0f * s;
        float box_h = 46.0f * s;
        float x0    = g_apex_screen_w - box_w - 20.0f * s;

        dl->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + box_w, y + box_h), g_apex_colors.pill_bg, r);
        dl->AddRect(ImVec2(x0, y), ImVec2(x0 + box_w, y + box_h), items[i].accent_abgr, r, 0, 1.5f);
        dl->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + 4.0f * s, y + box_h), items[i].accent_abgr, 0.0f);
        dl->AddText(ImVec2(x0 + 12.0f * s, y + 6.0f * s), items[i].accent_abgr, APEX_FULL_TITLE);
        dl->AddText(ImVec2(x0 + 12.0f * s, y + 23.0f * s), g_apex_colors.text, items[i].text);
        y += box_h + 8.0f * s;
    }
}

// ---------------------------------------------------------------------------
// getsmackd_fn.prx Reusable Section Header, Toggle Row, Slider & ESP Preview
// ---------------------------------------------------------------------------

static void draw_section_header(const char* title) {
    ImGui::TextColored(abgr_to_vec4(g_apex_colors.text), "%s", title);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + w, p.y + 1.5f), g_apex_colors.accent2, 0.0f);
    ImGui::Dummy(ImVec2(0.0f, 5.0f));
}

static void draw_risky_badge(void) {
    ImGui::SameLine(0.0f, 6.0f);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float round = (apex_bridge_backend() == APEX_BACKEND_VGUI_SURFACE) ? 0.0f : 6.0f;
    dl->AddRectFilled(p, ImVec2(p.x + 38.0f, p.y + 15.0f), IM_COL32(255, 56, 72, 238), round);
    dl->AddText(ImVec2(p.x + 5.0f, p.y + 1.0f), IM_COL32(255, 255, 255, 255), "RISKY");
    ImGui::Dummy(ImVec2(38.0f, 15.0f));
}

static bool draw_toggle_row(const char* label, int32_t* val, bool risky = false) {
    ImGui::TextUnformatted(label);
    if (risky) draw_risky_badge();
    float box_x = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x - 26.0f;
    float cur_right = ImGui::GetItemRectMax().x;
    if (box_x < cur_right + 8.0f) box_x = cur_right + 8.0f;
    ImGui::SameLine(box_x - ImGui::GetWindowPos().x);
    bool b = (*val != 0);
    char id[80];
    snprintf(id, sizeof(id), "##%s", label);
    if (ImGui::Checkbox(id, &b)) {
        *val = b ? 1 : 0;
        return true;
    }
    return false;
}

static void draw_esp_preview(void) {
    static float s_phase = 0.0f;
    s_phase += 0.04f;
    ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.y < 200.0f) avail.y = 240.0f;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 p1(p0.x + avail.x, p0.y + avail.y - 4.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    bool flat_vgui = (apex_bridge_backend() == APEX_BACKEND_VGUI_SURFACE);
    float r = flat_vgui ? 0.0f : 6.0f;

    dl->AddRectFilled(p0, p1, IM_COL32(17, 19, 25, 255), r);
    dl->AddRect(p0, p1, IM_COL32(46, 52, 68, 255), r, 0, 1.0f);

    if (g_apex.esp_enabled) {
        ImU32 col = g_apex.esp_rainbow
            ? IM_COL32((int)((sinf(s_phase) * 0.5f + 0.5f) * 255.0f),
                       (int)((sinf(s_phase + 2.094f) * 0.5f + 0.5f) * 255.0f),
                       (int)((sinf(s_phase + 4.188f) * 0.5f + 0.5f) * 255.0f), 255)
            : IM_COL32((int)(g_apex.col_glow_vis[0] * 255.0f),
                       (int)(g_apex.col_glow_vis[1] * 255.0f),
                       (int)(g_apex.col_glow_vis[2] * 255.0f), 255);

        float cx  = (p0.x + p1.x) * 0.5f;
        float cy  = (p0.y + p1.y) * 0.5f;
        float bx0 = cx - 50.0f, by0 = cy - 98.0f;
        float bx1 = cx + 50.0f, by1 = cy + 98.0f;

        if (g_apex.esp_full_box) {
            dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx1, by1), (col & 0x00FFFFFFu) | 0x2A000000u);
        }
        if (g_apex.esp_box_mode == 2) {
            float clen = 20.0f;
            dl->AddLine(ImVec2(bx0, by0), ImVec2(bx0 + clen, by0), col, 2.0f);
            dl->AddLine(ImVec2(bx0, by0), ImVec2(bx0, by0 + clen), col, 2.0f);
            dl->AddLine(ImVec2(bx1 - clen, by0), ImVec2(bx1, by0), col, 2.0f);
            dl->AddLine(ImVec2(bx1, by0), ImVec2(bx1, by0 + clen), col, 2.0f);
            dl->AddLine(ImVec2(bx0, by1), ImVec2(bx0 + clen, by1), col, 2.0f);
            dl->AddLine(ImVec2(bx0, by1 - clen), ImVec2(bx0, by1), col, 2.0f);
            dl->AddLine(ImVec2(bx1 - clen, by1), ImVec2(bx1, by1), col, 2.0f);
            dl->AddLine(ImVec2(bx1, by1 - clen), ImVec2(bx1, by1), col, 2.0f);
        } else if (g_apex.esp_box_mode == 1) {
            if (g_apex.esp_outlines) {
                dl->AddRect(ImVec2(bx0 - 1.0f, by0 - 1.0f), ImVec2(bx1 + 1.0f, by1 + 1.0f), IM_COL32(0, 0, 0, 255), 0.0f, 0, 2.0f);
            }
            dl->AddRect(ImVec2(bx0, by0), ImVec2(bx1, by1), col, 0.0f, 0, 1.5f);
        }

        ImU32 skel_col = g_apex.esp_skeleton ? col : IM_COL32(85, 92, 110, 255);
        if (flat_vgui) {
            dl->AddRect(ImVec2(cx - 13.0f, by0 + 12.0f), ImVec2(cx + 13.0f, by0 + 38.0f), skel_col, 0.0f, 0, 1.5f);
        } else {
            dl->AddCircle(ImVec2(cx, by0 + 25.0f), 14.0f, skel_col, 16, 1.5f);
        }
        dl->AddLine(ImVec2(cx, by0 + 38.0f), ImVec2(cx, by0 + 112.0f), skel_col, 1.5f);
        dl->AddLine(ImVec2(cx, by0 + 52.0f), ImVec2(cx - 30.0f, by0 + 102.0f), skel_col, 1.5f);
        dl->AddLine(ImVec2(cx, by0 + 52.0f), ImVec2(cx + 30.0f, by0 + 102.0f), skel_col, 1.5f);
        dl->AddLine(ImVec2(cx, by0 + 112.0f), ImVec2(cx - 24.0f, by1 - 10.0f), skel_col, 1.5f);
        dl->AddLine(ImVec2(cx, by0 + 112.0f), ImVec2(cx + 24.0f, by1 - 10.0f), skel_col, 1.5f);

        if (g_apex.esp_health_bar) {
            dl->AddRectFilled(ImVec2(bx0 - 9.0f, by0), ImVec2(bx0 - 5.0f, by1), IM_COL32(70, 224, 120, 255));
        }
        if (g_apex.esp_shield_bar) {
            dl->AddRectFilled(ImVec2(bx0 - 15.0f, by0), ImVec2(bx0 - 11.0f, cy + 12.0f), IM_COL32(64, 192, 255, 255));
        }
        if (g_apex.esp_name_tag) {
            dl->AddText(ImVec2(cx - 20.0f, by0 - 18.0f), IM_COL32(242, 244, 250, 255), "Wraith");
        }
        if (g_apex.esp_dist_tag) {
            dl->AddText(ImVec2(cx - 12.0f, by1 + 4.0f), g_apex_colors.accent2, "38m");
        }
        if (g_apex.esp_snaplines) {
            dl->AddLine(ImVec2(cx, by1), ImVec2(cx, p1.y - 2.0f), col, 1.5f);
        }
    }
    ImGui::Dummy(avail);
}

static void get_layout_dimensions(int32_t layout_id, float* out_w, float* out_h) {
    float s = apex_bridge_dpi_scale();
    switch (layout_id) {
        case APEX_LAYOUT_COMPACT: *out_w = 560.0f * s; *out_h = 374.0f * s; break;
        case APEX_LAYOUT_WIDE:    *out_w = 740.0f * s; *out_h = 480.0f * s; break;
        default:                  *out_w = 660.0f * s; *out_h = 446.0f * s; break;
    }
}

static void apply_fn_theme_style(void) {
    ImGuiStyle& st = ImGui::GetStyle();
    bool flat_vgui = (apex_bridge_backend() == APEX_BACKEND_VGUI_SURFACE);
    st.WindowRounding           = flat_vgui ? 0.0f : 10.0f;
    st.ChildRounding            = flat_vgui ? 0.0f : 7.0f;
    st.FrameRounding            = flat_vgui ? 0.0f : 5.0f;
    st.GrabRounding             = flat_vgui ? 0.0f : 4.0f;
    st.ScrollbarRounding        = flat_vgui ? 0.0f : 6.0f;
    st.PopupRounding            = flat_vgui ? 0.0f : 6.0f;
    st.TabRounding              = flat_vgui ? 0.0f : 4.0f;
    st.AntiAliasedLines         = !flat_vgui;
    st.AntiAliasedFill          = !flat_vgui;
    st.WindowMenuButtonPosition = ImGuiDir_None;
    st.WindowBorderSize         = g_apex.border_enabled ? 1.0f : 0.0f;
    st.ChildBorderSize          = g_apex.border_enabled ? 1.0f : 0.0f;
    st.FrameBorderSize          = 1.0f;
    st.WindowPadding            = ImVec2(12.0f, 10.0f);
    st.ItemSpacing              = ImVec2(8.0f, 6.0f);

    st.Colors[ImGuiCol_WindowBg]         = abgr_to_vec4(g_apex_colors.bg);
    st.Colors[ImGuiCol_ChildBg]          = abgr_to_vec4(g_apex_colors.card);
    st.Colors[ImGuiCol_Border]           = abgr_to_vec4(g_apex_colors.border);
    st.Colors[ImGuiCol_Text]             = abgr_to_vec4(g_apex_colors.text);
    st.Colors[ImGuiCol_FrameBg]          = ImVec4(0.14f, 0.15f, 0.21f, 0.94f);
    st.Colors[ImGuiCol_FrameBgHovered]   = ImVec4(0.20f, 0.22f, 0.30f, 0.98f);
    st.Colors[ImGuiCol_FrameBgActive]    = ImVec4(0.24f, 0.26f, 0.35f, 1.00f);
    st.Colors[ImGuiCol_CheckMark]        = abgr_to_vec4(g_apex_colors.accent);
    st.Colors[ImGuiCol_SliderGrab]       = abgr_to_vec4(g_apex_colors.accent);
    st.Colors[ImGuiCol_SliderGrabActive] = abgr_to_vec4(g_apex_colors.accent2);
    st.Colors[ImGuiCol_Button]           = ImVec4(0.16f, 0.18f, 0.25f, 0.95f);
    st.Colors[ImGuiCol_ButtonHovered]    = abgr_to_vec4(abgr_with_alpha(g_apex_colors.accent, 0x55));
    st.Colors[ImGuiCol_ButtonActive]     = abgr_to_vec4(g_apex_colors.accent);
    st.Colors[ImGuiCol_Header]           = abgr_to_vec4(abgr_with_alpha(g_apex_colors.accent, 0x45));
    st.Colors[ImGuiCol_HeaderHovered]    = abgr_to_vec4(abgr_with_alpha(g_apex_colors.accent, 0x70));
}

// ---------------------------------------------------------------------------
// 6-Tab Card Bodies (Combat / Visuals / Players / World / FPS / Settings)
// ---------------------------------------------------------------------------

static void render_left_card(void) {
    switch (g_apex.active_tab) {
    case APEX_TAB_COMBAT:
        draw_section_header("Aimbot & Targeting");
        draw_toggle_row("Enable Aimbot", &g_apex.aim_enabled);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::Combo("Aim Mode", &g_apex.aim_mode, kAimModes, IM_ARRAYSIZE(kAimModes));
        if (g_apex.aim_mode == 2) {
            ImGui::SameLine();
            draw_risky_badge();
        }
        draw_toggle_row("Auto-Legit Spectated", &g_apex.aim_auto_legit_spec);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::Combo("Priority", &g_apex.aim_priority, kPriority, IM_ARRAYSIZE(kPriority));
        ImGui::SetNextItemWidth(190.0f);
        ImGui::Combo("Target Bone", &g_apex.aim_bone_id, kBones, IM_ARRAYSIZE(kBones));
        draw_toggle_row("Force Head Visible", &g_apex.aim_force_head_vis);
        draw_toggle_row("Show Aim FOV Circle", &g_apex.show_fov_circle);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("Aim FOV", &g_apex.aim_fov_deg, 1.0f, 180.0f, "%.1f deg");
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("Smoothing", &g_apex.aim_smooth, 1.0f, 25.0f, "%.1f");
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("Max Step Deg", &g_apex.aim_max_step_deg, 0.5f, 15.0f, "%.1f");
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("Micro-Sway", &g_apex.aim_sway_amp, 0.0f, 0.5f, "%.2f");
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("Max Dist (m)", &g_apex.aim_max_dist_m, 25.0f, 500.0f, "%.0f m");
        ImGui::SetNextItemWidth(190.0f);
        ImGui::Combo("Prediction", &g_apex.aim_predict_mode, kPredModes, IM_ARRAYSIZE(kPredModes));
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("Drag Coeff", &g_apex.aim_drag_coeff, 0.0f, 0.35f, "%.2f");
        draw_toggle_row("Line-Of-Fire Guard", &g_apex.aim_vis_lof_check);
        break;

    case APEX_TAB_VISUALS:
        draw_section_header("Player ESP & Glow");
        draw_toggle_row("Enable Player ESP", &g_apex.esp_enabled);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::Combo("Box Style", &g_apex.esp_box_mode, kBoxModes, IM_ARRAYSIZE(kBoxModes));
        draw_toggle_row("Full Box Fill", &g_apex.esp_full_box);
        draw_toggle_row("Box Outlines", &g_apex.esp_outlines);
        draw_toggle_row("Health Bar", &g_apex.esp_health_bar);
        draw_toggle_row("Shield Tier Bar", &g_apex.esp_shield_bar);
        draw_toggle_row("22-Seg Skeleton", &g_apex.esp_skeleton);
        draw_toggle_row("Snaplines", &g_apex.esp_snaplines);
        draw_toggle_row("Name Tag", &g_apex.esp_name_tag);
        draw_toggle_row("Distance Tag (m)", &g_apex.esp_dist_tag);
        draw_toggle_row("Prediction Marker", &g_apex.esp_pred_marker);
        draw_toggle_row("Ignore Knocked", &g_apex.esp_ignore_knocked);
        draw_toggle_row("Show Teammates", &g_apex.esp_teammates);
        draw_toggle_row("RGB Rainbow ESP", &g_apex.esp_rainbow);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("ESP Max Dist", &g_apex.esp_max_dist_m, 25.0f, 600.0f, "%.0f m");

        draw_section_header("Highlight & Crosshair");
        if (draw_toggle_row("Entity Highlight Glow", &g_apex.glow_enabled, true)) {
            if (!g_apex.glow_enabled) apex_restore_all_game_state();
        }
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderInt("Glow Context", &g_apex.glow_context_id, 1, 32);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderInt("Inside Fill Fn", &g_apex.glow_inside_fn, 0, 127);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderInt("Outline Fn", &g_apex.glow_outline_fn, 0, 127);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::Combo("Crosshair", &g_apex.crosshair_mode, kXhairModes, IM_ARRAYSIZE(kXhairModes));
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("Crosshair Size", &g_apex.crosshair_size, 3.0f, 20.0f, "%.1f");
        draw_toggle_row("2D Radar HUD", &g_apex.radar_enabled);
        draw_toggle_row("Circular Radar", &g_apex.radar_circular);
        break;

    case APEX_TAB_PLAYERS:
        draw_section_header("Camera & Movement");
        draw_toggle_row("Thirdperson View", &g_apex.thirdperson_enabled, true);
        draw_toggle_row("Disable TP on ADS", &g_apex.thirdperson_no_ads);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("Ideal Distance", &g_apex.thirdperson_dist, 60.0f, 260.0f, "%.0f u");
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("Shoulder Offset", &g_apex.thirdperson_shoulder, -40.0f, 60.0f, "%.0f u");
        draw_toggle_row("Mantle Boost / Glide", &g_apex.move_mantle_boost, true);
        draw_toggle_row("Name Spoofer", &g_apex.name_spoof_enabled, true);
        ImGui::Text("Spoofed: %s", g_apex.name_spoof_text);
        if (ImGui::Button("Cycle Name Preset", ImVec2(170.0f, 24.0f))) {
            static const char* const kNames[] = { "#GetSmackd", "ps4.smackd.xyz", "ApexPredator", "SmackdVIP" };
            static int n_idx = 0;
            n_idx = (n_idx + 1) % 4;
            snprintf(g_apex.name_spoof_text, sizeof(g_apex.name_spoof_text), "%s", kNames[n_idx]);
        }
        break;

    case APEX_TAB_WORLD:
        draw_section_header("Loot ESP & Tiers");
        draw_toggle_row("Enable Loot ESP", &g_apex.loot_esp_enabled);
        draw_toggle_row("Loot Glow (No LOS)", &g_apex.loot_glow_no_los, true);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("Loot Max Dist", &g_apex.loot_max_dist_m, 20.0f, 300.0f, "%.0f m");
        {
            static const char* const kTiers[] = { "Common", "Rare", "Epic", "Legendary", "Heirloom" };
            for (int i = 0; i < 5; ++i) {
                bool bit = ((g_apex.loot_tier_mask >> i) & 1u) != 0;
                if (ImGui::Checkbox(kTiers[i], &bit)) {
                    if (bit) g_apex.loot_tier_mask |= (1u << i);
                    else     g_apex.loot_tier_mask &= ~(1u << i);
                }
                if (i == 0 || i == 1 || i == 3) ImGui::SameLine();
            }
        }
        draw_toggle_row("Track Rampart Cover", &g_apex.rampart_wall_track);
        break;

    case APEX_TAB_FPS:
        draw_section_header("Performance & Frame");
        draw_toggle_row("Engine cl_showfps", &g_apex.scene_cl_showfps);
        draw_toggle_row("Top Watermark Pill", &g_apex.show_watermark);
        draw_toggle_row("Live FPS Counter", &g_apex.show_fps);
        draw_toggle_row("In-Overlay Toasts", &g_apex.show_toast_popups);
        draw_toggle_row("PS4 Notifications", &g_apex.ps4_notifications_enabled);
        draw_toggle_row("Startup Bind Banner", &g_apex.show_startup_hint);
        break;

    case APEX_TAB_SETTINGS:
    default: {
        draw_section_header("Config, Keybind & UI");
        static const char* const kProfNames[APEX_NUM_PROFILES] = { "Profile 1", "Profile 2", "Profile 3" };
        ImGui::SetNextItemWidth(185.0f);
        ImGui::Combo("Config Profile", &g_apex.active_profile, kProfNames, APEX_NUM_PROFILES);

        if (ImGui::Button("Save Config", ImVec2(124.0f, 25.0f))) {
            apex_config_save_profile(g_apex.active_profile);
            g_cfg_feedback = CFG_MSG_SAVED;
        }
        ImGui::SameLine();
        if (ImGui::Button("Load Config", ImVec2(124.0f, 25.0f))) {
            apex_config_load_profile(g_apex.active_profile);
            g_cfg_feedback = CFG_MSG_LOADED;
        }

        if (ImGui::Button("Reset Defaults", ImVec2(124.0f, 25.0f))) {
            apex_config_reset_defaults();
            g_cfg_feedback = CFG_MSG_RESET;
        }
        if (g_cfg_feedback != CFG_MSG_NONE) {
            ImGui::SameLine();
            const char* fmsg = (g_cfg_feedback == CFG_MSG_SAVED) ? "Saved!" :
                               (g_cfg_feedback == CFG_MSG_LOADED) ? "Loaded!" : "Reset!";
            ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent), "%s", fmsg);
        }

        if (draw_toggle_row("Load Config on Boot", &g_apex.auto_load_config)) {
            apex_config_save_autoload();
        }

        uint64_t now_us = sceKernelGetProcessTime();
        char bind_buf[64];
        if (apex_pad_is_capturing_bind(now_us)) {
            snprintf(bind_buf, sizeof(bind_buf), "Press 1-2 Btns...");
        } else {
            apex_pad_format_combo(g_apex.menu_bind_mask, bind_buf, sizeof(bind_buf));
        }
        ImGui::TextUnformatted("Menu Open Bind");
        ImGui::SameLine(128.0f);
        if (ImGui::Button(bind_buf, ImVec2(118.0f, 24.0f))) {
            apex_pad_begin_bind_capture(now_us);
        }
        ImGui::SameLine();
        if (ImGui::Button(">##preset", ImVec2(26.0f, 24.0f))) {
            apex_pad_cycle_bind_preset();
        }

        draw_toggle_row("Watermark pill", &g_apex.show_watermark);

        int32_t prev_theme = g_apex.theme_id;
        ImGui::SetNextItemWidth(185.0f);
        if (ImGui::Combo("Menu Theme", &g_apex.theme_id, kThemeNames, APEX_THEME_COUNT) && g_apex.theme_id != prev_theme) {
            apex_config_apply_theme_preset(g_apex.theme_id);
        }
        ImGui::SetNextItemWidth(185.0f);
        ImGui::Combo("Menu Layout", &g_apex.layout_id, kLayoutNames, APEX_LAYOUT_COUNT);
        draw_toggle_row("Menu Border", &g_apex.border_enabled);
        break;
    }
    }
}

static void render_right_card(void) {
    switch (g_apex.active_tab) {
    case APEX_TAB_COMBAT:
        draw_section_header("Weapon, Trigger & RCS");
        draw_toggle_row("Enable Triggerbot", &g_apex.trig_enabled);
        draw_toggle_row("Trigger Team Check", &g_apex.trig_team_check);
        draw_toggle_row("Require ADS (L2)", &g_apex.trig_require_ads);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("Trigger Max Dist", &g_apex.trig_max_dist_m, 10.0f, 300.0f, "%.0f m");
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("Hitbox Tol (px)", &g_apex.trig_hitbox_px, 2.0f, 40.0f, "%.1f px");
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderInt("Pre-Fire Delay", &g_apex.trig_delay_ms, 0, 250);

        draw_section_header("Recoil Control (RCS)");
        draw_toggle_row("Aim-Punch RCS", &g_apex.rcs_enabled);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("Pitch Strength %%", &g_apex.rcs_pitch_pct, 0.0f, 100.0f, "%.0f%%");
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("Yaw Strength %%", &g_apex.rcs_yaw_pct, 0.0f, 100.0f, "%.0f%%");

        draw_section_header("Active Weapon Telemetry");
        ImGui::Text("Weapon  : %s", g_apex_telem.active_weapon_name[0] ? g_apex_telem.active_weapon_name : "None");
        ImGui::Text("Velocity: %.0f u/s", g_apex_telem.active_proj_speed);
        ImGui::Text("Mode    : %s", kAimModes[apex_get_combat_effective_mode()]);
        break;

    case APEX_TAB_VISUALS:
        draw_section_header("ESP Preview");
        draw_esp_preview();
        break;

    case APEX_TAB_PLAYERS:
        draw_section_header("Cosmetics, Swapper & HUD");
        draw_toggle_row("Heirloom Changer", &g_apex.heirloom_enabled, true);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::Combo("Heirloom Model", &g_apex.heirloom_id, kHeirlooms, IM_ARRAYSIZE(kHeirlooms));
        draw_toggle_row("Weapon Skin Override", &g_apex.skin_changer_enabled, true);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderInt("Skin Index", &g_apex.weapon_skin_idx, 0, 25);

        draw_section_header("Auto-Swap & Awareness");
        draw_toggle_row("Auto Armor Swap", &g_apex.auto_armor_swap);
        draw_toggle_row("Same-Tier Damaged", &g_apex.auto_armor_only_dmg);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderInt("Min Shield Deficit", &g_apex.auto_armor_min_def, 5, 100);
        draw_toggle_row("Auto Backpack Upgrade", &g_apex.auto_backpack_swap);
        draw_toggle_row("Spectator Detector", &g_apex.hud_spectators);
        draw_toggle_row("World Coords HUD", &g_apex.hud_world_coords);
        break;

    case APEX_TAB_WORLD:
        draw_section_header("Telemetry & Offset Guard");
        draw_toggle_row("Local HTTP (9080..87)", &g_apex.http_server_enabled);
        ImGui::Text("Status    : %s (Port %d)", g_apex_telem.http_bound_port > 0 ? "Listening" : "Stopped", g_apex_telem.http_bound_port);
        ImGui::Text("eboot_base: 0x%llX", (unsigned long long)g_apex_telem.eboot_base);
        ImGui::Text("Offsets   : %s", g_apex_telem.offsets_verified ? "VERIFIED" : "PENDING");
        ImGui::Text("Players   : %d | Loot: %d", g_apex_telem.tracked_players, g_apex_telem.tracked_loot);
        if (ImGui::Button("Re-Probe Apex Offsets", ImVec2(190.0f, 25.0f))) {
            apex_features_probe_offsets();
            apex_toast_push(g_apex_colors.accent2,
                            g_apex_telem.offsets_verified ? "Apex offsets verified" : "Offset probe pending");
        }
        break;

    case APEX_TAB_FPS:
        draw_section_header("Scene & LOD ConVars");
        draw_toggle_row("Override Scene LOD", &g_apex.scene_override_lod, true);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderFloat("LOD Switch Scale", &g_apex.scene_lod_scale, 0.1f, 5.0f, "%.2fx");
        ImGui::SetNextItemWidth(190.0f);
        ImGui::SliderInt("r_lod Level", &g_apex.scene_r_lod, -1, 4);
        if (ImGui::Button("Restore Scene Defaults", ImVec2(190.0f, 25.0f))) {
            g_apex.scene_override_lod = 0;
            g_apex.scene_lod_scale    = 1.0f;
            g_apex.scene_r_lod        = 0;
            g_apex.scene_cl_showfps   = 0;
            apex_apply_scene_and_cosmetics_now();
            apex_toast_push(g_apex_colors.accent2, "Scene ConVars restored");
        }
        break;

    case APEX_TAB_SETTINGS:
    default: {
        draw_section_header("Colors & Notifications");
        bool chg = false;
        ImGui::SetNextItemWidth(195.0f); chg |= ImGui::ColorEdit3("Menu Accent Col",    g_apex.col_accent);
        ImGui::SetNextItemWidth(195.0f); chg |= ImGui::ColorEdit3("Menu Secondary Col", g_apex.col_accent2);
        ImGui::SetNextItemWidth(195.0f); chg |= ImGui::ColorEdit3("Menu BG Color",      g_apex.col_bg);
        ImGui::SetNextItemWidth(195.0f); chg |= ImGui::ColorEdit3("Menu Card Color",    g_apex.col_card);
        ImGui::SetNextItemWidth(195.0f); chg |= ImGui::ColorEdit3("Menu Text Color",    g_apex.col_text);
        ImGui::SetNextItemWidth(195.0f); chg |= ImGui::ColorEdit3("Menu Border Color",  g_apex.col_border);
        if (chg) apex_config_apply_colors();

        ImGui::SetNextItemWidth(195.0f); ImGui::ColorEdit3("Glow Visible Col", g_apex.col_glow_vis);
        ImGui::SetNextItemWidth(195.0f); ImGui::ColorEdit3("Glow Hidden Col",  g_apex.col_glow_hid);

        ImGui::SetNextItemWidth(195.0f);
        ImGui::Combo("UI Font", &g_apex.font_id, kFontNames, APEX_FONT_COUNT);
        draw_toggle_row("Boot Notifications", &g_apex.ps4_notifications_enabled);
        draw_toggle_row("Overlay Toasts", &g_apex.show_toast_popups);

        if (ImGui::Button("Send Test PS4 Notify", ImVec2(175.0f, 25.0f))) {
            apex_notify(apex_notify_stage_png_icon(g_apex_telem.title_id),
                        "%s %s\nPortal: %s | Offsets %s",
                        APEX_FULL_TITLE, APEX_VERSION_STR, APEX_PORTAL_HOST,
                        g_apex_telem.offsets_verified ? "OK" : "Pending");
            apex_toast_push(g_apex_colors.accent2, "Dispatched PS4 Apex notify");
        }
        break;
    }
    }
}

// ---------------------------------------------------------------------------
// Main Menu Frame Entry (Matches getsmackd_fn.prx Layout 1:1)
// ---------------------------------------------------------------------------

extern "C" void apex_menu_render_frame(uint64_t now_us) {
    if (!apex_bridge_is_ready()) return;

    draw_watermark_pill(now_us);
    draw_startup_bind_banner(now_us);
    draw_overlay_toasts(now_us);

    if (!g_apex.menu_open) return;

    apply_fn_theme_style();

    if (g_apex.active_tab < 0 || g_apex.active_tab >= APEX_TAB_COUNT) {
        g_apex.active_tab = 0;
    }

    float win_w = 660.0f, win_h = 446.0f;
    get_layout_dimensions(g_apex.layout_id, &win_w, &win_h);
    ImGui::SetNextWindowSize(ImVec2(win_w, win_h), ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2((g_apex_screen_w - win_w) * 0.5f, (g_apex_screen_h - win_h) * 0.5f),
                            ImGuiCond_FirstUseEver);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize;
    if (ImGui::Begin("##GetSmackdApexMain", nullptr, flags)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 wp = ImGui::GetCursorScreenPos();
        float s = apex_bridge_dpi_scale();

        // Brand Header: #Get (Hot Pink) + Smackd (Electric Blue)
        float w_left = ImGui::CalcTextSize(APEX_BRAND_LEFT).x;
        dl->AddText(ImVec2(wp.x + 4.0f, wp.y + 4.0f), g_apex_colors.accent, APEX_BRAND_LEFT);
        dl->AddText(ImVec2(wp.x + 4.0f + w_left, wp.y + 4.0f), g_apex_colors.accent2, APEX_BRAND_RIGHT);

        float tab_start_x = 112.0f * s;
        ImGui::SameLine(tab_start_x);
        float avail_tab_w = (win_w - 24.0f) - tab_start_x;
        float gap_w = 4.0f * s;
        float btn_w = (avail_tab_w - gap_w * (APEX_TAB_COUNT - 1)) / (float)APEX_TAB_COUNT;
        if (btn_w < 68.0f) btn_w = 68.0f;

        for (int t = 0; t < APEX_TAB_COUNT; ++t) {
            bool active = (g_apex.active_tab == t);
            ImVec4 txtCol = active ? abgr_to_vec4(g_apex_colors.accent) : abgr_to_vec4(g_apex_colors.tab_dim);
            ImVec4 btnCol = active ? abgr_to_vec4(abgr_with_alpha(g_apex_colors.accent, 0x29)) : ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, txtCol);
            ImGui::PushStyleColor(ImGuiCol_Button, btnCol);
            if (ImGui::Button(kTabNames[t], ImVec2(btn_w, 25.0f * s))) {
                g_apex.active_tab = t;
            }
            ImGui::PopStyleColor(2);
            if (t + 1 < APEX_TAB_COUNT) ImGui::SameLine(0.0f, gap_w);
        }

        // Electric Blue 2px full-width header splitter
        ImVec2 sp = ImGui::GetCursorScreenPos();
        dl->AddRectFilled(sp, ImVec2(sp.x + ImGui::GetContentRegionAvail().x, sp.y + 2.0f), g_apex_colors.accent2);
        ImGui::Dummy(ImVec2(0.0f, 8.0f));

        float half_w = (ImGui::GetContentRegionAvail().x - 10.0f) * 0.5f;
        float body_h = ImGui::GetContentRegionAvail().y;

        ImGui::BeginChild("##ApexLeftCard", ImVec2(half_w, body_h), g_apex.border_enabled != 0);
        render_left_card();
        ImGui::EndChild();

        ImGui::SameLine(0.0f, 10.0f);

        ImGui::BeginChild("##ApexRightCard", ImVec2(half_w, body_h), g_apex.border_enabled != 0);
        render_right_card();
        ImGui::EndChild();
    }
    ImGui::End();
}
