// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/plugin_entry.c
// C11 / plugin_entry.c / PS4 Orbis PRX / #GetSmackd Apex Legends

#include "apex_state.h"
#include "apex_offsets.h"
#include "apex_notify.h"
#include "apex_pad_input.h"
#include "apex_render_bridge.h"
#include "apex_features.h"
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
attr_public uint32_t    g_pluginVersion = 0x01000000u;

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

void apex_menu_render_frame(uint64_t now_us);

typedef int32_t (*sce_vo_reg_bufs_t)(int32_t handle, int32_t startIndex, void* const* addresses, int32_t bufferNum, const void* attribute);
typedef int32_t (*sce_vo_submit_flip_t)(int32_t handle, int32_t bufferIndex, int32_t flipMode, int64_t flipArg);

static void write_boot_log(const char* line) {
    sceKernelMkdir(GOLDHEN_PATH, 0777);
    sceKernelMkdir(APEX_DATA_DIR, 0777);
    int fd = sceKernelOpen(APEX_DATA_DIR "/boot.log", 0x0001 | 0x0200 | 0x0008, 0666);
    if (fd < 0) return;
    if (line) {
        sceKernelWrite(fd, line, strlen(line));
        sceKernelWrite(fd, "\n", 1);
    }
    sceKernelClose(fd);
}

static void render_tick_on_surface(void* surface_addr, uint32_t width, uint32_t height, uint32_t pitch, int32_t tiling) {
    if (!g_overlay_started) return;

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
    // Only CPU-rasterize directly onto linear scanout buffers (tilingMode == 1)
    apex_bridge_end_frame((tiling == 1) ? surface_addr : NULL, pitch > 0 ? pitch : 1920u);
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
    int32_t vo = sceKernelLoadStartModule("libSceVideoOut.sprx", 0, NULL, 0, NULL, NULL);
    if (vo < 0) {
        write_boot_log("VIDEO_MOD_FAIL");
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
        write_boot_log("VIDEO_HOOKS_OK");
        return 0;
    }
    write_boot_log("VIDEO_DLSYM_FAIL");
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
    write_boot_log("WORKER_SLEEP_6S");
    sceKernelSleep(6);
    if (g_worker_stop) return NULL;

    write_boot_log("WORKER_INIT_START");
    apex_features_init(g_pending_base);

    if (apex_config_load(-1) != 0) {
        apex_config_write_defaults(&g_apex);
        apex_config_apply_colors();
    }
    apex_config_load_loot_blob();
    apex_pad_init();
    apex_bridge_setup();

    uint64_t now = sceKernelGetProcessTime();
    g_last_frame_us = now;
    apex_notify_boot_sequence_start(now, g_apex_telem.title_id);
    g_overlay_started = 1;

    // Immediate initial notification + staged loop fallback if VideoOut hooks are idle
    char msg[160];
    snprintf(msg, sizeof(msg), "WORKER_READY title=%s base=0x%llX off=%u",
             g_apex_telem.title_id, (unsigned long long)g_pending_base,
             (unsigned)g_apex_telem.offsets_verified);
    write_boot_log(msg);

    apex_install_game_vtable_hooks();
    install_video_hooks();

    // Watchdog loop drives notifications & pad polling if flip hook isn't invoked by title
    uint64_t prev_frames = g_apex_frame_count;
    while (!g_worker_stop) {
        sceKernelUsleep(16000);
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

    write_boot_log("PLUGIN_LOAD_ENTER");

    struct proc_info pi;
    memset(&pi, 0, sizeof(pi));
    if (sys_sdk_proc_info(&pi) != 0 || !pi.base_address) {
        write_boot_log("PROC_INFO_FAIL");
        return -1;
    }

    memset(&g_apex_telem, 0, sizeof(g_apex_telem));
    snprintf(g_apex_telem.title_id, sizeof(g_apex_telem.title_id), "%s", pi.titleid);
    g_pending_base = (uintptr_t)pi.base_address;
    snprintf(g_pending_title, sizeof(g_pending_title), "%s", pi.titleid);

    if (!is_supported_apex_title(pi.titleid)) {
        write_boot_log("NON_APEX_TITLE_ATTACHED");
    }

    g_worker_stop = 0;
    OrbisPthread thr;
    if (scePthreadCreate(&thr, NULL, apex_worker_thread, NULL, "GetSmackdApex") == 0) {
        scePthreadDetach(thr);
        write_boot_log("WORKER_SPAWNED");
    } else {
        write_boot_log("WORKER_SPAWN_FAIL");
    }
    return 0;
}

attr_public int32_t plugin_unload(int32_t argc, const char* argv[]) {
    (void)argc;
    (void)argv;
    g_worker_stop = 1;
    remove_video_hooks();
    apex_features_shutdown();
    if (g_overlay_started) {
        apex_config_save(g_apex.active_profile);
    }
    apex_bridge_shutdown();
    apex_pad_shutdown();
    g_overlay_started = 0;
    return 0;
}

attr_module_hidden int32_t module_start(int64_t argc, const void* args) {
    (void)argc;
    (void)args;
    return 0;
}

attr_module_hidden int32_t module_stop(int64_t argc, const void* args) {
    (void)argc;
    (void)args;
    return 0;
}
