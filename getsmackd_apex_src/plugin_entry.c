// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/plugin_entry.c
// C11 / plugin_entry.c / PS4 Orbis PRX / #GetSmackd Apex Legends

#include "apex_state.h"
#include "apex_offsets.h"
#include "apex_notify.h"
#include "apex_pad_input.h"
#include "apex_render_bridge.h"
#include "apex_features.h"
#include "apex_crashlog.h"
#include <Common.h>
#ifndef APEX_PS5
#include <Detour.h>
#else
#include <orbis/libkernel.h>
#endif
#include <stdio.h>
#include <string.h>

#if defined(__clang__) || defined(__GNUC__)
#define attr_public        __attribute__((visibility("default")))
#define attr_module_hidden __attribute__((weak)) __attribute__((visibility("hidden")))
#else
#define attr_public
#define attr_module_hidden
#endif

#ifndef final_printf
#define final_printf(...) ((void)0)
#endif

attr_public const char* g_pluginName = "#GetSmackd Apex";
attr_public const char* g_pluginDesc = "Apex Legends Overlay, Combat, ESP, Loot & Telemetry";
attr_public const char* g_pluginAuth = "#GetSmackd";
attr_public uint32_t    g_pluginVersion = 0x01030000u;

typedef struct ApexVideoSurface {
    void*    addr;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    int32_t  tiling;
    int      valid;
} ApexVideoSurface;

static ApexVideoSurface g_surfaces[16];
#ifndef APEX_PS5
static Detour           g_det_reg_bufs;
static Detour           g_det_submit_flip;
#else
typedef int32_t (*fn_vo_reg_t)(int32_t, int32_t, void* const*, int32_t, const void*);
typedef int32_t (*fn_vo_flip_t)(int32_t, int32_t, int32_t, int64_t);
static uintptr_t*       g_vo_reg_slot           = NULL;
static uintptr_t*       g_vo_flip_slot          = NULL;
static uintptr_t        g_vo_reg_orig           = 0;
static uintptr_t        g_vo_flip_orig          = 0;
static void*            g_vo_reg_fn             = NULL;
static void*            g_vo_flip_fn            = NULL;
static void*            g_vo_reg_target         = NULL;
static void*            g_vo_flip_target        = NULL;
static volatile int     g_ps5_started           = 0;
#endif
static int              g_video_hooks_installed = 0;
static uint64_t         g_last_frame_us         = 0;
static volatile uint64_t g_real_flip_seq        = 0;
static volatile uint64_t g_real_flip_last_us    = 0;
static float            g_real_flip_fps         = 60.0f;
static volatile int     g_overlay_started       = 0;
static volatile int     g_worker_stop           = 0;
static uintptr_t        g_pending_base          = 0;
static char             g_pending_title[16];
static uint32_t         g_trace_frames          = 0;
static uint32_t         g_trace_regbufs         = 0;

typedef void (*fn_pt_t)(void* this_ptr, uintptr_t panel, uint64_t forceRepaint, uint64_t allowForce);
typedef void (*fn_vgui_paint8e_t)(void* this_ptr, uintptr_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5);
typedef void (*fn_push_mc_t)(void* surf, uintptr_t panel, uint8_t force);
typedef void (*fn_pop_mc_t)(void* surf, uintptr_t panel);
typedef void (*fn_flush_txt_t)(void* surf);
typedef void (*fn_vgui_get_screen_t)(void* surf, int32_t* out_w, int32_t* out_h);
typedef uint64_t (*fn_vgui_get_font_t)(void* surf);

static uintptr_t*      g_vgui_paint_slot        = NULL;
static uintptr_t       g_vgui_paint_orig_addr   = 0;
static uintptr_t*      g_vgui_8e_slot           = NULL;
static uintptr_t       g_vgui_8e_orig_addr      = 0;
static uintptr_t*      g_push_mc_slot           = NULL;
static uintptr_t       g_push_orig_addr         = 0;
static int             g_vgui_hook_installed    = 0;
static volatile int    g_vgui_in_paint          = 0;
static uint32_t        g_vgui_trace_frames      = 0;
static volatile int    g_vgui_caller_logged     = 0;
static volatile int    g_vgui_8e_logged         = 0;
static volatile int    g_push_logged            = 0;
static uintptr_t       g_push_last_panel        = 0;
static uintptr_t       g_push_b_panel           = 0;
static uintptr_t       g_last_valid_surf_panel  = 0;
static volatile int    g_vgui_8e_active         = 0;
static volatile uint64_t g_vgui_8e_last_us      = 0;
static volatile uint64_t g_vgui_match_last_us   = 0;
static volatile uint64_t g_vgui_retb_last_us    = 0;
static volatile uint64_t g_vgui_120f_last_us    = 0;
static volatile uint64_t g_vgui_last_draw_us    = 0;
static volatile int    g_p2_depth               = 0;
static volatile int    g_p2_matched             = 0;
static volatile int    g_p2_drew                = 0;
static uint8_t         g_p2_force               = 0;
static uintptr_t       g_p2_panel               = 0;
static int             g_pt_drew_ret_a          = 0;
static int             g_vgui_menu_stats_logged = 0;
static uintptr_t       g_pass_seen_rvas[12];
static uint32_t        g_pass_seen_count        = 0;
static volatile int    g_seq_capture_state      = 0; // 0=idle, 1=capturing, 2=done
static uint64_t        g_seq_start_us           = 0;
static uint32_t        g_seq_count              = 0;

static void trace_vgui_pass(const char* fn_tag, uintptr_t rva, uintptr_t panel) {
    if (g_seq_capture_state == 0 && g_apex.menu_open != 0 && g_vgui_trace_frames > 0u) {
        g_seq_capture_state = 1;
        g_seq_start_us = sceKernelGetProcessTime();
        g_seq_count = 0;
    }
    if (g_seq_capture_state == 1) {
        uint64_t now_us = sceKernelGetProcessTime();
        uint64_t dt_us  = (now_us >= g_seq_start_us) ? (now_us - g_seq_start_us) : 0ULL;
        if (dt_us <= 22000ULL && g_seq_count < 20u) {
            uint8_t in_p = 0;
            int32_t sc_p = 0;
            float   zpos = 0.0f;
            if (g_pending_base) {
                apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_IN_PAINT), &in_p, 1);
                apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_PANEL_COUNT), &sc_p, 4);
                apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_ZPOS), &zpos, 4);
            }
            char smsg[144];
            snprintf(smsg, sizeof(smsg), "%u dt=%lluus %s rva=0x%llX pan=0x%llX in=%u sc=%d z=%.2f",
                     (unsigned)g_seq_count, (unsigned long long)dt_us, fn_tag,
                     (unsigned long long)rva, (unsigned long long)panel,
                     (unsigned)in_p, (int)sc_p, zpos);
            apex_crashlog_step("VGUI_SEQ", smsg);
            g_seq_count++;
        } else {
            g_seq_capture_state = 2;
        }
    }
    if (g_pass_seen_count >= 12u || rva == 0ULL) return;
    uintptr_t sig = (rva & 0xFFFFFFFFFFFFULL) ^ ((uintptr_t)fn_tag[0] << 56);
    for (uint32_t i = 0; i < g_pass_seen_count; ++i) {
        if (g_pass_seen_rvas[i] == sig) return;
    }
    uint32_t idx = __sync_fetch_and_add(&g_pass_seen_count, 1u);
    if (idx < 12u) {
        g_pass_seen_rvas[idx] = sig;
        char msg[128];
        snprintf(msg, sizeof(msg), "%s rva=0x%llX panel=0x%llX",
                 fn_tag, (unsigned long long)rva, (unsigned long long)panel);
        apex_crashlog_step("VGUI_PASS_TRACE", msg);
    }
}

