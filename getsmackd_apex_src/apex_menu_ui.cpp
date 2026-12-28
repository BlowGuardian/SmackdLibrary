// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_menu_ui.cpp
// C++17 / apex_menu_ui.cpp / PS4 Orbis PRX / #GetSmackd Apex Legends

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

static const char* kThemeNames[]  = { "Smackd Neon", "Midnight Blue", "Crimson", "Emerald", "Monochrome" };
static const char* kLayoutNames[] = { "Standard", "Compact", "Wide" };
static const char* kFontNames[]   = { "Satoshi Medium", "Tajawal", "Rajdhani", "Proggy Clean", "System Default" };
static const char* kAimModes[]    = { "Off", "Normal", "pSilent" };
static const char* kPriority[]    = { "Closest Crosshair", "Closest World Dist", "Lowest Health", "Crosshair + Dist Blend" };
static const char* kBones[]       = { "Head", "Neck", "Upper Chest", "Lower Chest", "Stomach", "Pelvis" };
static const char* kPredModes[]   = { "Off", "Linear Velocity", "Gravity + Drag Solver" };
static const char* kBoxModes[]    = { "Off", "2D Box", "Corner Box" };
static const char* kXhairModes[]  = { "Off", "Cross", "Circle", "Dot", "Rotating" };
static const char* kHeirlooms[]   = {
    "None (Default)", "Wraith Kunai", "Bloodhound Axe", "Lifeline Shock Sticks",
    "Pathfinder Gloves", "Octane Butterfly", "Revenant Scythe", "Universal Buster", "Universal Hooksword"
};

static uint64_t g_last_fps_us  = 0;
static float    g_smoothed_fps = 60.0f;

static ImVec4 abgr_to_vec4(uint32_t c) {
    return ImVec4(
        (float)(c & 0xFFu) / 255.0f,
        (float)((c >> 8) & 0xFFu) / 255.0f,
        (float)((c >> 16) & 0xFFu) / 255.0f,
        (float)((c >> 24) & 0xFFu) / 255.0f);
}

static void draw_ps_button_icon(ImDrawList* dl, ImVec2 center, float radius, uint32_t btn_bit, ImU32 accent) {
    ImU32 badge_fill = IM_COL32(28, 30, 42, 240);
    bool flat_vgui = (apex_bridge_backend() == APEX_BACKEND_VGUI_SURFACE);
    if (flat_vgui || btn_bit == APX_PAD_L1 || btn_bit == APX_PAD_R1 || btn_bit == APX_PAD_L2 || btn_bit == APX_PAD_R2) {
        float w_mul = (btn_bit == APX_PAD_L1 || btn_bit == APX_PAD_R1 || btn_bit == APX_PAD_L2 || btn_bit == APX_PAD_R2) ? 1.4f : 1.0f;
        float round = flat_vgui ? 0.0f : 5.0f;
        ImVec2 p0(center.x - radius * w_mul, center.y - radius * 0.85f);
        ImVec2 p1(center.x + radius * w_mul, center.y + radius * 0.85f);
        dl->AddRectFilled(p0, p1, badge_fill, round);
        dl->AddRect(p0, p1, accent, round, 0, 1.0f);
        const char* t = apex_pad_button_short_label(btn_bit);
        ImVec2 ts = ImGui::CalcTextSize(t);
        dl->AddText(ImVec2(center.x - ts.x * 0.5f, center.y - ts.y * 0.5f), IM_COL32(245, 248, 255, 255), t);
        return;
    }

    dl->AddCircleFilled(center, radius, badge_fill, 24);
    dl->AddCircle(center, radius, accent, 24, 1.5f);
    float r = radius * 0.48f;
    if (btn_bit == APX_PAD_CROSS) {
        ImU32 c = IM_COL32(115, 175, 255, 255);
        dl->AddLine(ImVec2(center.x - r, center.y - r), ImVec2(center.x + r, center.y + r), c, 2.0f);
        dl->AddLine(ImVec2(center.x + r, center.y - r), ImVec2(center.x - r, center.y + r), c, 2.0f);
    } else if (btn_bit == APX_PAD_CIRCLE) {
        dl->AddCircle(center, r, IM_COL32(255, 105, 115, 255), 20, 2.0f);
    } else if (btn_bit == APX_PAD_SQUARE) {
        dl->AddRect(ImVec2(center.x - r, center.y - r), ImVec2(center.x + r, center.y + r), IM_COL32(235, 130, 225, 255), 1.0f, 0, 2.0f);
    } else if (btn_bit == APX_PAD_TRIANGLE) {
        dl->AddTriangle(
            ImVec2(center.x, center.y - r),
            ImVec2(center.x - r, center.y + r),
            ImVec2(center.x + r, center.y + r),
            IM_COL32(95, 235, 175, 255), 2.0f);
    } else {
        const char* t = apex_pad_button_short_label(btn_bit);
        ImVec2 ts = ImGui::CalcTextSize(t);
        dl->AddText(ImVec2(center.x - ts.x * 0.5f, center.y - ts.y * 0.5f), IM_COL32(240, 244, 255, 255), t);
    }
}

