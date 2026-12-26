// smackdfpsunlock/src/main.cpp
// Universal GoldHEN plugin ([default] in plugins.ini): hooks libSceVideoOut in every PS4 game
// so 30fps caps (sceVideoOutSetFlipRate) and VSync locks (sceVideoOutSubmitFlip) run unlocked.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <GoldHEN/Common.h>
#include <GoldHEN/Detour.h>
#include <orbis/libkernel.h>

#define attr_public __attribute__((visibility("default")))

attr_public const char *g_pluginName    = "Smackd FPS Unlocker";
attr_public const char *g_pluginDesc    = "Unlocks 30fps and VSync frame caps on all PS4 games (Smackd Mod Loader)";
attr_public const char *g_pluginAuth    = "Smackd";
attr_public uint32_t g_pluginVersion    = 0x00000100;

#define LOG_PATH     "/data/SmackdModLoader/fps_unlocker.log"
#define MODE_PATH    "/data/SmackdModLoader/fps_vsync.txt"
#define ENABLED_PATH "/data/SmackdModLoader/fps_enabled.txt"

#define ORBIS_O_RDONLY 0x0000
#define ORBIS_O_WRONLY 0x0001
#define ORBIS_O_APPEND 0x0008
#define ORBIS_O_CREAT  0x0200

typedef int32_t (*set_flip_rate_t)(int32_t handle, int32_t rate);
typedef int32_t (*submit_flip_t)(int32_t handle, int32_t index, int32_t flipMode, int64_t flipArg);

static Detour g_det_fliprate;
static Detour g_det_submit;
static set_flip_rate_t g_orig_set_flip_rate = NULL;
static submit_flip_t   g_orig_submit_flip   = NULL;

static volatile int g_hooked_fliprate = 0;
static volatile int g_hooked_submit   = 0;
static volatile int g_hsync_unlock    = 1;   // 1 = also unlock VSYNC -> HSYNC (>60fps); 0 = SetFlipRate(0) only
static volatile int g_stop_worker     = 0;

static void log_line(const char *msg)
{
    int fd = sceKernelOpen(LOG_PATH, ORBIS_O_WRONLY | ORBIS_O_APPEND | ORBIS_O_CREAT, 0666);
    if (fd < 0)
        return;
    sceKernelWrite(fd, msg, strlen(msg));
    sceKernelWrite(fd, "\n", 1);
    sceKernelClose(fd);
}