static int draw_overlay_with_surf(uintptr_t panel, uintptr_t caller_rva, int32_t stack_cnt);

void apex_menu_render_frame(uint64_t now_us);

typedef int32_t (*sce_vo_reg_bufs_t)(int32_t handle, int32_t startIndex, void* const* addresses, int32_t bufferNum, const void* attribute);
typedef int32_t (*sce_vo_submit_flip_t)(int32_t handle, int32_t bufferIndex, int32_t flipMode, int64_t flipArg);

static void render_tick_on_vgui(void* surf, uint32_t width, uint32_t height, uint16_t default_font) {
    if (!g_overlay_started || !surf) return;

    int trace = (g_vgui_trace_frames < 3u);
    if (trace) {
        char fmsg[96];
        snprintf(fmsg, sizeof(fmsg), "frame=%u w=%u h=%u font=%u surf=0x%llX",
                 (unsigned)g_vgui_trace_frames, (unsigned)width, (unsigned)height,
                 (unsigned)default_font, (unsigned long long)(uintptr_t)surf);
        apex_crashlog_step("VGUI_FRAME_ENTER", fmsg);
    }

    uint64_t now = sceKernelGetProcessTime();
    float dt = (g_last_frame_us > 0 && now > g_last_frame_us)
             ? (float)(now - g_last_frame_us) * 1e-6f : (1.0f / 60.0f);
    g_last_frame_us = now;
    g_apex_frame_count++;
    g_apex_telem.hook_frames = g_apex_frame_count;

    apex_safe_cache_begin_frame();
    apex_pad_poll_and_dispatch(now);
    apex_http_start_or_poll(now);

    char bind_lbl[48];
    apex_pad_format_combo(g_apex.menu_bind_mask, bind_lbl, sizeof(bind_lbl));
    apex_notify_boot_sequence_tick(now, bind_lbl, g_apex_telem.title_id, g_apex_telem.offsets_verified);

    apex_bridge_begin_frame(width > 0 ? width : 1920u, height > 0 ? height : 1080u, dt);
    apex_features_tick(now, g_apex.menu_open ? 0u : apex_pad_get_held_mask());
    apex_menu_render_frame(now);
    apex_bridge_end_frame_vgui(g_pending_base, surf, default_font);

    if (trace) {
        apex_crashlog_step("VGUI_FRAME_EXIT", "");
        g_vgui_trace_frames++;
    }
}

static void hook_push_make_current(void* surf_this, uintptr_t panel, uint8_t force) {
    int prev_depth = __sync_fetch_and_add(&g_p2_depth, 1);
    int is_outer = (prev_depth == 0);
    if (is_outer) {
        g_p2_matched = 0;
        g_p2_drew    = 0;
        g_p2_panel   = 0;
        g_p2_force   = 0;
    }

    if (is_outer && g_overlay_started && !g_worker_stop && g_pending_base && panel != 0) {
        uintptr_t ret_addr = (uintptr_t)__builtin_return_address(0);
        uintptr_t rva = (ret_addr >= g_pending_base) ? (ret_addr - g_pending_base) : 0ULL;
        trace_vgui_pass("P2", rva, panel);
        if (__sync_lock_test_and_set(&g_push_logged, 1) == 0) {
            char pmsg[112];
            snprintf(pmsg, sizeof(pmsg), "rva=0x%llX st=0x%llX panel=0x%llX force=%u",
                     (unsigned long long)rva, (unsigned long long)(uintptr_t)surf_this,
                     (unsigned long long)panel, (unsigned)force);
            apex_crashlog_step("VGUI_PUSH_FIRST", pmsg);
        }
        if (surf_this == (void*)(g_pending_base + APX_RVA_SURF_SINGLETON)) {
            if (rva == APX_RVA_PUSH_RET_B) {
                g_push_b_panel = panel;
            } else if (rva == APX_RVA_PUSH_RET_A || rva == 0x00403E8BULL) {
                g_push_last_panel = panel;
                g_pt_drew_ret_a   = 0;
            }

            uintptr_t ui_ctx = 0, ui_vtable = 0, ui_mode = 0;
            int has_ui = 0;
            if (apex_safe_read((const void*)(g_pending_base + APX_RVA_UI_CTX_PTR), &ui_ctx, sizeof(ui_ctx)) &&
                apex_is_valid_ptr((const void*)ui_ctx) &&
                apex_safe_read((const void*)ui_ctx, &ui_vtable, sizeof(ui_vtable)) &&
                ui_vtable == (g_pending_base + APX_RVA_UI_CTX_VTABLE)) {
                apex_safe_read((const void*)(g_pending_base + APX_RVA_UI_INGAME_FLAG), &ui_mode, sizeof(ui_mode));
                has_ui = 1;
            }

            // Match exact top-level Paint2 call for Lobby (0x403D9E, force=1, mode==0) or In-Game (0x404030, force=0, mode!=0).
            // All rendering still happens inside PaintTraverse AFTER orig PaintTraverse finishes while in_paint==1!
            int lobby_match  = (rva == APX_RVA_PUSH_RET_A && force == 1u && has_ui && ui_mode == 0);
            int ingame_match = (rva == APX_RVA_PUSH_RET_B && force == 0u && has_ui && ui_mode != 0);
            if (lobby_match || ingame_match) {
                g_p2_panel   = panel;
                g_p2_force   = force;
                g_p2_drew    = 0;
                g_p2_matched = 1;
            }
        }
    }

    fn_push_mc_t orig = (fn_push_mc_t)(uintptr_t)g_push_orig_addr;
    if (orig) orig(surf_this, panel, force);

    if (is_outer) {
        g_p2_matched = 0;
        g_p2_panel   = 0;
        g_p2_force   = 0;
    }
    __sync_fetch_and_sub(&g_p2_depth, 1);
}

