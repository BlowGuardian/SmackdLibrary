// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_features_world.cpp
// C++17 / apex_features_world.cpp / PS4 Orbis PRX / #GetSmackd Apex Legends

#include "apex_features.h"
#include "apex_offsets.h"
#include "apex_notify.h"
#include "apex_pad_input.h"
#include "apex_render_bridge.h"
#include "apex_crashlog.h"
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
    "mdl/techart/mshop/weapons/class/heirloom/wraith/v18_kunai/heirloom_wraith_v18_kunai_v.rmdl",
    "mdl/techart/mshop/weapons/class/heirloom/bloodhound/v19_axe/heirloom_bloodhound_v19_axe_v.rmdl",
    "mdl/techart/mshop/weapons/class/heirloom/lifeline/v19_drumstick/lifeline_v19_drumstick_v.rmdl",
    "mdl/techart/mshop/weapons/class/heirloom/pathfinder/v19_glove/heirloom_pathfinder_v19_glove_v.rmdl",
    "mdl/techart/mshop/weapons/class/heirloom/octane/v19_balisong/heirloom_octane_v19_balisong_v.rmdl",
    "mdl/techart/mshop/weapons/class/heirloom/revenant/v21_scythe/heirloom_revenant_v21_scythe_v.rmdl",
    "mdl/techart/mshop/weapons/class/heirloom/agnostic/v24_cosmicmerc/heirloom_karambit_v24_cosmicmerc_v.rmdl",
    "mdl/techart/mshop/weapons/class/heirloom/agnostic/v24_maniaworld/heirloom_hooksword_v24_maniaworld_v.rmdl"
};

static int32_t g_cached_heirloom_id    = -1;
static int32_t g_cached_heirloom_idx   = -1;
static bool    g_heirloom_warned_miss  = false;
static float   g_esp_rainbow_phase     = 0.0f;
static int     g_esp_probe_logged      = 0;
static int     g_esp_probe_matrix_ok   = 0;
static int     g_esp_probe_actor_ok    = 0;
static int     g_esp_probe_target_ok   = 0;
static int32_t g_npc_slots[128]{};
static int32_t g_npc_slot_count        = 0;
static int32_t g_npc_scan_cursor       = 129;
static int     g_npc_initial_swept     = 0;
static int32_t g_loot_slots[64]{};
static int32_t g_loot_slot_count       = 0;
static int32_t g_loot_scan_cursor      = 129;
static int     g_loot_initial_swept    = 0;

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
static uintptr_t g_cvar_fov_scale = 0;
static bool    g_fov_probed     = false;
static float   g_orig_fov_scale = 1.0f;
static bool    g_fov_captured   = false;
static bool    g_fov_logged     = false;
static uintptr_t g_cvar_tp_ideal    = 0;
static uintptr_t g_cvar_tp_shoulder = 0;
static bool    g_tp_probed          = false;
static bool    g_tp_logged          = false;
static bool    g_tp_flag_captured   = false;
static uint8_t g_tp_flag_orig       = 0;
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
    if (handle == 0u || handle == 0xFFFFFFFFu || (handle & 0xFFFFu) >= 0x4000u) return 0;
    uintptr_t list_base = eboot_base + (g_apex_telem.mag_bias_active ? APX_RVA_ENTITY_LIST_MAG : APX_RVA_ENTITY_LIST);
    ApexEntitySlot slot{};
    if (!apex_safe_read((const void*)(list_base + (size_t)(handle & 0x3FFFu) * sizeof(ApexEntitySlot)), &slot, sizeof(slot))) {
        return 0;
    }
    if (slot.serial != (handle >> 16) || !apex_is_valid_ptr((const void*)slot.entityPtr)) return 0;
    return slot.entityPtr;
}

static bool read_entity_signifier(uintptr_t ent, char* out_buf, size_t cap) {
    if (!out_buf || cap == 0) return false;
    out_buf[0] = '\0';
    uintptr_t sig_ptr = 0;
    if (!apex_safe_read((const void*)(ent + APX_ENT_SIGNIFIER_NAME), &sig_ptr, sizeof(sig_ptr)) ||
        !apex_is_valid_ptr((const void*)sig_ptr)) {
        return false;
    }
    if (!apex_safe_read((const void*)sig_ptr, out_buf, cap - 1)) return false;
    out_buf[cap - 1] = '\0';
    return out_buf[0] != '\0';
}

static bool is_player_or_npc(uintptr_t ent, bool* out_is_npc) {
    char sig[24]{};
    if (!read_entity_signifier(ent, sig, sizeof(sig))) return false;
    if (strcmp(sig, "player") == 0) {
        if (out_is_npc) *out_is_npc = false;
        return true;
    }
    if (strncmp(sig, "npc_", 4) == 0) {
        if (out_is_npc) *out_is_npc = true;
        return true;
    }
    return false;
}

static uintptr_t resolve_local_player(uintptr_t eboot_base, uint32_t* out_h1, uint32_t* out_h2) {
    uint32_t h1 = 0xFFFFFFFFu, h2 = 0xFFFFFFFFu;
    apex_safe_read((const void*)(eboot_base + APX_RVA_LOCAL_HANDLE), &h1, sizeof(h1));
    apex_safe_read((const void*)(eboot_base + APX_RVA_LOCAL_HANDLE_ALT), &h2, sizeof(h2));
    if (out_h1) *out_h1 = h1;
    if (out_h2) *out_h2 = h2;

    uintptr_t candidates[2] = {
        resolve_entity_from_handle(eboot_base, h1),
        resolve_entity_from_handle(eboot_base, h2)
    };
    for (int i = 0; i < 2; ++i) {
        if (candidates[i]) {
            bool is_npc = false;
            if (is_player_or_npc(candidates[i], &is_npc) && !is_npc) {
                return candidates[i];
            }
        }
    }
    return candidates[0] ? candidates[0] : candidates[1];
}

static inline bool read_entity_origin(uintptr_t eboot_base, uintptr_t ent, ApexVec3& out_org) {
    return apex_get_entity_origin(eboot_base, ent, &out_org);
}

static bool resolve_view_proj_matrix(
    uintptr_t base,
    float out_m[16],
    int* out_src,
    uintptr_t* out_mptr = nullptr,
    uintptr_t* out_vr = nullptr,
    uintptr_t* out_vt = nullptr,
    uintptr_t* out_fn = nullptr) {
    if (out_src)  *out_src = 0;
    if (out_mptr) *out_mptr = 0;
    if (out_vr)   *out_vr = 0;
    if (out_vt)   *out_vt = 0;
    if (out_fn)   *out_fn = 0;

    auto validate_mat = [](const float tmp[16]) -> bool {
        float sum_abs = 0.0f;
        for (int i = 0; i < 16; ++i) {
            if (!apex_is_finite_f32(tmp[i])) return false;
            sum_abs += fabsf(tmp[i]);
        }
        float diag_xy = fabsf(tmp[0]) + fabsf(tmp[1]) + fabsf(tmp[4]) + fabsf(tmp[5]);
        float row_w   = fabsf(tmp[12]) + fabsf(tmp[13]) + fabsf(tmp[14]) + fabsf(tmp[15]);
        return sum_abs > 0.01f && diag_xy > 0.001f && row_w > 0.0001f;
    };

    // Primary Path (verified MAG @ 0x9770): CViewRender->vtable[+0x80](view_render, 0)
    uintptr_t view_render = 0;
    uintptr_t vr_rva = g_apex_telem.mag_bias_active ? APX_RVA_VIEW_RENDER_MAG : APX_RVA_VIEW_RENDER;
    if (apex_safe_read((const void*)(base + vr_rva), &view_render, sizeof(view_render))) {
        if (out_vr) *out_vr = view_render;
        if (apex_is_valid_ptr((const void*)view_render)) {
            uintptr_t vt = 0;
            if (apex_safe_read((const void*)view_render, &vt, sizeof(vt))) {
                if (out_vt) *out_vt = vt;
                if (apex_is_valid_ptr((const void*)vt) && (vt & 7u) == 0u && vt >= base) {
                    uintptr_t fn_addr = 0;
                    if (apex_safe_read((const void*)(vt + APX_VIEWRENDER_MATRIX_VTABLE_OFF), &fn_addr, sizeof(fn_addr))) {
                        if (out_fn) *out_fn = fn_addr;
                        if (apex_is_exec_ptr(fn_addr, base)) {
                            typedef const float* (*get_mat_t)(uintptr_t, int);
                            const float* p = reinterpret_cast<get_mat_t>(fn_addr)(view_render, 0);
                            float tmp[16]{};
                            if (p && apex_safe_read(p, tmp, sizeof(tmp)) && validate_mat(tmp)) {
                                memcpy(out_m, tmp, sizeof(tmp));
                                if (out_src) *out_src = 2;
                                return true;
                            }
                        }
                    }
                }
            }
        }
    }

    // Fallback Path: double-buffered ViewProj ptr at eboot+0x62FC990
    uintptr_t mptr = 0;
    if (apex_safe_read((const void*)(base + APX_RVA_VIEW_MATRIX_PTR), &mptr, sizeof(mptr))) {
        if (out_mptr) *out_mptr = mptr;
        if (apex_is_valid_ptr((const void*)mptr)) {
            float tmp[16]{};
            if (apex_safe_read((const void*)mptr, tmp, sizeof(tmp)) && validate_mat(tmp)) {
                memcpy(out_m, tmp, sizeof(tmp));
                if (out_src) *out_src = 1;
                return true;
            }
        }
    }
    return false;
}