static void draw_watermark_pill(uint64_t now_us) {
    if (g_last_fps_us != 0 && now_us > g_last_fps_us) {
        float dt = (float)(now_us - g_last_fps_us) * 1e-6f;
        if (dt > 0.0005f && dt < 0.5f) {
            float inst = 1.0f / dt;
            g_smoothed_fps = g_smoothed_fps * 0.90f + inst * 0.10f;
        }
    }
    g_last_fps_us = now_us;
    if (!g_apex.show_watermark) return;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    char label[128];
    if (g_apex_telem.spectated && g_apex.hud_spectators) {
        snprintf(label, sizeof(label), "%s Apex %s | %.0f FPS | SPEC: %d",
                 APEX_FULL_TITLE, APEX_VERSION_STR, g_smoothed_fps, g_apex_telem.spectator_count);
    } else if (g_apex.show_fps) {
        snprintf(label, sizeof(label), "%s %s | %.0f FPS | %s",
                 APEX_FULL_TITLE, APEX_VERSION_STR, g_smoothed_fps, APEX_PORTAL_HOST);
    } else {
        snprintf(label, sizeof(label), "%s %s | Profile %d",
                 APEX_FULL_TITLE, APEX_VERSION_STR, g_apex.active_profile + 1);
    }

    ImVec2 ts = ImGui::CalcTextSize(label);
    float w = ts.x + 28.0f;
    float h = ts.y + 12.0f;
    float x = (g_apex_screen_w - w) * 0.5f;
    float y = 14.0f;
    float round = (apex_bridge_backend() == APEX_BACKEND_VGUI_SURFACE) ? 0.0f : (h * 0.5f);
    ImU32 border = g_apex_telem.spectated ? IM_COL32(255, 72, 92, 255) : g_apex_colors.border;
    ImU32 bg     = (g_apex_colors.pill_bg & 0x00FFFFFFu) | 0xEA000000u;

    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), bg, round);
    dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), border, round, 0, 1.0f);
    dl->AddRectFilled(ImVec2(x + 8.0f, y + h * 0.5f - 4.0f),
                      ImVec2(x + 16.0f, y + h * 0.5f + 4.0f),
                      g_apex_telem.offsets_verified ? g_apex_colors.accent2 : IM_COL32(255, 190, 50, 255),
                      0.0f);
    dl->AddText(ImVec2(x + 22.0f, y + 6.0f), g_apex_colors.text, label);
}

static void draw_startup_bind_banner(uint64_t now_us) {
    if (!g_apex.show_startup_hint || g_apex.menu_open) return;
    uint64_t t0 = apex_notify_get_boot_t0_us();
    uint64_t dur = (uint64_t)(g_apex.startup_hint_secs > 2 ? g_apex.startup_hint_secs : 12) * 1000000ULL;
    if (t0 == 0 || now_us < t0 || (now_us - t0) > dur) return;

    uint32_t a = 0, b = 0;
    int n = apex_pad_split_combo(g_apex.menu_bind_mask, &a, &b);
    const char* prefix = "Open Menu With";
    ImVec2 pts = ImGui::CalcTextSize(prefix);
    float icon_w = (n == 2) ? 74.0f : 34.0f;
    float w = pts.x + icon_w + 30.0f;
    float h = 34.0f;
    float x = (g_apex_screen_w - w) * 0.5f;
    float y = 52.0f;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    float r = (apex_bridge_backend() == APEX_BACKEND_VGUI_SURFACE) ? 0.0f : 10.0f;
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(16, 17, 26, 228), r);
    dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), g_apex_colors.accent, r, 0, 1.0f);
    dl->AddText(ImVec2(x + 12.0f, y + (h - pts.y) * 0.5f), g_apex_colors.text, prefix);

    float ix = x + 18.0f + pts.x;
    float iy = y + h * 0.5f;
    if (n >= 1) draw_ps_button_icon(dl, ImVec2(ix + 12.0f, iy), 11.0f, a, g_apex_colors.accent2);
    if (n == 2) {
        dl->AddText(ImVec2(ix + 29.0f, y + 8.0f), g_apex_colors.muted, "+");
        draw_ps_button_icon(dl, ImVec2(ix + 54.0f, iy), 11.0f, b, g_apex_colors.accent2);
    }
}