static int draw_overlay_with_surf(uintptr_t panel, uintptr_t caller_rva, int32_t stack_cnt) {
    if (panel == 0 || !apex_is_valid_ptr((const void*)panel)) return 0;
    if (__sync_lock_test_and_set(&g_vgui_in_paint, 1) != 0) return 0;

    int drew = 0;
    void* surf = (void*)(g_pending_base + APX_RVA_SURF_SINGLETON);
    fn_push_mc_t fn_push = NULL;
    fn_pop_mc_t  fn_pop  = NULL;
    apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_PUSH_MAKE_CURRENT), &fn_push, sizeof(fn_push));
    apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_POP_MAKE_CURRENT), &fn_pop, sizeof(fn_pop));

    if (apex_is_valid_ptr(surf) && apex_is_valid_ptr((const void*)fn_push) && apex_is_valid_ptr((const void*)fn_pop)) {
        int32_t saved_x = 0, saved_y = 0, saved_94 = 0, saved_f0 = 0, saved_104 = 0;
        int32_t saved_col[4] = { 0, 0, 0, 0 };
        int32_t saved_clip_rect[4] = { 0, 0, 0, 0 };
        float   saved_a = 1.0f;
        float   saved_zpos = 0.0f;
        uint8_t saved_clip = 0;
        uint8_t* sp = (uint8_t*)surf;

        int32_t depth_guard = 0;
        apex_safe_read(sp + 0xE8u, &depth_guard, sizeof(depth_guard));
        if (depth_guard > 0x7F) {
            __sync_lock_release(&g_vgui_in_paint);
            return 0;
        }

        fn_flush_txt_t fn_flush = NULL;
        if (apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_DRAW_FLUSH_TEXT), &fn_flush, sizeof(fn_flush)) &&
            apex_is_valid_ptr((const void*)fn_flush)) {
            fn_flush(surf);
        }

        apex_safe_read(sp + 0x10u, &saved_x, sizeof(saved_x));
        apex_safe_read(sp + 0x14u, &saved_y, sizeof(saved_y));
        apex_safe_read(sp + 0x18u, &saved_a, sizeof(saved_a));
        apex_safe_read(sp + 0x30u, saved_col, sizeof(saved_col));
        apex_safe_read(sp + 0x94u, &saved_94, sizeof(saved_94));
        apex_safe_read(sp + 0xF0u, &saved_f0, sizeof(saved_f0));
        apex_safe_read(sp + 0x104u, &saved_104, sizeof(saved_104));
        apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_ZPOS), &saved_zpos, sizeof(saved_zpos));
        apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_CLIP_ENABLE), &saved_clip, sizeof(saved_clip));
        apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_CLIP_RECT), saved_clip_rect, sizeof(saved_clip_rect));

        int32_t sw = 0, sh = 0;
        apex_safe_read((const void*)(g_pending_base + APX_RVA_VGUI_SCREEN_W), &sw, sizeof(sw));
        apex_safe_read((const void*)(g_pending_base + APX_RVA_VGUI_SCREEN_H), &sh, sizeof(sh));
        if (sw < 640 || sw > 3840 || sh < 480 || sh > 2160) {
            fn_vgui_get_screen_t fn_gs = NULL;
            if (apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_GET_SCREEN_SIZE), &fn_gs, sizeof(fn_gs)) &&
                apex_is_valid_ptr((const void*)fn_gs)) {
                fn_gs(surf, &sw, &sh);
            }
            if (sw < 640 || sw > 3840 || sh < 480 || sh > 2160) {
                sw = 1920;
                sh = 1080;
            }
        }

        uint16_t def_font = 0;
        fn_vgui_get_font_t fn_gf = NULL;
        if (apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_GET_DEFAULT_FONT), &fn_gf, sizeof(fn_gf)) &&
            apex_is_valid_ptr((const void*)fn_gf)) {
            def_font = (uint16_t)(fn_gf(surf) & 0xFFFFu);
        }

        int32_t depth_before = 0, depth_after = 0;
        apex_safe_read(sp + 0xE8u, &depth_before, sizeof(depth_before));
        fn_push(surf, panel, 0);
        apex_safe_read(sp + 0xE8u, &depth_after, sizeof(depth_after));

        if (depth_after == depth_before + 1) {
            int32_t zero = 0;
            uint8_t one_u8 = 1u;
            float   one  = 1.0f;
            float   zpos_zero = 0.0f;
            int32_t full_clip[4] = { 0, 0, sw, sh };
            apex_safe_write_rw(sp + 0x10u, &zero, sizeof(zero));
            apex_safe_write_rw(sp + 0x14u, &zero, sizeof(zero));
            apex_safe_write_rw(sp + 0x18u, &one,  sizeof(one));
            apex_safe_write_rw(sp + 0x94u, &zero, sizeof(zero));
            apex_safe_write_rw((void*)(g_pending_base + APX_RVA_SURF_ZPOS), &zpos_zero, sizeof(zpos_zero));
            apex_safe_write_rw((void*)(g_pending_base + APX_RVA_SURF_CLIP_RECT), full_clip, sizeof(full_clip));
            apex_safe_write_rw((void*)(g_pending_base + APX_RVA_SURF_CLIP_ENABLE), &one_u8, sizeof(one_u8));

            render_tick_on_vgui(surf, (uint32_t)sw, (uint32_t)sh, def_font);
            if (apex_is_valid_ptr((const void*)fn_flush)) {
                fn_flush(surf);
            }
            g_vgui_last_draw_us = sceKernelGetProcessTime();
            drew = 1;
        }

        fn_pop(surf, panel);

        if (g_vgui_trace_frames == 1u ||
            (g_vgui_menu_stats_logged == 0 && g_apex.menu_open != 0) ||
            (g_vgui_menu_stats_logged == 1 && g_apex.menu_open != 0 && g_apex.active_tab == APEX_TAB_VISUALS)) {
            uint32_t rects = 0, texts = 0, apis = 0;
            apex_bridge_get_vgui_stats(&rects, &texts, &apis);
            char smsg[128];
            snprintf(smsg, sizeof(smsg), "rva=0x%llX sc=%d rects=%u texts=%u apis=0x%X tab=%d menu=%d",
                     (unsigned long long)caller_rva, (int)stack_cnt,
                     (unsigned)rects, (unsigned)texts, (unsigned)apis,
                     (int)g_apex.active_tab, (int)g_apex.menu_open);
            apex_crashlog_step("VGUI_DRAW_STATS", smsg);
            if (g_apex.menu_open != 0) {
                g_vgui_menu_stats_logged = (g_apex.active_tab == APEX_TAB_VISUALS) ? 2 : 1;
            }
        }

        apex_safe_write_rw(sp + 0x10u, &saved_x, sizeof(saved_x));
        apex_safe_write_rw(sp + 0x14u, &saved_y, sizeof(saved_y));
        apex_safe_write_rw(sp + 0x18u, &saved_a, sizeof(saved_a));
        apex_safe_write_rw(sp + 0x30u, saved_col, sizeof(saved_col));
        apex_safe_write_rw(sp + 0x94u, &saved_94, sizeof(saved_94));
        apex_safe_write_rw(sp + 0xF0u, &saved_f0, sizeof(saved_f0));
        apex_safe_write_rw(sp + 0x104u, &saved_104, sizeof(saved_104));
        apex_safe_write_rw((void*)(g_pending_base + APX_RVA_SURF_ZPOS), &saved_zpos, sizeof(saved_zpos));
        apex_safe_write_rw((void*)(g_pending_base + APX_RVA_SURF_CLIP_RECT), saved_clip_rect, sizeof(saved_clip_rect));
        apex_safe_write_rw((void*)(g_pending_base + APX_RVA_SURF_CLIP_ENABLE), &saved_clip, sizeof(saved_clip));
    }

    __sync_lock_release(&g_vgui_in_paint);
    return drew;
}

static void hook_vgui_paint_8e(void* this_ptr, uintptr_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    fn_vgui_paint8e_t orig = (fn_vgui_paint8e_t)(uintptr_t)g_vgui_8e_orig_addr;
    if (orig) {
        orig(this_ptr, a1, a2, a3, a4, a5);
    }

    if (!g_overlay_started || g_worker_stop || !g_pending_base) return;
    uintptr_t ret_addr = (uintptr_t)__builtin_return_address(0);
    uintptr_t rva = (ret_addr >= g_pending_base) ? (ret_addr - g_pending_base) : 0ULL;
    trace_vgui_pass("P8E", rva, a1);

    void* surf_panel = NULL;
    apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_CURRENT_PANEL), &surf_panel, sizeof(surf_panel));

    if (__sync_lock_test_and_set(&g_vgui_8e_logged, 1) == 0) {
        char m8e[112];
        snprintf(m8e, sizeof(m8e), "rva=0x%llX a1=0x%llX sp=0x%llX last=0x%llX",
                 (unsigned long long)rva, (unsigned long long)a1,
                 (unsigned long long)(uintptr_t)surf_panel,
                 (unsigned long long)g_last_valid_surf_panel);
        apex_crashlog_step("VGUI_8E_FIRST", m8e);
    }

    if (rva != APX_RVA_VGUI_PAINT_RET_ADDR) return;

    uint64_t now_us = sceKernelGetProcessTime();
    g_vgui_8e_active  = 1;
    g_vgui_8e_last_us = now_us;

    // Defer to primary PaintTraverse passes whenever recently active
    if (g_vgui_last_draw_us != 0ULL && (now_us - g_vgui_last_draw_us) < 150000ULL) {
        return;
    }

    uintptr_t panel = apex_is_valid_ptr(surf_panel) ? (uintptr_t)surf_panel :
                      (apex_is_valid_ptr((const void*)g_last_valid_surf_panel) ? g_last_valid_surf_panel : a1);
    draw_overlay_with_surf(panel, rva, -1);
}

