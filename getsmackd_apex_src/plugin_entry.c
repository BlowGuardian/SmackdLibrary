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
#include <Detour.h>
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
static Detour           g_det_reg_bufs;
static Detour           g_det_submit_flip;
static int              g_video_hooks_installed = 0;
static uint64_t         g_last_frame_us         = 0;
static volatile int     g_overlay_started       = 0;
static volatile int     g_worker_stop           = 0;
static uintptr_t        g_pending_base          = 0;
static char             g_pending_title[16];
static uint32_t         g_trace_frames          = 0;
static uint32_t         g_trace_regbufs         = 0;

typedef void (*fn_vgui_paint_t)(void* this_ptr, int32_t mode, uintptr_t a2, uintptr_t a3);
typedef void (*fn_vgui_get_screen_t)(void* surf, int32_t* out_w, int32_t* out_h);
typedef uint64_t (*fn_vgui_get_font_t)(void* surf);

static uintptr_t*      g_vgui_paint_slot       = NULL;
static uintptr_t       g_vgui_paint_orig_addr  = 0;
static int             g_vgui_hook_installed   = 0;
static volatile int    g_vgui_in_paint         = 0;
static uint32_t        g_vgui_trace_frames     = 0;
static volatile int    g_vgui_caller_logged    = 0;
static int             g_vgui_menu_stats_logged = 0;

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

    apex_pad_poll_and_dispatch(now);
    apex_http_start_or_poll(now);

    char bind_lbl[48];
    apex_pad_format_combo(g_apex.menu_bind_mask, bind_lbl, sizeof(bind_lbl));
    apex_notify_boot_sequence_tick(now, bind_lbl, g_apex_telem.title_id, g_apex_telem.offsets_verified);

    apex_bridge_begin_frame(width > 0 ? width : 1920u, height > 0 ? height : 1080u, dt);
    apex_features_tick(now, apex_pad_get_held_mask());
    apex_menu_render_frame(now);
    apex_bridge_end_frame_vgui(g_pending_base, surf, default_font);

    if (trace) {
        apex_crashlog_step("VGUI_FRAME_EXIT", "");
        g_vgui_trace_frames++;
    }
}

static void hook_engine_vgui_paint(void* this_ptr, int32_t mode, uintptr_t a2, uintptr_t a3) {
    fn_vgui_paint_t orig = (fn_vgui_paint_t)(uintptr_t)g_vgui_paint_orig_addr;
    if (orig) {
        orig(this_ptr, mode, a2, a3);
    }

    if (!g_overlay_started || g_worker_stop || !g_pending_base) return;

    uintptr_t ret_addr = (uintptr_t)__builtin_return_address(0);
    int match = (ret_addr == g_pending_base + APX_RVA_VGUI_PAINT_RET_ADDR);
    if (__sync_lock_test_and_set(&g_vgui_caller_logged, 1) == 0) {
        char cmsg[80];
        snprintf(cmsg, sizeof(cmsg), "ret=0x%llX rva=0x%llX match=%d mode=%d",
                 (unsigned long long)ret_addr,
                 (unsigned long long)(ret_addr >= g_pending_base ? (ret_addr - g_pending_base) : 0ULL),
                 match, (int)mode);
        apex_crashlog_step("VGUI_CALL_FIRST", cmsg);
    }
    if (!match) return;

    if (__sync_lock_test_and_set(&g_vgui_in_paint, 1) != 0) return;

    void* surf = NULL;
    if (apex_safe_read((const void*)(g_pending_base + APX_RVA_VGUI_SURFACE_PTR), &surf, sizeof(surf)) &&
        apex_is_valid_ptr(surf)) {
        int32_t saved_x = 0, saved_y = 0, saved_clip = 0;
        float   saved_a = 1.0f;
        uint8_t* sp = (uint8_t*)surf;
        apex_safe_read(sp + 0x10u, &saved_x, sizeof(saved_x));
        apex_safe_read(sp + 0x14u, &saved_y, sizeof(saved_y));
        apex_safe_read(sp + 0x18u, &saved_a, sizeof(saved_a));
        apex_safe_read(sp + 0xF0u, &saved_clip, sizeof(saved_clip));

        int32_t zero = 0;
        float   one  = 1.0f;
        apex_safe_write_rw(sp + 0x10u, &zero, sizeof(zero));
        apex_safe_write_rw(sp + 0x14u, &zero, sizeof(zero));
        apex_safe_write_rw(sp + 0x18u, &one,  sizeof(one));
        apex_safe_write_rw(sp + 0xF0u, &zero, sizeof(zero));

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

        render_tick_on_vgui(surf, (uint32_t)sw, (uint32_t)sh, def_font);

        if (g_vgui_trace_frames == 1u || (!g_vgui_menu_stats_logged && g_apex.menu_open != 0)) {
            uint32_t rects = 0, texts = 0, apis = 0;
            apex_bridge_get_vgui_stats(&rects, &texts, &apis);
            char smsg[96];
            snprintf(smsg, sizeof(smsg), "rects=%u texts=%u apis=0x%X clip=%d menu=%d",
                     (unsigned)rects, (unsigned)texts, (unsigned)apis,
                     (int)saved_clip, (int)g_apex.menu_open);
            apex_crashlog_step("VGUI_DRAW_STATS", smsg);
            if (g_apex.menu_open != 0) g_vgui_menu_stats_logged = 1;
        }

        apex_safe_write_rw(sp + 0x10u, &saved_x, sizeof(saved_x));
        apex_safe_write_rw(sp + 0x14u, &saved_y, sizeof(saved_y));
        apex_safe_write_rw(sp + 0x18u, &saved_a, sizeof(saved_a));
        apex_safe_write_rw(sp + 0xF0u, &saved_clip, sizeof(saved_clip));
    }

    __sync_lock_release(&g_vgui_in_paint);
}