static void draw_overlay_toasts(uint64_t now_us) {
    ApexToastItem items[APEX_NOTIFY_TOAST_CAP];
    int n = apex_toast_collect_active(now_us, items, APEX_NOTIFY_TOAST_CAP);
    if (n <= 0) return;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    float r = (apex_bridge_backend() == APEX_BACKEND_VGUI_SURFACE) ? 0.0f : 7.0f;
    float y = 94.0f;
    for (int i = 0; i < n; ++i) {
        ImVec2 ts = ImGui::CalcTextSize(items[i].text);
        float w = ts.x + 26.0f;
        float h = ts.y + 12.0f;
        float x = g_apex_screen_w - w - 22.0f;
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(18, 19, 28, 232), r);
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + 4.0f, y + h), items[i].accent_abgr, 0.0f);
        dl->AddText(ImVec2(x + 12.0f, y + 6.0f), IM_COL32(246, 248, 255, 255), items[i].text);
        y += h + 6.0f;
    }
}

static void apply_imgui_theme_style(void) {
    ImGuiStyle& st = ImGui::GetStyle();
    bool flat_vgui = (apex_bridge_backend() == APEX_BACKEND_VGUI_SURFACE);
    float r_win   = flat_vgui ? 0.0f : 10.0f;
    float r_child = flat_vgui ? 0.0f : 8.0f;
    float r_frame = flat_vgui ? 0.0f : 6.0f;
    st.WindowRounding        = r_win;
    st.ChildRounding         = r_child;
    st.FrameRounding         = r_frame;
    st.GrabRounding          = r_frame;
    st.ScrollbarRounding     = flat_vgui ? 0.0f : 6.0f;
    st.PopupRounding         = flat_vgui ? 0.0f : 6.0f;
    st.TabRounding           = flat_vgui ? 0.0f : 4.0f;
    st.AntiAliasedLines      = !flat_vgui;
    st.AntiAliasedFill       = !flat_vgui;
    st.WindowMenuButtonPosition = ImGuiDir_None;
    st.WindowBorderSize      = 1.0f;
    st.ChildBorderSize       = 1.0f;
    st.FrameBorderSize       = 1.0f;
    st.WindowPadding         = ImVec2(14.0f, 12.0f);
    st.ItemSpacing           = ImVec2(10.0f, 8.0f);

    st.Colors[ImGuiCol_WindowBg]         = abgr_to_vec4(g_apex_colors.bg);
    st.Colors[ImGuiCol_ChildBg]          = abgr_to_vec4(g_apex_colors.card);
    st.Colors[ImGuiCol_Border]           = abgr_to_vec4(g_apex_colors.border);
    st.Colors[ImGuiCol_Text]             = abgr_to_vec4(g_apex_colors.text);
    st.Colors[ImGuiCol_FrameBg]          = ImVec4(0.14f, 0.15f, 0.22f, 0.90f);
    st.Colors[ImGuiCol_FrameBgHovered]   = ImVec4(0.20f, 0.22f, 0.32f, 0.95f);
    st.Colors[ImGuiCol_CheckMark]        = abgr_to_vec4(g_apex_colors.accent2);
    st.Colors[ImGuiCol_SliderGrab]       = abgr_to_vec4(g_apex_colors.accent);
    st.Colors[ImGuiCol_SliderGrabActive] = abgr_to_vec4(g_apex_colors.accent2);
    st.Colors[ImGuiCol_Button]           = ImVec4(0.18f, 0.19f, 0.28f, 0.95f);
    st.Colors[ImGuiCol_ButtonHovered]    = abgr_to_vec4(g_apex_colors.accent);
    st.Colors[ImGuiCol_Header]           = abgr_to_vec4(g_apex_colors.accent);
}