static void hook_paint_traverse(void* this_ptr, uintptr_t vguiPanel, uint64_t forceRepaint, uint64_t allowForce) {
    fn_pt_t orig = (fn_pt_t)(uintptr_t)g_vgui_paint_orig_addr;
    if (orig) {
        orig(this_ptr, vguiPanel, forceRepaint, allowForce);
    }

    if (!g_overlay_started || g_worker_stop || !g_pending_base) return;
    if (this_ptr != (void*)(g_pending_base + APX_RVA_IPANEL_SINGLETON)) return;

    uintptr_t ret_addr = (uintptr_t)__builtin_return_address(0);
    uintptr_t rva = (ret_addr >= g_pending_base) ? (ret_addr - g_pending_base) : 0ULL;
    trace_vgui_pass("PT", rva, vguiPanel);
    int is_ret_a = (rva == APX_RVA_PAINTTRAVERSE_RET_A);
    int is_ret_b = (rva == APX_RVA_PAINTTRAVERSE_RET_B);
    int is_120f  = (rva == 0x0120F43AULL);
    if (!is_ret_a && !is_ret_b && !is_120f) return;

    uint8_t in_paint = 0;
    void* surf_panel = NULL;
    int32_t stack_cnt = 0;
    uintptr_t stack_top = 0;
    apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_IN_PAINT), &in_paint, sizeof(in_paint));
    apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_CURRENT_PANEL), &surf_panel, sizeof(surf_panel));
    if (apex_is_valid_ptr(surf_panel)) {
        g_last_valid_surf_panel = (uintptr_t)surf_panel;
    }

    uint64_t now_us = sceKernelGetProcessTime();
    apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_PANEL_COUNT), &stack_cnt, sizeof(stack_cnt));
    if (stack_cnt > 0 && stack_cnt <= 16) {
        apex_safe_read((const void*)(g_pending_base + APX_RVA_SURF_PANEL_STACK + (uintptr_t)(stack_cnt - 1) * 8u),
                       &stack_top, sizeof(stack_top));
    }

    if (__sync_lock_test_and_set(&g_vgui_caller_logged, 1) == 0) {
        char cmsg[128];
        snprintf(cmsg, sizeof(cmsg), "rva=0x%llX panel=0x%llX in=%u sp=0x%llX push=0x%llX sc=%d",
                 (unsigned long long)rva, (unsigned long long)vguiPanel,
                 (unsigned)in_paint, (unsigned long long)(uintptr_t)surf_panel,
                 (unsigned long long)g_push_last_panel, (int)stack_cnt);
        apex_crashlog_step("VGUI_CALL_FIRST", cmsg);
    }

    if (in_paint != 1 || !apex_is_valid_ptr(surf_panel)) return;

    // Primary exact Paint2 + PaintTraverse sync:
    // - Lobby (force==1): draw on RET_A (depth<=1) or RET_B (root overlay)
    // - In-Game (force==0): prefer RET_B (post-HUD/Killfeed) when active, else fallback cleanly to RET_A
    if (g_p2_depth == 1 && g_p2_matched && !g_p2_drew) {
        int hit = 0;
        if (g_p2_force == 0u) {
            if (is_ret_b && stack_cnt >= 1 && (stack_cnt != 2 || stack_top == vguiPanel)) {
                hit = 1;
                g_vgui_retb_last_us = now_us;
            } else if (is_ret_a && vguiPanel == g_p2_panel &&
                       (g_vgui_retb_last_us == 0ULL || (now_us - g_vgui_retb_last_us) >= 150000ULL)) {
                hit = 1;
            }
        } else {
            if (is_ret_a && vguiPanel == g_p2_panel && stack_cnt <= 1) {
                hit = 1;
            } else if (is_ret_b && stack_cnt >= 1 && (stack_cnt != 2 || stack_top == vguiPanel)) {
                hit = 1;
                g_vgui_retb_last_us = now_us;
            }
        }
        if (hit) {
            g_p2_drew = 1;
            g_vgui_match_last_us = now_us;
            draw_overlay_with_surf((uintptr_t)surf_panel, rva, stack_cnt);
            return;
        }
        // Wait for RET_B within same in-game Paint2 frame before rejecting mismatched panels
        if (g_p2_force == 0u && is_ret_a && g_vgui_retb_last_us != 0ULL && (now_us - g_vgui_retb_last_us) < 150000ULL) {
            return;
        }
        // While primary matched context is active (<120ms), skip mismatched child panels
        if (g_vgui_match_last_us != 0ULL && (now_us - g_vgui_match_last_us) < 120000ULL) {
            return;
        }
    }

    // Watchdog fallback when Paint2 UI-ctx did not match (e.g. loading screens)
    if (g_vgui_match_last_us != 0ULL && (now_us - g_vgui_match_last_us) < 120000ULL) {
        return;
    }

    // Fallback Priority 1: PaintTraverse RET_B (0x12EEF0B)
    if (is_ret_b) {
        if (stack_cnt >= 2 && stack_top != 0 && stack_top != vguiPanel) return;
        g_vgui_retb_last_us = now_us;
        draw_overlay_with_surf((uintptr_t)surf_panel, rva, stack_cnt);
        return;
    }

    // Priority 2: Post-Paint8E overlay panel (0x120F43A) when RET_B isn't active
    if (is_120f) {
        if (g_vgui_retb_last_us != 0ULL && (now_us - g_vgui_retb_last_us) < 150000ULL) return;
        if (stack_cnt >= 2 && stack_top != 0 && stack_top != vguiPanel) return;
        g_vgui_120f_last_us = now_us;
        draw_overlay_with_surf((uintptr_t)surf_panel, rva, stack_cnt);
        return;
    }

    // Fallback: RET_A (0x12EEE8B) only when no later pass is active
    if ((g_vgui_retb_last_us != 0ULL && (now_us - g_vgui_retb_last_us) < 150000ULL) ||
        (g_vgui_120f_last_us != 0ULL && (now_us - g_vgui_120f_last_us) < 150000ULL) ||
        (g_vgui_8e_active && (now_us - g_vgui_8e_last_us) < 150000ULL)) {
        return;
    }

    if (g_push_last_panel != 0) {
        if (is_ret_a && vguiPanel == g_push_last_panel) {
            if (stack_cnt >= 2 && stack_top != 0 && stack_top != vguiPanel) return;
            g_pt_drew_ret_a = 1;
        } else {
            return;
        }
    } else if (!(is_ret_a && vguiPanel == (uintptr_t)surf_panel)) {
        return;
    }

    draw_overlay_with_surf((uintptr_t)surf_panel, rva, stack_cnt);
}