static int install_vgui_paint_hook(int log_probe) {
    if (g_vgui_hook_installed) return 0;
    if (!g_pending_base) return -1;

    uintptr_t slot_addr = g_pending_base + APX_RVA_VGUI_PAINT_SLOT;
    uintptr_t expected  = g_pending_base + APX_RVA_VGUI_PAINT_EXPECTED;
    uintptr_t cur_fn    = 0;
    uintptr_t cvar_ptr  = 0;
    void*     surf_ptr  = NULL;

    int ok_slot = apex_safe_read((const void*)slot_addr, &cur_fn, sizeof(cur_fn));
    int ok_cvar = apex_safe_read((const void*)(g_pending_base + APX_RVA_VGUI_CVAR_CHECK_PTR), &cvar_ptr, sizeof(cvar_ptr));
    int ok_surf = apex_safe_read((const void*)(g_pending_base + APX_RVA_VGUI_SURFACE_PTR), &surf_ptr, sizeof(surf_ptr));

    if (log_probe) {
        char pbuf[160];
        snprintf(pbuf, sizeof(pbuf), "slot=0x%llX(ok=%d) exp=0x%llX cvar=0x%llX(ok=%d) surf=0x%llX(ok=%d)",
                 (unsigned long long)cur_fn, ok_slot,
                 (unsigned long long)expected,
                 (unsigned long long)cvar_ptr, ok_cvar,
                 (unsigned long long)(uintptr_t)surf_ptr, ok_surf);
        apex_crashlog_step("VGUI_PROBE", pbuf);
    }

    if (!ok_slot || cur_fn != expected || !ok_surf || !apex_is_valid_ptr(surf_ptr)) {
        return -1;
    }

    uintptr_t page = slot_addr & ~(uintptr_t)0x3FFFull;
    if (sceKernelMprotect((const void*)page, 0x4000, 7) != 0) {
        apex_crashlog_step("VGUI_MPROTECT_FAIL", "");
        return -1;
    }

    uintptr_t* slot = (uintptr_t*)slot_addr;
    uintptr_t prev = __sync_val_compare_and_swap(slot, expected, (uintptr_t)hook_engine_vgui_paint);
    if (prev != expected) {
        apex_crashlog_step("VGUI_CAS_FAIL", "");
        return -1;
    }

    g_vgui_paint_slot      = slot;
    g_vgui_paint_orig_addr = expected;
    g_vgui_hook_installed  = 1;
    apex_crashlog_step("VGUI_HOOK_OK", "EngineVGui::Paint hooked");
    return 0;
}

static void remove_vgui_paint_hook(void) {
    if (g_vgui_hook_installed && g_vgui_paint_slot) {
        uintptr_t page = ((uintptr_t)g_vgui_paint_slot) & ~(uintptr_t)0x3FFFull;
        sceKernelMprotect((const void*)page, 0x4000, 7);
        __sync_val_compare_and_swap(g_vgui_paint_slot, (uintptr_t)hook_engine_vgui_paint, g_vgui_paint_orig_addr);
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

    apex_pad_poll_and_dispatch(now);
    apex_http_start_or_poll(now);

    char bind_lbl[48];
    apex_pad_format_combo(g_apex.menu_bind_mask, bind_lbl, sizeof(bind_lbl));
    apex_notify_boot_sequence_tick(now, bind_lbl, g_apex_telem.title_id, g_apex_telem.offsets_verified);

    if (trace) apex_crashlog_step("F1_BRIDGE_BEGIN", "");
    apex_bridge_begin_frame(width > 0 ? width : 1920u, height > 0 ? height : 1080u, dt);
    if (trace) apex_crashlog_step("F2_FEATURES_TICK", "");
    apex_features_tick(now, apex_pad_get_held_mask());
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
    int32_t rc = Detour_Stub(&g_det_reg_bufs, sce_vo_reg_bufs_t, handle, startIndex, addresses, bufferNum, attribute);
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
    return Detour_Stub(&g_det_submit_flip, sce_vo_submit_flip_t, handle, bufferIndex, flipMode, flipArg);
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
}

static void remove_video_hooks(void) {
    if (g_video_hooks_installed) {
        Detour_RestoreFunction(&g_det_submit_flip);
        Detour_RestoreFunction(&g_det_reg_bufs);
        Detour_Destroy(&g_det_submit_flip);
        Detour_Destroy(&g_det_reg_bufs);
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
    if (apex_config_load(-1) != 0) {
        apex_config_write_defaults(&g_apex);
        apex_config_apply_colors();
    }
    apex_config_load_loot_blob();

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
    struct proc_info pi;
    for (size_t zi = 0; zi < sizeof(pi); ++zi) ((volatile uint8_t*)&pi)[zi] = 0;
    apex_crashlog_step("P1A_PI_ZEROED", "");
    int32_t pi_rc = sys_sdk_proc_info(&pi);
    apex_crashlog_step("P1B_SYS_SDK_RETURNED", "");
    pi.titleid[sizeof(pi.titleid) - 1] = '\0';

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
    if (g_overlay_started) {
        apex_config_save(g_apex.active_profile);
    }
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
    return 0;
}

attr_public int32_t module_stop(size_t argc, const void* args) {
    (void)argc;
    (void)args;
    return 0;
}