static void render_tab_combat(void) {
    ImGui::Columns(2, "combat_cols", false);

    ImGui::BeginChild("combat_left", ImVec2(0, 0), true);
    ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent2), "Aimbot & Ballistics");
    ImGui::Separator();

    bool aim_en = (g_apex.aim_enabled != 0);
    if (ImGui::Checkbox("Enable Aimbot", &aim_en)) g_apex.aim_enabled = aim_en ? 1 : 0;
    ImGui::Combo("Mode", &g_apex.aim_mode, kAimModes, IM_ARRAYSIZE(kAimModes));
    bool auto_legit = (g_apex.aim_auto_legit_spec != 0);
    if (ImGui::Checkbox("Auto-Legit While Spectated", &auto_legit)) g_apex.aim_auto_legit_spec = auto_legit ? 1 : 0;
    ImGui::Combo("Priority", &g_apex.aim_priority, kPriority, IM_ARRAYSIZE(kPriority));
    ImGui::Combo("Target Bone", &g_apex.aim_bone_id, kBones, IM_ARRAYSIZE(kBones));
    bool force_head = (g_apex.aim_force_head_vis != 0);
    if (ImGui::Checkbox("Force Head When Visible", &force_head)) g_apex.aim_force_head_vis = force_head ? 1 : 0;
    bool fov_cir = (g_apex.show_fov_circle != 0);
    if (ImGui::Checkbox("Show Aim FOV Circle", &fov_cir)) g_apex.show_fov_circle = fov_cir ? 1 : 0;
    ImGui::SliderFloat("FOV Radius (deg)", &g_apex.aim_fov_deg, 1.0f, 180.0f, "%.1f");
    ImGui::SliderFloat("Smoothness", &g_apex.aim_smooth, 1.0f, 25.0f, "%.1f");
    ImGui::SliderFloat("Max Step Deg", &g_apex.aim_max_step_deg, 0.5f, 15.0f, "%.1f");
    ImGui::SliderFloat("Micro-Sway", &g_apex.aim_sway_amp, 0.0f, 0.5f, "%.2f");
    ImGui::SliderFloat("Max Distance (m)", &g_apex.aim_max_dist_m, 25.0f, 500.0f, "%.0f m");
    ImGui::Combo("Prediction", &g_apex.aim_predict_mode, kPredModes, IM_ARRAYSIZE(kPredModes));
    ImGui::SliderFloat("Drag Coeff", &g_apex.aim_drag_coeff, 0.0f, 0.35f, "%.2f");
    bool lof = (g_apex.aim_vis_lof_check != 0);
    if (ImGui::Checkbox("Line-Of-Fire Obstruction Guard", &lof)) g_apex.aim_vis_lof_check = lof ? 1 : 0;
    ImGui::EndChild();

    ImGui::NextColumn();
    ImGui::BeginChild("combat_right", ImVec2(0, 0), true);
    ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent2), "Triggerbot, Recoil & Weapon");
    ImGui::Separator();

    bool trig_en = (g_apex.trig_enabled != 0);
    if (ImGui::Checkbox("Enable Triggerbot", &trig_en)) g_apex.trig_enabled = trig_en ? 1 : 0;
    bool trig_team = (g_apex.trig_team_check != 0);
    if (ImGui::Checkbox("Trigger Team Check", &trig_team)) g_apex.trig_team_check = trig_team ? 1 : 0;
    bool trig_ads = (g_apex.trig_require_ads != 0);
    if (ImGui::Checkbox("Require ADS (L2)", &trig_ads)) g_apex.trig_require_ads = trig_ads ? 1 : 0;
    ImGui::SliderFloat("Trigger Max Dist", &g_apex.trig_max_dist_m, 10.0f, 300.0f, "%.0f m");
    ImGui::SliderFloat("Hitbox Tolerance (px)", &g_apex.trig_hitbox_px, 2.0f, 40.0f, "%.1f px");
    ImGui::SliderInt("Pre-Fire Delay (ms)", &g_apex.trig_delay_ms, 0, 250);

    ImGui::Spacing();
    ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent), "Recoil Control (RCS)");
    bool rcs_en = (g_apex.rcs_enabled != 0);
    if (ImGui::Checkbox("Enable Aim-Punch RCS", &rcs_en)) g_apex.rcs_enabled = rcs_en ? 1 : 0;
    ImGui::SliderFloat("Pitch Strength %%", &g_apex.rcs_pitch_pct, 0.0f, 100.0f, "%.0f%%");
    ImGui::SliderFloat("Yaw Strength %%", &g_apex.rcs_yaw_pct, 0.0f, 100.0f, "%.0f%%");

    ImGui::Spacing();
    ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent), "Active Weapon Telemetry");
    ImGui::Text("Weapon: %s", g_apex_telem.active_weapon_name[0] ? g_apex_telem.active_weapon_name : "None");
    ImGui::Text("Launch Speed: %.0f u/s", g_apex_telem.active_proj_speed);
    ImGui::Text("Effective Aim: %s", kAimModes[apex_get_combat_effective_mode()]);
    ImGui::EndChild();

    ImGui::Columns(1);
}