static int install_vgui_paint_hook(int log_probe) {
    if (g_vgui_hook_installed) return 0;
    if (!g_pending_base) return -1;

    uintptr_t pt_slot_addr   = g_pending_base + APX_RVA_IPANEL_PAINTTRAVERSE_SL;
    uintptr_t pt_expected    = g_pending_base + APX_RVA_IPANEL_PAINTTRAVERSE_EX;
    uintptr_t push_slot_addr = g_pending_base + APX_RVA_VGUI_PAINT2_SLOT;
    uintptr_t push_expected  = g_pending_base + APX_RVA_VGUI_PAINT2_EXPECTED;
    uintptr_t ipanel_vt      = 0;
    uintptr_t cur_pt_fn      = 0;
    uintptr_t cur_push_fn    = 0;
    void*     surf_ptr       = (void*)(g_pending_base + APX_RVA_SURF_SINGLETON);

    int ok_vt   = apex_safe_read((const void*)(g_pending_base + APX_RVA_IPANEL_SINGLETON), &ipanel_vt, sizeof(ipanel_vt));
    int ok_pt   = apex_safe_read((const void*)pt_slot_addr, &cur_pt_fn, sizeof(cur_pt_fn));
    int ok_push = apex_safe_read((const void*)push_slot_addr, &cur_push_fn, sizeof(cur_push_fn));
    if (!ok_push || cur_push_fn != push_expected) {
        push_slot_addr = g_pending_base + APX_RVA_SURF_PUSH_MAKE_CURRENT;
        ok_push = apex_safe_read((const void*)push_slot_addr, &cur_push_fn, sizeof(cur_push_fn));
    }

    if (log_probe) {
        char pbuf[176];
        snprintf(pbuf, sizeof(pbuf), "vt=0x%llX(ok=%d) pt=0x%llX(exp=0x%llX ok=%d) p2=0x%llX(ok=%d)",
                 (unsigned long long)ipanel_vt, ok_vt,
                 (unsigned long long)cur_pt_fn, (unsigned long long)pt_expected, ok_pt,
                 (unsigned long long)cur_push_fn, ok_push);
        apex_crashlog_step("VGUI_PROBE", pbuf);
    }

    if (!ok_vt || ipanel_vt != (g_pending_base + APX_RVA_IPANEL_VTABLE) ||
        !ok_pt || cur_pt_fn != pt_expected ||
        !ok_push || !apex_is_valid_ptr((const void*)cur_push_fn) ||
        !apex_is_valid_ptr(surf_ptr)) {
        return -1;
    }

    uintptr_t pt_page = pt_slot_addr & ~(uintptr_t)0x3FFFull;
    if (sceKernelMprotect((const void*)pt_page, 0x4000, APX_PROT_RW) != 0) {
        apex_crashlog_step("VGUI_MPROTECT_FAIL", "pt");
        return -1;
    }
    uintptr_t push_page = push_slot_addr & ~(uintptr_t)0x3FFFull;
    if (push_page != pt_page && sceKernelMprotect((const void*)push_page, 0x4000, APX_PROT_RW) != 0) {
        apex_crashlog_step("VGUI_MPROTECT_FAIL", "push");
        return -1;
    }

    uintptr_t* push_slot = (uintptr_t*)push_slot_addr;
    uintptr_t prev_push = __sync_val_compare_and_swap(push_slot, cur_push_fn, (uintptr_t)hook_push_make_current);
    if (prev_push != cur_push_fn) {
        apex_crashlog_step("VGUI_CAS_FAIL", "push");
        return -1;
    }
    g_push_mc_slot   = push_slot;
    g_push_orig_addr = cur_push_fn;

    uintptr_t* pt_slot = (uintptr_t*)pt_slot_addr;
    uintptr_t prev_pt = __sync_val_compare_and_swap(pt_slot, pt_expected, (uintptr_t)hook_paint_traverse);
    if (prev_pt != pt_expected) {
        __sync_val_compare_and_swap(push_slot, (uintptr_t)hook_push_make_current, cur_push_fn);
        apex_crashlog_step("VGUI_CAS_FAIL", "pt");
        return -1;
    }

    g_vgui_paint_slot      = pt_slot;
    g_vgui_paint_orig_addr = pt_expected;

    // Also hook top-level CEngineVGui::Paint slot (0x01FB6BA0 -> 0x012EEFE0) to draw AFTER all game/RUI UIs
    uintptr_t p8e_slot_addr = g_pending_base + APX_RVA_VGUI_PAINT_SLOT;
    uintptr_t p8e_expected  = g_pending_base + APX_RVA_VGUI_PAINT_EXPECTED;
    uintptr_t cur_8e_fn     = 0;
    if (apex_safe_read((const void*)p8e_slot_addr, &cur_8e_fn, sizeof(cur_8e_fn)) &&
        cur_8e_fn == p8e_expected) {
        uintptr_t p8e_page = p8e_slot_addr & ~(uintptr_t)0x3FFFull;
        if (sceKernelMprotect((const void*)p8e_page, 0x4000, APX_PROT_RW) == 0) {
            uintptr_t* p8e_slot = (uintptr_t*)p8e_slot_addr;
            if (__sync_val_compare_and_swap(p8e_slot, cur_8e_fn, (uintptr_t)hook_vgui_paint_8e) == cur_8e_fn) {
                g_vgui_8e_slot      = p8e_slot;
                g_vgui_8e_orig_addr = cur_8e_fn;
            }
        }
    }

    g_vgui_hook_installed  = 1;
    apex_crashlog_step("VGUI_HOOK_OK", g_vgui_8e_slot ? "PaintTraverse + Paint2 + Paint8E hooked" : "PaintTraverse + Paint2 hooked");
    return 0;
}

static void remove_vgui_paint_hook(void) {
    if (g_vgui_hook_installed) {
        if (g_vgui_8e_slot && g_vgui_8e_orig_addr) {
            uintptr_t page = ((uintptr_t)g_vgui_8e_slot) & ~(uintptr_t)0x3FFFull;
            sceKernelMprotect((const void*)page, 0x4000, APX_PROT_RW);
            __sync_val_compare_and_swap(g_vgui_8e_slot, (uintptr_t)hook_vgui_paint_8e, g_vgui_8e_orig_addr);
        }
        if (g_push_mc_slot && g_push_orig_addr) {
            uintptr_t page = ((uintptr_t)g_push_mc_slot) & ~(uintptr_t)0x3FFFull;
            sceKernelMprotect((const void*)page, 0x4000, APX_PROT_RW);
            __sync_val_compare_and_swap(g_push_mc_slot, (uintptr_t)hook_push_make_current, g_push_orig_addr);
        }
        if (g_vgui_paint_slot && g_vgui_paint_orig_addr) {
            uintptr_t page = ((uintptr_t)g_vgui_paint_slot) & ~(uintptr_t)0x3FFFull;
            sceKernelMprotect((const void*)page, 0x4000, APX_PROT_RW);
            __sync_val_compare_and_swap(g_vgui_paint_slot, (uintptr_t)hook_paint_traverse, g_vgui_paint_orig_addr);
        }
        g_vgui_hook_installed = 0;
    }
}

