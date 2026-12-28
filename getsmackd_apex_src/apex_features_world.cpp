// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_features_world.cpp
// C++17 / apex_features_world.cpp / PS4 Orbis PRX / #GetSmackd Apex Legends

#include "apex_features.h"
#include "apex_offsets.h"
#include "apex_notify.h"
#include "apex_pad_input.h"
#include "apex_render_bridge.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

extern "C" {
int32_t sceKernelLoadStartModule(const char* moduleFileName, size_t args, const void* argp, uint32_t flags, const void* opt, int32_t* res);
int32_t sceKernelDlsym(int32_t handle, const char* symbol, void** addrp);
int32_t sceKernelMprotect(const void* addr, size_t len, int32_t prot);
}

typedef int32_t (*fn_vq_t)(const void*, int32_t, ApexVirtualQueryInfo*, size_t);
typedef int32_t (*fn_net_socket_t)(const char*, int32_t, int32_t, int32_t);
typedef int32_t (*fn_net_bind_t)(int32_t, const void*, uint32_t);
typedef int32_t (*fn_net_listen_t)(int32_t, int32_t);
typedef int32_t (*fn_net_accept_t)(int32_t, void*, uint32_t*);
typedef int32_t (*fn_net_recv_t)(int32_t, void*, size_t, int32_t);
typedef int32_t (*fn_net_send_t)(int32_t, const void*, size_t, int32_t);
typedef int32_t (*fn_net_close_t)(int32_t);
typedef int32_t (*fn_net_setsockopt_t)(int32_t, int32_t, int32_t, const void*, uint32_t);

static fn_vq_t             p_sceKernelVirtualQuery = nullptr;
static fn_net_socket_t     p_sceNetSocket          = nullptr;
static fn_net_bind_t       p_sceNetBind            = nullptr;
static fn_net_listen_t     p_sceNetListen          = nullptr;
static fn_net_accept_t     p_sceNetAccept          = nullptr;
static fn_net_recv_t       p_sceNetRecv            = nullptr;
static fn_net_send_t       p_sceNetSend            = nullptr;
static fn_net_close_t      p_sceNetSocketClose     = nullptr;
static fn_net_setsockopt_t p_sceNetSetsockopt      = nullptr;
static bool                g_apis_resolved         = false;

extern "C" void apex_combat_step(uintptr_t eboot_base, uintptr_t local_player, const float* view_proj, uint64_t now_us, uint32_t pad_mask);