static void render_tab_visuals(void) {
    ImGui::Columns(2, "vis_cols", false);

    ImGui::BeginChild("vis_left", ImVec2(0, 0), true);
    ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent2), "Player ESP & Highlight Glow");
    ImGui::Separator();

    bool esp_en = (g_apex.esp_enabled != 0);
    if (ImGui::Checkbox("Enable Player ESP", &esp_en)) g_apex.esp_enabled = esp_en ? 1 : 0;
    ImGui::Combo("Box Style", &g_apex.esp_box_mode, kBoxModes, IM_ARRAYSIZE(kBoxModes));
    bool hb = (g_apex.esp_health_bar != 0);     if (ImGui::Checkbox("Health Bar", &hb)) g_apex.esp_health_bar = hb ? 1 : 0;
    bool sb = (g_apex.esp_shield_bar != 0);     if (ImGui::Checkbox("Shield Tier Bar", &sb)) g_apex.esp_shield_bar = sb ? 1 : 0;
    bool sk = (g_apex.esp_skeleton != 0);       if (ImGui::Checkbox("22-Segment Skeleton", &sk)) g_apex.esp_skeleton = sk ? 1 : 0;
    bool sn = (g_apex.esp_snaplines != 0);      if (ImGui::Checkbox("Snaplines", &sn)) g_apex.esp_snaplines = sn ? 1 : 0;
    bool nt = (g_apex.esp_name_tag != 0);       if (ImGui::Checkbox("Name Tag", &nt)) g_apex.esp_name_tag = nt ? 1 : 0;
    bool dt = (g_apex.esp_dist_tag != 0);       if (ImGui::Checkbox("Distance Tag (m)", &dt)) g_apex.esp_dist_tag = dt ? 1 : 0;
    bool pm = (g_apex.esp_pred_marker != 0);    if (ImGui::Checkbox("Prediction Marker", &pm)) g_apex.esp_pred_marker = pm ? 1 : 0;
    bool ik = (g_apex.esp_ignore_knocked != 0); if (ImGui::Checkbox("Ignore Knocked", &ik)) g_apex.esp_ignore_knocked = ik ? 1 : 0;
    bool tm = (g_apex.esp_teammates != 0);      if (ImGui::Checkbox("Show Teammates", &tm)) g_apex.esp_teammates = tm ? 1 : 0;
    ImGui::SliderFloat("ESP Max Dist", &g_apex.esp_max_dist_m, 25.0f, 600.0f, "%.0f m");

    ImGui::Spacing();
    bool glow_en = (g_apex.glow_enabled != 0);
    if (ImGui::Checkbox("Enable Entity Highlight Glow", &glow_en)) {
        g_apex.glow_enabled = glow_en ? 1 : 0;
        if (!glow_en) apex_restore_all_game_state();
    }
    ImGui::SliderInt("Glow Context ID", &g_apex.glow_context_id, 1, 32);
    ImGui::SliderInt("Inside Fill Fn", &g_apex.glow_inside_fn, 0, 127);
    ImGui::SliderInt("Outline Edge Fn", &g_apex.glow_outline_fn, 0, 127);
    ImGui::SliderInt("Outline Radius", &g_apex.glow_outline_radius, 8, 128);
    ImGui::ColorEdit3("Glow Visible", g_apex.col_glow_vis);
    ImGui::ColorEdit3("Glow Hidden", g_apex.col_glow_hid);
    ImGui::ColorEdit3("Glow Knocked", g_apex.col_glow_knock);
    ImGui::EndChild();

    ImGui::NextColumn();
    ImGui::BeginChild("vis_right", ImVec2(0, 0), true);
    ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent2), "Loot ESP, Radar & Crosshair");
    ImGui::Separator();

    bool l_en = (g_apex.loot_esp_enabled != 0);
    if (ImGui::Checkbox("Enable Loot ESP", &l_en)) g_apex.loot_esp_enabled = l_en ? 1 : 0;
    bool l_nl = (g_apex.loot_glow_no_los != 0);
    if (ImGui::Checkbox("Loot Highlight (No LOS)", &l_nl)) g_apex.loot_glow_no_los = l_nl ? 1 : 0;
    ImGui::SliderFloat("Loot Max Dist", &g_apex.loot_max_dist_m, 20.0f, 300.0f, "%.0f m");

    static const char* kTiers[] = { "Common", "Rare", "Epic", "Legendary", "Heirloom" };
    for (int i = 0; i < 5; ++i) {
        bool bit = ((g_apex.loot_tier_mask >> i) & 1u) != 0;
        if (ImGui::Checkbox(kTiers[i], &bit)) {
            if (bit) g_apex.loot_tier_mask |= (1u << i);
            else     g_apex.loot_tier_mask &= ~(1u << i);
        }
        if (i < 4) ImGui::SameLine();
    }

    ImGui::Spacing();
    bool rw = (g_apex.rampart_wall_track != 0);
    if (ImGui::Checkbox("Track Rampart Amped Cover", &rw)) g_apex.rampart_wall_track = rw ? 1 : 0;

    ImGui::Spacing();
    ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent), "2D Radar & RUI");
    bool rad_en = (g_apex.radar_enabled != 0);
    if (ImGui::Checkbox("Enable 2D Radar", &rad_en)) g_apex.radar_enabled = rad_en ? 1 : 0;
    bool rad_cir = (g_apex.radar_circular != 0);
    if (ImGui::Checkbox("Circular Mask", &rad_cir)) g_apex.radar_circular = rad_cir ? 1 : 0;
    ImGui::SliderFloat("Radar Radius", &g_apex.radar_radius_px, 50.0f, 180.0f, "%.0f px");
    ImGui::SliderFloat("Radar Range", &g_apex.radar_range_units, 1500.0f, 12000.0f, "%.0f u");
    ImGui::Combo("Crosshair", &g_apex.crosshair_mode, kXhairModes, IM_ARRAYSIZE(kXhairModes));
    ImGui::SliderFloat("Crosshair Size", &g_apex.crosshair_size, 3.0f, 20.0f, "%.1f");
    ImGui::EndChild();

    ImGui::Columns(1);
}