static void render_tick_on_surface(void* surface_addr, uint32_t width, uint32_t height, uint32_t pitch, int32_t tiling) {
    if (!g_overlay_started) return;

    int trace = (g_trace_frames < 3u);
    if (trace) {
        char fmsg[96];
        snprintf(fmsg, sizeof(fmsg), "frame=%u w=%u h=%u pitch=%u tiling=%d addr=0x%llX",
                 (unsigned)g_trace_frames, (unsigned)width, (unsigned)height,
                 (unsigned)pitch, (int)tiling, (unsigned long long)(uintptr_t)surface_addr);
        apex_crashlog_step("F0_TICK_ENTER", fmsg);
    }

    uint64_t now = sceKernelGetProcessTime();
    float dt = (g_last_frame_us > 0 && now > g_last_frame_us)
             ? (float)(now - g_last_frame_us) * 1e-6f : (1.0f / 60.0f);
    g_last_frame_us = now;
    g_apex_frame_count++;
    g_apex_telem.hook_frames = g_apex_frame_count;

    apex_safe_cache_begin_frame();
    apex_pad_poll_and_dispatch(now);
    apex_http_start_or_poll(now);

    char bind_lbl[48];
    apex_pad_format_combo(g_apex.menu_bind_mask, bind_lbl, sizeof(bind_lbl));
    apex_notify_boot_sequence_tick(now, bind_lbl, g_apex_telem.title_id, g_apex_telem.offsets_verified);

    if (trace) apex_crashlog_step("F1_BRIDGE_BEGIN", "");
    apex_bridge_begin_frame(width > 0 ? width : 1920u, height > 0 ? height : 1080u, dt);
    if (trace) apex_crashlog_step("F2_FEATURES_TICK", "");
    apex_features_tick(now, g_apex.menu_open ? 0u : apex_pad_get_held_mask());
    if (trace) apex_crashlog_step("F3_MENU_UI", "");
    apex_menu_render_frame(now);
    if (trace) apex_crashlog_step("F4_BRIDGE_END", (tiling == 1) ? "linear_fb" : "tiled_skip");
    // Only CPU-rasterize directly onto linear scanout buffers (tilingMode == 1)
    apex_bridge_end_frame((tiling == 1) ? surface_addr : NULL, pitch > 0 ? pitch : 1920u);
    if (trace) {
        apex_crashlog_step("F5_TICK_EXIT", "");
        g_trace_frames++;
    }
}

static int32_t hook_sceVideoOutRegisterBuffers(
    int32_t handle,
    int32_t startIndex,
    void* const* addresses,
    int32_t bufferNum,
    const void* attribute) {
#ifndef APEX_PS5
    int32_t rc = Detour_Stub(&g_det_reg_bufs, sce_vo_reg_bufs_t, handle, startIndex, addresses, bufferNum, attribute);
#else
    fn_vo_reg_t orig = g_vo_reg_target ? (fn_vo_reg_t)g_vo_reg_target : (fn_vo_reg_t)g_vo_reg_fn;
    int32_t rc = orig ? orig(handle, startIndex, addresses, bufferNum, attribute) : -1;
#endif
    apex_set_video_out_handle(handle);
    if (rc == 0 && addresses && bufferNum > 0) {
        int32_t tiling = 0;
        uint32_t w = 1920u, h = 1080u, pitch = 1920u;
        if (attribute) {
            // OrbisVideoOutBufferAttribute: [0]=pixelFormat, [1]=tilingMode, [2]=aspectRatio, [3]=width, [4]=height, [5]=pitchInPixel
            const uint32_t* a = (const uint32_t*)attribute;
            tiling = (int32_t)a[1];
            if (a[3] >= 640u && a[3] <= 3840u) w = a[3];
            if (a[4] >= 480u && a[4] <= 2160u) h = a[4];
            if (a[5] >= w    && a[5] <= 4096u) pitch = a[5];
            else pitch = w;
        }
        for (int32_t i = 0; i < bufferNum; ++i) {
            int32_t idx = startIndex + i;
            if (idx >= 0 && idx < 16) {
                g_surfaces[idx].addr   = addresses[i];
                g_surfaces[idx].width  = w;
                g_surfaces[idx].height = h;
                g_surfaces[idx].pitch  = pitch;
                g_surfaces[idx].tiling = tiling;
                g_surfaces[idx].valid  = (addresses[i] != NULL) ? 1 : 0;
            }
        }
        if (g_trace_regbufs < 2u) {
            char vmsg[96];
            snprintf(vmsg, sizeof(vmsg), "start=%d num=%d w=%u h=%u pitch=%u tiling=%d a0=0x%llX",
                     (int)startIndex, (int)bufferNum, (unsigned)w, (unsigned)h,
                     (unsigned)pitch, (int)tiling, (unsigned long long)(uintptr_t)addresses[0]);
            apex_crashlog_step("VO_REG_BUFS", vmsg);
            g_trace_regbufs++;
        }
    }
    return rc;
}

static int32_t hook_sceVideoOutSubmitFlip(
    int32_t handle,
    int32_t bufferIndex,
    int32_t flipMode,
    int64_t flipArg) {
    apex_set_video_out_handle(handle);
    uint64_t now_us = sceKernelGetProcessTime();
    uint64_t prev_us = g_real_flip_last_us;
    g_real_flip_last_us = now_us;
    g_real_flip_seq++;
    if (prev_us != 0 && now_us > prev_us) {
        uint64_t fdt = now_us - prev_us;
        if (fdt >= 2500ULL && fdt <= 500000ULL) {
            float inst = 1000000.0f / (float)fdt;
            if (inst > 240.0f) inst = 240.0f;
            g_real_flip_fps = g_real_flip_fps * 0.90f + inst * 0.10f;
        }
    }

    if (!g_vgui_hook_installed) {
        if (bufferIndex >= 0 && bufferIndex < 16 && g_surfaces[bufferIndex].valid) {
            render_tick_on_surface(
                g_surfaces[bufferIndex].addr,
                g_surfaces[bufferIndex].width,
                g_surfaces[bufferIndex].height,
                g_surfaces[bufferIndex].pitch,
                g_surfaces[bufferIndex].tiling);
        } else {
            render_tick_on_surface(NULL, 1920u, 1080u, 1920u, 0);
        }
    }
#ifndef APEX_PS5
    return Detour_Stub(&g_det_submit_flip, sce_vo_submit_flip_t, handle, bufferIndex, flipMode, flipArg);
#else
    fn_vo_flip_t orig = g_vo_flip_target ? (fn_vo_flip_t)g_vo_flip_target : (fn_vo_flip_t)g_vo_flip_fn;
    return orig ? orig(handle, bufferIndex, flipMode, flipArg) : -1;
#endif
}

float apex_get_real_fps(void) {
    if (g_real_flip_seq > 2ULL && g_real_flip_fps >= 1.0f && g_real_flip_fps <= 300.0f) {
        return g_real_flip_fps;
    }
    return 60.0f;
}

uint64_t apex_get_real_flip_seq(void) {
    return g_real_flip_seq;
}

static int is_supported_apex_title(const char* tid) {
    if (!tid || !tid[0]) return 0;
    static const char* kApexIds[] = {
        "CUSA12540", "CUSA12552", "CUSA12553", "CUSA12592", "CUSA12593", "CUSA20438"
    };
    for (size_t i = 0; i < sizeof(kApexIds) / sizeof(kApexIds[0]); ++i) {
        if (strcmp(tid, kApexIds[i]) == 0) return 1;
    }
    return 0;
}

#ifdef APEX_PS5
static void* resolve_vo_stub(void* stub) {
    uint8_t code[8];
    memset(code, 0, sizeof(code));
    if (!stub || !apex_safe_read(stub, code, sizeof(code))) return NULL;
    uintptr_t a = (uintptr_t)stub;
    if (code[0] == 0xFF && code[1] == 0x25) {
        int32_t disp = 0;
        memcpy(&disp, code + 2, sizeof(disp));
        uintptr_t slot = (uintptr_t)((int64_t)(a + 6) + (int64_t)disp);
        uintptr_t dst = 0;
        if (apex_safe_read((const void*)slot, &dst, sizeof(dst)) && apex_is_valid_ptr((const void*)dst)) {
            return (void*)dst;
        }
    }
    return NULL;
}
#endif