namespace {

static constexpr const char* kHeirloomModels[] = {
    nullptr,
    "mdl/weapons/kunai/wraith_kunai_v21.rmdl",
    "mdl/weapons/raptor_bite/raptor_bite_v21.rmdl",
    "mdl/weapons/drumsticks/lifeline_drumsticks_v21.rmdl",
    "mdl/weapons/boxing_gloves/boxing_gloves_v21.rmdl",
    "mdl/weapons/butterfly_knife/butterfly_knife_v21.rmdl",
    "mdl/weapons/deadmans_curve/deadmans_curve_v21.rmdl",
    "mdl/weapons/buster_sword/buster_sword_v21.rmdl",
    "mdl/techart/mshop/weapons/class/heirloom/agnostic/v24_maniaworld/heirloom_hooksword/heirloom_hooksword.rmdl"
};

static constexpr uint32_t kHighlightFieldOffsets[12] = {
    0x228, 0x230, 0x238, 0x240, 0x250, 0x258, 0x25C, 0x29C, 0x2B8, 0x2C0, 0x2C8, 0x2D0
};

struct GlowBackupSlot {
    uintptr_t ent;
    uint32_t  saved[12];
    bool      captured;
};

struct VtableHookRec {
    uintptr_t* slot;
    uintptr_t  orig;
    uintptr_t  detour;
    bool       installed;
};

static GlowBackupSlot g_glow_backups[64];
static VtableHookRec  g_vtable_highlight{};
static VtableHookRec  g_vtable_thirdperson{};
static bool           g_prev_spectated     = false;
static float          g_rot_xhair_ang      = 0.0f;
static bool           g_mantle_armed       = false;
static float          g_mantle_end_time    = 0.0f;

// Scene & Name backup
static float   g_orig_lod_scale = 1.0f;
static int32_t g_orig_r_lod     = 0;
static int32_t g_orig_showfps   = 0;
static bool    g_scene_captured = false;
static char    g_orig_player_name[64];
static bool    g_name_captured  = false;
static uint64_t g_name_retry_us = 0;
static int32_t  g_name_retries  = 0;

// HTTP Telemetry server state (ports 9080..9087)
static int32_t  g_http_listen_fd = -1;
static int32_t  g_http_port      = 0;
static uint64_t g_rl_window_us   = 0;
static uint32_t g_rl_count       = 0;

static uintptr_t resolve_entity_from_handle(uintptr_t eboot_base, uint32_t handle) {
    if (handle == 0xFFFFFFFFu || (handle & 0x3FFFu) >= 0x4000u) return 0;
    uintptr_t list_base = eboot_base + (g_apex_telem.mag_bias_active ? APX_RVA_ENTITY_LIST_MAG : APX_RVA_ENTITY_LIST);
    ApexEntitySlot slot{};
    if (!apex_safe_read((const void*)(list_base + (size_t)(handle & 0x3FFFu) * sizeof(ApexEntitySlot)), &slot, sizeof(slot))) {
        return 0;
    }
    if (slot.serial != (handle >> 16) || !apex_is_valid_ptr((const void*)slot.entityPtr)) return 0;
    return slot.entityPtr;
}

static bool world_to_screen(const float* m, const ApexVec3& world, ApexVec2& out) {
    if (!m) return false;
    float w = m[12] * world.x + m[13] * world.y + m[14] * world.z + m[15];
    if (w < 0.001f) return false;
    float inv_w = 1.0f / w;
    float nx = (m[0] * world.x + m[1] * world.y + m[2] * world.z + m[3]) * inv_w;
    float ny = (m[4] * world.x + m[5] * world.y + m[6] * world.z + m[7]) * inv_w;
    out.x = (g_apex_screen_w * 0.5f) * (1.0f + nx);
    out.y = (g_apex_screen_h * 0.5f) * (1.0f - ny);
    return apex_is_finite_f32(out.x) && apex_is_finite_f32(out.y);
}

static uint32_t shield_tier_color(int32_t max_shield) {
    if (max_shield >= 125) return 0xFFFF3848u; // Red Evo
    if (max_shield >= 100) return 0xFFD848A8u; // Purple
    if (max_shield >= 75)  return 0xFFFC9630u; // Blue
    if (max_shield >= 50)  return 0xFFFFFFFFu; // White
    return 0xFF888888u;
}

static int32_t shield_to_tier(int32_t max_shield) {
    if (max_shield >= 125) return 5;
    if (max_shield >= 100) return 3;
    if (max_shield >= 75)  return 2;
    if (max_shield >= 50)  return 1;
    return 0;
}

static uint32_t loot_rarity_color(uint32_t r) {
    switch (r) {
        case 4: return 0xFF3636FFu; // Heirloom Red
        case 3: return 0xFF3CE0FCu; // Gold
        case 2: return 0xFFF055C0u; // Purple
        case 1: return 0xFFFC9630u; // Blue
        default: return 0xFFEEEEEEu;
    }
}

static void restore_glow_slot(GlowBackupSlot& slot) {
    if (!slot.captured || !apex_is_valid_ptr((const void*)slot.ent)) return;
    for (int i = 0; i < 12; ++i) {
        apex_safe_write_rw((void*)(slot.ent + kHighlightFieldOffsets[i]), &slot.saved[i], sizeof(uint32_t));
    }
    slot.captured = false;
    slot.ent      = 0;
}

static void apply_player_glow(uintptr_t eboot_base, uintptr_t ent, int slot_idx, bool visible, bool knocked) {
    GlowBackupSlot& bk = g_glow_backups[slot_idx & 63];
    if (!g_apex.glow_enabled) {
        restore_glow_slot(bk);
        return;
    }
    if (!bk.captured || bk.ent != ent) {
        bk.ent = ent;
        bool ok = true;
        for (int i = 0; i < 12; ++i) {
            if (!apex_safe_read((const void*)(ent + kHighlightFieldOffsets[i]), &bk.saved[i], sizeof(uint32_t))) {
                ok = false;
                break;
            }
        }
        bk.captured = ok;
    }

    uint8_t ctx = (uint8_t)(g_apex.glow_context_id > 0 ? g_apex.glow_context_id : 1);
    uint8_t one = 1, two = 2;
    apex_safe_write_rw((void*)(ent + 0x29Cu), &ctx, 1);
    apex_safe_write_rw((void*)(ent + 0x2B8u), &one, 1);
    apex_safe_write_rw((void*)(ent + 0x2BCu), &two, 1);

    uintptr_t settings_base = 0;
    if (apex_safe_read((const void*)(eboot_base + APX_RVA_HIGHLIGHT_SETTINGS), &settings_base, sizeof(settings_base)) &&
        apex_is_valid_ptr((const void*)settings_base)) {
        const float* col = knocked ? g_apex.col_glow_knock : (visible ? g_apex.col_glow_vis : g_apex.col_glow_hid);
        uintptr_t entry = settings_base + (size_t)ctx * 0x34u;
        uint8_t funcs[3] = { (uint8_t)g_apex.glow_inside_fn, (uint8_t)g_apex.glow_outline_fn, (uint8_t)g_apex.glow_outline_radius };
        apex_safe_write_rw((void*)(entry + 0x00u), funcs, sizeof(funcs));
        apex_safe_write_rw((void*)(entry + 0x04u), col, sizeof(float) * 3);
    }
}

static bool validate_utf8_name(const char* s, bool allow_empty) {
    if (!s) return false;
    size_t len = 0;
    while (len < 64 && s[len] != '\0') ++len;
    if (len == 0) return allow_empty;
    if (len >= 64) return false;
    bool visible = false;
    for (size_t i = 0; i < len; ++i) {
        uint8_t b = (uint8_t)s[i];
        if (b < 0x20u || b == 0x7Fu) return false;
        if (b != ' ') visible = true;
    }
    return visible;
}

static uintptr_t cas_uintptr(uintptr_t* slot, uintptr_t expected, uintptr_t desired) {
#if defined(__clang__) || defined(__GNUC__)
    return __sync_val_compare_and_swap(slot, expected, desired);
#else
    uintptr_t prev = *slot;
    if (prev == expected) *slot = desired;
    return prev;
#endif
}

static uintptr_t hook_highlight_stub(uintptr_t self) {
    typedef uintptr_t (*orig_t)(uintptr_t);
    auto orig = reinterpret_cast<orig_t>(g_vtable_highlight.orig);
    return orig ? orig(self) : 0;
}

static bool hook_thirdperson_check(uintptr_t ent) {
    if (g_apex.thirdperson_enabled) {
        if (!g_apex.thirdperson_no_ads || (apex_pad_get_held_mask() & APX_PAD_L2) == 0) {
            return true;
        }
    }
    typedef bool (*orig_tp_t)(uintptr_t);
    auto orig = reinterpret_cast<orig_tp_t>(g_vtable_thirdperson.orig);
    return orig ? orig(ent) : false;
}

static void draw_crosshair_and_fov(void) {
    float cx = g_apex_screen_w * 0.5f;
    float cy = g_apex_screen_h * 0.5f;

    if (g_apex.show_fov_circle && g_apex.aim_fov_deg > 0.0f) {
        float rad = (g_apex.aim_fov_deg / 90.0f) * (g_apex_screen_h * 0.5f);
        if (rad < 10.0f) rad = 10.0f;
        apex_overlay_circle(cx, cy, rad, 0x78FFFFFFu, 48, 1.25f);
    }

    uint32_t xcol = g_apex_colors.accent2;
    float sz  = g_apex.crosshair_size;
    float gap = g_apex.crosshair_gap;

    switch (g_apex.crosshair_mode) {
    case APEX_XHAIR_CROSS:
        if (g_apex.crosshair_outline) {
            apex_overlay_line(cx - gap - sz, cy, cx - gap, cy, 0xCC000000u, 3.0f);
            apex_overlay_line(cx + gap, cy, cx + gap + sz, cy, 0xCC000000u, 3.0f);
            apex_overlay_line(cx, cy - gap - sz, cx, cy - gap, 0xCC000000u, 3.0f);
            apex_overlay_line(cx, cy + gap, cx, cy + gap + sz, 0xCC000000u, 3.0f);
        }
        apex_overlay_line(cx - gap - sz, cy, cx - gap, cy, xcol, 1.5f);
        apex_overlay_line(cx + gap, cy, cx + gap + sz, cy, xcol, 1.5f);
        apex_overlay_line(cx, cy - gap - sz, cx, cy - gap, xcol, 1.5f);
        apex_overlay_line(cx, cy + gap, cx, cy + gap + sz, xcol, 1.5f);
        break;
    case APEX_XHAIR_CIRCLE:
        if (g_apex.crosshair_outline) apex_overlay_circle(cx, cy, sz, 0xCC000000u, 24, 3.0f);
        apex_overlay_circle(cx, cy, sz, xcol, 24, 1.5f);
        break;
    case APEX_XHAIR_DOT:
        apex_overlay_rect(cx - 2.0f, cy - 2.0f, 4.0f, 4.0f, xcol, 1.0f, 1);
        break;
    case APEX_XHAIR_ROTATE: {
        g_rot_xhair_ang += 0.045f;
        float r = sz + 3.0f;
        float dx = cosf(g_rot_xhair_ang) * r, dy = sinf(g_rot_xhair_ang) * r;
        float px = -dy, py = dx;
        apex_overlay_line(cx - px, cy - py, cx + px, cy + py, xcol, 1.2f);
        apex_overlay_line(cx - dx, cy - dy, cx + dx, cy + dy, xcol, 1.2f);
        break;
    }
    default:
        break;
    }
}

static void render_radar_widget(uintptr_t eboot_base, uintptr_t local_player, int32_t local_team, const ApexVec3& local_org) {
    if (!g_apex.radar_enabled) return;
    float cx = g_apex.radar_pos_x;
    float cy = g_apex.radar_pos_y;
    float r  = (g_apex.radar_radius_px > 20.0f) ? g_apex.radar_radius_px : 95.0f;

    if (g_apex.radar_circular) {
        apex_overlay_circle_filled(cx, cy, r, 0xB80E1018u, 36);
        apex_overlay_circle(cx, cy, r, g_apex_colors.border, 36, 1.5f);
    } else {
        apex_overlay_rect(cx - r, cy - r, r * 2.0f, r * 2.0f, 0xB80E1018u, 1.0f, 1);
        apex_overlay_rect(cx - r, cy - r, r * 2.0f, r * 2.0f, g_apex_colors.border, 1.5f, 0);
    }
    apex_overlay_line(cx - r, cy, cx + r, cy, 0x38FFFFFFu, 1.0f);
    apex_overlay_line(cx, cy - r, cx, cy + r, 0x38FFFFFFu, 1.0f);
    apex_overlay_circle_filled(cx, cy, 3.5f, 0xFF38E848u, 12);

    ApexQAngle ang{};
    apex_safe_read((const void*)(local_player + APX_ENT_VIEW_ANGLES), &ang, sizeof(ang));
    float yaw_rad = (ang.yaw - 90.0f) * (3.14159265f / 180.0f);
    float s = sinf(yaw_rad), c = cosf(yaw_rad);
    float range = (g_apex.radar_range_units > 100.0f) ? g_apex.radar_range_units : 6000.0f;

    uintptr_t list_base = eboot_base + (g_apex_telem.mag_bias_active ? APX_RVA_ENTITY_LIST_MAG : APX_RVA_ENTITY_LIST);
    for (int idx = 1; idx <= 64; ++idx) {
        ApexEntitySlot slot{};
        if (!apex_safe_read((const void*)(list_base + (size_t)idx * sizeof(ApexEntitySlot)), &slot, sizeof(slot))) continue;
        uintptr_t ent = slot.entityPtr;
        if (!apex_is_valid_ptr((const void*)ent) || ent == local_player) continue;

        int32_t life = 1, hp = 0, team = 0, bleed = 0;
        apex_safe_read((const void*)(ent + APX_ENT_LIFE_STATE), &life, sizeof(life));
        apex_safe_read((const void*)(ent + APX_ENT_HEALTH), &hp, sizeof(hp));
        apex_safe_read((const void*)(ent + APX_ENT_TEAM), &team, sizeof(team));
        apex_safe_read((const void*)(ent + APX_ENT_BLEEDOUT_STATE), &bleed, sizeof(bleed));
        if (life != 0 || hp <= 0 || team == local_team) continue;

        ApexVec3 org{};
        if (!apex_safe_read((const void*)(ent + APX_ENT_ORIGIN), &org, sizeof(org))) continue;
        float dx = org.x - local_org.x, dy = org.y - local_org.y;
        float rx = (dx * c - dy * s) / range * r;
        float ry = (dx * s + dy * c) / range * r;
        if (g_apex.radar_circular) {
            float d2 = rx * rx + ry * ry;
            if (d2 > (r - 4.0f) * (r - 4.0f)) {
                float sc = (r - 4.0f) / sqrtf(d2);
                rx *= sc; ry *= sc;
            }
        } else {
            rx = apex_clamp_f32(rx, -(r - 4.0f), r - 4.0f);
            ry = apex_clamp_f32(ry, -(r - 4.0f), r - 4.0f);
        }
        uint32_t col = bleed > 0 ? 0xFF60A0FFu : 0xFF4048FFu;
        apex_overlay_circle_filled(cx + rx, cy - ry, 3.5f, col, 10);
    }
}

static void step_spectator_and_hud(uintptr_t eboot_base, uintptr_t local_player, const ApexVec3& local_org) {
    uint32_t local_idx = 0;
    apex_safe_read((const void*)(local_player + APX_ENT_INDEX), &local_idx, sizeof(local_idx));
    uintptr_t list_base  = eboot_base + (g_apex_telem.mag_bias_active ? APX_RVA_ENTITY_LIST_MAG : APX_RVA_ENTITY_LIST);
    uintptr_t names_base = eboot_base + (g_apex_telem.mag_bias_active ? APX_RVA_PLAYER_NAMES_MAG : APX_RVA_PLAYER_NAMES);

    int32_t spec_count = 0;
    for (int32_t idx = 1; idx <= 128; ++idx) {
        ApexEntitySlot slot{};
        if (!apex_safe_read((const void*)(list_base + (size_t)idx * sizeof(ApexEntitySlot)), &slot, sizeof(slot))) continue;
        uintptr_t ent = slot.entityPtr;
        if (!apex_is_valid_ptr((const void*)ent) || ent == local_player) continue;

        int32_t life = 0, obs_mode = 0;
        uint32_t obs_target = 0;
        apex_safe_read((const void*)(ent + APX_ENT_LIFE_STATE), &life, sizeof(life));
        if (life == 0) continue;
        apex_safe_read((const void*)(ent + APX_ENT_OBSERVER_MODE), &obs_mode, sizeof(obs_mode));
        if (obs_mode <= 0) continue;
        apex_safe_read((const void*)(ent + APX_ENT_OBSERVER_TARGET), &obs_target, sizeof(obs_target));
        if ((obs_target & 0x3FFFu) != (local_idx & 0x3FFFu)) continue;

        if (spec_count < 8) {
            apex_safe_read((const void*)(names_base + (size_t)idx * 0x20u),
                           g_apex_telem.spectator_names[spec_count], 31);
            g_apex_telem.spectator_names[spec_count][31] = '\0';
            if (!g_apex_telem.spectator_names[spec_count][0]) {
                snprintf(g_apex_telem.spectator_names[spec_count], 32, "Spectator %d", idx);
            }
        }
        spec_count++;
    }

    g_apex_telem.spectator_count = spec_count;
    g_apex_telem.spectated       = (spec_count > 0) ? 1 : 0;

    if (g_apex_telem.spectated && !g_prev_spectated) {
        apex_toast_push(0xFF3848FFu, g_apex.aim_auto_legit_spec
            ? "SPECTATED (%d) - Auto Legit Aim" : "SPECTATED BY %d PLAYER(S)", spec_count);
    }
    g_prev_spectated = (g_apex_telem.spectated != 0);

    if (g_apex.hud_world_coords) {
        char coords[96];
        snprintf(coords, sizeof(coords), "POS: %.1f, %.1f, %.1f", local_org.x, local_org.y, local_org.z);
        apex_overlay_text(18.0f, 48.0f, coords, g_apex_colors.text);
    }

    if (g_apex.hud_spectators && g_apex_telem.spectator_count > 0) {
        int shown = (g_apex_telem.spectator_count < 8) ? g_apex_telem.spectator_count : 8;
        float x = 18.0f, y = 78.0f;
        apex_overlay_rect(x, y, 224.0f, 24.0f + (float)shown * 18.0f, 0xCC161018u, 1.0f, 1);
        apex_overlay_rect(x, y, 224.0f, 24.0f + (float)shown * 18.0f, 0xFF3848FFu, 1.2f, 0);
        char hdr[48];
        snprintf(hdr, sizeof(hdr), "SPECTATORS (%d)", g_apex_telem.spectator_count);
        apex_overlay_text(x + 8.0f, y + 4.0f, hdr, 0xFF4860FFu);
        for (int i = 0; i < shown; ++i) {
            apex_overlay_text(x + 10.0f, y + 24.0f + (float)i * 18.0f, g_apex_telem.spectator_names[i], 0xFFFFFFFFu);
        }
    }
}

static void step_player_esp_and_glow(
    uintptr_t eboot_base,
    uintptr_t local_player,
    int32_t local_team,
    const ApexVec3& local_org,
    const float* view_proj) {
    uintptr_t list_base  = eboot_base + (g_apex_telem.mag_bias_active ? APX_RVA_ENTITY_LIST_MAG : APX_RVA_ENTITY_LIST);
    uintptr_t names_base = eboot_base + (g_apex_telem.mag_bias_active ? APX_RVA_PLAYER_NAMES_MAG : APX_RVA_PLAYER_NAMES);

    int32_t tracked = 0;
    for (int32_t idx = 1; idx <= 64; ++idx) {
        ApexEntitySlot slot{};
        if (!apex_safe_read((const void*)(list_base + (size_t)idx * sizeof(ApexEntitySlot)), &slot, sizeof(slot))) {
            restore_glow_slot(g_glow_backups[idx - 1]);
            continue;
        }
        uintptr_t ent = slot.entityPtr;
        if (!apex_is_valid_ptr((const void*)ent) || ent == local_player) {
            restore_glow_slot(g_glow_backups[idx - 1]);
            continue;
        }

        int32_t life = 1, hp = 0, max_hp = 100, sh = 0, max_sh = 0, team = 0, bleed = 0;
        apex_safe_read((const void*)(ent + APX_ENT_LIFE_STATE), &life, sizeof(life));
        apex_safe_read((const void*)(ent + APX_ENT_HEALTH), &hp, sizeof(hp));
        apex_safe_read((const void*)(ent + APX_ENT_MAX_HEALTH), &max_hp, sizeof(max_hp));
        apex_safe_read((const void*)(ent + APX_ENT_SHIELD), &sh, sizeof(sh));
        apex_safe_read((const void*)(ent + APX_ENT_MAX_SHIELD), &max_sh, sizeof(max_sh));
        apex_safe_read((const void*)(ent + APX_ENT_TEAM), &team, sizeof(team));
        apex_safe_read((const void*)(ent + APX_ENT_BLEEDOUT_STATE), &bleed, sizeof(bleed));

        if (life != 0 || hp <= 0 || (!g_apex.esp_teammates && team == local_team)) {
            restore_glow_slot(g_glow_backups[idx - 1]);
            continue;
        }

        tracked++;
        apply_player_glow(eboot_base, ent, idx - 1, true, bleed > 0);

        if (!g_apex.esp_enabled || !view_proj) continue;
        if (g_apex.esp_ignore_knocked && bleed > 0) continue;

        ApexVec3 org{};
        if (!apex_safe_read((const void*)(ent + APX_ENT_ORIGIN), &org, sizeof(org))) continue;
        float dx = org.x - local_org.x, dy = org.y - local_org.y, dz = org.z - local_org.z;
        float dist_m = sqrtf(dx * dx + dy * dy + dz * dz) / 39.37f;
        if (dist_m > g_apex.esp_max_dist_m) continue;

        ApexVec3 head_pos{ org.x, org.y, org.z + (bleed > 0 ? 30.0f : 70.0f) };
        ApexVec2 sf{}, sh2{};
        if (!world_to_screen(view_proj, org, sf) || !world_to_screen(view_proj, head_pos, sh2)) continue;

        float box_h = fabsf(sf.y - sh2.y) * 1.15f;
        if (box_h < 4.0f) continue;
        float box_w = box_h * 0.52f;
        float bx = sf.x - box_w * 0.5f;
        float by = sh2.y - box_h * 0.08f;
        uint32_t box_col = (bleed > 0) ? 0xFF60A0FFu : 0xFF32FF64u;

        if (g_apex.esp_box_mode == 1) {
            apex_overlay_rect(bx, by, box_w, box_h, box_col, 1.5f, 0);
        } else if (g_apex.esp_box_mode == 2) {
            float cw = box_w * 0.25f, ch = box_h * 0.22f;
            apex_overlay_line(bx, by, bx + cw, by, box_col, 1.5f);
            apex_overlay_line(bx, by, bx, by + ch, box_col, 1.5f);
            apex_overlay_line(bx + box_w, by, bx + box_w - cw, by, box_col, 1.5f);
            apex_overlay_line(bx + box_w, by, bx + box_w, by + ch, box_col, 1.5f);
            apex_overlay_line(bx, by + box_h, bx + cw, by + box_h, box_col, 1.5f);
            apex_overlay_line(bx, by + box_h, bx, by + box_h - ch, box_col, 1.5f);
            apex_overlay_line(bx + box_w, by + box_h, bx + box_w - cw, by + box_h, box_col, 1.5f);
            apex_overlay_line(bx + box_w, by + box_h, bx + box_w, by + box_h - ch, box_col, 1.5f);
        }

        if (g_apex.esp_health_bar) {
            float frac = apex_clamp_f32((float)hp / (float)(max_hp > 0 ? max_hp : 100), 0.0f, 1.0f);
            apex_overlay_rect(bx - 6.0f, by, 3.0f, box_h, 0xAA000000u, 1.0f, 1);
            apex_overlay_rect(bx - 6.0f, by + box_h * (1.0f - frac), 3.0f, box_h * frac, 0xFF38E848u, 1.0f, 1);
        }
        if (g_apex.esp_shield_bar && max_sh > 0) {
            float frac = apex_clamp_f32((float)sh / (float)max_sh, 0.0f, 1.0f);
            apex_overlay_rect(bx - 10.0f, by, 3.0f, box_h, 0xAA000000u, 1.0f, 1);
            apex_overlay_rect(bx - 10.0f, by + box_h * (1.0f - frac), 3.0f, box_h * frac, shield_tier_color(max_sh), 1.0f, 1);
        }
        if (g_apex.esp_snaplines) {
            apex_overlay_line(g_apex_screen_w * 0.5f, g_apex_screen_h, sf.x, sf.y, box_col, 1.0f);
        }
        if (g_apex.esp_name_tag || g_apex.esp_dist_tag) {
            char name[32]{"Enemy"};
            apex_safe_read((const void*)(names_base + (size_t)idx * 0x20u), name, 31);
            name[31] = '\0';
            char tag[64]{};
            if (g_apex.esp_name_tag && g_apex.esp_dist_tag) snprintf(tag, sizeof(tag), "%s [%.0fm]", name, dist_m);
            else if (g_apex.esp_name_tag) snprintf(tag, sizeof(tag), "%s", name);
            else snprintf(tag, sizeof(tag), "%.0fm", dist_m);
            apex_overlay_text(bx, by - 14.0f, tag, 0xFFFFFFFFu);
        }
    }
    g_apex_telem.tracked_players = tracked;
}

static void step_loot_esp(uintptr_t eboot_base, const ApexVec3& local_org, const float* view_proj) {
    if (!g_apex.loot_esp_enabled || !view_proj) {
        g_apex_telem.tracked_loot = 0;
        return;
    }

    typedef uintptr_t (*get_item_data_t)(uint32_t);
    auto get_item_data = reinterpret_cast<get_item_data_t>(eboot_base + APX_RVA_ITEM_DATA_FN);
    uintptr_t list_base = eboot_base + (g_apex_telem.mag_bias_active ? APX_RVA_ENTITY_LIST_MAG : APX_RVA_ENTITY_LIST);

    int32_t shown = 0;
    for (int32_t idx = 128; idx < 8192 && shown < 48; ++idx) {
        ApexEntitySlot slot{};
        if (!apex_safe_read((const void*)(list_base + (size_t)idx * sizeof(ApexEntitySlot)), &slot, sizeof(slot))) continue;
        uintptr_t ent = slot.entityPtr;
        if (!apex_is_valid_ptr((const void*)ent)) continue;

        uintptr_t sig_ptr = 0;
        if (!apex_safe_read((const void*)(ent + APX_ENT_SIGNIFIER_NAME), &sig_ptr, sizeof(sig_ptr)) ||
            !apex_is_valid_ptr((const void*)sig_ptr)) continue;
        char sig[24]{};
        apex_safe_read((const void*)sig_ptr, sig, sizeof(sig) - 1);
        if (strcmp(sig, "prop_survival") != 0) continue;

        ApexVec3 org{};
        if (!apex_safe_read((const void*)(ent + APX_ENT_ORIGIN), &org, sizeof(org))) continue;
        float dx = org.x - local_org.x, dy = org.y - local_org.y, dz = org.z - local_org.z;
        float dist_m = sqrtf(dx * dx + dy * dy + dz * dz) / 39.37f;
        if (dist_m > g_apex.loot_max_dist_m) continue;

        uint32_t script_int = 0;
        apex_safe_read((const void*)(ent + APX_ENT_SCRIPT_INT), &script_int, sizeof(script_int));
        uint32_t tier = 0, cat = 9;
        char label[32]{"Item"};
        uintptr_t item_data = apex_is_valid_ptr((const void*)get_item_data) ? get_item_data(script_int) : 0;
        if (apex_is_valid_ptr((const void*)item_data)) {
            uint32_t rt = 0, rc = 9;
            apex_safe_read((const void*)(item_data + 0x0Cu), &rt, sizeof(rt));
            apex_safe_read((const void*)(item_data + 0x10u), &rc, sizeof(rc));
            tier = (rt <= 4u) ? rt : 0;
            cat  = (rc <= 9u) ? rc : 9;
            uintptr_t name_p = 0;
            if (apex_safe_read((const void*)(item_data + 0x00u), &name_p, sizeof(name_p)) &&
                apex_is_valid_ptr((const void*)name_p)) {
                apex_safe_read((const void*)name_p, label, sizeof(label) - 1);
                label[sizeof(label) - 1] = '\0';
            }
        }
        if (((g_apex.loot_tier_mask >> tier) & 1u) == 0) continue;
        if (((g_apex.loot_cat_mask  >> cat)  & 1u) == 0) continue;

        if (g_apex.loot_glow_no_los) {
            uint8_t ctx = (uint8_t)(20u + tier);
            uint8_t en = 1;
            apex_safe_write_rw((void*)(ent + 0x29Cu), &ctx, 1);
            apex_safe_write_rw((void*)(ent + 0x2B8u), &en, 1);
        }

        ApexVec2 sp{};
        if (world_to_screen(view_proj, org, sp)) {
            char tag[48];
            snprintf(tag, sizeof(tag), "%s [%.0fm]", label, dist_m);
            apex_overlay_text(sp.x, sp.y, tag, loot_rarity_color(tier));
        }
        shown++;
    }
    g_apex_telem.tracked_loot = shown;
}

static void step_movement_and_auto_swap(uintptr_t eboot_base, uintptr_t local_player, uint32_t pad_mask) {
    int32_t sh = 0, max_sh = 0;
    apex_safe_read((const void*)(local_player + APX_ENT_SHIELD), &sh, sizeof(sh));
    apex_safe_read((const void*)(local_player + APX_ENT_MAX_SHIELD), &max_sh, sizeof(max_sh));
    g_apex_telem.local_armor_tier = shield_to_tier(max_sh);

    if (g_apex.move_mantle_boost) {
        uint8_t trav = 0;
        float m_end = 0.0f, m_prog = 0.0f, curtime = 0.0f;
        uintptr_t curtime_ptr = 0;
        apex_safe_read((const void*)(eboot_base + APX_RVA_NW_CURTIME_PTR), &curtime_ptr, sizeof(curtime_ptr));
        if (apex_is_valid_ptr((const void*)curtime_ptr)) {
            apex_safe_read((const void*)curtime_ptr, &curtime, sizeof(curtime));
        }
        apex_safe_read((const void*)(local_player + APX_ENT_TRAVERSAL_STATE), &trav, sizeof(trav));
        apex_safe_read((const void*)(local_player + APX_ENT_MANTLE_STATE_B), &m_end, sizeof(m_end));
        apex_safe_read((const void*)(local_player + APX_ENT_MANTLE_TIMER), &m_prog, sizeof(m_prog));
        if (trav == 0x0Cu || (m_end > curtime && m_prog > 0.78f)) {
            g_mantle_armed    = true;
            g_mantle_end_time = m_end;
        }
        if (g_mantle_armed && (pad_mask & APX_PAD_CROSS) && curtime >= (g_mantle_end_time - 0.016f)) {
            g_mantle_armed = false;
            apex_toast_push(g_apex_colors.accent2, "Superglide window primed");
        }
    } else {
        g_mantle_armed = false;
    }

    if (g_apex.auto_armor_swap || g_apex.auto_backpack_swap) {
        uint32_t iflags = 0, ihandle = 0xFFFFFFFFu;
        apex_safe_read((const void*)(eboot_base + APX_RVA_INTERACT_STATE_FLAGS), &iflags, sizeof(iflags));
        if (iflags & 2u) {
            apex_safe_read((const void*)(eboot_base + APX_RVA_INTERACT_TARGET_ENT), &ihandle, sizeof(ihandle));
            uintptr_t targ = resolve_entity_from_handle(eboot_base, ihandle);
            if (targ) {
                int32_t t_sh = 0, t_max_sh = 0;
                apex_safe_read((const void*)(targ + APX_ENT_SHIELD), &t_sh, sizeof(t_sh));
                apex_safe_read((const void*)(targ + APX_ENT_MAX_SHIELD), &t_max_sh, sizeof(t_max_sh));
                int32_t t_tier = shield_to_tier(t_max_sh);
                if (g_apex.auto_armor_swap && t_tier > 0 && t_sh > 0) {
                    int32_t def = max_sh - sh;
                    if (t_tier > g_apex_telem.local_armor_tier ||
                        (t_tier == g_apex_telem.local_armor_tier && (!g_apex.auto_armor_only_dmg || def >= g_apex.auto_armor_min_def) && t_sh > sh)) {
                        apex_toast_push(g_apex_colors.accent, "Armor Swap Ready (Tier %d)", t_tier);
                    }
                }
            }
        }
    }
}

} // namespace