static void render_tab_misc(void) {
    ImGui::Columns(2, "misc_cols", false);

    ImGui::BeginChild("misc_left", ImVec2(0, 0), true);
    ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent2), "Movement, Auto-Swap & HUD");
    ImGui::Separator();

    bool mb = (g_apex.move_mantle_boost != 0);
    if (ImGui::Checkbox("Mantle Boost / Superglide Helper", &mb)) g_apex.move_mantle_boost = mb ? 1 : 0;
    bool asw = (g_apex.auto_armor_swap != 0);
    if (ImGui::Checkbox("Auto Armor Swap Helper", &asw)) g_apex.auto_armor_swap = asw ? 1 : 0;
    bool dmg = (g_apex.auto_armor_only_dmg != 0);
    if (ImGui::Checkbox("Only Swap Same-Tier When Damaged", &dmg)) g_apex.auto_armor_only_dmg = dmg ? 1 : 0;
    ImGui::SliderInt("Min Shield Deficit", &g_apex.auto_armor_min_def, 5, 100);
    bool bpk = (g_apex.auto_backpack_swap != 0);
    if (ImGui::Checkbox("Auto Backpack Upgrade Helper", &bpk)) g_apex.auto_backpack_swap = bpk ? 1 : 0;

    ImGui::Spacing();
    bool spc = (g_apex.hud_spectators != 0);
    if (ImGui::Checkbox("8-Slot Spectator Detector", &spc)) g_apex.hud_spectators = spc ? 1 : 0;
    bool wc = (g_apex.hud_world_coords != 0);
    if (ImGui::Checkbox("Show World Coordinates HUD", &wc)) g_apex.hud_world_coords = wc ? 1 : 0;

    ImGui::Spacing();
    ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent), "HTTP Telemetry & Offset Guard");
    bool http_en = (g_apex.http_server_enabled != 0);
    if (ImGui::Checkbox("Enable Local HTTP Server (9080..9087)", &http_en)) g_apex.http_server_enabled = http_en ? 1 : 0;
    ImGui::Text("HTTP Status: %s (Port %d)", g_apex_telem.http_bound_port > 0 ? "Listening" : "Stopped", g_apex_telem.http_bound_port);
    ImGui::Text("eboot_base: 0x%llX | Offsets: %s",
                (unsigned long long)g_apex_telem.eboot_base,
                g_apex_telem.offsets_verified ? "VERIFIED" : "UNVERIFIED (Dump Needed)");
    if (ImGui::Button("Re-Probe Apex Offsets")) {
        apex_features_probe_offsets();
        apex_toast_push(g_apex_colors.accent2,
                        g_apex_telem.offsets_verified ? "Apex offsets verified" : "Offset probe failed (dump eboot.bin)");
    }
    ImGui::EndChild();

    ImGui::NextColumn();
    ImGui::BeginChild("misc_right", ImVec2(0, 0), true);
    ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent2), "Camera, Cosmetics & Scene");
    ImGui::Separator();

    bool tp = (g_apex.thirdperson_enabled != 0);
    if (ImGui::Checkbox("Third-Person Mode", &tp)) {
        g_apex.thirdperson_enabled = tp ? 1 : 0;
        apex_apply_scene_and_cosmetics_now();
    }
    bool tp_ads = (g_apex.thirdperson_no_ads != 0);
    if (ImGui::Checkbox("Disable Third-Person While ADS", &tp_ads)) g_apex.thirdperson_no_ads = tp_ads ? 1 : 0;
    ImGui::SliderFloat("cam_idealdist", &g_apex.thirdperson_dist, 60.0f, 220.0f, "%.0f");
    ImGui::SliderFloat("Shoulder Offset", &g_apex.thirdperson_shoulder, -40.0f, 60.0f, "%.0f");

    ImGui::Spacing();
    bool hl_en = (g_apex.heirloom_enabled != 0);
    if (ImGui::Checkbox("Heirloom Viewmodel Changer", &hl_en)) g_apex.heirloom_enabled = hl_en ? 1 : 0;
    ImGui::Combo("Heirloom", &g_apex.heirloom_id, kHeirlooms, IM_ARRAYSIZE(kHeirlooms));
    bool sk_en = (g_apex.skin_changer_enabled != 0);
    if (ImGui::Checkbox("Weapon Skin Index Override", &sk_en)) g_apex.skin_changer_enabled = sk_en ? 1 : 0;
    ImGui::SliderInt("Weapon Skin ID", &g_apex.weapon_skin_idx, 0, 32);

    ImGui::Spacing();
    bool lod = (g_apex.scene_override_lod != 0);
    if (ImGui::Checkbox("Override Scene LOD ConVars", &lod)) {
        g_apex.scene_override_lod = lod ? 1 : 0;
        apex_apply_scene_and_cosmetics_now();
    }
    ImGui::SliderFloat("r_lod_switch_scale", &g_apex.scene_lod_scale, 0.25f, 3.0f, "%.2f");
    ImGui::SliderInt("r_lod", &g_apex.scene_r_lod, 0, 4);
    bool sfps = (g_apex.scene_cl_showfps != 0);
    if (ImGui::Checkbox("cl_showfps", &sfps)) g_apex.scene_cl_showfps = sfps ? 1 : 0;

    ImGui::Spacing();
    bool ns = (g_apex.name_spoof_enabled != 0);
    if (ImGui::Checkbox("Player Name Spoofer (UTF-8)", &ns)) g_apex.name_spoof_enabled = ns ? 1 : 0;
    ImGui::InputText("Custom Name", g_apex.name_spoof_text, sizeof(g_apex.name_spoof_text));
    ImGui::EndChild();

    ImGui::Columns(1);
}