static int install_video_hooks(void) {
    if (g_video_hooks_installed) return 0;
    apex_crashlog_step("W8A_VIDEO_MOD_LOAD", "");
    int32_t vo = sceKernelLoadStartModule("libSceVideoOut.sprx", 0, NULL, 0, NULL, NULL);
    if (vo < 0) {
        char ebuf[32];
        snprintf(ebuf, sizeof(ebuf), "rc=0x%X", (unsigned)vo);
        apex_crashlog_step("VIDEO_MOD_FAIL", ebuf);
        return -1;
    }

    void* fn_reg  = NULL;
    void* fn_flip = NULL;
    sceKernelDlsym(vo, "sceVideoOutRegisterBuffers", &fn_reg);
    sceKernelDlsym(vo, "sceVideoOutSubmitFlip", &fn_flip);

#ifndef APEX_PS5
    if (fn_reg) {
        Detour_Construct(&g_det_reg_bufs, DetourMode_x64);
        Detour_DetourFunction(&g_det_reg_bufs, (uint64_t)(uintptr_t)fn_reg, (void*)hook_sceVideoOutRegisterBuffers);
    }
    if (fn_flip) {
        Detour_Construct(&g_det_submit_flip, DetourMode_x64);
        Detour_DetourFunction(&g_det_submit_flip, (uint64_t)(uintptr_t)fn_flip, (void*)hook_sceVideoOutSubmitFlip);
        g_video_hooks_installed = 1;
        apex_crashlog_step("VIDEO_HOOKS_OK", "");
        return 0;
    }
    apex_crashlog_step("VIDEO_DLSYM_FAIL", "");
    return -1;
#else
    typedef int32_t (*fn_vo_vq_t)(const void*, int32_t, ApexVirtualQueryInfo*, size_t);
    fn_vo_vq_t p_vq = NULL;
    int32_t km = sceKernelLoadStartModule("libkernel.sprx", 0, NULL, 0, NULL, NULL);
    if (km < 0) km = 0x2001;
    sceKernelDlsym(km, "sceKernelVirtualQuery", (void**)&p_vq);

    g_vo_reg_fn = fn_reg;
    g_vo_flip_fn = fn_flip;
    g_vo_reg_target  = resolve_vo_stub(fn_reg);
    g_vo_flip_target = resolve_vo_stub(fn_flip);

    OrbisKernelModule mods[64];
    size_t mcount = 0;
    if (p_vq && sceKernelGetModuleList(mods, 64, &mcount) == 0) {
        for (size_t i = 0; i < mcount; ++i) {
            OrbisKernelModuleInfo mi;
            memset(&mi, 0, sizeof(mi));
            mi.size = sizeof(mi);
            if (sceKernelGetModuleInfo(mods[i], &mi) != 0) continue;
            int is_eboot = (i == 0);
            for (uint32_t s = 0; s < mi.segmentCount && s < 4; ++s) {
                if ((uintptr_t)mi.segmentInfo[s].address == g_pending_base) is_eboot = 1;
            }
            if (!is_eboot) continue;
            for (uint32_t s = 0; s < mi.segmentCount && s < 4; ++s) {
                uintptr_t cur = (uintptr_t)mi.segmentInfo[s].address & ~0x7ULL;
                uintptr_t end = (uintptr_t)mi.segmentInfo[s].address + mi.segmentInfo[s].size;
                while (cur < end) {
                    ApexVirtualQueryInfo vq;
                    memset(&vq, 0, sizeof(vq));
                    if (p_vq((const void*)cur, 0, &vq, sizeof(vq)) != 0 || vq.end <= cur) {
                        cur = (cur + 0x4000ULL) & ~0x3FFFULL;
                        continue;
                    }
                    uintptr_t rend = (vq.end < end) ? vq.end : end;
                    if ((vq.protection & 1) != 0 && (vq.protection & 4) == 0) {
                        for (uintptr_t p = cur; p + 8 <= rend; p += 8) {
                            uintptr_t v = *(const uintptr_t*)p;
                            if (!g_vo_reg_slot && fn_reg && (v == (uintptr_t)fn_reg || v == (uintptr_t)g_vo_reg_target)) {
                                uintptr_t pg = p & ~0x3FFFULL;
                                if (sceKernelMprotect((const void*)pg, 0x4000, APX_PROT_RW) == 0 &&
                                    __sync_val_compare_and_swap((uintptr_t*)p, v, (uintptr_t)hook_sceVideoOutRegisterBuffers) == v) {
                                    g_vo_reg_slot = (uintptr_t*)p;
                                    g_vo_reg_orig = v;
                                }
                            } else if (!g_vo_flip_slot && fn_flip && (v == (uintptr_t)fn_flip || v == (uintptr_t)g_vo_flip_target)) {
                                uintptr_t pg = p & ~0x3FFFULL;
                                if (sceKernelMprotect((const void*)pg, 0x4000, APX_PROT_RW) == 0 &&
                                    __sync_val_compare_and_swap((uintptr_t*)p, v, (uintptr_t)hook_sceVideoOutSubmitFlip) == v) {
                                    g_vo_flip_slot = (uintptr_t*)p;
                                    g_vo_flip_orig = v;
                                }
                            }
                        }
                    }
                    cur = (rend + 7ULL) & ~7ULL;
                }
            }
            break;
        }
    }
    g_video_hooks_installed = 1;
    apex_crashlog_step("VIDEO_HOOKS_OK", g_vo_flip_slot ? "PS5 GOT hooked" : "VGUI primary only");
    return 0;
#endif
}

static void remove_video_hooks(void) {
    if (g_video_hooks_installed) {
#ifndef APEX_PS5
        Detour_RestoreFunction(&g_det_submit_flip);
        Detour_RestoreFunction(&g_det_reg_bufs);
        Detour_Destroy(&g_det_submit_flip);
        Detour_Destroy(&g_det_reg_bufs);
#else
        if (g_vo_flip_slot && g_vo_flip_orig) {
            uintptr_t pg = ((uintptr_t)g_vo_flip_slot) & ~0x3FFFULL;
            sceKernelMprotect((const void*)pg, 0x4000, APX_PROT_RW);
            __sync_val_compare_and_swap(g_vo_flip_slot, (uintptr_t)hook_sceVideoOutSubmitFlip, g_vo_flip_orig);
        }
        if (g_vo_reg_slot && g_vo_reg_orig) {
            uintptr_t pg = ((uintptr_t)g_vo_reg_slot) & ~0x3FFFULL;
            sceKernelMprotect((const void*)pg, 0x4000, APX_PROT_RW);
            __sync_val_compare_and_swap(g_vo_reg_slot, (uintptr_t)hook_sceVideoOutRegisterBuffers, g_vo_reg_orig);
        }
#endif
        g_video_hooks_installed = 0;
    }
}