extern "C" {

int apex_resolve_runtime_apis(void) {
    if (g_apis_resolved) return p_sceKernelVirtualQuery ? 0 : -1;
    g_apis_resolved = true;

    int32_t kmod = sceKernelLoadStartModule("libkernel.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (kmod < 0) kmod = 0x2001; // standard Orbis libkernel handle fallback
    sceKernelDlsym(kmod, "sceKernelVirtualQuery", reinterpret_cast<void**>(&p_sceKernelVirtualQuery));

    int32_t nmod = sceKernelLoadStartModule("libSceNet.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (nmod >= 0) {
        sceKernelDlsym(nmod, "sceNetSocket",      reinterpret_cast<void**>(&p_sceNetSocket));
        sceKernelDlsym(nmod, "sceNetBind",        reinterpret_cast<void**>(&p_sceNetBind));
        sceKernelDlsym(nmod, "sceNetListen",      reinterpret_cast<void**>(&p_sceNetListen));
        sceKernelDlsym(nmod, "sceNetAccept",      reinterpret_cast<void**>(&p_sceNetAccept));
        sceKernelDlsym(nmod, "sceNetRecv",        reinterpret_cast<void**>(&p_sceNetRecv));
        sceKernelDlsym(nmod, "sceNetSend",        reinterpret_cast<void**>(&p_sceNetSend));
        sceKernelDlsym(nmod, "sceNetSocketClose", reinterpret_cast<void**>(&p_sceNetSocketClose));
        sceKernelDlsym(nmod, "sceNetSetsockopt",  reinterpret_cast<void**>(&p_sceNetSetsockopt));
    }
    return p_sceKernelVirtualQuery ? 0 : -1;
}

bool apex_is_valid_ptr(const void* p) {
    uintptr_t a = (uintptr_t)p;
    return a >= 0x10000ull && a < 0x800000000000ull;
}

bool apex_safe_read(const void* src, void* dst, size_t size) {
    uintptr_t a = (uintptr_t)src;
    if (!apex_is_valid_ptr(src) || !dst || size == 0 || a > (0x800000000000ull - size)) return false;
    if (!p_sceKernelVirtualQuery) return false;
    ApexVirtualQueryInfo info{};
    if (p_sceKernelVirtualQuery(src, 0, &info, sizeof(info)) != 0) return false;
    if ((info.protection & 1) == 0) return false;
    if (a < info.start || a + size > info.end) return false;
    memcpy(dst, src, size);
    return true;
}

bool apex_safe_write_rw(void* dst, const void* src, size_t size) {
    uintptr_t a = (uintptr_t)dst;
    if (!apex_is_valid_ptr(dst) || !src || size == 0 || a > (0x800000000000ull - size)) return false;
    if (!p_sceKernelVirtualQuery) return false;
    ApexVirtualQueryInfo info{};
    if (p_sceKernelVirtualQuery(dst, 0, &info, sizeof(info)) != 0) return false;
    if ((info.protection & 3) != 3) return false;
    if (a < info.start || a + size > info.end) return false;
    memcpy(dst, src, size);
    return true;
}

void apex_features_probe_offsets(void) {
    uintptr_t base = g_apex_telem.eboot_base;
    if (!apex_is_valid_ptr((const void*)base)) {
        g_apex_telem.offsets_verified = 0;
        return;
    }
    uintptr_t el_nw = 0, el_mag = 0;
    bool ok_nw  = apex_safe_read((const void*)(base + APX_RVA_ENTITY_LIST), &el_nw, sizeof(el_nw));
    bool ok_mag = apex_safe_read((const void*)(base + APX_RVA_ENTITY_LIST_MAG), &el_mag, sizeof(el_mag));
    if (ok_nw && apex_is_valid_ptr((const void*)el_nw)) {
        g_apex_telem.mag_bias_active  = 0;
        g_apex_telem.offsets_verified = 1;
    } else if (ok_mag && apex_is_valid_ptr((const void*)el_mag)) {
        g_apex_telem.mag_bias_active  = 1;
        g_apex_telem.offsets_verified = 1;
    } else {
        g_apex_telem.offsets_verified = 0;
    }
}

void apex_features_init(uintptr_t eboot_base) {
    g_apex_telem.eboot_base = eboot_base;
    apex_resolve_runtime_apis();
    apex_features_probe_offsets();
}

void apex_apply_scene_and_cosmetics_now(void) {
    uintptr_t base = g_apex_telem.eboot_base;
    if (!apex_is_valid_ptr((const void*)base)) return;

    // ThirdPerson cam_idealdist & shoulderdist ConVars
    uintptr_t cv_ideal = 0, cv_shoulder = 0;
    apex_safe_read((const void*)(base + APX_RVA_CVAR_CAM_IDEALDIST), &cv_ideal, sizeof(cv_ideal));
    apex_safe_read((const void*)(base + APX_RVA_CVAR_SHOULDERDIST), &cv_shoulder, sizeof(cv_shoulder));
    bool tp_active = g_apex.thirdperson_enabled &&
                     !(g_apex.thirdperson_no_ads && (apex_pad_get_held_mask() & APX_PAD_L2));
    if (apex_is_valid_ptr((const void*)cv_ideal)) {
        float val = tp_active ? g_apex.thirdperson_dist : 0.0f;
        apex_safe_write_rw((void*)(cv_ideal + 0x48u), &val, sizeof(val));
    }
    if (apex_is_valid_ptr((const void*)cv_shoulder)) {
        float val = tp_active ? g_apex.thirdperson_shoulder : 0.0f;
        apex_safe_write_rw((void*)(cv_shoulder + 0x48u), &val, sizeof(val));
    }

    // Scene LOD & cl_showfps ConVars (only invoke engine setters when overridden or restoring)
    static bool s_lod_overridden = false;
    static bool s_fps_overridden = false;
    if (g_apex.scene_override_lod != 0 || g_apex.scene_cl_showfps != 0 || s_lod_overridden || s_fps_overridden) {
        uintptr_t cv_lod_sc = 0, cv_rlod = 0, cv_fps = 0;
        apex_safe_read((const void*)(base + APX_RVA_CVAR_LOD_SWITCH_SCALE), &cv_lod_sc, sizeof(cv_lod_sc));
        apex_safe_read((const void*)(base + APX_RVA_CVAR_R_LOD), &cv_rlod, sizeof(cv_rlod));
        apex_safe_read((const void*)(base + APX_RVA_CVAR_CL_SHOWFPS), &cv_fps, sizeof(cv_fps));
        if (!g_scene_captured) {
            if (apex_is_valid_ptr((const void*)cv_lod_sc)) apex_safe_read((const void*)(cv_lod_sc + 0x48u), &g_orig_lod_scale, sizeof(float));
            if (apex_is_valid_ptr((const void*)cv_rlod))   apex_safe_read((const void*)(cv_rlod + 0x4Cu),   &g_orig_r_lod, sizeof(int32_t));
            if (apex_is_valid_ptr((const void*)cv_fps))    apex_safe_read((const void*)(cv_fps + 0x4Cu),    &g_orig_showfps, sizeof(int32_t));
            g_scene_captured = true;
        }

        typedef void (*set_f32_t)(uintptr_t, float);
        typedef void (*set_i32_t)(uintptr_t, int32_t);
        auto set_f32 = reinterpret_cast<set_f32_t>(base + APX_RVA_CONVAR_FLOAT_FN);
        auto set_i32 = reinterpret_cast<set_i32_t>(base + APX_RVA_CONVAR_INT_FN);
        if (g_apex.scene_override_lod != 0 || s_lod_overridden) {
            if (apex_is_valid_ptr((const void*)cv_lod_sc) && apex_is_valid_ptr((const void*)set_f32)) {
                set_f32(cv_lod_sc, g_apex.scene_override_lod ? apex_clamp_f32(g_apex.scene_lod_scale, 0.1f, 5.0f) : g_orig_lod_scale);
            }
            if (apex_is_valid_ptr((const void*)cv_rlod) && apex_is_valid_ptr((const void*)set_i32)) {
                set_i32(cv_rlod, g_apex.scene_override_lod ? g_apex.scene_r_lod : g_orig_r_lod);
            }
            s_lod_overridden = (g_apex.scene_override_lod != 0);
        }
        if (g_apex.scene_cl_showfps != 0 || s_fps_overridden) {
            if (apex_is_valid_ptr((const void*)cv_fps) && apex_is_valid_ptr((const void*)set_i32)) {
                set_i32(cv_fps, g_apex.scene_cl_showfps ? 1 : g_orig_showfps);
            }
            s_fps_overridden = (g_apex.scene_cl_showfps != 0);
        }
    }
}

void apex_restore_all_game_state(void) {
    for (int i = 0; i < 64; ++i) {
        restore_glow_slot(g_glow_backups[i]);
    }
    g_apex.thirdperson_enabled = 0;
    g_apex.scene_override_lod  = 0;
    g_apex.scene_cl_showfps    = 0;
    g_apex.name_spoof_enabled  = 0;
    apex_apply_scene_and_cosmetics_now();

    if (g_name_captured && apex_is_valid_ptr((const void*)g_apex_telem.eboot_base)) {
        uintptr_t names_base = g_apex_telem.eboot_base +
            (g_apex_telem.mag_bias_active ? APX_RVA_PLAYER_NAMES_MAG : APX_RVA_PLAYER_NAMES);
        apex_safe_write_rw((void*)names_base, g_orig_player_name, sizeof(g_orig_player_name));
        g_name_captured = false;
    }
}

int apex_install_game_vtable_hooks(void) {
    uintptr_t base = g_apex_telem.eboot_base;
    if (!apex_is_valid_ptr((const void*)base) || !g_apex_telem.offsets_verified) return -1;

    uintptr_t* hl_slot = reinterpret_cast<uintptr_t*>(base + APX_RVA_HIGHLIGHT_VTABLE_PTR);
    uintptr_t hl_orig = 0;
    if (apex_safe_read(hl_slot, &hl_orig, sizeof(hl_orig)) && apex_is_valid_ptr((const void*)hl_orig)) {
        uintptr_t pg = reinterpret_cast<uintptr_t>(hl_slot) & ~uintptr_t(0x3FFF);
        if (sceKernelMprotect(reinterpret_cast<void*>(pg), 0x4000, 7) == 0) {
            if (cas_uintptr(hl_slot, hl_orig, (uintptr_t)hook_highlight_stub) == hl_orig) {
                g_vtable_highlight = { hl_slot, hl_orig, (uintptr_t)hook_highlight_stub, true };
            }
        }
    }

    uintptr_t* tp_slot = reinterpret_cast<uintptr_t*>(base + APX_RVA_THIRDPERSON_SLOT_PTR);
    uintptr_t tp_orig = 0;
    if (apex_safe_read(tp_slot, &tp_orig, sizeof(tp_orig)) && apex_is_valid_ptr((const void*)tp_orig)) {
        uintptr_t pg = reinterpret_cast<uintptr_t>(tp_slot) & ~uintptr_t(0x3FFF);
        if (sceKernelMprotect(reinterpret_cast<void*>(pg), 0x4000, 7) == 0) {
            if (cas_uintptr(tp_slot, tp_orig, (uintptr_t)hook_thirdperson_check) == tp_orig) {
                g_vtable_thirdperson = { tp_slot, tp_orig, (uintptr_t)hook_thirdperson_check, true };
            }
        }
    }
    return (g_vtable_highlight.installed || g_vtable_thirdperson.installed) ? 0 : -1;
}

void apex_remove_game_vtable_hooks(void) {
    if (g_vtable_highlight.installed && apex_is_valid_ptr(g_vtable_highlight.slot)) {
        uintptr_t pg = reinterpret_cast<uintptr_t>(g_vtable_highlight.slot) & ~uintptr_t(0x3FFF);
        sceKernelMprotect(reinterpret_cast<void*>(pg), 0x4000, 7);
        cas_uintptr(g_vtable_highlight.slot, g_vtable_highlight.detour, g_vtable_highlight.orig);
        g_vtable_highlight.installed = false;
    }
    if (g_vtable_thirdperson.installed && apex_is_valid_ptr(g_vtable_thirdperson.slot)) {
        uintptr_t pg = reinterpret_cast<uintptr_t>(g_vtable_thirdperson.slot) & ~uintptr_t(0x3FFF);
        sceKernelMprotect(reinterpret_cast<void*>(pg), 0x4000, 7);
        cas_uintptr(g_vtable_thirdperson.slot, g_vtable_thirdperson.detour, g_vtable_thirdperson.orig);
        g_vtable_thirdperson.installed = false;
    }
}

void apex_features_tick(uint64_t now_us, uint32_t held_pad_mask) {
    uintptr_t base = g_apex_telem.eboot_base;
    if (!apex_is_valid_ptr((const void*)base)) {
        draw_crosshair_and_fov();
        return;
    }

    uint32_t local_handle = 0xFFFFFFFFu;
    apex_safe_read((const void*)(base + APX_RVA_LOCAL_HANDLE), &local_handle, sizeof(local_handle));
    uintptr_t local_player = resolve_entity_from_handle(base, local_handle);
    if (!local_player) {
        g_apex_telem.in_game = 0;
        draw_crosshair_and_fov();
        return;
    }
    g_apex_telem.in_game = 1;

    int32_t local_team = 0;
    apex_safe_read((const void*)(local_player + APX_ENT_TEAM), &local_team, sizeof(local_team));
    apex_safe_read((const void*)(local_player + APX_ENT_ORIGIN), &g_apex_telem.local_origin, sizeof(ApexVec3));

    // Resolve ViewProj 4x4 matrix from ViewRender
    float view_proj[16]{};
    bool has_matrix = false;
    uintptr_t view_render = 0;
    uintptr_t vr_rva = g_apex_telem.mag_bias_active ? APX_RVA_VIEW_RENDER_MAG : APX_RVA_VIEW_RENDER;
    if (apex_safe_read((const void*)(base + vr_rva), &view_render, sizeof(view_render)) &&
        apex_is_valid_ptr((const void*)view_render)) {
        uintptr_t matrix_ptr = 0;
        if (apex_safe_read((const void*)(view_render + APX_VIEWRENDER_MATRIX_OFF), &matrix_ptr, sizeof(matrix_ptr)) &&
            apex_is_valid_ptr((const void*)matrix_ptr)) {
            has_matrix = apex_safe_read((const void*)matrix_ptr, view_proj, sizeof(view_proj));
        }
    }

    step_spectator_and_hud(base, local_player, g_apex_telem.local_origin);
    step_player_esp_and_glow(base, local_player, local_team, g_apex_telem.local_origin, has_matrix ? view_proj : nullptr);
    step_loot_esp(base, g_apex_telem.local_origin, has_matrix ? view_proj : nullptr);
    render_radar_widget(base, local_player, local_team, g_apex_telem.local_origin);
    step_movement_and_auto_swap(base, local_player, held_pad_mask);
    apex_combat_step(base, local_player, has_matrix ? view_proj : nullptr, now_us, held_pad_mask);
    draw_crosshair_and_fov();

    // Heirloom & Skin Changer
    if (g_apex.heirloom_enabled || g_apex.skin_changer_enabled) {
        uint32_t wpn_h = 0;
        apex_safe_read((const void*)(local_player + APX_ENT_ACTIVE_WEAPON), &wpn_h, sizeof(wpn_h));
        uintptr_t wpn = resolve_entity_from_handle(base, wpn_h);
        if (wpn) {
            if (g_apex.skin_changer_enabled && g_apex.weapon_skin_idx >= 0) {
                apex_safe_write_rw((void*)(wpn + APX_WPN_SKIN_INDEX), &g_apex.weapon_skin_idx, sizeof(int32_t));
            }
            if (g_apex.heirloom_enabled && g_apex.heirloom_id > 0 &&
                g_apex.heirloom_id < (int32_t)(sizeof(kHeirloomModels) / sizeof(kHeirloomModels[0]))) {
                char wname[64]{};
                apex_safe_read((const void*)(wpn + APX_WPN_NAME_PTR), wname, sizeof(wname) - 1);
                if (strstr(wname, "_melee_survival") != nullptr) {
                    uint32_t vm_h = 0;
                    apex_safe_read((const void*)(local_player + APX_ENT_VIEWMODEL_HANDLE), &vm_h, sizeof(vm_h));
                    uintptr_t vm = resolve_entity_from_handle(base, vm_h);
                    if (vm && kHeirloomModels[g_apex.heirloom_id]) {
                        typedef void (*set_model_t)(uintptr_t, const char*);
                        typedef void (*play_seq_t)(uintptr_t, const char*);
                        auto set_model = reinterpret_cast<set_model_t>(base + APX_RVA_SET_MODEL_FN);
                        auto play_seq  = reinterpret_cast<play_seq_t>(base + APX_RVA_PLAY_SEQUENCE_FN);
                        if (apex_is_valid_ptr((const void*)set_model)) set_model(vm, kHeirloomModels[g_apex.heirloom_id]);
                        if (apex_is_valid_ptr((const void*)play_seq))  play_seq(vm, "melee_idle.rseq");
                    }
                }
            }
        }
    }

    // Player Name Spoofer
    if (g_apex.name_spoof_enabled && validate_utf8_name(g_apex.name_spoof_text, false)) {
        uintptr_t names_base = base + (g_apex_telem.mag_bias_active ? APX_RVA_PLAYER_NAMES_MAG : APX_RVA_PLAYER_NAMES);
        uintptr_t local_slot = names_base + (size_t)1u * 0x20u;
        if (!g_name_captured) {
            apex_safe_read((const void*)local_slot, g_orig_player_name, 31);
            g_orig_player_name[31] = '\0';
            g_name_captured = true;
        }
        if (g_name_retries < 3 && now_us >= g_name_retry_us) {
            g_name_retry_us = now_us + 2000000ULL;
            g_name_retries++;
            apex_safe_write_rw((void*)local_slot, g_apex.name_spoof_text, 32);
        }
    }

    apex_apply_scene_and_cosmetics_now();
}

int apex_http_start_or_poll(uint64_t now_us) {
    if (!g_apex.http_server_enabled) {
        apex_http_stop();
        return 0;
    }
    apex_resolve_runtime_apis();
    if (!p_sceNetSocket || !p_sceNetBind || !p_sceNetListen || !p_sceNetAccept ||
        !p_sceNetRecv || !p_sceNetSend || !p_sceNetSocketClose || !p_sceNetSetsockopt) {
        return -1;
    }
    if (g_http_listen_fd < 0) {
        struct { uint8_t len; uint8_t fam; uint16_t port; uint32_t addr; uint8_t zero[8]; } sa{};
        sa.len = 16;
        sa.fam = 2; // AF_INET
        for (int p = 9080; p <= 9087; ++p) {
            int fd = p_sceNetSocket("apx_http", 2, 1, 0);
            if (fd < 0) continue;
            int nb = 1;
            p_sceNetSetsockopt(fd, 0xFFFF, 0x1200, &nb, sizeof(nb));
            sa.port = (uint16_t)(((p & 0xFF) << 8) | ((p >> 8) & 0xFF));
            sa.addr = 0;
            if (p_sceNetBind(fd, &sa, sizeof(sa)) == 0 && p_sceNetListen(fd, 4) == 0) {
                g_http_listen_fd            = fd;
                g_http_port                 = p;
                g_apex_telem.http_bound_port = p;
                break;
            }
            p_sceNetSocketClose(fd);
        }
        if (g_http_listen_fd < 0) return -1;
    }

    int client = p_sceNetAccept(g_http_listen_fd, nullptr, nullptr);
    if (client < 0) return 0;

    char req[512]{};
    p_sceNetRecv(client, req, sizeof(req) - 1, 0);

    bool allowed = true;
    if (now_us - g_rl_window_us >= 10000000ULL) {
        g_rl_window_us = now_us;
        g_rl_count     = 1;
    } else if (g_rl_count >= 25u) {
        allowed = false;
    } else {
        g_rl_count++;
    }

    char body[512]{};
    int status = 200;
    const char* st_txt = "OK";
    if (!allowed) {
        status = 429;
        st_txt = "Too Many Requests";
        snprintf(body, sizeof(body), "{\"error\":\"rate_limited\"}");
    } else {
        snprintf(body, sizeof(body),
            "{\"title\":\"%s\",\"version\":\"%s\",\"inGame\":%s,\"players\":%d,\"aimMode\":%d,\"spectated\":%s,\"spectators\":%d,\"weapon\":\"%s\",\"offsetsOk\":%s}",
            APEX_FULL_TITLE, APEX_VERSION_STR,
            g_apex_telem.in_game ? "true" : "false",
            g_apex_telem.tracked_players,
            apex_get_combat_effective_mode(),
            g_apex_telem.spectated ? "true" : "false",
            g_apex_telem.spectator_count,
            g_apex_telem.active_weapon_name,
            g_apex_telem.offsets_verified ? "true" : "false");
    }

    char resp[896]{};
    int n = snprintf(resp, sizeof(resp),
        "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n%s",
        status, st_txt, strlen(body), body);
    if (n > 0) p_sceNetSend(client, resp, (size_t)n, 0);
    p_sceNetSocketClose(client);
    (void)g_http_port;
    return 0;
}

void apex_http_stop(void) {
    if (g_http_listen_fd >= 0 && p_sceNetSocketClose) {
        p_sceNetSocketClose(g_http_listen_fd);
        g_http_listen_fd            = -1;
        g_http_port                 = 0;
        g_apex_telem.http_bound_port = 0;
    }
}

void apex_features_shutdown(void) {
    apex_http_stop();
    apex_remove_game_vtable_hooks();
    apex_restore_all_game_state();
}

} // extern "C"