static void render_tab_settings(uint64_t now_us) {
    ImGui::Columns(2, "settings_cols", false);

    ImGui::BeginChild("settings_left", ImVec2(0, 0), true);
    ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent2), "Config, Keybind & UI");
    ImGui::Separator();

    for (int i = 0; i < APEX_NUM_PROFILES; ++i) {
        char lbl[24];
        snprintf(lbl, sizeof(lbl), "Profile %d", i + 1);
        if (ImGui::RadioButton(lbl, g_apex.active_profile == i)) g_apex.active_profile = i;
        if (i < APEX_NUM_PROFILES - 1) ImGui::SameLine();
    }
    if (ImGui::Button("Save Profile"))  apex_config_save_profile(g_apex.active_profile);
    ImGui::SameLine();
    if (ImGui::Button("Load Profile"))  apex_config_load_profile(g_apex.active_profile);
    ImGui::SameLine();
    if (ImGui::Button("Reset Defaults")) apex_config_reset_defaults();

    bool autoload = (g_apex.auto_load_config != 0);
    if (ImGui::Checkbox("Auto-Load Config on Boot", &autoload)) {
        g_apex.auto_load_config = autoload ? 1 : 0;
        apex_config_save_autoload();
    }

    ImGui::Spacing();
    char bind_str[48];
    apex_pad_format_combo(g_apex.menu_bind_mask, bind_str, sizeof(bind_str));
    ImGui::Text("Menu Open Bind: %s", bind_str);
    if (apex_pad_is_capturing_bind(now_us)) {
        ImGui::Button("Listening for 1-2 DS4 Buttons...");
    } else if (ImGui::Button("Capture DS4 Bind")) {
        apex_pad_begin_bind_capture(now_us);
    }
    ImGui::SameLine();
    if (ImGui::Button("Cycle Preset")) apex_pad_cycle_bind_preset();

    ImGui::Spacing();
    int prev_theme = g_apex.theme_id;
    if (ImGui::Combo("Theme Preset", &g_apex.theme_id, kThemeNames, IM_ARRAYSIZE(kThemeNames)) &&
        g_apex.theme_id != prev_theme) {
        apex_config_apply_theme_preset(g_apex.theme_id);
    }
    ImGui::Combo("Layout Size", &g_apex.layout_id, kLayoutNames, IM_ARRAYSIZE(kLayoutNames));
    int prev_font = g_apex.font_id;
    if (ImGui::Combo("Menu Font", &g_apex.font_id, kFontNames, IM_ARRAYSIZE(kFontNames)) &&
        g_apex.font_id != prev_font) {
        apex_bridge_set_font(g_apex.font_id);
    }
    ImGui::EndChild();

    ImGui::NextColumn();
    ImGui::BeginChild("settings_right", ImVec2(0, 0), true);
    ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent2), "Colors & Notifications");
    ImGui::Separator();

    bool c_changed = false;
    c_changed |= ImGui::ColorEdit4("Primary Accent", g_apex.col_accent);
    c_changed |= ImGui::ColorEdit4("Secondary Accent", g_apex.col_accent2);
    c_changed |= ImGui::ColorEdit4("Window Background", g_apex.col_bg);
    c_changed |= ImGui::ColorEdit4("Card Surface", g_apex.col_card);
    c_changed |= ImGui::ColorEdit4("Text Color", g_apex.col_text);
    c_changed |= ImGui::ColorEdit4("Border Glow", g_apex.col_border);
    if (c_changed) apex_config_apply_colors();

    ImGui::Spacing();
    bool wm = (g_apex.show_watermark != 0);
    if (ImGui::Checkbox("Top Watermark Pill", &wm)) g_apex.show_watermark = wm ? 1 : 0;
    bool sfps = (g_apex.show_fps != 0);
    if (ImGui::Checkbox("Live FPS Counter", &sfps)) g_apex.show_fps = sfps ? 1 : 0;
    bool psn = (g_apex.ps4_notifications_enabled != 0);
    if (ImGui::Checkbox("PS4 Orbis Notifications", &psn)) g_apex.ps4_notifications_enabled = psn ? 1 : 0;
    bool tst = (g_apex.show_toast_popups != 0);
    if (ImGui::Checkbox("In-Overlay Toasts", &tst)) g_apex.show_toast_popups = tst ? 1 : 0;
    if (ImGui::Button("Send Test Apex Notification")) {
        apex_notify(apex_notify_stage_png_icon(g_apex_telem.title_id),
                    "%s %s\nPortal: %s | Offsets %s",
                    APEX_FULL_TITLE, APEX_VERSION_STR, APEX_PORTAL_HOST,
                    g_apex_telem.offsets_verified ? "OK" : "Pending Dump");
        apex_toast_push(g_apex_colors.accent2, "Dispatched PS4 Apex notification");
    }
    ImGui::EndChild();

    ImGui::Columns(1);
}