static void send_notification(const char *msg)
{
    OrbisNotificationRequest req;
    memset(&req, 0, sizeof(req));
    req.type            = NotificationRequest;
    req.targetId        = -1;
    req.useIconImageUri = 1;
    strncpy(req.iconUri, "cxml://psnotification/tex_icon_system", sizeof(req.iconUri) - 1);
    strncpy(req.message, msg, sizeof(req.message) - 1);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

static int is_enabled_flag(void)
{
    int fd = sceKernelOpen(ENABLED_PATH, ORBIS_O_RDONLY, 0);
    if (fd < 0)
        return 1; // manual [default] install without Mod Loader flag stays active
    char buf[16];
    int64_t n = (int64_t)sceKernelRead(fd, buf, sizeof(buf) - 1);
    sceKernelClose(fd);
    if (n <= 0)
        return 1;
    buf[(size_t)n] = '\0';
    for (int i = 0; i < (int)n; ++i) {
        if (buf[i] == ' ' || buf[i] == '\t' || buf[i] == '\r' || buf[i] == '\n')
            continue;
        return buf[i] != '0';
    }
    return 1;
}

static void load_mode_config(void)
{
    int fd = sceKernelOpen(MODE_PATH, ORBIS_O_RDONLY, 0);
    if (fd < 0)
        return;
    char buf[32];
    int64_t n = (int64_t)sceKernelRead(fd, buf, sizeof(buf) - 1);
    sceKernelClose(fd);
    if (n > 0) {
        buf[(size_t)n] = '\0';
        if (buf[0] == '0')
            g_hsync_unlock = 0;
        else if (buf[0] == '1')
            g_hsync_unlock = 1;
    }
}

static int32_t hook_SetFlipRate(int32_t handle, int32_t rate)
{
    (void)rate;
    // Always force rate = 0 (60Hz+ flip interval) so 30fps / 20fps caps are unlocked.
    if (g_orig_set_flip_rate)
        return g_orig_set_flip_rate(handle, 0);
    return 0;
}

static int32_t hook_SubmitFlip(int32_t handle, int32_t index, int32_t flipMode, int64_t flipArg)
{
    if (g_hsync_unlock && flipMode == 1) // ORBIS_VIDEO_OUT_FLIP_VSYNC -> ORBIS_VIDEO_OUT_FLIP_HSYNC
        flipMode = 2;
    if (g_orig_submit_flip)
        return g_orig_submit_flip(handle, index, flipMode, flipArg);
    return -1;
}

// Follow an initial `jmp rel32` (E9 xx xx xx xx) wrapper if libSceVideoOut uses a PLT stub,
// and refuse short relative branches inside the first 16 bytes that GoldHEN Detour cannot relocate safely.
static void *resolve_detour_target(void *fn, const char *sym)
{
    if (!fn)
        return NULL;
    uint8_t *p = (uint8_t *)fn;
    for (int hop = 0; hop < 3; ++hop) {
        if (p[0] == 0xE9) {
            int32_t rel = 0;
            memcpy(&rel, p + 1, 4);
            p = p + 5 + rel;
            continue;
        }
        break;
    }
    // Check for E8/E9/EB (short relative call/jmp) within the first 14 bytes overwritten by detour.
    for (int i = 0; i < 6; ++i) {
        if (p[i] == 0xE9 || p[i] == 0xE8 || p[i] == 0xEB) {
            char msg[128];
            snprintf(msg, sizeof(msg), "%s: skipped unsafe stub (%02X at +%d)", sym, p[i], i);
            log_line(msg);
            return NULL;
        }
    }
    return (void *)p;
}

static void *find_videoout_sym(const char *sym)
{
    static int logged_mods = 0;
    OrbisKernelModule mods[256];
    size_t count = 0;
    if (sceKernelGetModuleList(mods, 256, &count) == 0) {
        if (!logged_mods) {
            logged_mods = 1;
            char mb[96];
            snprintf(mb, sizeof(mb), "module_list count=%zu", count);
            log_line(mb);
        }
        for (size_t i = 0; i < count && i < 256; ++i) {
            void *addr = NULL;
            if (sceKernelDlsym(mods[i], sym, &addr) == 0 && addr != NULL)
                return addr;
        }
    }
    static OrbisKernelModule vo_mod = -1;
    if (vo_mod < 0) {
        vo_mod = sceKernelLoadStartModule("libSceVideoOut.sprx", 0, NULL, 0, NULL, NULL);
        char lb[96];
        snprintf(lb, sizeof(lb), "LoadStartModule(libSceVideoOut.sprx) = 0x%X", (unsigned)vo_mod);
        log_line(lb);
    }
    if (vo_mod >= 0) {
        void *addr = NULL;
        if (sceKernelDlsym(vo_mod, sym, &addr) == 0 && addr != NULL)
            return addr;
    }
    return NULL;
}

static int try_install_hooks(void)
{
    static int logged_bytes = 0;
    if (!g_hooked_fliprate) {
        void *raw = find_videoout_sym("sceVideoOutSetFlipRate");
        if (raw && !logged_bytes) {
            const uint8_t *b = (const uint8_t *)raw;
            char hb[128];
            snprintf(hb, sizeof(hb), "SetFlipRate@%p: %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
                     raw, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
            log_line(hb);
        }
        void *tgt = resolve_detour_target(raw, "sceVideoOutSetFlipRate");
        if (tgt) {
            Detour_Construct(&g_det_fliprate, DetourMode_x64);
            g_orig_set_flip_rate = (set_flip_rate_t)Detour_DetourFunction(
                &g_det_fliprate, (uint64_t)tgt, (void *)&hook_SetFlipRate);
            if (g_orig_set_flip_rate) {
                g_hooked_fliprate = 1;
                char msg[96];
                snprintf(msg, sizeof(msg), "hooked sceVideoOutSetFlipRate at %p", tgt);
                log_line(msg);
            }
        }
    }
    if (!g_hooked_submit) {
        void *raw = find_videoout_sym("sceVideoOutSubmitFlip");
        if (raw && !logged_bytes) {
            const uint8_t *b = (const uint8_t *)raw;
            char hb[128];
            snprintf(hb, sizeof(hb), "SubmitFlip@%p: %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
                     raw, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
            log_line(hb);
        }
        logged_bytes = 1;
        void *tgt = resolve_detour_target(raw, "sceVideoOutSubmitFlip");
        if (tgt) {
            Detour_Construct(&g_det_submit, DetourMode_x64);
            g_orig_submit_flip = (submit_flip_t)Detour_DetourFunction(
                &g_det_submit, (uint64_t)tgt, (void *)&hook_SubmitFlip);
            if (g_orig_submit_flip) {
                g_hooked_submit = 1;
                char msg[96];
                snprintf(msg, sizeof(msg), "hooked sceVideoOutSubmitFlip at %p", tgt);
                log_line(msg);
            }
        }
    }
    return g_hooked_fliprate || g_hooked_submit;
}

static void *worker(void *arg)
{
    (void)arg;
    for (int i = 0; i < 60 && !g_stop_worker && (!g_hooked_fliprate || !g_hooked_submit); ++i) {
        try_install_hooks();
        if (g_hooked_fliprate && g_hooked_submit)
            break;
        sceKernelUsleep(100000); // 100 ms
    }
    if (g_hooked_fliprate || g_hooked_submit) {
        sceKernelSleep(5);
        send_notification("Smackd FPS Unlocker Active (All Games)");
    }
    return NULL;
}

extern "C" {

int module_start(size_t argc, const void *argp)
{
    (void)argc;
    (void)argp;

    struct proc_info pinfo;
    memset(&pinfo, 0, sizeof(pinfo));
    if (sys_sdk_proc_info(&pinfo) == 0 && strcmp(pinfo.titleid, "SMKD00003") == 0)
        return 0; // Keep Smackd Mod Loader UI at clean 60Hz VSync

    if (!is_enabled_flag())
        return 0; // Explicitly turned OFF in Smackd Mod Loader

    load_mode_config();
    char hdr[128];
    snprintf(hdr, sizeof(hdr), "module_start title=%s hsync=%d",
             pinfo.titleid[0] ? pinfo.titleid : "?", g_hsync_unlock);
    log_line(hdr);

    // Arm hooks immediately before the title creates its VideoOut buffers if libSceVideoOut is loaded.
    try_install_hooks();

    OrbisPthread thr;
    if (scePthreadCreate(&thr, NULL, worker, NULL, "smackdfpsunlock") == 0)
        scePthreadDetach(thr);

    return 0;
}

int module_stop(size_t argc, const void *argp)
{
    (void)argc;
    (void)argp;
    g_stop_worker = 1;
    return 0;
}

attr_public int plugin_load(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    return 0;
}

attr_public int plugin_unload(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    return 0;
}

}