static void* apex_worker_thread(void* arg) {
    (void)arg;
    apex_crashlog_step("W0_THREAD_ENTER", "sleeping 6s");
    sceKernelSleep(6);
    if (g_worker_stop) return NULL;

    apex_crashlog_step("W1_FEATURES_INIT", "");
    apex_features_init(g_pending_base);

    apex_crashlog_step("W2_CONFIG_LOAD", "");
    apex_config_boot_load();

    apex_crashlog_step("W3_PAD_INIT", "");
    apex_pad_init();
    apex_pad_install_hooks();

    apex_crashlog_step("W4_BRIDGE_SETUP", "");
    apex_bridge_setup();

    uint64_t now = sceKernelGetProcessTime();
    g_last_frame_us = now;
    apex_crashlog_step("W5_NOTIFY_START", g_apex_telem.title_id);
    apex_notify_boot_sequence_start(now, g_apex_telem.title_id);
    g_overlay_started = 1;

    char msg[160];
    snprintf(msg, sizeof(msg), "title=%s base=0x%llX off=%u",
             g_apex_telem.title_id, (unsigned long long)g_pending_base,
             (unsigned)g_apex_telem.offsets_verified);
    apex_crashlog_step("W6_WORKER_READY", msg);

    apex_crashlog_step("W7_VTABLE_HOOKS", "");
    apex_install_game_vtable_hooks();
    install_vgui_paint_hook(1);
    install_video_hooks();
    apex_crashlog_step("W9_WATCHDOG_ENTER", "");

    // Watchdog loop retries VGUI hook + drives notifications & fallback pad polling
    uint64_t prev_frames = g_apex_frame_count;
    uint32_t retry_ticks = 0;
    while (!g_worker_stop) {
        sceKernelUsleep(16000);
        if (!g_vgui_hook_installed && (++retry_ticks % 30u) == 0u) {
            install_vgui_paint_hook(retry_ticks <= 90u ? 1 : 0);
        }
        if (g_apex_frame_count == prev_frames) {
            uint64_t t = sceKernelGetProcessTime();
            char bind_lbl[48];
            apex_pad_format_combo(g_apex.menu_bind_mask, bind_lbl, sizeof(bind_lbl));
            apex_pad_poll_and_dispatch(t);
            apex_notify_boot_sequence_tick(t, bind_lbl, g_apex_telem.title_id, g_apex_telem.offsets_verified);
            apex_http_start_or_poll(t);
        } else {
            prev_frames = g_apex_frame_count;
        }
    }
    return NULL;
}

attr_public int32_t plugin_load(int32_t argc, const char* argv[]) {
    (void)argc;
    (void)argv;

    apex_crashlog_step("P0_PLUGIN_LOAD_ENTER", APEX_VERSION_STR);
    apex_crashlog_install();

    apex_crashlog_step("P1_PRE_PROC_INFO", "");
#ifndef APEX_PS5
    struct proc_info pi;
    for (size_t zi = 0; zi < sizeof(pi); ++zi) ((volatile uint8_t*)&pi)[zi] = 0;
    apex_crashlog_step("P1A_PI_ZEROED", "");
    int32_t pi_rc = sys_sdk_proc_info(&pi);
    apex_crashlog_step("P1B_SYS_SDK_RETURNED", "");
    pi.titleid[sizeof(pi.titleid) - 1] = '\0';
#else
    struct {
        uintptr_t base_address;
        char      titleid[16];
    } pi;
    memset(&pi, 0, sizeof(pi));
    snprintf(pi.titleid, sizeof(pi.titleid), "%s", "CUSA12552");
    {
        FILE* f = fopen("/app0/sce_sys/param.sfo", "rb");
        if (f) {
            uint8_t buf[4096];
            size_t n = fread(buf, 1, sizeof(buf), f);
            fclose(f);
            for (size_t k = 0; k + 9 <= n; ++k) {
                if (memcmp(buf + k, "CUSA", 4) == 0 &&
                    buf[k + 4] >= '0' && buf[k + 4] <= '9' &&
                    buf[k + 5] >= '0' && buf[k + 5] <= '9' &&
                    buf[k + 6] >= '0' && buf[k + 6] <= '9' &&
                    buf[k + 7] >= '0' && buf[k + 7] <= '9' &&
                    buf[k + 8] >= '0' && buf[k + 8] <= '9') {
                    memcpy(pi.titleid, buf + k, 9);
                    pi.titleid[9] = '\0';
                    break;
                }
            }
        }
    }
    int32_t pi_rc = -1;
    {
        OrbisKernelModule mods[64];
        size_t mcount = 0;
        if (sceKernelGetModuleList(mods, 64, &mcount) == 0 && mcount > 0) {
            for (size_t i = 0; i < mcount; ++i) {
                OrbisKernelModuleInfo mi;
                memset(&mi, 0, sizeof(mi));
                mi.size = sizeof(mi);
                if (sceKernelGetModuleInfo(mods[i], &mi) == 0 && mi.segmentCount > 0) {
                    if (strstr(mi.name, ".sprx") == NULL && strstr(mi.name, ".prx") == NULL) {
                        pi.base_address = (uintptr_t)mi.segmentInfo[0].address;
                        pi_rc = 0;
                        break;
                    }
                }
            }
            if (pi_rc != 0) {
                OrbisKernelModuleInfo mi;
                memset(&mi, 0, sizeof(mi));
                mi.size = sizeof(mi);
                if (sceKernelGetModuleInfo(mods[0], &mi) == 0 && mi.segmentCount > 0) {
                    pi.base_address = (uintptr_t)mi.segmentInfo[0].address;
                    pi_rc = 0;
                }
            }
        }
    }
    apex_crashlog_step("P1B_PS5_PROC_RESOLVED", pi.titleid);
#endif

    {
        char pmsg[96];
        snprintf(pmsg, sizeof(pmsg), "rc=%d title=%s base=0x%llX",
                 (int)pi_rc, pi.titleid, (unsigned long long)(uintptr_t)pi.base_address);
        apex_crashlog_step("P2_POST_PROC_INFO", pmsg);
    }

    if (pi_rc != 0 || !pi.base_address) {
        apex_crashlog_step("P2B_PROC_INFO_FAIL", "");
        return -1;
    }

    apex_crashlog_step("P3_TELEM_SETUP", "");
    memset(&g_apex_telem, 0, sizeof(g_apex_telem));
    snprintf(g_apex_telem.title_id, sizeof(g_apex_telem.title_id), "%s", pi.titleid);
    g_pending_base = (uintptr_t)pi.base_address;
    snprintf(g_pending_title, sizeof(g_pending_title), "%s", pi.titleid);
    apex_crashlog_set_target(g_pending_base, g_pending_title);

    if (!is_supported_apex_title(pi.titleid)) {
        apex_crashlog_step("P3B_NON_APEX_TITLE", pi.titleid);
    }

    g_worker_stop = 0;
    OrbisPthread thr = NULL;
    apex_crashlog_step("P4_PRE_PTHREAD_CREATE", "");
    int32_t t_rc = scePthreadCreate(&thr, NULL, apex_worker_thread, NULL, "GetSmackdApex");
    {
        char tmsg[64];
        snprintf(tmsg, sizeof(tmsg), "rc=0x%X thr=0x%llX",
                 (unsigned)t_rc, (unsigned long long)(uintptr_t)thr);
        apex_crashlog_step("P5_POST_PTHREAD_CREATE", tmsg);
    }
    if (t_rc == 0) {
        scePthreadDetach(thr);
        apex_crashlog_step("P6_POST_PTHREAD_DETACH", "");
    } else {
        apex_crashlog_step("P6B_WORKER_SPAWN_FAIL", "");
    }
    apex_crashlog_step("P7_RETURN_0", "");
    return 0;
}

attr_public int32_t plugin_unload(int32_t argc, const char* argv[]) {
    (void)argc;
    (void)argv;
    apex_crashlog_step("UNLOAD_ENTER", "");
    g_worker_stop = 1;
    remove_vgui_paint_hook();
    remove_video_hooks();
    apex_features_shutdown();
    apex_bridge_shutdown();
    apex_pad_shutdown();
    apex_crashlog_uninstall();
    g_overlay_started = 0;
    return 0;
}

attr_public int32_t module_start(size_t argc, const void* args) {
    (void)argc;
    (void)args;
    apex_crashlog_reset();
    apex_crashlog_step("M0_MODULE_START", APEX_VERSION_STR);
#ifdef APEX_PS5
    if (__sync_bool_compare_and_swap(&g_ps5_started, 0, 1)) {
        return plugin_load(0, NULL);
    }
#endif
    return 0;
}

attr_public int32_t module_stop(size_t argc, const void* args) {
    (void)argc;
    (void)args;
    return 0;
}