extern "C" void apex_menu_render_frame(uint64_t now_us) {
    if (!apex_bridge_is_ready()) return;

    draw_watermark_pill(now_us);
    draw_startup_bind_banner(now_us);
    draw_overlay_toasts(now_us);

    if (!g_apex.menu_open) return;

    apply_imgui_theme_style();
    float scale = apex_bridge_dpi_scale();
    static const float kW[3] = { 920.0f, 760.0f, 1080.0f };
    static const float kH[3] = { 590.0f, 500.0f, 670.0f };
    int lid = (g_apex.layout_id >= 0 && g_apex.layout_id < APEX_LAYOUT_COUNT) ? g_apex.layout_id : 0;
    ImVec2 win_sz(kW[lid] * scale, kH[lid] * scale);

    ImGui::SetNextWindowSize(win_sz, ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2((g_apex_screen_w - win_sz.x) * 0.5f, (g_apex_screen_h - win_sz.y) * 0.5f),
                            ImGuiCond_FirstUseEver);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize;
    if (!ImGui::Begin(APEX_FULL_TITLE, nullptr, flags)) {
        ImGui::End();
        return;
    }

    ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent), APEX_BRAND_LEFT);
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::TextColored(abgr_to_vec4(g_apex_colors.accent2), "%s Apex", APEX_BRAND_RIGHT);
    ImGui::SameLine();
    ImGui::TextDisabled("%s | %s", APEX_VERSION_STR, g_apex_telem.title_id[0] ? g_apex_telem.title_id : "R5ps4");

    ImGui::Separator();
    static const char* kTabLabels[] = { "Combat", "Visuals & Loot", "World & Misc", "Settings" };
    for (int t = 0; t < 4; ++t) {
        if (t > 0) ImGui::SameLine();
        bool active = (g_apex.active_tab == t);
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, abgr_to_vec4(g_apex_colors.accent));
        if (ImGui::Button(kTabLabels[t], ImVec2(150.0f * scale, 32.0f * scale))) {
            g_apex.active_tab = t;
        }
        if (active) ImGui::PopStyleColor();
    }
    ImGui::Separator();

    switch (g_apex.active_tab) {
    case APEX_TAB_COMBAT:   render_tab_combat(); break;
    case APEX_TAB_VISUALS:  render_tab_visuals(); break;
    case APEX_TAB_MISC:     render_tab_misc(); break;
    case APEX_TAB_SETTINGS: render_tab_settings(now_us); break;
    default:                render_tab_combat(); break;
    }

    ImGui::End();
}