static int32_t find_model_index_in_table(uintptr_t base, const char* target_rmdl) {
    if (!target_rmdl || !target_rmdl[0]) return -1;
    uintptr_t table_base = base + APX_RVA_MODEL_BASE_CTX;
    char buf[144];
    for (int32_t i = 1; i < 4096; ++i) {
        uintptr_t name_ptr = 0;
        if (!apex_safe_read((const void*)(table_base + (size_t)i * 16u), &name_ptr, sizeof(name_ptr))) break;
        if (!apex_is_valid_ptr((const void*)name_ptr)) continue;
        if (!apex_safe_read((const void*)name_ptr, buf, sizeof(buf) - 1)) continue;
        buf[sizeof(buf) - 1] = '\0';
        if (strcmp(buf, target_rmdl) == 0) {
            return i;
        }
    }
    return -1;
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

static bool hook_thirdperson_check(uintptr_t cinput) {
    // CInput vtable+0x130 (0x00B20380) resets camera to 1st person; skip it while ThirdPerson is active
    if (g_apex.thirdperson_enabled) {
        if (!g_apex.thirdperson_no_ads || (apex_pad_get_held_mask() & APX_PAD_L2) == 0) {
            return true;
        }
    }
    typedef bool (*orig_tp_t)(uintptr_t);
    auto orig = reinterpret_cast<orig_tp_t>(g_vtable_thirdperson.orig);
    return orig ? orig(cinput) : false;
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
    for (int idx = 1; idx <= 128; ++idx) {
        ApexEntitySlot slot{};
        if (!apex_safe_read((const void*)(list_base + (size_t)idx * sizeof(ApexEntitySlot)), &slot, sizeof(slot))) continue;
        uintptr_t ent = slot.entityPtr;
        if (!apex_is_valid_ptr((const void*)ent) || ent == local_player) continue;
        if (!is_player_or_npc(ent, nullptr)) continue;

        uint8_t life = 1;
        int32_t hp = 0, team = 0, bleed = 0;
        apex_safe_read((const void*)(ent + APX_ENT_LIFE_STATE), &life, sizeof(life));
        apex_safe_read((const void*)(ent + APX_ENT_HEALTH), &hp, sizeof(hp));
        apex_safe_read((const void*)(ent + APX_ENT_TEAM), &team, sizeof(team));
        apex_safe_read((const void*)(ent + APX_ENT_BLEEDOUT_STATE), &bleed, sizeof(bleed));
        if (life != 0 || hp <= 0 || team == local_team) continue;

        ApexVec3 org{};
        if (!read_entity_origin(eboot_base, ent, org)) continue;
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

        uint8_t life = 0;
        int32_t obs_mode = 0;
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

    g_esp_rainbow_phase += 0.045f;
    if (g_esp_rainbow_phase > 62.83185f) g_esp_rainbow_phase -= 62.83185f;
    uint32_t rainbow_abgr = 0xFF000000u |
        ((uint32_t)((sinf(g_esp_rainbow_phase + 4.188f) * 0.5f + 0.5f) * 255.0f) << 16) |
        ((uint32_t)((sinf(g_esp_rainbow_phase + 2.094f) * 0.5f + 0.5f) * 255.0f) << 8) |
        (uint32_t)((sinf(g_esp_rainbow_phase) * 0.5f + 0.5f) * 255.0f);
    uint32_t vis_rgb =
        ((uint32_t)(apex_clamp_f32(g_apex.col_glow_vis[2], 0.0f, 1.0f) * 255.0f) << 16) |
        ((uint32_t)(apex_clamp_f32(g_apex.col_glow_vis[1], 0.0f, 1.0f) * 255.0f) << 8) |
        (uint32_t)(apex_clamp_f32(g_apex.col_glow_vis[0], 0.0f, 1.0f) * 255.0f) | 0xFF000000u;

    // Fast chunked extended-slot sweep (129..8192) for Firing Range npc_dummie entities
    int32_t sweep_end = !g_npc_initial_swept ? 8192 : (g_npc_scan_cursor + 512);
    if (!g_npc_initial_swept) g_npc_scan_cursor = 129;
    g_npc_initial_swept = 1;
    ApexEntitySlot chunk[64]{};
    for (int32_t cur = g_npc_scan_cursor; cur < sweep_end; cur += 64) {
        int32_t sidx_base = 129 + ((cur - 129) % (8192 - 129 + 1));
        int32_t nread = 8192 - sidx_base + 1;
        if (nread > 64) nread = 64;
        if (!apex_safe_read((const void*)(list_base + (size_t)sidx_base * sizeof(ApexEntitySlot)), chunk, (size_t)nread * sizeof(ApexEntitySlot))) {
            continue;
        }
        for (int32_t j = 0; j < nread; ++j) {
            if (!apex_is_valid_ptr((const void*)chunk[j].entityPtr) || chunk[j].entityPtr == local_player) continue;
            bool is_npc = false;
            if (!is_player_or_npc(chunk[j].entityPtr, &is_npc) || !is_npc) continue;
            int32_t sidx = sidx_base + j;
            bool seen = false;
            for (int32_t k = 0; k < g_npc_slot_count; ++k) {
                if (g_npc_slots[k] == sidx) { seen = true; break; }
            }
            if (!seen && g_npc_slot_count < 128) {
                g_npc_slots[g_npc_slot_count++] = sidx;
            }
        }
    }
    g_npc_scan_cursor = 129 + ((sweep_end - 129) % (8192 - 129 + 1));

    int32_t total_pass = 128 + g_npc_slot_count;
    int32_t tracked = 0;
    int32_t esp_drawn = 0;
    int32_t esp_cap = g_apex.menu_open ? 4 : 14;
    for (int32_t pass_i = 0; pass_i < total_pass; ++pass_i) {
        int32_t idx = (pass_i < 128) ? (pass_i + 1) : g_npc_slots[pass_i - 128];
        ApexEntitySlot slot{};
        if (!apex_safe_read((const void*)(list_base + (size_t)idx * sizeof(ApexEntitySlot)), &slot, sizeof(slot))) {
            if (idx <= 64) restore_glow_slot(g_glow_backups[idx - 1]);
            continue;
        }
        uintptr_t ent = slot.entityPtr;
        if (!apex_is_valid_ptr((const void*)ent) || ent == local_player) {
            if (idx <= 64) restore_glow_slot(g_glow_backups[idx - 1]);
            if (pass_i >= 128) {
                g_npc_slots[pass_i - 128] = g_npc_slots[--g_npc_slot_count];
                --total_pass;
                --pass_i;
            }
            continue;
        }

        bool is_npc = false;
        if (!is_player_or_npc(ent, &is_npc)) {
            if (idx <= 64) restore_glow_slot(g_glow_backups[idx - 1]);
            if (pass_i >= 128) {
                g_npc_slots[pass_i - 128] = g_npc_slots[--g_npc_slot_count];
                --total_pass;
                --pass_i;
            }
            continue;
        }

        uint8_t life = 1;
        int32_t hp = 0, max_hp = 100, sh = 0, max_sh = 0, team = 0, bleed = 0;
        apex_safe_read((const void*)(ent + APX_ENT_LIFE_STATE), &life, sizeof(life));
        apex_safe_read((const void*)(ent + APX_ENT_HEALTH), &hp, sizeof(hp));
        apex_safe_read((const void*)(ent + APX_ENT_MAX_HEALTH), &max_hp, sizeof(max_hp));
        apex_safe_read((const void*)(ent + APX_ENT_SHIELD), &sh, sizeof(sh));
        apex_safe_read((const void*)(ent + APX_ENT_MAX_SHIELD), &max_sh, sizeof(max_sh));
        apex_safe_read((const void*)(ent + APX_ENT_TEAM), &team, sizeof(team));
        apex_safe_read((const void*)(ent + APX_ENT_BLEEDOUT_STATE), &bleed, sizeof(bleed));

        if (life != 0 || hp <= 0 || (is_npc && !g_apex.esp_npcs) ||
            (!g_apex.esp_teammates && team == local_team && (!is_npc || local_team != 0))) {
            if (idx <= 64) restore_glow_slot(g_glow_backups[idx - 1]);
            continue;
        }

        tracked++;
        if (idx <= 64) {
            apply_player_glow(eboot_base, ent, idx - 1, true, bleed > 0);
        } else if (g_apex.glow_enabled) {
            uint8_t en = 1, via = 2;
            apex_safe_write_rw((void*)(ent + 0x2B8u), &en, 1);
            apex_safe_write_rw((void*)(ent + 0x2C8u), &via, 1);
        }

        if (!g_apex.esp_enabled || !view_proj) continue;
        if (g_apex.esp_ignore_knocked && bleed > 0) continue;
        if (esp_drawn >= esp_cap) continue;

        ApexVec3 org{};
        if (!read_entity_origin(eboot_base, ent, org)) continue;
        float dx = org.x - local_org.x, dy = org.y - local_org.y, dz = org.z - local_org.z;
        float dist_m = sqrtf(dx * dx + dy * dy + dz * dz) / 39.37f;
        if (dist_m > g_apex.esp_max_dist_m) continue;

        float world_h = (bleed > 0) ? 34.0f : 74.0f;
        ApexVec3 head_pos{ org.x, org.y, org.z + 66.0f };
        int32_t hb_idx = -1;
        if (bleed == 0 && apex_get_aim_bone_world(eboot_base, ent, &org, 0, false, &head_pos, &hb_idx)) {
            float dz_h = head_pos.z - org.z;
            if (dz_h >= 18.0f && dz_h < 50.0f) {
                world_h = 50.0f; // crouched
            }
        }
        ApexVec3 top_pos{ org.x, org.y, org.z + world_h };
        ApexVec3 bot_pos = org;

        ApexVec2 sf{}, sh2{};
        if (!world_to_screen(view_proj, bot_pos, sf) || !world_to_screen(view_proj, top_pos, sh2)) continue;
        if (sf.x < -200.0f || sf.x > g_apex_screen_w + 200.0f ||
            sf.y < -200.0f || sf.y > g_apex_screen_h + 200.0f) continue;

        esp_drawn++;
        bool menu_lite = (g_apex.menu_open != 0);

        float min_y = fminf(sf.y, sh2.y);
        float max_y = fmaxf(sf.y, sh2.y);
        float box_h = max_y - min_y;
        if (box_h < 6.0f) box_h = 6.0f;
        float box_w = box_h * 0.50f;
        float bx = 0.5f * (sf.x + sh2.x) - box_w * 0.5f;
        float by = max_y - box_h;
        uint32_t box_col = g_apex.esp_rainbow ? rainbow_abgr : ((bleed > 0) ? 0xFF60A0FFu : vis_rgb);

        if (g_apex.esp_full_box) {
            apex_overlay_rect(bx, by, box_w, box_h, (box_col & 0x00FFFFFFu) | 0x2E000000u, 1.0f, 1);
        }

        if (g_apex.esp_box_mode == 1) {
            if (g_apex.esp_outlines) {
                apex_overlay_rect(bx - 1.0f, by - 1.0f, box_w + 2.0f, box_h + 2.0f, 0xEC000000u, 1.0f, 0);
                apex_overlay_rect(bx + 1.5f, by + 1.5f, box_w - 3.0f, box_h - 3.0f, 0xEC000000u, 1.0f, 0);
            }
            apex_overlay_rect(bx, by, box_w, box_h, box_col, 1.8f, 0);
        } else if (g_apex.esp_box_mode == 2) {
            float cw = box_w * 0.25f, ch = box_h * 0.22f;
            auto draw_corners = [&](float pad, uint32_t col, float th) {
                apex_overlay_line(bx - pad, by - pad, bx + cw + pad, by - pad, col, th);
                apex_overlay_line(bx - pad, by - pad, bx - pad, by + ch + pad, col, th);
                apex_overlay_line(bx + box_w + pad, by - pad, bx + box_w - cw - pad, by - pad, col, th);
                apex_overlay_line(bx + box_w + pad, by - pad, bx + box_w + pad, by + ch + pad, col, th);
                apex_overlay_line(bx - pad, by + box_h + pad, bx + cw + pad, by + box_h + pad, col, th);
                apex_overlay_line(bx - pad, by + box_h + pad, bx - pad, by + box_h - ch - pad, col, th);
                apex_overlay_line(bx + box_w + pad, by + box_h + pad, bx + box_w - cw - pad, by + box_h + pad, col, th);
                apex_overlay_line(bx + box_w + pad, by + box_h + pad, bx + box_w + pad, by + box_h - ch - pad, col, th);
            };
            if (g_apex.esp_outlines) draw_corners(1.0f, 0xEC000000u, 3.0f);
            draw_corners(0.0f, box_col, 1.8f);
        }

        int skel_ok_dbg = 0;
        if (!menu_lite && g_apex.esp_skeleton && dist_m <= fminf(g_apex.esp_max_dist_m, 220.0f)) {
            static const char* const kSkelNames[17] = {
                "def_c_head", "def_c_neckA", "def_c_spineC", "def_c_spineB", "def_c_hip",
                "def_l_shoulder", "def_l_elbow", "def_l_wrist",
                "def_r_shoulder", "def_r_elbow", "def_r_wrist",
                "def_l_thigh", "def_l_knee", "def_l_ankle",
                "def_r_thigh", "def_r_knee", "def_r_ankle"
            };
            static const char* const kSkelAlts[17] = {
                "jx_c_head", "def_c_neckB", "jx_c_chest", "def_c_spineA", "def_c_pelvis",
                "def_l_clav", "jx_l_elbow", "def_l_hand",
                "def_r_clav", "jx_r_elbow", "def_r_hand",
                "jx_l_hip", "jx_l_knee", "def_l_ball",
                "jx_r_hip", "jx_r_knee", "def_r_ball"
            };
            static const uint8_t kSkelPairs[16][2] = {
                {0, 1}, {1, 2}, {2, 3}, {3, 4},
                {1, 5}, {5, 6}, {6, 7},
                {1, 8}, {8, 9}, {9, 10},
                {4, 11}, {11, 12}, {12, 13},
                {4, 14}, {14, 15}, {15, 16}
            };
            ApexVec3 jw[17]{};
            ApexVec2 js[17]{};
            bool j_ok[17]{};
            int valid_bones = 0;
            for (int bi = 0; bi < 17; ++bi) {
                int32_t ridx = apex_lookup_bone_cached(eboot_base, ent, kSkelNames[bi]);
                if (ridx < 0 && kSkelAlts[bi]) {
                    ridx = apex_lookup_bone_cached(eboot_base, ent, kSkelAlts[bi]);
                }
                if (ridx >= 0 && apex_get_entity_bone_world(eboot_base, ent, &org, ridx, &jw[bi]) &&
                    world_to_screen(view_proj, jw[bi], js[bi])) {
                    j_ok[bi] = true;
                    valid_bones++;
                }
            }
            skel_ok_dbg = valid_bones;
            if (valid_bones >= 2) {
                if (g_apex.esp_skeleton_outline) {
                    for (int pi = 0; pi < 16; ++pi) {
                        uint8_t a = kSkelPairs[pi][0], b = kSkelPairs[pi][1];
                        if (!j_ok[a] || !j_ok[b]) continue;
                        float dxj = jw[b].x - jw[a].x, dyj = jw[b].y - jw[a].y, dzj = jw[b].z - jw[a].z;
                        float d2j = dxj * dxj + dyj * dyj + dzj * dzj;
                        if (d2j < 0.25f || d2j > 10000.0f) continue;
                        apex_overlay_line(js[a].x, js[a].y, js[b].x, js[b].y, 0xEC000000u, 3.0f);
                    }
                    if (j_ok[0]) apex_overlay_circle(js[0].x, js[0].y, fmaxf(3.0f, box_w * 0.14f), 0xEC000000u, 12, 2.8f);
                }
                for (int pi = 0; pi < 16; ++pi) {
                    uint8_t a = kSkelPairs[pi][0], b = kSkelPairs[pi][1];
                    if (!j_ok[a] || !j_ok[b]) continue;
                    float dxj = jw[b].x - jw[a].x, dyj = jw[b].y - jw[a].y, dzj = jw[b].z - jw[a].z;
                    float d2j = dxj * dxj + dyj * dyj + dzj * dzj;
                    if (d2j < 0.25f || d2j > 10000.0f) continue;
                    apex_overlay_line(js[a].x, js[a].y, js[b].x, js[b].y, box_col, 1.5f);
                }
                if (j_ok[0]) apex_overlay_circle(js[0].x, js[0].y, fmaxf(3.0f, box_w * 0.14f), box_col, 12, 1.3f);
            } else {
                float sx = bx + box_w * 0.5f;
                float neck_y = by + box_h * 0.18f, hip_y = by + box_h * 0.54f;
                float sh_y   = by + box_h * 0.24f, arm_w = box_w * 0.34f, leg_w = box_w * 0.24f;
                auto dline = [&](float ax, float ay, float bx2, float by2) {
                    if (g_apex.esp_skeleton_outline) apex_overlay_line(ax, ay, bx2, by2, 0xEC000000u, 3.0f);
                    apex_overlay_line(ax, ay, bx2, by2, box_col, 1.5f);
                };
                if (g_apex.esp_skeleton_outline) apex_overlay_circle(sx, by + box_h * 0.10f, fmaxf(3.0f, box_w * 0.14f), 0xEC000000u, 12, 2.8f);
                apex_overlay_circle(sx, by + box_h * 0.10f, fmaxf(3.0f, box_w * 0.14f), box_col, 12, 1.3f);
                dline(sx, neck_y, sx, hip_y);
                dline(sx - arm_w, sh_y, sx + arm_w, sh_y);
                dline(sx - arm_w, sh_y, sx - arm_w * 1.15f, by + box_h * 0.50f);
                dline(sx + arm_w, sh_y, sx + arm_w * 1.15f, by + box_h * 0.50f);
                dline(sx, hip_y, sx - leg_w, by + box_h * 0.96f);
                dline(sx, hip_y, sx + leg_w, by + box_h * 0.96f);
            }
        }
        if (!g_esp_probe_target_ok) {
            g_esp_probe_target_ok = 1;
            char tmsg[208];
            snprintf(tmsg, sizeof(tmsg),
                     "idx=%d npc=%d hb=%d skel=%d/17 wh=%.0f o=(%.0f,%.0f,%.0f) h=(%.0f,%.0f,%.0f) sf=(%.0f,%.0f) sh=(%.0f,%.0f) d=%.0fm",
                     (int)idx, is_npc ? 1 : 0, (int)hb_idx, skel_ok_dbg, world_h,
                     org.x, org.y, org.z, head_pos.x, head_pos.y, head_pos.z,
                     sf.x, sf.y, sh2.x, sh2.y, dist_m);
            apex_crashlog_step("ESP_PROBE_TARGET", tmsg);
        }

        float bar_x = bx - 5.0f;
        if (g_apex.esp_health_bar) {
            float frac = apex_clamp_f32((float)hp / (float)(max_hp > 0 ? max_hp : 100), 0.0f, 1.0f);
            if (g_apex.esp_outlines) apex_overlay_rect(bar_x - 1.0f, by - 1.0f, 5.0f, box_h + 2.0f, 0xEC000000u, 1.0f, 1);
            apex_overlay_rect(bar_x, by, 3.0f, box_h, 0xAA0E1016u, 1.0f, 1);
            apex_overlay_rect(bar_x, by + box_h * (1.0f - frac), 3.0f, box_h * frac, 0xFF38E848u, 1.0f, 1);
            bar_x -= 5.0f;
        }
        if (g_apex.esp_shield_bar && max_sh > 0) {
            float frac = apex_clamp_f32((float)sh / (float)max_sh, 0.0f, 1.0f);
            if (g_apex.esp_outlines) apex_overlay_rect(bar_x - 1.0f, by - 1.0f, 5.0f, box_h + 2.0f, 0xEC000000u, 1.0f, 1);
            apex_overlay_rect(bar_x, by, 3.0f, box_h, 0xAA0E1016u, 1.0f, 1);
            apex_overlay_rect(bar_x, by + box_h * (1.0f - frac), 3.0f, box_h * frac, shield_tier_color(max_sh), 1.0f, 1);
        }
        if (g_apex.esp_snaplines) {
            apex_overlay_line(g_apex_screen_w * 0.5f, g_apex_screen_h, sf.x, sf.y, box_col, 1.2f);
        }
        if (!menu_lite && g_apex.esp_name_tag || !menu_lite && g_apex.esp_dist_tag) {
            char name[32]{};
            if (!is_npc && idx <= 128) {
                apex_safe_read((const void*)(names_base + (size_t)idx * 0x20u), name, 31);
                name[31] = '\0';
            }
            if (!name[0]) snprintf(name, sizeof(name), is_npc ? "Dummy" : "Enemy");
            char tag[64]{};
            if (g_apex.esp_name_tag && g_apex.esp_dist_tag) snprintf(tag, sizeof(tag), "%s [%.0fm]", name, dist_m);
            else if (g_apex.esp_name_tag) snprintf(tag, sizeof(tag), "%s", name);
            else snprintf(tag, sizeof(tag), "%.0fm", dist_m);
            apex_overlay_text_ex(bx, by - 16.0f, tag, 0xFFFFFFFFu, g_apex.esp_text_outline);
        }
    }
    g_apex_telem.tracked_players = tracked;
}

static void step_loot_esp(uintptr_t eboot_base, const ApexVec3& local_org, const float* view_proj) {
    if (!g_apex.loot_esp_enabled || !view_proj) {
        g_apex_telem.tracked_loot = 0;
        return;
    }

    uintptr_t list_base = eboot_base + (g_apex_telem.mag_bias_active ? APX_RVA_ENTITY_LIST_MAG : APX_RVA_ENTITY_LIST);
    int32_t sweep_end = !g_loot_initial_swept ? 4096 : (g_loot_scan_cursor + 512);
    if (!g_loot_initial_swept) g_loot_scan_cursor = 129;
    g_loot_initial_swept = 1;
    ApexEntitySlot chunk[64]{};
    for (int32_t cur = g_loot_scan_cursor; cur < sweep_end; cur += 64) {
        int32_t sidx_base = 129 + ((cur - 129) % (4096 - 129 + 1));
        int32_t nread = 4096 - sidx_base + 1;
        if (nread > 64) nread = 64;
        if (!apex_safe_read((const void*)(list_base + (size_t)sidx_base * sizeof(ApexEntitySlot)), chunk, (size_t)nread * sizeof(ApexEntitySlot))) {
            continue;
        }
        for (int32_t j = 0; j < nread; ++j) {
            if (!apex_is_valid_ptr((const void*)chunk[j].entityPtr)) continue;
            char sig[24]{};
            if (!read_entity_signifier(chunk[j].entityPtr, sig, sizeof(sig))) continue;
            if (strcmp(sig, "prop_survival") != 0 && strcmp(sig, "prop_death_box") != 0) continue;
            int32_t sidx = sidx_base + j;
            bool seen = false;
            for (int32_t k = 0; k < g_loot_slot_count; ++k) {
                if (g_loot_slots[k] == sidx) { seen = true; break; }
            }
            if (!seen && g_loot_slot_count < 64) {
                g_loot_slots[g_loot_slot_count++] = sidx;
            }
        }
    }
    g_loot_scan_cursor = 129 + ((sweep_end - 129) % (4096 - 129 + 1));

    int32_t shown = 0;
    for (int32_t k = 0; k < g_loot_slot_count && shown < 48; ++k) {
        int32_t idx = g_loot_slots[k];
        ApexEntitySlot slot{};
        if (!apex_safe_read((const void*)(list_base + (size_t)idx * sizeof(ApexEntitySlot)), &slot, sizeof(slot)) ||
            !apex_is_valid_ptr((const void*)slot.entityPtr)) {
            g_loot_slots[k--] = g_loot_slots[--g_loot_slot_count];
            continue;
        }
        uintptr_t ent = slot.entityPtr;

        char sig[24]{};
        if (!read_entity_signifier(ent, sig, sizeof(sig))) {
            g_loot_slots[k--] = g_loot_slots[--g_loot_slot_count];
            continue;
        }
        bool is_loot = (strcmp(sig, "prop_survival") == 0);
        bool is_dbox = (!is_loot && strcmp(sig, "prop_death_box") == 0);
        if (!is_loot && !is_dbox) {
            g_loot_slots[k--] = g_loot_slots[--g_loot_slot_count];
            continue;
        }

        ApexVec3 org{};
        if (!read_entity_origin(eboot_base, ent, org)) continue;
        float dx = org.x - local_org.x, dy = org.y - local_org.y, dz = org.z - local_org.z;
        float dist_m = sqrtf(dx * dx + dy * dy + dz * dz) / 39.37f;
        if (dist_m > g_apex.loot_max_dist_m) continue;

        uint32_t script_int = 0;
        apex_safe_read((const void*)(ent + APX_ENT_SCRIPT_INT), &script_int, sizeof(script_int));
        uint32_t tier = is_dbox ? 3u : 0u;
        if (is_loot) {
            uint8_t cur_ctx = 0;
            if (apex_safe_read((const void*)(ent + 0x29Cu), &cur_ctx, sizeof(cur_ctx)) && cur_ctx >= 20u && cur_ctx <= 24u) {
                tier = (uint32_t)(cur_ctx - 20u);
            } else if ((g_apex.loot_tier_mask & 1u) == 0u && !g_apex.loot_glow_no_los) {
                // Default allow if highlight context not set yet
                tier = 1u;
            }
        }
        if (((g_apex.loot_tier_mask >> tier) & 1u) == 0 && !is_dbox) {
            if ((g_apex.loot_tier_mask & 1u) == 0u && tier == 0u) continue;
        }

        if (g_apex.loot_glow_no_los && is_loot) {
            uint8_t ctx = (uint8_t)(20u + tier);
            uint8_t en = 1;
            apex_safe_write_rw((void*)(ent + 0x29Cu), &ctx, 1);
            apex_safe_write_rw((void*)(ent + 0x2B8u), &en, 1);
        }

        ApexVec2 sp{};
        if (world_to_screen(view_proj, org, sp)) {
            char tag[48];
            if (is_dbox) snprintf(tag, sizeof(tag), "Death Box [%.0fm]", dist_m);
            else         snprintf(tag, sizeof(tag), "Loot #%u [%.0fm]", (unsigned)script_int, dist_m);
            apex_overlay_text_ex(sp.x, sp.y, tag, loot_rarity_color(tier), g_apex.esp_text_outline);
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

static uintptr_t resolve_convar_root(uintptr_t base, uintptr_t cv, const char* expect_name) {
    uintptr_t vt_exp = base + APX_RVA_CONVAR_LIST;
    uintptr_t vt = 0;
    if (!apex_safe_read((const void*)cv, &vt, sizeof(vt)) || vt != vt_exp) return 0;

    uintptr_t parent = 0;
    if (apex_safe_read((const void*)(cv + 0x38u), &parent, sizeof(parent)) &&
        apex_is_valid_ptr((const void*)parent) && parent != cv) {
        uintptr_t pvt = 0;
        if (apex_safe_read((const void*)parent, &pvt, sizeof(pvt)) && pvt == vt_exp) {
            cv = parent;
        }
    }
    uintptr_t name_ptr = 0;
    if (!apex_safe_read((const void*)(cv + 0x10u), &name_ptr, sizeof(name_ptr)) ||
        !apex_is_valid_ptr((const void*)name_ptr)) {
        return 0;
    }
    char nm[48]{};
    if (!apex_safe_read((const void*)name_ptr, nm, sizeof(nm) - 1)) return 0;
    nm[sizeof(nm) - 1] = '\0';
    return (strcmp(nm, expect_name) == 0) ? cv : 0;
}

static uintptr_t find_convar_by_name(uintptr_t base, const char* name) {
    uintptr_t vt_exp = base + APX_RVA_CONVAR_LIST;
    static const uint64_t kSeedRvas[6] = {
        APX_RVA_CVAR_CAM_IDEALDIST,
        APX_RVA_CVAR_SHOULDERDIST,
        APX_RVA_CVAR_LOD_SWITCH_SCALE,
        APX_RVA_CVAR_R_LOD,
        APX_RVA_CVAR_CL_SHOWFPS,
        APX_RVA_VGUI_CVAR_CHECK_PTR
    };

    for (int s = 0; s < 6; ++s) {
        uintptr_t cur = 0;
        if (!apex_safe_read((const void*)(base + kSeedRvas[s]), &cur, sizeof(cur))) continue;
        for (int hop = 0; hop < 8192 && apex_is_valid_ptr((const void*)cur); ++hop) {
            uintptr_t hit = resolve_convar_root(base, cur, name);
            if (hit) return hit;
            uintptr_t next = 0;
            if (!apex_safe_read((const void*)(cur + 0x08u), &next, sizeof(next)) || next == cur) break;
            cur = next;
        }
    }

    // Fallback: scan eboot RW non-exec data/bss pages once for ConVar vtable + matching name
    if (!p_sceKernelVirtualQuery) return 0;
    uintptr_t scan_cur = (base + 0x01C00000ULL) & ~7ULL;
    uintptr_t scan_end = base + 0x09800000ULL;
    while (scan_cur < scan_end) {
        ApexVirtualQueryInfo info{};
        if (p_sceKernelVirtualQuery((const void*)scan_cur, 0, &info, sizeof(info)) != 0 || info.end <= scan_cur) {
            scan_cur = (scan_cur + 0x4000ULL) & ~0x3FFFULL;
            continue;
        }
        uintptr_t r_end = (info.end < scan_end) ? info.end : scan_end;
        if ((info.protection & 3) == 3 && (info.protection & 4) == 0) {
            for (uintptr_t p = scan_cur; p + 0x60u <= r_end; p += 8u) {
                if (*reinterpret_cast<const uintptr_t*>(p) == vt_exp) {
                    uintptr_t hit = resolve_convar_root(base, p, name);
                    if (hit) return hit;
                }
            }
        }
        scan_cur = (r_end + 7ULL) & ~7ULL;
    }
    return 0;
}

void apex_apply_scene_and_cosmetics_now(void) {
    uintptr_t base = g_apex_telem.eboot_base;
    if (!apex_is_valid_ptr((const void*)base)) return;

    // Camera FOV Changer via cl_fovScale ConVar (default 1.0 = 70 deg; range 70..140 deg)
    static bool s_fov_overridden = false;
    if (g_apex.fov_changer_enabled != 0 || s_fov_overridden) {
        if (!g_fov_probed) {
            g_fov_probed     = true;
            g_cvar_fov_scale = find_convar_by_name(base, "cl_fovScale");
        }
        if (apex_is_valid_ptr((const void*)g_cvar_fov_scale)) {
            if (!g_fov_captured) {
                float cur_v = 1.0f;
                if (apex_safe_read((const void*)(g_cvar_fov_scale + 0x58u), &cur_v, sizeof(cur_v)) &&
                    apex_is_finite_f32(cur_v) && cur_v >= 0.7f && cur_v <= 2.5f) {
                    g_orig_fov_scale = cur_v;
                }
                g_fov_captured = true;
            }
            float target = g_apex.fov_changer_enabled
                         ? apex_clamp_f32(g_apex.fov_changer_deg / 70.0f, 0.85f, 2.25f)
                         : g_orig_fov_scale;
            float now_v = 0.0f;
            apex_safe_read((const void*)(g_cvar_fov_scale + 0x58u), &now_v, sizeof(now_v));
            if (fabsf(now_v - target) > 0.002f) {
                uintptr_t fn_set_f = base + APX_RVA_CONVAR_FLOAT_FN;
                if (apex_is_exec_ptr(fn_set_f, base)) {
                    typedef void (*cvar_setf_t)(uintptr_t, float);
                    reinterpret_cast<cvar_setf_t>(fn_set_f)(g_cvar_fov_scale, target);
                }
                apex_safe_write_rw((void*)(g_cvar_fov_scale + 0x58u), &target, sizeof(target));
            }
            if (!g_fov_logged) {
                g_fov_logged = true;
                char fmsg[96];
                snprintf(fmsg, sizeof(fmsg), "cv=0x%llX orig=%.3f target=%.3f",
                         (unsigned long long)g_cvar_fov_scale, g_orig_fov_scale, target);
                apex_crashlog_step("FOV_CVAR_OK", fmsg);
            }
        } else if (!g_fov_logged) {
            g_fov_logged = true;
            apex_crashlog_step("FOV_CVAR_MISS", "cl_fovScale not found");
        }
        s_fov_overridden = (g_apex.fov_changer_enabled != 0);
    }

    // ThirdPerson via CInput (eboot+0x05EB3130) + CAM_ToThirdPerson/FirstPerson + cam_idealdist/shoulderdist (+0x58)
    static bool s_tp_overridden = false;
    bool tp_active = (g_apex.thirdperson_enabled != 0) &&
                     !(g_apex.thirdperson_no_ads && (apex_pad_get_held_mask() & APX_PAD_L2) != 0);
    if (tp_active || s_tp_overridden) {
        if (!g_tp_probed) {
            g_tp_probed        = true;
            g_cvar_tp_ideal    = find_convar_by_name(base, "cam_idealdist");
            g_cvar_tp_shoulder = find_convar_by_name(base, "c_thirdpersonshoulderdist");
            if (!g_cvar_tp_ideal) {
                apex_safe_read((const void*)(base + 0x05EA5538ULL), &g_cvar_tp_ideal, sizeof(g_cvar_tp_ideal));
            }
            if (!g_cvar_tp_shoulder) {
                apex_safe_read((const void*)(base + 0x05EA5898ULL), &g_cvar_tp_shoulder, sizeof(g_cvar_tp_shoulder));
            }
        }

        uintptr_t fn_set_f = base + APX_RVA_CONVAR_FLOAT_FN;
        typedef void (*cvar_setf_t)(uintptr_t, float);
        if (apex_is_valid_ptr((const void*)g_cvar_tp_ideal)) {
            float val = tp_active ? g_apex.thirdperson_dist : 0.0f;
            float cur = 0.0f;
            apex_safe_read((const void*)(g_cvar_tp_ideal + 0x58u), &cur, sizeof(cur));
            if (fabsf(cur - val) > 0.01f) {
                if (apex_is_exec_ptr(fn_set_f, base)) reinterpret_cast<cvar_setf_t>(fn_set_f)(g_cvar_tp_ideal, val);
                apex_safe_write_rw((void*)(g_cvar_tp_ideal + 0x58u), &val, sizeof(val));
            }
        }
        if (apex_is_valid_ptr((const void*)g_cvar_tp_shoulder)) {
            float val = tp_active ? g_apex.thirdperson_shoulder : 0.0f;
            float cur = 0.0f;
            apex_safe_read((const void*)(g_cvar_tp_shoulder + 0x58u), &cur, sizeof(cur));
            if (fabsf(cur - val) > 0.01f) {
                if (apex_is_exec_ptr(fn_set_f, base)) reinterpret_cast<cvar_setf_t>(fn_set_f)(g_cvar_tp_shoulder, val);
                apex_safe_write_rw((void*)(g_cvar_tp_shoulder + 0x58u), &val, sizeof(val));
            }
        }

        uintptr_t cinput = base + APX_RVA_CINPUT_SINGLETON;
        uint8_t cur_tp = 0xFFu;
        if (apex_safe_read((const void*)(cinput + 0x8Du), &cur_tp, sizeof(cur_tp)) && cur_tp <= 1u) {
            uint8_t want_tp = tp_active ? 1u : 0u;
            if (cur_tp != want_tp) {
                uintptr_t fn_cam = base + (tp_active ? APX_RVA_THIRDPERSON_CHECK_FN : APX_RVA_THIRDPERSON_HOOK_FN);
                if (apex_is_exec_ptr(fn_cam, base)) {
                    typedef void (*cam_fn_t)(uintptr_t);
                    reinterpret_cast<cam_fn_t>(fn_cam)(cinput);
                }
            }
        }

        uintptr_t lp = resolve_local_player(base, nullptr, nullptr);
        if (lp) {
            if (!g_tp_flag_captured) {
                apex_safe_read((const void*)(lp + APX_ENT_THIRDPERSON_FLAG), &g_tp_flag_orig, sizeof(g_tp_flag_orig));
                g_tp_flag_captured = true;
            }
            uint8_t fval = tp_active ? 1u : g_tp_flag_orig;
            apex_safe_write_rw((void*)(lp + APX_ENT_THIRDPERSON_FLAG), &fval, sizeof(fval));
        }

        if (!g_tp_logged) {
            g_tp_logged = true;
            char tpmsg[128];
            snprintf(tpmsg, sizeof(tpmsg), "id=0x%llX sh=0x%llX tp_cur=%u act=%d hook=%d",
                     (unsigned long long)g_cvar_tp_ideal, (unsigned long long)g_cvar_tp_shoulder,
                     (unsigned)cur_tp, tp_active ? 1 : 0, g_vtable_thirdperson.installed ? 1 : 0);
            apex_crashlog_step("TP_CVAR_OK", tpmsg);
        }
        s_tp_overridden = tp_active;
    }

    // Scene LOD ConVar (write value fields via apex_safe_write_rw only; never invoke unverified engine ConVar::SetValue)
    static bool s_lod_overridden = false;
    if (g_apex.scene_override_lod != 0 || s_lod_overridden) {
        uintptr_t cv_lod_sc = 0, cv_rlod = 0;
        apex_safe_read((const void*)(base + APX_RVA_CVAR_LOD_SWITCH_SCALE), &cv_lod_sc, sizeof(cv_lod_sc));
        apex_safe_read((const void*)(base + APX_RVA_CVAR_R_LOD), &cv_rlod, sizeof(cv_rlod));
        if (!g_scene_captured) {
            if (apex_is_valid_ptr((const void*)cv_lod_sc)) apex_safe_read((const void*)(cv_lod_sc + 0x48u), &g_orig_lod_scale, sizeof(float));
            if (apex_is_valid_ptr((const void*)cv_rlod))   apex_safe_read((const void*)(cv_rlod + 0x4Cu),   &g_orig_r_lod, sizeof(int32_t));
            g_scene_captured = true;
        }
        uintptr_t vt = 0;
        if (apex_is_valid_ptr((const void*)cv_lod_sc) &&
            apex_safe_read((const void*)cv_lod_sc, &vt, sizeof(vt)) &&
            apex_is_valid_ptr((const void*)vt)) {
            float lval = g_apex.scene_override_lod ? apex_clamp_f32(g_apex.scene_lod_scale, 0.1f, 5.0f) : g_orig_lod_scale;
            apex_safe_write_rw((void*)(cv_lod_sc + 0x48u), &lval, sizeof(lval));
        }
        if (apex_is_valid_ptr((const void*)cv_rlod) &&
            apex_safe_read((const void*)cv_rlod, &vt, sizeof(vt)) &&
            apex_is_valid_ptr((const void*)vt)) {
            int32_t rval = g_apex.scene_override_lod ? g_apex.scene_r_lod : g_orig_r_lod;
            apex_safe_write_rw((void*)(cv_rlod + 0x4Cu), &rval, sizeof(rval));
        }
        s_lod_overridden = (g_apex.scene_override_lod != 0);
    }
}

void apex_restore_all_game_state(void) {
    for (int i = 0; i < 64; ++i) {
        restore_glow_slot(g_glow_backups[i]);
    }
    g_apex.fov_changer_enabled = 0;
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

    // Hook CInput->vtable[+0x130] (0x01F279E8 -> 0x00B20380 CAM_ToFirstPerson) cleanly
    uintptr_t tp_slot_rva = APX_RVA_THIRDPERSON_SLOT_PTR;
    uintptr_t cinput_vt = 0;
    if (apex_safe_read((const void*)(base + APX_RVA_CINPUT_SINGLETON), &cinput_vt, sizeof(cinput_vt)) &&
        cinput_vt == (base + APX_RVA_CINPUT_VTABLE)) {
        tp_slot_rva = APX_RVA_CINPUT_VTABLE + 0x130ULL;
    }
    uintptr_t* tp_slot = reinterpret_cast<uintptr_t*>(base + tp_slot_rva);
    uintptr_t tp_orig = 0;
    if (apex_safe_read(tp_slot, &tp_orig, sizeof(tp_orig)) &&
        tp_orig == (base + APX_RVA_THIRDPERSON_HOOK_FN)) {
        uintptr_t pg = reinterpret_cast<uintptr_t>(tp_slot) & ~uintptr_t(0x3FFF);
        if (sceKernelMprotect(reinterpret_cast<void*>(pg), 0x4000, 7) == 0) {
            if (cas_uintptr(tp_slot, tp_orig, (uintptr_t)hook_thirdperson_check) == tp_orig) {
                g_vtable_thirdperson = { tp_slot, tp_orig, (uintptr_t)hook_thirdperson_check, true };
                apex_crashlog_step("TP_HOOK_OK", "CInput+0x130 hooked");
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

    uint32_t h1 = 0xFFFFFFFFu, h2 = 0xFFFFFFFFu;
    uintptr_t local_player = resolve_local_player(base, &h1, &h2);
    if (!local_player) {
        g_apex_telem.in_game = 0;
        g_cached_heirloom_id  = -1;
        g_cached_heirloom_idx = -1;
        g_heirloom_warned_miss = false;
        draw_crosshair_and_fov();
        return;
    }
    g_apex_telem.in_game = 1;

    int32_t local_team = 0;
    apex_safe_read((const void*)(local_player + APX_ENT_TEAM), &local_team, sizeof(local_team));
    read_entity_origin(base, local_player, g_apex_telem.local_origin);

    float view_proj[16]{};
    int vp_src = 0;
    uintptr_t dbg_mptr = 0, dbg_vr = 0, dbg_vt = 0, dbg_fn = 0;
    bool has_matrix = resolve_view_proj_matrix(base, view_proj, &vp_src, &dbg_mptr, &dbg_vr, &dbg_vt, &dbg_fn);

    step_spectator_and_hud(base, local_player, g_apex_telem.local_origin);
    step_player_esp_and_glow(base, local_player, local_team, g_apex_telem.local_origin, has_matrix ? view_proj : nullptr);
    step_loot_esp(base, g_apex_telem.local_origin, has_matrix ? view_proj : nullptr);
    render_radar_widget(base, local_player, local_team, g_apex_telem.local_origin);
    step_movement_and_auto_swap(base, local_player, held_pad_mask);
    apex_combat_step(base, local_player, has_matrix ? view_proj : nullptr, now_us, held_pad_mask);
    draw_crosshair_and_fov();

    if (!g_esp_probe_logged || (vp_src != 0 && !g_esp_probe_matrix_ok) ||
        (!g_esp_probe_actor_ok && (g_apex_telem.tracked_players > 0 || g_npc_slot_count > 0))) {
        const char* tag = (!g_esp_probe_logged) ? "ESP_FIRST_MATCH"
                        : ((vp_src != 0 && !g_esp_probe_matrix_ok) ? "ESP_MATRIX_OK" : "ESP_FIRST_ACTOR");
        g_esp_probe_logged = 1;
        if (vp_src != 0) g_esp_probe_matrix_ok = 1;
        if (g_apex_telem.tracked_players > 0 || g_npc_slot_count > 0) g_esp_probe_actor_ok = 1;
        char emsg[256];
        snprintf(emsg, sizeof(emsg),
                 "lp=0x%llX org=(%.0f,%.0f,%.0f) vp=%d sw=%.0f sh=%.0f r0=(%.2f,%.2f,%.2f,%.1f) r3=(%.2f,%.2f,%.2f,%.1f) vr=0x%llX pl=%d npc=%d",
                 (unsigned long long)local_player,
                 g_apex_telem.local_origin.x, g_apex_telem.local_origin.y, g_apex_telem.local_origin.z,
                 vp_src, g_apex_screen_w, g_apex_screen_h,
                 has_matrix ? view_proj[0] : 0.0f, has_matrix ? view_proj[1] : 0.0f,
                 has_matrix ? view_proj[2] : 0.0f, has_matrix ? view_proj[3] : 0.0f,
                 has_matrix ? view_proj[12] : 0.0f, has_matrix ? view_proj[13] : 0.0f,
                 has_matrix ? view_proj[14] : 0.0f, has_matrix ? view_proj[15] : 0.0f,
                 (unsigned long long)dbg_vr,
                 (int)g_apex_telem.tracked_players, (int)g_npc_slot_count);
        apex_crashlog_step(tag, emsg);
    }

    // Heirloom & Skin Changer (safe int32 modelIndex resolution; never pass char* to SetModelIndex)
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
                if (strstr(wname, "_melee_") != nullptr) {
                    if (g_cached_heirloom_id != g_apex.heirloom_id) {
                        g_cached_heirloom_id   = g_apex.heirloom_id;
                        g_cached_heirloom_idx  = find_model_index_in_table(base, kHeirloomModels[g_apex.heirloom_id]);
                        g_heirloom_warned_miss = false;
                    }
                    if (g_cached_heirloom_idx > 0 && g_cached_heirloom_idx < 4096) {
                        uint32_t vm_h = 0;
                        apex_safe_read((const void*)(local_player + APX_ENT_VIEWMODEL_HANDLE), &vm_h, sizeof(vm_h));
                        uintptr_t vm = resolve_entity_from_handle(base, vm_h);
                        uintptr_t vm_vt = 0;
                        if (vm && apex_safe_read((const void*)vm, &vm_vt, sizeof(vm_vt)) &&
                            apex_is_valid_ptr((const void*)vm_vt) && (vm_vt & 7u) == 0u && vm_vt >= base) {
                            int32_t cur_midx = -1;
                            apex_safe_read((const void*)(vm + 0xE38u), &cur_midx, sizeof(cur_midx));
                            if (cur_midx != g_cached_heirloom_idx) {
                                typedef void (*set_model_idx_t)(uintptr_t, int32_t, int32_t);
                                auto set_model_idx = reinterpret_cast<set_model_idx_t>(base + APX_RVA_SET_MODEL_FN);
                                set_model_idx(vm, g_cached_heirloom_idx, 0);
                            }
                        }
                    } else if (!g_heirloom_warned_miss) {
                        g_heirloom_warned_miss = true;
                        apex_toast_push(g_apex_colors.accent, "Heirloom model not precached in map");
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

bool apex_is_exec_ptr(uintptr_t addr, uintptr_t eboot_base) {
    if (!apex_is_valid_ptr((const void*)addr) || addr < eboot_base) return false;
    if (!p_sceKernelVirtualQuery) return false;
    ApexVirtualQueryInfo info{};
    if (p_sceKernelVirtualQuery((const void*)addr, 0, &info, sizeof(info)) != 0) return false;
    return (info.protection & 4) != 0;
}

bool apex_get_entity_origin(uintptr_t eboot_base, uintptr_t ent, ApexVec3* out_org) {
    if (!apex_is_valid_ptr((const void*)ent) || !out_org) return false;

    // Primary Path (verified MAG @ 0x8f00): C_BaseEntity::GetAbsOrigin vtable[+0x48]
    uintptr_t vt = 0;
    if (apex_safe_read((const void*)ent, &vt, sizeof(vt)) &&
        apex_is_valid_ptr((const void*)vt) && (vt & 7u) == 0u && vt >= eboot_base) {
        uintptr_t fn_addr = 0;
        if (apex_safe_read((const void*)(vt + 0x48u), &fn_addr, sizeof(fn_addr)) &&
            apex_is_exec_ptr(fn_addr, eboot_base)) {
            typedef const ApexVec3* (*get_org_t)(uintptr_t);
            const ApexVec3* p = reinterpret_cast<get_org_t>(fn_addr)(ent);
            ApexVec3 tmp{};
            if (p && apex_safe_read(p, &tmp, sizeof(tmp)) &&
                apex_is_finite_f32(tmp.x) && apex_is_finite_f32(tmp.y) && apex_is_finite_f32(tmp.z) &&
                (fabsf(tmp.x) > 0.01f || fabsf(tmp.y) > 0.01f || fabsf(tmp.z) > 0.01f)) {
                *out_org = tmp;
                return true;
            }
        }
    }

    // Fallback: direct entity origin field
    ApexVec3 raw{};
    if (apex_safe_read((const void*)(ent + APX_ENT_ORIGIN), &raw, sizeof(raw)) &&
        apex_is_finite_f32(raw.x) && apex_is_finite_f32(raw.y) && apex_is_finite_f32(raw.z) &&
        (fabsf(raw.x) > 0.01f || fabsf(raw.y) > 0.01f || fabsf(raw.z) > 0.01f)) {
        *out_org = raw;
        return true;
    }
    return false;
}

struct BoneNameCacheSlot {
    uintptr_t studio_inner;
    uint64_t  name_hash;
    int16_t   bone_idx;
};
static BoneNameCacheSlot g_bone_name_cache[512]{};

int32_t apex_lookup_bone_cached(uintptr_t eboot_base, uintptr_t ent, const char* bone_name) {
    if (!apex_is_valid_ptr((const void*)ent) || !bone_name || !bone_name[0]) return -1;

    uintptr_t p_hdr = 0, hdr_inner = 0;
    if (!apex_safe_read((const void*)(ent + APX_ENT_STUDIO_HDR), &p_hdr, sizeof(p_hdr)) ||
        !apex_is_valid_ptr((const void*)p_hdr) ||
        !apex_safe_read((const void*)(p_hdr + 0x08u), &hdr_inner, sizeof(hdr_inner)) ||
        !apex_is_valid_ptr((const void*)hdr_inner)) {
        return -1;
    }

    uint64_t h = 14695981039346656037ULL;
    for (const unsigned char* p = (const unsigned char*)bone_name; *p; ++p) {
        h ^= (uint64_t)*p;
        h *= 1099511628211ULL;
    }
    uint32_t slot = (uint32_t)(((hdr_inner >> 4) ^ h) & 511u);
    for (uint32_t probe = 0; probe < 8u; ++probe) {
        BoneNameCacheSlot& c = g_bone_name_cache[(slot + probe) & 511u];
        if (c.studio_inner == hdr_inner && c.name_hash == h) {
            return (int32_t)c.bone_idx;
        }
        if (c.studio_inner == 0) {
            uintptr_t fn_addr = eboot_base + APX_RVA_MAG_LOOKUP_BONE_FN;
            if (!apex_is_exec_ptr(fn_addr, eboot_base)) return -1;
            typedef int32_t (*lookup_bone_t)(uintptr_t, const char*);
            int32_t b = reinterpret_cast<lookup_bone_t>(fn_addr)(ent, bone_name);
            c.studio_inner = hdr_inner;
            c.name_hash    = h;
            c.bone_idx     = (int16_t)b;
            return b;
        }
    }
    uintptr_t fn_addr = eboot_base + APX_RVA_MAG_LOOKUP_BONE_FN;
    if (!apex_is_exec_ptr(fn_addr, eboot_base)) return -1;
    typedef int32_t (*lookup_bone_t)(uintptr_t, const char*);
    return reinterpret_cast<lookup_bone_t>(fn_addr)(ent, bone_name);
}

bool apex_get_aim_bone_world(uintptr_t eboot_base, uintptr_t ent, const ApexVec3* base_org, int32_t bone_sel_0_to_4, bool knocked, ApexVec3* out_world, int32_t* out_bone_idx) {
    if (!out_world || !base_org) return false;
    if (out_bone_idx) *out_bone_idx = -1;
    static const char* const kBoneNames[5] = {
        "def_c_head", "def_c_neckA", "def_c_spineC", "def_c_spineB", "def_c_hip"
    };
    int32_t sel = (bone_sel_0_to_4 >= 0 && bone_sel_0_to_4 <= 4) ? bone_sel_0_to_4 : 1;
    if (knocked && sel == 0) sel = 2;

    int32_t b = apex_lookup_bone_cached(eboot_base, ent, kBoneNames[sel]);
    if (b < 0 && sel == 0) b = apex_lookup_bone_cached(eboot_base, ent, "jx_c_head");
    if (b < 0 && sel == 0) b = apex_lookup_bone_cached(eboot_base, ent, "head");
    if (out_bone_idx) *out_bone_idx = b;

    if (b >= 0 && apex_get_entity_bone_world(eboot_base, ent, base_org, b, out_world)) {
        float dx = out_world->x - base_org->x;
        float dy = out_world->y - base_org->y;
        float dz = out_world->z - base_org->z;
        if ((dx * dx + dy * dy + dz * dz) < (110.0f * 110.0f)) {
            return true;
        }
    }

    static constexpr float kFallbackZ[5] = { 62.0f, 54.0f, 44.0f, 38.0f, 32.0f };
    float dz = knocked ? 22.0f : kFallbackZ[sel];
    *out_world = ApexVec3{ base_org->x, base_org->y, base_org->z + dz };
    return false;
}

bool apex_get_local_eye_pos(uintptr_t eboot_base, uintptr_t local_player, ApexVec3* out_eye) {
    if (!apex_is_valid_ptr((const void*)local_player) || !out_eye) return false;
    ApexVec3 org{};
    if (!apex_get_entity_origin(eboot_base, local_player, &org)) return false;

    uintptr_t fn_addr = eboot_base + APX_RVA_GET_LOCAL_EYEPOS_FN;
    if (apex_is_exec_ptr(fn_addr, eboot_base)) {
        typedef const ApexVec3* (*get_eye_t)(uintptr_t);
        const ApexVec3* p = reinterpret_cast<get_eye_t>(fn_addr)(local_player);
        ApexVec3 tmp{};
        if (p && apex_safe_read(p, &tmp, sizeof(tmp)) &&
            apex_is_finite_f32(tmp.x) && apex_is_finite_f32(tmp.y) && apex_is_finite_f32(tmp.z)) {
            float dx = tmp.x - org.x, dy = tmp.y - org.y, dz = tmp.z - org.z;
            if ((dx * dx + dy * dy + dz * dz) < (120.0f * 120.0f)) {
                *out_eye = tmp;
                return true;
            }
        }
    }

    int32_t hb = apex_lookup_bone_cached(eboot_base, local_player, "def_c_head");
    if (hb >= 0 && apex_get_entity_bone_world(eboot_base, local_player, &org, hb, out_eye)) {
        return true;
    }
    *out_eye = ApexVec3{ org.x, org.y, org.z + 62.0f };
    return true;
}

bool apex_get_entity_bone_world(uintptr_t eboot_base, uintptr_t ent, const ApexVec3* base_org, int32_t bone_idx, ApexVec3* out_world) {
    if (!apex_is_valid_ptr((const void*)ent) || !out_world || bone_idx < 0 || bone_idx >= 512) return false;

    // Validate CStudioHdr bone count (MAG @ 0x9237)
    uintptr_t p_hdr = 0, hdr_inner = 0;
    if (apex_safe_read((const void*)(ent + APX_ENT_STUDIO_HDR), &p_hdr, sizeof(p_hdr)) &&
        apex_is_valid_ptr((const void*)p_hdr) &&
        apex_safe_read((const void*)(p_hdr + 0x08u), &hdr_inner, sizeof(hdr_inner)) &&
        apex_is_valid_ptr((const void*)hdr_inner)) {
        uint16_t num_bones = 0;
        if (apex_safe_read((const void*)(hdr_inner + 0x74u), &num_bones, sizeof(num_bones)) &&
            num_bones > 0 && bone_idx >= (int32_t)num_bones) {
            return false;
        }
    }

    uintptr_t bone_base = 0;
    if (!apex_safe_read((const void*)(ent + APX_ENT_BONE_ARRAY), &bone_base, sizeof(bone_base)) ||
        !apex_is_valid_ptr((const void*)bone_base)) {
        return false;
    }

    ApexVec3 origin_root{};
    bool got_root = false;
    uintptr_t vt = 0;
    if (apex_safe_read((const void*)ent, &vt, sizeof(vt)) &&
        apex_is_valid_ptr((const void*)vt) && (vt & 7u) == 0u && vt >= eboot_base) {
        uintptr_t fn_addr = 0;
        if (apex_safe_read((const void*)(vt + 0x1F0u), &fn_addr, sizeof(fn_addr)) &&
            apex_is_exec_ptr(fn_addr, eboot_base)) {
            typedef const ApexVec3* (*get_broot_t)(uintptr_t);
            const ApexVec3* p = reinterpret_cast<get_broot_t>(fn_addr)(ent);
            ApexVec3 tmp{};
            if (p && apex_safe_read(p, &tmp, sizeof(tmp)) &&
                apex_is_finite_f32(tmp.x) && apex_is_finite_f32(tmp.y) && apex_is_finite_f32(tmp.z)) {
                origin_root = tmp;
                got_root = true;
            }
        }
    }
    if (!got_root) {
        if (!base_org) return false;
        origin_root = *base_org;
    }

    ApexMatrix3x4 mat{};
    if (!apex_safe_read((const void*)(bone_base + (size_t)bone_idx * 0x30u), &mat, sizeof(mat))) {
        return false;
    }
    if (!apex_is_finite_f32(mat.m[0][3]) || !apex_is_finite_f32(mat.m[1][3]) || !apex_is_finite_f32(mat.m[2][3]) ||
        fabsf(mat.m[0][3]) > 512.0f || fabsf(mat.m[1][3]) > 512.0f || fabsf(mat.m[2][3]) > 512.0f) {
        return false;
    }
    out_world->x = origin_root.x + mat.m[0][3];
    out_world->y = origin_root.y + mat.m[1][3];
    out_world->z = origin_root.z + mat.m[2][3];
    return apex_is_finite_f32(out_world->x) && apex_is_finite_f32(out_world->y) && apex_is_finite_f32(out_world->z);
}

int32_t apex_get_cached_npc_slots(const int32_t** out_slots) {
    if (out_slots) *out_slots = g_npc_slots;
    return g_npc_slot_count;
}

void apex_features_shutdown(void) {
    apex_http_stop();
    apex_remove_game_vtable_hooks();
    apex_restore_all_game_state();
}

} // extern "C"
