// WE DO IT BETTER/engine.c
// #GetSmackd 2.0 (WeDoItBetterFN Reconstructed Source - Verified CUSA07022 v05.31 + CUSA07669/CUSA07822 Guard)
// Full feature parity: Memory/Silent Aim, Magic Bullet, Bullet TP, 2D/3D/Corner/Full Box ESP,
// 16-Bone Follow-Rig Skeletons, Open Radar, Crosshair (+Nazi), Vehicle Fly, Speedhack, NoRecoil/NoSpread,
// NoCamShake, RapidFire, InstantReload, FastPickaxe/MeleeReach, AutoNearbyChests, ChestExploit, Pilgrim.
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <orbis/libkernel.h>
#include <orbis/UserService.h>
#include <orbis/_types/pad.h>
#include "plugin_common.h"
#include "bridge.h"

attr_public const char *g_pluginName    = "GetSmackd2";
attr_public const char *g_pluginDesc    = "#GetSmackd 2.0 (Fortnite PS4)";
attr_public const char *g_pluginAuth    = "#GetSmackd";
attr_public uint32_t    g_pluginVersion = 0x00020000;

#define BUILD_VER   "2.1"
#define BUILD_TAG   "GETSMACKD-2.1 (CUSA07022 v05.31 Reconstructed + CrashLogs + CrispPill + RoundFOV)"
#define BASE_DIR    "/data/GoldHEN/GetSmackd2"
#define LOG_FILE    "/data/GoldHEN/GetSmackd2/log.txt"
#define CRASH_FILE  "/data/GoldHEN/GetSmackd2/crash.txt"
#define BOOT_FILE   "/data/GoldHEN/GetSmackd2/boot.txt"
#define CFG_FILE    "/data/GoldHEN/GetSmackd2/config.cfg"
#define START_DELAY_MS 22000ULL
#define PAD_POLL_MS    16u

// ---- Verified CUSA07022 v05.31 Addresses ----
#define A_PROCESSEVENT       0x00f925a0ULL
#define A_GENGINE_A          0x15cc5de8ULL
#define A_GENGINE_B          0x15cf7ed0ULL
#define A_GOBJECTS           0x15c66640ULL
#define A_NAMEPOOL           0x15c16040ULL
#define A_CLS_CONTAINER      0x12b7c260ULL
#define A_CLS_FORTENGINE     0x12f3fb00ULL
#define A_CLS_GAMEINSTANCE   0x12f542e0ULL
#define A_CLS_PROJECTILE     0x135d1798ULL
#define A_CLS_RANGEDWPN      0x13859d08ULL
#define A_CLS_INTERACTION    0x12c67568ULL
#define A_CLS_PICKUP         0x13124168ULL
#define A_CLS_MELEEDEFS      0x135711e8ULL
#define A_FN_GETPAWN         0x118e81f0ULL
#define A_FN_GETLOC          0x117af4f0ULL
#define A_FN_SETLOC          0x117b0058ULL
#define A_FN_TELEPORT        0x117b1328ULL
#define A_FN_GETVEHICLE      0x13777a18ULL
#define A_FN_INTERACT        0x12c641b8ULL
#define A_FN_ISKEYDOWN       0x11ab67b8ULL
#define A_FN_FOV             0x11ab3250ULL
#define A_FN_STOPSHAKES      0x11aaa840ULL
#define A_FN_STARTSHAKE1     0x11ab0f30ULL
#define A_FN_STARTSHAKE2     0x11ab10f8ULL
#define A_FN_CURWPN          0x1373f3f0ULL
#define A_FN_SETRELOAD       0x13836e08ULL
#define A_FN_HASINSTRELOAD   0x13636680ULL
#define A_FN_MUZZLELOC       0x13828460ULL
#define A_FN_PROJSPEED       0x13829618ULL
#define A_FN_ISPROJWPN       0x1382f7c0ULL
#define A_FN_LWPTARGET       0x13852228ULL
#define A_FN_CLEARLWP        0x13848d08ULL
#define A_FN_HOMINGTGT       0x13851f88ULL
#define A_FN_CLEARHOMING     0x13848c28ULL
#define A_FN_FORCEREVIVE     0x137b1bf8ULL
#define A_FN_PILGRIM_TIMED   0x155156b8ULL
#define A_FN_PILGRIM_OD      0x155729b8ULL

// ---- UE Struct Offsets (CUSA07022 v05.31) ----
#define OBJ_CLASS            0x10
#define OBJ_NAME             0x18
#define OBJ_OUTER            0x20
#define ACTOR_ROOT           0x1b0
#define ACTOR_MESH           0x2e8
#define ACTOR_OWNER          0x158
#define ACTOR_INSTIGATOR     0x198
#define ACTOR_TIMEDILATION   0x68
#define CHAR_MOVEMENT        0x2f0
#define CMC_MAXWALK          0x278
#define SCENE_REL_LOC        0x138
#define SCENE_REL_ROT        0x150
#define CTRL_ROT             0x2e0
#define PC_CHEATMANAGER      0x3d0
#define GI_LOCALPLAYERS      0x38
#define LP_CONTROLLER        0x30
#define HUD_CANVAS           0x2b8
#define HUD_RENDER_SLOT      0x788
#define PAWN_HEALTHSET       0x1488
#define PS_CURHEALTH         0xd6c
#define PS_MAXHEALTH         0xd70
#define PS_CURSHIELD         0xd74
#define PS_MAXSHIELD         0xd78
#define HS_HEALTH            0x48
#define HS_MAXHEALTH         0x70
#define HS_SHIELD            0x98
#define HS_CURSHIELD         0xc0
#define ATTR_CUR             0x0c

// ---- Runtime & Feature State (Defaults matching WeDoItBetter) ----
static uint64_t g_base = 0;
static Detour   g_det_pe;
static void    *g_pe_stub = 0;
typedef void (*pe_fn_t)(void *, void *, void *);
typedef void (*hud_render_t)(void *);
typedef void (*gvp_t)(void *, double *, double *);

static volatile int g_hooked = 0, g_rendering = 0, g_busy = 0;
static volatile uint64_t g_gt = 0;
static uint64_t g_eng = 0, g_pc = 0;
typedef struct { uint64_t vt, slot, orig; } HudPatch;
static HudPatch g_hpat[8];
static uint64_t g_hud_cls = 0, g_ps_cls = 0, g_veh_cls = 0, g_actor_cls = 0, g_interact = 0;
static uint64_t g_cfn_text = 0, g_cfn_line = 0, g_cfn_project = 0, g_font = 0, g_esp_cv = 0;
static int g_super_off = 0x40;
static int g_ingame = 0, g_live_fps = 0;
static uint32_t g_chests_opened = 0, g_clover_rewards = 0;
static uint64_t g_world_cur = 0;

// ---- Signal-Free Flight Recorder & Crash Snapshot ----
enum { PH_IDLE=0, PH_TICK, PH_PLR, PH_WORLD, PH_AIM, PH_MODS, PH_HUD, PH_UI, PH_MENU, PH_PAD, PH_STUB };
static const char *const PH_NAMES[11] = { "IDLE", "TICK", "PLR", "WORLD", "AIM", "MODS", "HUD", "UI", "MENU", "PAD", "STUB" };
static volatile int g_phase = PH_IDLE;
static volatile const char *g_subphase = "init";
static volatile uint64_t g_phase_since = 0;
#define PE_RING 8
static struct { uint64_t fn, self; } g_pe_ring[PE_RING];
static volatile uint32_t g_pe_ri = 0;
static volatile uint32_t g_pending_pulse = 0;

// Mod State
static WdbState g_cfg = {
    .version_str = BUILD_VER,
    .wm_on = 1, .fps_show = 1, .theme = 0, .open_bind = 0, .menu_scale = 100, .menu_bg_op = 92,
    .radar_size = 168, .cfg_autoload = 1, .cfg_status = "READY",
    .aim_bone = 0, .smoothing = 2, .aim_fov = 22, .visibility_check = 1, .allies_check = 1,
    .esp_r = 255, .esp_g = 62, .esp_b = 166, .veh_r = 56, .veh_g = 168, .veh_b = 255,
    .box_style = 3, .health_bars = 1, .names = 1, .distance = 1, .outlines = 1,
    .scan_range_m = 250, .open_radius_m = 5, .farm_jump_m = 25, .farm_hit_speed = 35,
    .tp_delay_ms = 350, .hold_time_ms = 200,
    .rapid_fire_pct = 200, .fov_degrees = 105, .movement_speed = 180,
    .harvest_tool_speed = 25, .melee_reach_cm = 450, .melee_cone_deg = 90, .flight_speed_cms = 3000,
};

// Camera & Projection Cache
static double g_cam_loc[3], g_cam_rot[3], g_cb_f[3], g_cb_r[3], g_cb_u[3], g_cb_k = 900.0;
static float  g_cam_fov = 80.0f;
static int    g_cam_ok = 0, g_cb_ok = 0, g_cb_w = 0, g_cb_h = 0, g_sv_ok = 0, g_fast_proj_ok = 0;
static double g_sv_mat[16], g_sv_clipx = 1920.0, g_sv_clipy = 1080.0;
static double g_proj_cx = 960.0, g_proj_cy = 540.0, g_proj_kx = 900.0, g_proj_ky = 900.0;
static uint64_t g_pcm = 0;
static int    g_pov_off = -1;

// Input State
static int32_t g_pad = -1;
static volatile uint32_t g_pad_buttons = 0;
static volatile int g_pad_l2 = 0, g_pad_r2 = 0, g_pad_cross = 0, g_pad_l3 = 0;
static volatile float g_pad_lx = 0.0f, g_pad_ly = 0.0f;
static volatile uint64_t g_pad_r2_until = 0, g_tapout_until = 0;
static volatile uint32_t g_pad_neutralised = 0;
static int32_t (*p_gethandle)(OrbisUserServiceUserId, int32_t, int32_t) = 0;
static int32_t (*p_readstate)(int32_t, OrbisPadData *) = 0;
static int32_t (*p_readstate_ext)(int32_t, uint32_t, OrbisPadData *) = 0;
static int32_t (*p_read_export)(int32_t, OrbisPadData *, int32_t) = 0;
static int32_t (*p_read_ext)(int32_t, uint32_t, OrbisPadData *, int32_t) = 0;
static int32_t (*volatile p_rs_impl)(int32_t, OrbisPadData *, int32_t) = 0;
static int32_t (*volatile p_rd_impl)(int32_t, OrbisPadData *, int32_t, int32_t) = 0;
static int g_pad_hooked = 0;
static uint32_t g_fn_sp_l = 0, g_fn_sp_r = 0;
static int g_supported_title = 0;

// ---- Helpers & Safe Memory Reads ----
static uint64_t now_ms(void) { return sceKernelGetProcessTime() / 1000ULL; }
static int plausible(uint64_t p) { return p >= 0x100000ULL && p <= 0x00007ffffffffff8ULL && (p & 3ULL) == 0; }

typedef struct { uint64_t s, e; int prot; uint64_t gen; } FastRng;
static FastRng g_mrng[64];
static uint64_t g_fast_gen = 1;

static int mem_query_ok(uint64_t addr, uint64_t sz, int need_prot) {
    if (addr < 0x100000ULL || addr > 0x00007ffffffff000ULL || sz == 0 || sz > 0x400000ULL) return 0;
    uint32_t idx = (uint32_t)((addr >> 14) & 63u);
    FastRng *r = &g_mrng[idx];
    if (r->gen == g_fast_gen && addr >= r->s && addr + sz <= r->e && (r->prot & need_prot) == need_prot)
        return 1;
    void *st = 0, *en = 0; int prot = 0;
    if (sceKernelQueryMemoryProtection((void *)(addr & ~0xfffULL), &st, &en, &prot) != 0) return 0;
    if ((prot & need_prot) != need_prot) return 0;
    uint64_t rs = (uint64_t)st, re = (uint64_t)en;
    if (addr < rs || addr + sz > re) return 0;
    r->s = rs; r->e = re; r->prot = prot; r->gen = g_fast_gen;
    return 1;
}
static int readable(uint64_t a, uint64_t sz) { return mem_query_ok(a, sz, 1); }
static int writable(uint64_t a, uint64_t sz) { return mem_query_ok(a, sz, 3); }
static int fast_ok(uint64_t a, uint64_t sz)  { return mem_query_ok(a, sz, 1); }
static uint64_t rd64(uint64_t a)  { return readable(a, 8) ? *(volatile uint64_t *)a : 0; }
static uint64_t frd64(uint64_t a) { return fast_ok(a, 8) ? *(volatile uint64_t *)a : 0; }
static float    f32_at(uint64_t a){ return fast_ok(a, 4) ? *(volatile float *)a : 0.0f; }

static void logf_(const char *fmt, ...) {
    char buf[512];
    va_list va; va_start(va, fmt);
    int n = vsnprintf(buf, sizeof buf - 2, fmt, va);
    va_end(va);
    if (n <= 0) return;
    buf[n++] = '\n'; buf[n] = 0;
    int fd = sceKernelOpen(LOG_FILE, 0x0001 | 0x0200 | 0x0008, 0666);
    if (fd >= 0) { sceKernelWrite(fd, buf, (size_t)n); sceKernelClose(fd); }
}

static inline void phase_set(int ph, const char *sub) {
    g_phase = ph; g_subphase = sub; g_phase_since = now_ms();
}
static int c_app(char *dst, int pos, int cap, const char *s) {
    if (!s) return pos;
    while (*s && pos < cap - 1) dst[pos++] = *s++;
    dst[pos] = 0; return pos;
}
static int c_hex(char *dst, int pos, int cap, uint64_t v) {
    static const char H[] = "0123456789abcdef";
    pos = c_app(dst, pos, cap, "0x");
    int started = 0;
    for (int sh = 60; sh >= 0; sh -= 4) {
        int d = (int)((v >> sh) & 0xf);
        if (d || started || sh == 0) { started = 1; if (pos < cap - 1) dst[pos++] = H[d]; }
    }
    return pos;
}
static int c_dec(char *dst, int pos, int cap, int64_t v) {
    char tmp[24]; int tn = 0;
    if (v < 0) { if (pos < cap - 1) dst[pos++] = '-'; v = -v; }
    if (v == 0) tmp[tn++] = '0';
    while (v > 0 && tn < (int)sizeof tmp) { tmp[tn++] = (char)('0' + (v % 10)); v /= 10; }
    while (tn > 0 && pos < cap - 1) dst[pos++] = tmp[--tn];
    return pos;
}
static void crash_snapshot(const char *tag, int also_log) {
    static char buf[1024];
    int p = 0, cap = (int)sizeof buf;
    p = c_app(buf, p, cap, "==== FLIGHT "); p = c_app(buf, p, cap, BUILD_TAG);
    p = c_app(buf, p, cap, " ====\ntag="); p = c_app(buf, p, cap, tag ? tag : "tick");
    int phv = g_phase; if (phv < 0 || phv > PH_STUB) phv = 0;
    const char *sp = (const char *)g_subphase; if (!sp) sp = "?";
    p = c_app(buf, p, cap, " phase="); p = c_app(buf, p, cap, PH_NAMES[phv]);
    p = c_app(buf, p, cap, " sub="); p = c_app(buf, p, cap, sp);
    p = c_app(buf, p, cap, " ms="); p = c_dec(buf, p, cap, (int64_t)now_ms());
    p = c_app(buf, p, cap, "\ningame="); p = c_dec(buf, p, cap, g_ingame);
    p = c_app(buf, p, cap, " menu="); p = c_dec(buf, p, cap, g_cfg.menu_open);
    p = c_app(buf, p, cap, " pad_hook="); p = c_dec(buf, p, cap, g_pad_hooked);
    p = c_app(buf, p, cap, " pad_neut="); p = c_dec(buf, p, cap, (int64_t)g_pad_neutralised);
    p = c_app(buf, p, cap, " plr="); p = c_dec(buf, p, cap, g_nplr);
    p = c_app(buf, p, cap, " pc="); p = c_hex(buf, p, cap, g_pc);
    p = c_app(buf, p, cap, "\npe_ring:");
    uint32_t ri = g_pe_ri;
    for (int k = 0; k < PE_RING; k++) {
        uint32_t slot = (ri - PE_RING + (uint32_t)k) & (PE_RING - 1);
        p = c_app(buf, p, cap, "\n  ["); p = c_dec(buf, p, cap, k);
        p = c_app(buf, p, cap, "] fn="); p = c_hex(buf, p, cap, g_pe_ring[slot].fn);
        p = c_app(buf, p, cap, " self="); p = c_hex(buf, p, cap, g_pe_ring[slot].self);
    }
    if (p < cap - 1) buf[p++] = '\n';
    int fd = sceKernelOpen(CRASH_FILE, 0x0001 | 0x0200 | 0x0400, 0666);
    if (fd >= 0) { sceKernelWrite(fd, buf, (size_t)p); sceKernelClose(fd); }
    if (also_log) {
        int lfd = sceKernelOpen(LOG_FILE, 0x0001 | 0x0200 | 0x0008, 0666);
        if (lfd >= 0) { sceKernelWrite(lfd, buf, (size_t)p); sceKernelClose(lfd); }
    }
}
void wdb_crash_snap(const char *tag) { crash_snapshot(tag, 1); }
static void boot_mark(char c) {
    int fd = sceKernelOpen(BOOT_FILE, 0x0001 | 0x0200 | 0x0400, 0666);
    if (fd >= 0) { sceKernelWrite(fd, &c, 1); sceKernelClose(fd); }
}

static void call_pe2(uint64_t obj, uint64_t fn, void *params) {
    if (g_pe_stub && plausible(obj) && plausible(fn))
        ((pe_fn_t)g_pe_stub)((void *)obj, (void *)fn, params);
}
static void call_pe(uint64_t obj, uint64_t fn) { call_pe2(obj, fn, 0); }

static int patch_qword(uint64_t addr, uint64_t val, uint64_t *old_out) {
    if (!readable(addr, 8)) return 0;
    void *st = 0, *en = 0; int prot = 0;
    uint64_t pg = addr & ~0xfffULL;
    if (sceKernelQueryMemoryProtection((void *)pg, &st, &en, &prot) != 0) return 0;
    if (old_out) *old_out = *(volatile uint64_t *)addr;
    if (*(volatile uint64_t *)addr == val) return 1;
    if (sceKernelMprotect((void *)pg, 0x1000, 0x7) != 0) return 0;
    *(volatile uint64_t *)addr = val;
    sceKernelMprotect((void *)pg, 0x1000, prot);
    return 1;
}

static int patch_bytes(uint64_t addr, const uint8_t *buf, size_t len) {
    if (!readable(addr, len)) return 0;
    void *st = 0, *en = 0; int prot = 0;
    uint64_t pg = addr & ~0xfffULL;
    if (sceKernelQueryMemoryProtection((void *)pg, &st, &en, &prot) != 0) return 0;
    if (sceKernelMprotect((void *)pg, 0x1000, 0x7) != 0) return 0;
    memcpy((void *)addr, buf, len);
    sceKernelMprotect((void *)pg, 0x1000, prot);
    return 1;
}

// ---- NamePool & GObjects ----
static int fname_str(uint32_t idx, char *out, int max) {
    out[0] = 0;
    uint64_t blk = rd64(A_NAMEPOOL + 0x10 + (uint64_t)(idx >> 16) * 8);
    if (!plausible(blk)) return 0;
    uint64_t entry = blk + (uint64_t)(idx & 0xffffu) * 2;
    if (!fast_ok(entry, 4)) return 0;
    uint16_t hdr = *(volatile uint16_t *)entry;
    int len = hdr >> 6, wide = hdr & 1;
    if (len <= 0 || len >= max) return 0;
    if (wide) {
        if (!fast_ok(entry + 2, (uint64_t)len * 2)) return 0;
        const volatile uint16_t *w = (const volatile uint16_t *)(entry + 2);
        for (int i = 0; i < len; i++) out[i] = (char)(w[i] & 0x7f);
    } else {
        if (!fast_ok(entry + 2, (uint64_t)len)) return 0;
        const volatile char *c = (const volatile char *)(entry + 2);
        for (int i = 0; i < len; i++) out[i] = c[i];
    }
    out[len] = 0;
    return 1;
}
static int obj_name(uint64_t o, char *out, int max) {
    return plausible(o) && fast_ok(o + OBJ_NAME, 8) && fname_str((uint32_t)frd64(o + OBJ_NAME), out, max);
}
static int class_name(uint64_t cls, char *out, int max) { return obj_name(cls, out, max); }

static uint32_t find_fname_index(const char *name) {
    size_t L = strlen(name);
    for (int b = 0; b < 256; b++) {
        uint64_t blk = rd64(A_NAMEPOOL + 0x10 + (uint64_t)b * 8);
        if (!plausible(blk) || !readable(blk, 0x20000)) break;
        const uint8_t *p = (const uint8_t *)blk;
        for (uint32_t o = 0; o + 2 + L < 0x20000; o += 2) {
            uint16_t h = *(const uint16_t *)(p + o);
            if ((h & 1) || (h >> 6) != (int)L) continue;
            if (memcmp(p + o + 2, name, L) == 0) return (uint32_t)((b << 16) | (o >> 1));
        }
    }
    return 0;
}

static int is_sub_of(uint64_t cls, uint64_t base) {
    for (int i = 0; i < 48 && plausible(cls); i++) {
        if (cls == base) return 1;
        cls = frd64(cls + (uint64_t)g_super_off);
    }
    return 0;
}
static int fn_matches(uint64_t fn, uint64_t obj) {
    if (!fn || !obj) return 0;
    uint64_t fo = frd64(fn + OBJ_OUTER), oc = frd64(obj + OBJ_CLASS);
    return plausible(fo) && plausible(oc) && (fo == oc || is_sub_of(oc, fo));
}
static int streqi(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = (*a >= 'A' && *a <= 'Z') ? *a + 32 : *a;
        char y = (*b >= 'A' && *b <= 'Z') ? *b + 32 : *b;
        if (x != y) return 0;
    }
    return *a == 0 && *b == 0;
}
static int strstri(const char *h, const char *n) {
    size_t L = strlen(n); if (!L) return 1;
    for (; *h; h++) {
        size_t i = 0;
        for (; i < L && h[i]; i++) {
            char a = (h[i] >= 'A' && h[i] <= 'Z') ? h[i] + 32 : h[i];
            char b = (n[i] >= 'A' && n[i] <= 'Z') ? n[i] + 32 : n[i];
            if (a != b) break;
        }
        if (i == L) return 1;
    }
    return 0;
}
static int obj_is_class(uint64_t o, const char *want) {
    char nm[64];
    return plausible(o) && class_name(frd64(o + OBJ_CLASS), nm, sizeof nm) && streqi(nm, want);
}
static uint64_t find_object_by_text(const char *want, const char *cls) {
    uint64_t chunks = rd64(A_GOBJECTS);
    if (!plausible(chunks)) return 0;
    for (int ci = 0; ci < 64; ci++) {
        uint64_t chunk = rd64(chunks + ci * 8);
        if (!plausible(chunk) || !readable(chunk, 65536ULL * 24)) break;
        for (int i = 0; i < 65536; i++) {
            const uint8_t *it = (const uint8_t *)(chunk + (uint64_t)i * 24);
            uint64_t q0 = *(const uint64_t *)it;
            if (!q0 || (q0 & 0x1020000000000000ULL)) continue;
            uint64_t obj = ((q0 & 0x3fff00000000ULL) | *(const uint32_t *)(it + 8)) << 3;
            if (!plausible(obj) || !fast_ok(obj + OBJ_NAME, 8)) continue;
            char nm[64];
            if (!obj_name(obj, nm, sizeof nm) || strcmp(nm, want) != 0) continue;
            if (!cls || obj_is_class(obj, cls)) return obj;
        }
    }
    return 0;
}
static int find_methods_on(uint64_t cls, const char *const *names, uint64_t *out, int n) {
    if (!plausible(cls)) return 0;
    uint32_t idx[8]; int want = 0;
    for (int i = 0; i < n && i < 8; i++) { idx[i] = find_fname_index(names[i]); if (idx[i]) want++; }
    if (!want) return 0;
    uint64_t chunks = rd64(A_GOBJECTS); if (!plausible(chunks)) return 0;
    int found = 0;
    for (int ci = 0; ci < 64; ci++) {
        uint64_t chunk = rd64(chunks + ci * 8);
        if (!plausible(chunk) || !readable(chunk, 65536ULL * 24)) break;
        for (int i = 0; i < 65536; i++) {
            const uint8_t *it = (const uint8_t *)(chunk + (uint64_t)i * 24);
            uint64_t q0 = *(const uint64_t *)it;
            if (!q0 || (q0 & 0x1020000000000000ULL)) continue;
            uint64_t o = ((q0 & 0x3fff00000000ULL) | *(const uint32_t *)(it + 8)) << 3;
            if (!plausible(o) || !fast_ok(o + OBJ_NAME, 8)) continue;
            uint32_t nm = (uint32_t)frd64(o + OBJ_NAME);
            for (int k = 0; k < n && k < 8; k++) {
                if (!idx[k] || nm != idx[k] || out[k]) continue;
                if (!obj_is_class(o, "Function")) continue;
                uint64_t outer = frd64(o + OBJ_OUTER);
                if (plausible(outer) && is_sub_of(cls, outer)) { out[k] = o; found++; }
            }
        }
    }
    return found;
}
static void find_super_off(void) {
    static int done = 0; if (done) return;
    uint64_t c = A_CLS_RANGEDWPN;
    if (!plausible(c)) return;
    for (int o = 0x30; o <= 0x60; o += 8) {
        uint64_t s = rd64(c + (uint64_t)o);
        char nm[64];
        if (plausible(s) && class_name(s, nm, sizeof nm) && !strcmp(nm, "FortWeapon")) {
            g_super_off = o; done = 1; return;
        }
    }
    done = 1;
}

static int resolve_pc(void) {
    if (!g_eng || !plausible(g_eng)) {
        uint64_t cands[2] = { rd64(A_GENGINE_A), rd64(A_GENGINE_B) };
        for (int i = 0; i < 2; i++) if (plausible(cands[i]) && obj_is_class(cands[i], "FortEngine")) { g_eng = cands[i]; break; }
    }
    if (!g_eng) return 0;
    uint64_t gi = 0;
    uint64_t cand = frd64(g_eng + 0x10f8);
    if (plausible(cand) && obj_is_class(cand, "FortGameInstance")) gi = cand;
    if (!gi) return 0;
    uint64_t arr = frd64(gi + GI_LOCALPLAYERS);
    int32_t num = fast_ok(gi + GI_LOCALPLAYERS + 8, 4) ? *(volatile int32_t *)(gi + GI_LOCALPLAYERS + 8) : 0;
    if (!plausible(arr) || num <= 0 || num > 8) return 0;
    uint64_t lp = frd64(arr);
    if (!plausible(lp)) return 0;
    uint64_t pc = frd64(lp + LP_CONTROLLER);
    if (!plausible(pc)) return 0;
    g_pc = pc;
    return 1;
}

static int actor_alive(uint64_t a) {
    if (!plausible(a) || !fast_ok(a + 8, 4)) return 0;
    uint32_t fl = *(volatile uint32_t *)(a + 8);
    return (fl & 0x30000000u) == 0;
}
static int in_world(double x, double y, double z) {
    return (x == x && y == y && z == z) &&
           x > -1500000.0 && x < 1500000.0 &&
           y > -1500000.0 && y < 1500000.0 &&
           z > -500000.0  && z < 500000.0;
}
static int actor_pos_mem(uint64_t a, double *out) {
    if (!plausible(a) || !fast_ok(a + ACTOR_ROOT, 8)) return 0;
    uint64_t rc = frd64(a + ACTOR_ROOT);
    if (!plausible(rc) || !fast_ok(rc + SCENE_REL_LOC, 0x18)) return 0;
    const volatile double *v = (const volatile double *)(rc + SCENE_REL_LOC);
    if (!in_world(v[0], v[1], v[2])) return 0;
    out[0] = v[0]; out[1] = v[1]; out[2] = v[2];
    return 1;
}
static uint64_t pawn_fast(void) {
    if (!g_pc || !plausible(g_pc)) return 0;
    uint64_t p = frd64(g_pc + 0x2d0);
    if (!plausible(p) && readable(A_FN_GETPAWN, 8) && fn_matches(A_FN_GETPAWN, g_pc)) {
        uint8_t pr[16] __attribute__((aligned(16))); memset(pr, 0, sizeof pr);
        call_pe2(g_pc, A_FN_GETPAWN, pr);
        p = *(uint64_t *)pr;
    }
    return (plausible(p) && actor_alive(p)) ? p : 0;
}
static uint64_t get_active_weapon(uint64_t pawn) {
    if (!plausible(pawn)) return 0;
    if (readable(A_FN_CURWPN, 8) && fn_matches(A_FN_CURWPN, pawn)) {
        uint8_t p[16] __attribute__((aligned(16))); memset(p, 0, sizeof p);
        call_pe2(pawn, A_FN_CURWPN, p);
        uint64_t w = *(uint64_t *)p;
        if (plausible(w) && actor_alive(w)) return w;
    }
    uint64_t w = frd64(pawn + 0x9d0);
    return (plausible(w) && actor_alive(w)) ? w : 0;
}

// ---- Player & World Data Caches ----
#define MAX_PLR 64
#define MAX_WORLD_ENT 128
typedef struct { uint64_t obj; double x, y, z; uint8_t kind, open; char nm[24]; } WEnt;
typedef struct {
    uint64_t ps, pawn;
    double x, y, z, vx, vy, vz, yaw;
    uint64_t vel_t;
    float hp, hpmax, sh, shmax, d2;
    int have, alive, local, bot, bot_known, dbno, hpk, named, vis, vis_ok;
    uint8_t team;
    char name[28], wpn_nm[24];
} WPlr;
static WPlr g_plrs[MAX_PLR]; static int g_nplr = 0;
static WEnt g_chests[MAX_WORLD_ENT]; static int g_nchests = 0;
static WEnt g_vehs[MAX_WORLD_ENT];   static int g_nvehs = 0;
static uint64_t g_vis_chests[512];   static int g_nvis_chests = 0;
static double g_me[3]; static int g_me_ok = 0;
static uint64_t g_world_scan_t = 0;

// 16-bone skeleton indices
static uint32_t g_bone_idx[WDB_NBONES];
static int g_bone_lay = -1;
static uint64_t g_fn_socket = 0x1189c288ULL, g_fn_bone = 0, g_fn_los = 0;
static const char *const BONE_NAMES[WDB_NBONES][2] = {
    {"head",0}, {"neck_01","neck"}, {"spine_03","spine_02"}, {"pelvis","hips"},
    {"upperarm_l","clavicle_l"}, {"lowerarm_l",0}, {"hand_l",0},
    {"upperarm_r","clavicle_r"}, {"lowerarm_r",0}, {"hand_r",0},
    {"thigh_l",0}, {"calf_l",0}, {"foot_l",0},
    {"thigh_r",0}, {"calf_r",0}, {"foot_r",0}
};

static int pe_bone(uint64_t mesh, uint32_t bidx, double *out) {
    if (!bidx || !plausible(mesh) || !readable(g_fn_socket, 8) || !fn_matches(g_fn_socket, mesh)) return 0;
    uint8_t p[0x30] __attribute__((aligned(16))); memset(p, 0, sizeof p);
    *(uint32_t *)p = bidx;
    call_pe2(mesh, g_fn_socket, p);
    const double *v = (const double *)(p + (g_bone_lay == 1 ? 0x10 : 0x08));
    if (!in_world(v[0], v[1], v[2])) return 0;
    out[0] = v[0]; out[1] = v[1]; out[2] = v[2];
    return 1;
}

static void resolve_runtime_assets(void) {
    static uint64_t last = 0; uint64_t t = now_ms();
    if (t - last < 2000) return;
    last = t;
    find_super_off();
    if (!g_actor_cls) g_actor_cls = find_object_by_text("Actor", "Class");
    if (!g_veh_cls)   g_veh_cls   = find_object_by_text("FortAthenaVehicle", "Class");
    if (!g_ps_cls)    g_ps_cls    = find_object_by_text("PlayerState", "Class");
    if (!g_hud_cls)   g_hud_cls   = find_object_by_text("HUD", "Class");
    for (int k = 0; k < WDB_NBONES; k++) {
        if (!g_bone_idx[k]) {
            g_bone_idx[k] = find_fname_index(BONE_NAMES[k][0]);
            if (!g_bone_idx[k] && BONE_NAMES[k][1]) g_bone_idx[k] = find_fname_index(BONE_NAMES[k][1]);
        }
    }
    if (!g_fn_los && g_pc) {
        const char *ln[1] = { "LineOfSightTo" };
        find_methods_on(frd64(g_pc + OBJ_CLASS), ln, &g_fn_los, 1);
    }
    if (g_pc && (!plausible(g_interact) || frd64(g_interact + OBJ_OUTER) != g_pc)) {
        g_interact = 0;
        uint64_t chunks = rd64(A_GOBJECTS);
        if (plausible(chunks)) {
            for (int ci = 0; ci < 32 && !g_interact; ci++) {
                uint64_t ch = rd64(chunks + ci * 8);
                if (!plausible(ch) || !readable(ch, 65536ULL * 24)) break;
                for (int i = 0; i < 65536; i++) {
                    const uint8_t *it = (const uint8_t *)(ch + (uint64_t)i * 24);
                    uint64_t q0 = *(const uint64_t *)it;
                    if (!q0 || (q0 & 0x1020000000000000ULL)) continue;
                    uint64_t o = ((q0 & 0x3fff00000000ULL) | *(const uint32_t *)(it + 8)) << 3;
                    if (plausible(o) && frd64(o + OBJ_OUTER) == g_pc && frd64(o + OBJ_CLASS) == A_CLS_INTERACTION) { g_interact = o; break; }
                }
            }
        }
    }
}

// ---- Camera & Projection ----
static void cam_basis(int w, int h) {
    double pr = g_cam_rot[0] * 0.017453292519943295, yr = g_cam_rot[1] * 0.017453292519943295;
    double sp = __builtin_sin(pr), cp = __builtin_cos(pr), sy = __builtin_sin(yr), cy = __builtin_cos(yr);
    g_cb_f[0] = cp * cy; g_cb_f[1] = cp * sy; g_cb_f[2] = sp;
    double rx = -sy, ry = cy, rz = 0.0;
    double rl = __builtin_sqrt(rx*rx + ry*ry); if (rl > 1e-6) { rx /= rl; ry /= rl; }
    g_cb_r[0] = rx; g_cb_r[1] = ry; g_cb_r[2] = rz;
    g_cb_u[0] = g_cb_r[1]*g_cb_f[2] - g_cb_r[2]*g_cb_f[1];
    g_cb_u[1] = g_cb_r[2]*g_cb_f[0] - g_cb_r[0]*g_cb_f[2];
    g_cb_u[2] = g_cb_r[0]*g_cb_f[1] - g_cb_r[1]*g_cb_f[0];
    double fov = g_cam_fov; if (fov < 15.0 || fov > 165.0) fov = 80.0;
    g_cb_k = (w * 0.5) / __builtin_tan(fov * 0.5 * 0.017453292519943295);
    g_cb_w = w; g_cb_h = h; g_cb_ok = 1;
}
static int sv_project(double px, double py, double pz, double *sx, double *sy) {
    if (!g_sv_ok) return 0;
    double x = px*g_sv_mat[0] + py*g_sv_mat[4] + pz*g_sv_mat[8]  + g_sv_mat[12];
    double y = px*g_sv_mat[1] + py*g_sv_mat[5] + pz*g_sv_mat[9]  + g_sv_mat[13];
    double w = px*g_sv_mat[3] + py*g_sv_mat[7] + pz*g_sv_mat[11] + g_sv_mat[15];
    if (!(w > 0.001) || !(x == x && y == y && w == w)) return 0;
    *sx = (g_sv_clipx * 0.5) + (x / w) * (g_sv_clipx * 0.5);
    *sy = (g_sv_clipy * 0.5) - (y / w) * (g_sv_clipy * 0.5);
    return 1;
}
static void esp_prepare_cam(uint64_t cv, int sw, int sh) {
    g_fast_gen++;
    if (!g_cfn_project && readable(0x11b29a00ULL, 8) && fn_matches(0x11b29a00ULL, cv))
        g_cfn_project = 0x11b29a00ULL;
    g_esp_cv = cv; g_cb_ok = 0; g_sv_ok = 0; g_cam_ok = 0;
    uint64_t pcm = g_pc ? frd64(g_pc + 0x320) : 0;
    if (!plausible(pcm) || !fast_ok(pcm + 0x1550, 0x60)) return;
    const volatile double *pv = (const volatile double *)(pcm + 0x1560);
    if (!in_world(pv[0], pv[1], pv[2])) return;
    g_cam_loc[0] = pv[0]; g_cam_loc[1] = pv[1]; g_cam_loc[2] = pv[2];
    g_cam_rot[0] = pv[3]; g_cam_rot[1] = pv[4]; g_cam_rot[2] = pv[5];
    float fov = f32_at(pcm + 0x1590);
    if (fov >= 15.0f && fov <= 165.0f) g_cam_fov = fov;
    g_pcm = pcm; g_pov_off = 0x10; g_cam_ok = 1;
    cam_basis(sw, sh);

    uint64_t view = frd64(cv + 0x2e8);
    if (plausible(view) && fast_ok(view + 0x5d0, 128) && fast_ok(cv + 0x30, 8)) {
        float cx_f = *(volatile float *)(cv + 0x30), cy_f = *(volatile float *)(cv + 0x34);
        if (cx_f >= 320.f && cy_f >= 240.f) {
            const volatile double *m = (const volatile double *)(view + 0x5d0);
            for (int k = 0; k < 16; k++) g_sv_mat[k] = m[k];
            g_sv_clipx = (double)cx_f; g_sv_clipy = (double)cy_f;
            if (g_cfn_project && fn_matches(g_cfn_project, cv)) {
                uint8_t pr0[0x30] __attribute__((aligned(16))); memset(pr0, 0, sizeof pr0);
                double *p0 = (double *)pr0;
                p0[0] = g_cam_loc[0] + g_cb_f[0] * 1000.0; p0[1] = g_cam_loc[1] + g_cb_f[1] * 1000.0; p0[2] = g_cam_loc[2] + g_cb_f[2] * 1000.0;
                call_pe2(cv, g_cfn_project, pr0);
                double cx0 = *(double *)(pr0 + 0x18), cy0 = *(double *)(pr0 + 0x20), cz0 = *(double *)(pr0 + 0x28);
                double tx, ty; g_sv_ok = 1;
                if (!(cz0 > 0.0 && sv_project(p0[0], p0[1], p0[2], &tx, &ty) && __builtin_fabs(tx - cx0) < 1.0 && __builtin_fabs(ty - cy0) < 1.0))
                    g_sv_ok = 0;
            }
        }
    }
}
int wdb_project(double wx, double wy, double wz, int sw, int sh, double *sx, double *sy) {
    if (g_sv_ok) return sv_project(wx, wy, wz, sx, sy);
    if (g_esp_cv && g_cfn_project && fn_matches(g_cfn_project, g_esp_cv)) {
        uint8_t p[0x30] __attribute__((aligned(16))); memset(p, 0, sizeof p);
        double *v = (double *)p; v[0] = wx; v[1] = wy; v[2] = wz;
        call_pe2(g_esp_cv, g_cfn_project, p);
        double oz = *(double *)(p + 0x28);
        if (oz > 0.0) { *sx = *(double *)(p + 0x18); *sy = *(double *)(p + 0x20); return 1; }
    }
    if (!g_cam_ok || !g_cb_ok) return 0;
    double dx = wx - g_cam_loc[0], dy = wy - g_cam_loc[1], dz = wz - g_cam_loc[2];
    double dep = dx*g_cb_f[0] + dy*g_cb_f[1] + dz*g_cb_f[2];
    if (dep < 40.0) return 0;
    *sx = sw * 0.5 + (dx*g_cb_r[0] + dy*g_cb_r[1] + dz*g_cb_r[2]) / dep * g_cb_k;
    *sy = sh * 0.5 - (dx*g_cb_u[0] + dy*g_cb_u[1] + dz*g_cb_u[2]) / dep * g_cb_k;
    return 1;
}

// ---- Player & World Scanner ----
static void refresh_players(void) {
    uint64_t mpw = pawn_fast();
    if (mpw) { if (actor_pos_mem(mpw, g_me)) g_me_ok = 1; }
    if (!g_pc) return;
    uint64_t lvl = frd64(g_pc + OBJ_OUTER);
    uint64_t w   = plausible(lvl) ? frd64(lvl + 0xc8) : 0;
    uint64_t gs  = plausible(w) ? frd64(w + 0x1b0) : 0;
    if (!plausible(gs) || !fast_ok(gs + 0x280, 16)) return;
    uint64_t arr = frd64(gs + 0x280);
    int32_t  num = *(volatile int32_t *)(gs + 0x288);
    if (!plausible(arr) || num <= 0 || num > 128) return;

    uint8_t my_team = 255;
    uint64_t my_ps = frd64(g_pc + 0x270);
    if (plausible(my_ps) && fast_ok(my_ps + 0xfd1, 1)) my_team = *(volatile uint8_t *)(my_ps + 0xfd1);

    int out_i = 0; uint64_t tnow = now_ms();
    for (int i = 0; i < num && out_i < MAX_PLR; i++) {
        uint64_t ps = frd64(arr + (uint64_t)i * 8);
        if (!plausible(ps)) continue;
        uint64_t pw = frd64(ps + 0x308); // APlayerState::PawnPrivate
        if (!plausible(pw) || !actor_alive(pw)) continue;
        double pos[3]; if (!actor_pos_mem(pw, pos)) continue;

        WPlr *pl = &g_plrs[out_i++];
        memset(pl, 0, sizeof *pl);
        pl->ps = ps; pl->pawn = pw; pl->have = 1; pl->alive = 1;
        pl->local = (pw == mpw || ps == my_ps) ? 1 : 0;
        pl->x = pos[0]; pl->y = pos[1]; pl->z = pos[2];
        pl->team = fast_ok(ps + 0xfd1, 1) ? *(volatile uint8_t *)(ps + 0xfd1) : 255;
        if (g_cfg.allies_check && !pl->local && my_team != 255 && pl->team == my_team) { out_i--; continue; }
        pl->dbno = (fast_ok(pw + 0x880, 1) && ((*(volatile uint8_t *)(pw + 0x880) >> 7) & 1)) ? 1 : 0;
        pl->yaw  = fast_ok(pw + ACTOR_ROOT, 8) ? f32_at(frd64(pw + ACTOR_ROOT) + SCENE_REL_ROT + 8) : 0.0;
        if (g_me_ok) {
            double dx = pl->x - g_me[0], dy = pl->y - g_me[1], dz = pl->z - g_me[2];
            pl->d2 = (float)(dx*dx + dy*dy + dz*dz);
        }

        // HP/Shield from PlayerState / HealthSet
        if (fast_ok(ps + PS_CURHEALTH, 16)) {
            float h = f32_at(ps + PS_CURHEALTH), m = f32_at(ps + PS_MAXHEALTH);
            if (m >= 1.0f && m <= 2000.0f && h >= 0.0f) {
                pl->hp = h; pl->hpmax = m; pl->sh = f32_at(ps + PS_CURSHIELD); pl->shmax = f32_at(ps + PS_MAXSHIELD); pl->hpk = 1;
            }
        }
        if (!pl->hpk) {
            uint64_t hs = frd64(pw + PAWN_HEALTHSET);
            if (plausible(hs) && fast_ok(hs + HS_CURSHIELD + ATTR_CUR, 4)) {
                float h = f32_at(hs + HS_HEALTH + ATTR_CUR), m = f32_at(hs + HS_MAXHEALTH + ATTR_CUR);
                if (m >= 1.0f && m <= 2000.0f) {
                    pl->hp = h; pl->hpmax = m; pl->sh = f32_at(hs + HS_CURSHIELD + ATTR_CUR); pl->shmax = f32_at(hs + HS_SHIELD + ATTR_CUR); pl->hpk = 1;
                }
            }
        }
        // Visibility trace
        if (g_fn_los && g_pc && fn_matches(g_fn_los, g_pc) && pl->d2 < 35000.0f * 35000.0f) {
            uint8_t lp[0x28] __attribute__((aligned(16))); memset(lp, 0, sizeof lp);
            *(uint64_t *)(lp + 0x00) = pw;
            call_pe2(g_pc, g_fn_los, lp);
            pl->vis = lp[0x20] ? 1 : 0; pl->vis_ok = 1;
        } else { pl->vis = 1; pl->vis_ok = 0; }
        snprintf(pl->name, sizeof pl->name, "Player");
        (void)tnow;
    }
    g_nplr = out_i;
}

static void refresh_world(void) {
    uint64_t t = now_ms();
    if (t - g_world_scan_t < 1500) return;
    g_world_scan_t = t;
    uint64_t chunks = rd64(A_GOBJECTS); if (!plausible(chunks)) return;
    int nc = 0, nv = 0;
    for (int ci = 0; ci < 32; ci++) {
        uint64_t ch = rd64(chunks + ci * 8);
        if (!plausible(ch) || !readable(ch, 65536ULL * 24)) break;
        for (int i = 0; i < 65536; i++) {
            const uint8_t *it = (const uint8_t *)(ch + (uint64_t)i * 24);
            uint64_t q0 = *(const uint64_t *)it;
            if (!q0 || (q0 & 0x1020000000000000ULL)) continue;
            uint64_t o = ((q0 & 0x3fff00000000ULL) | *(const uint32_t *)(it + 8)) << 3;
            if (!plausible(o) || !actor_alive(o)) continue;
            uint64_t cls = frd64(o + OBJ_CLASS); if (!plausible(cls)) continue;
            int is_c = is_sub_of(cls, A_CLS_CONTAINER) ? 1 : 0;
            int is_v = (!is_c && g_veh_cls && is_sub_of(cls, g_veh_cls)) ? 1 : 0;
            if (!is_c && !is_v) continue;
            double p[3]; if (!actor_pos_mem(o, p)) continue;
            if (is_c && nc < MAX_WORLD_ENT) {
                int op = (fast_ok(o + 0xd1a, 1) && ((*(volatile uint8_t *)(o + 0xd1a) >> 4) & 1)) ? 1 : 0;
                g_chests[nc++] = (WEnt){ o, p[0], p[1], p[2], 0, (uint8_t)op, "Chest" };
            } else if (is_v && nv < MAX_WORLD_ENT) {
                g_vehs[nv++] = (WEnt){ o, p[0], p[1], p[2], 1, 0, "Vehicle" };
            }
        }
    }
    g_nchests = nc; g_nvehs = nv;
}

// ---- Aimbot, Silent Aim & Bullet TP ----
static const WPlr *g_silent_tgt = 0;
static double g_silent_pt[3], g_silent_rot[3];
static int g_silent_ok = 0;

static int aim_target_pt(const WPlr *pl, double *out) {
    if (!pl || !pl->have) return 0;
    int bone = g_cfg.aim_bone;
    if (bone == 8) bone = (int)((now_ms() / 120ULL) % 4ULL);
    static const int MAP[8] = { 0, 1, 2, 3, 8, 5, 14, 11 }; // Head, Neck, Chest, Pelvis, RArm, LArm, RLeg, LLeg
    uint64_t mesh = frd64(pl->pawn + ACTOR_MESH);
    if (plausible(mesh) && bone < 8 && pe_bone(mesh, g_bone_idx[MAP[bone]], out)) return 1;
    out[0] = pl->x; out[1] = pl->y; out[2] = pl->z + (bone == 0 ? 64.0 : (bone == 3 ? 0.0 : 35.0));
    return 1;
}

static int aim_key_held(void) {
    switch (g_cfg.aim_key) {
    case 0: return g_pad_l2;
    case 1: return g_pad_r2;
    case 2: return (g_pad_buttons & ORBIS_PAD_BUTTON_L1) != 0;
    case 3: return (g_pad_buttons & ORBIS_PAD_BUTTON_R1) != 0;
    case 4: return g_pad_l3;
    case 5: return (g_pad_buttons & ORBIS_PAD_BUTTON_R3) != 0;
    default: return 1;
    }
}

static void aim_tick(void) {
    if (!g_ingame || !g_cam_ok || !g_pc) { g_silent_ok = 0; g_silent_tgt = 0; return; }
    double f[3];
    double pr = g_cam_rot[0] * 0.017453292519943295, yr = g_cam_rot[1] * 0.017453292519943295;
    f[0] = __builtin_cos(pr) * __builtin_cos(yr); f[1] = __builtin_cos(pr) * __builtin_sin(yr); f[2] = __builtin_sin(pr);
    double lim = (g_cfg.aim_fov >= 180) ? -1.1 : __builtin_cos((double)g_cfg.aim_fov * 0.017453292519943295);

    const WPlr *best = 0; double best_dot = lim; double best_pt[3] = {0,0,0};
    for (int i = 0; i < g_nplr; i++) {
        const WPlr *p = &g_plrs[i];
        if (!p->have || !p->alive || p->local) continue;
        if (g_cfg.visibility_check && p->vis_ok && !p->vis) continue;
        double pt[3]; aim_target_pt(p, pt);
        double dx = pt[0]-g_cam_loc[0], dy = pt[1]-g_cam_loc[1], dz = pt[2]-g_cam_loc[2];
        double len = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
        if (len < 30.0 || len > 50000.0) continue;
        double dot = (dx*f[0] + dy*f[1] + dz*f[2]) / len;
        if (dot >= best_dot) {
            best_dot = dot; best = p; best_pt[0] = pt[0]; best_pt[1] = pt[1]; best_pt[2] = pt[2];
        }
    }

    if (best) {
        double dx = best_pt[0]-g_cam_loc[0], dy = best_pt[1]-g_cam_loc[1], dz = best_pt[2]-g_cam_loc[2];
        double hl = __builtin_sqrt(dx*dx + dy*dy);
        double tp = __builtin_atan2(dz, hl) * 57.29577951308232;
        double ty = __builtin_atan2(dy, dx) * 57.29577951308232;
        g_silent_tgt = best;
        g_silent_pt[0] = best_pt[0]; g_silent_pt[1] = best_pt[1]; g_silent_pt[2] = best_pt[2];
        g_silent_rot[0] = tp; g_silent_rot[1] = ty; g_silent_rot[2] = 0.0;
        g_silent_ok = (g_cfg.silent_aim || g_cfg.magic_bullet || g_cfg.bullet_tp) ? 1 : 0;

        if (g_cfg.memory_aim && !g_cfg.menu_open && aim_key_held() && writable(g_pc + CTRL_ROT, 24)) {
            double *cr = (double *)(g_pc + CTRL_ROT);
            double s = (g_cfg.smoothing > 0) ? (double)(g_cfg.smoothing + 1) : 1.0;
            double dp = tp - cr[0], dyaw = ty - cr[1];
            while (dyaw > 180.0) dyaw -= 360.0; while (dyaw < -180.0) dyaw += 360.0;
            cr[0] += dp / s; cr[1] += dyaw / s; cr[2] = 0.0;
        }
        uint64_t mpw = pawn_fast();
        uint64_t wpn = mpw ? get_active_weapon(mpw) : 0;
        if (g_silent_ok && plausible(wpn) && is_sub_of(frd64(wpn + OBJ_CLASS), A_CLS_RANGEDWPN)) {
            if (readable(A_FN_LWPTARGET, 8) && fn_matches(A_FN_LWPTARGET, wpn)) {
                uint8_t prm[16] __attribute__((aligned(16))); memset(prm, 0, sizeof prm);
                *(uint64_t *)prm = best->pawn;
                call_pe2(wpn, A_FN_LWPTARGET, prm);
            }
            if (readable(A_FN_HOMINGTGT, 8) && fn_matches(A_FN_HOMINGTGT, wpn)) {
                uint8_t prm[16] __attribute__((aligned(16))); memset(prm, 0, sizeof prm);
                *(uint64_t *)prm = best->pawn;
                call_pe2(wpn, A_FN_HOMINGTGT, prm);
            }
        }
    } else {
        g_silent_ok = 0; g_silent_tgt = 0;
    }
}

static gvp_t g_gvp_orig = 0;
static void gvp_hook(void *self, double *loc, double *rot) {
    if (g_gvp_orig) g_gvp_orig(self, loc, rot);
    if (!g_ingame || g_cfg.menu_open || !g_silent_ok || !(g_cfg.silent_aim || g_cfg.magic_bullet)) return;
    if ((uint64_t)self != g_pc || !rot || !fast_ok((uint64_t)rot, 24)) return;
    if (!g_pad_r2 && now_ms() >= g_pad_r2_until) return;
    rot[0] = g_silent_rot[0]; rot[1] = g_silent_rot[1]; rot[2] = 0.0;
}

static void projectile_tp_pe(uint64_t obj) {
    if (!g_cfg.bullet_tp && !g_cfg.magic_bullet) return;
    if (!g_silent_ok || !g_silent_tgt || !g_ingame || !plausible(obj)) return;
    uint64_t cls = frd64(obj + OBJ_CLASS);
    static uint64_t sk[64]; static uint8_t sv[64];
    uint32_t sl = (uint32_t)((cls ^ (cls >> 8)) & 63u);
    if (sk[sl] != cls) { sv[sl] = is_sub_of(cls, A_CLS_PROJECTILE) ? 1 : 0; sk[sl] = cls; }
    if (!sv[sl] || !fn_matches(A_FN_SETLOC, obj)) return;

    uint64_t mpw = pawn_fast();
    uint64_t own = fast_ok(obj + ACTOR_OWNER, 8) ? frd64(obj + ACTOR_OWNER) : 0;
    uint64_t inst = fast_ok(obj + ACTOR_INSTIGATOR, 8) ? frd64(obj + ACTOR_INSTIGATOR) : 0;
    int mine = ((mpw && inst == mpw) || (own && (own == mpw || own == g_pc)));
    if (!mine && own && plausible(own) && fast_ok(own + ACTOR_OWNER, 8) && frd64(own + ACTOR_OWNER) == mpw) mine = 1;
    if (!mine) return;

    double pt[3];
    if (!aim_target_pt(g_silent_tgt, pt)) return;
    uint8_t prm[0x140] __attribute__((aligned(16))); memset(prm, 0, sizeof prm);
    double *v = (double *)prm; v[0] = pt[0]; v[1] = pt[1]; v[2] = pt[2];
    prm[0x118] = 1;
    call_pe2(obj, A_FN_SETLOC, prm);
}

// ---- Exploits, Gunplay, Movement, FOV, Chests & Pilgrim Tick ----
static void mods_tick(void) {
    if (!g_ingame || !g_pc) return;
    uint64_t pw = pawn_fast();
    uint64_t wpn = pw ? get_active_weapon(pw) : 0;

    // 1. Speedhack & Pickaxe / Melee Reach
    static float s_orig_walk = 600.0f; static uint64_t s_cmc_saved = 0;
    if (pw) {
        uint64_t cmc = frd64(pw + CHAR_MOVEMENT);
        if (plausible(cmc) && writable(cmc + CMC_MAXWALK, 4)) {
            if (s_cmc_saved != cmc) { s_orig_walk = f32_at(cmc + CMC_MAXWALK); if (s_orig_walk < 200.f) s_orig_walk = 600.f; s_cmc_saved = cmc; }
            *(volatile float *)(cmc + CMC_MAXWALK) = g_cfg.speedhack ? (s_orig_walk * (g_cfg.movement_speed / 100.0f)) : s_orig_walk;
        }
        int is_melee = (wpn && is_sub_of(frd64(wpn + OBJ_CLASS), A_CLS_MELEEDEFS)) ? 1 : 0;
        if (writable(pw + ACTOR_TIMEDILATION, 4)) {
            float td = 1.0f;
            if (g_cfg.fast_pickaxe && is_melee) td = (float)g_cfg.harvest_tool_speed / 10.0f;
            else if (g_cfg.speedhack && !is_melee) td = (float)g_cfg.movement_speed / 100.0f;
            *(volatile float *)(pw + ACTOR_TIMEDILATION) = td;
        }
    }

    // 2. Weapon Mods (No Recoil, No Spread, Rapid Fire, Instant Reload)
    if (wpn && writable(wpn + ACTOR_TIMEDILATION, 4)) {
        *(volatile float *)(wpn + ACTOR_TIMEDILATION) = g_cfg.rapid_fire ? ((float)g_cfg.rapid_fire_pct / 100.0f) : 1.0f;
        if (is_sub_of(frd64(wpn + OBJ_CLASS), A_CLS_RANGEDWPN)) {
            if (g_cfg.no_recoil && writable(wpn + 0x2930, 0x18)) {
                *(volatile uint8_t *)(wpn + 0x2930) = 0; // bUseAthenaRecoil
                *(volatile int32_t *)(wpn + 0x2938) = 0; // BulletCountForPerBulletRecoil
                *(volatile int32_t *)(wpn + 0x293c) = 0;
                *(volatile float   *)(wpn + 0x2940) = 0.0f;
            }
            if (g_cfg.no_spread && writable(wpn + 0x2944, 12)) {
                *(volatile int32_t *)(wpn + 0x2944) = 0; // BulletCountForPerBulletSpread
                *(volatile float   *)(wpn + 0x2948) = 0.0f;
                if (writable(wpn + 0x2a48, 4)) *(volatile float *)(wpn + 0x2a48) = 0.0f;
            }
            if (g_cfg.rapid_fire && writable(wpn + 0x117c, 4)) {
                *(volatile float *)(wpn + 0x117c) = 0.0f;
                if (writable(wpn + 0x2890, 4)) *(volatile float *)(wpn + 0x2890) = 0.001f;
            }
            if (g_cfg.instant_reload) {
                if (writable(wpn + 0x1210, 4)) *(volatile float *)(wpn + 0x1210) = 0.001f;
                if (fast_ok(wpn + 0x3a9, 1) && (*(volatile uint8_t *)(wpn + 0x3a9) & 1) && fn_matches(A_FN_SETRELOAD, wpn)) {
                    uint8_t rp[8] __attribute__((aligned(16))); memset(rp, 0, sizeof rp);
                    call_pe2(wpn, A_FN_SETRELOAD, rp);
                }
            }
        }
    }

    // 3. No Camera Shake & FOV Changer
    if (g_cfg.no_camera_shake && g_pcm && fn_matches(A_FN_STOPSHAKES, g_pcm)) {
        uint8_t sp[8] __attribute__((aligned(16))); memset(sp, 0, sizeof sp); sp[0] = 1;
        call_pe2(g_pcm, A_FN_STOPSHAKES, sp);
    }
    static int s_fov_applied = 0;
    if (g_cfg.fov_changer && !g_pad_l2) {
        if (fn_matches(A_FN_FOV, g_pc)) {
            uint8_t fp[8] __attribute__((aligned(16))); *(float *)fp = (float)g_cfg.fov_degrees;
            call_pe2(g_pc, A_FN_FOV, fp);
            s_fov_applied = 1;
        }
    } else if (s_fov_applied && !g_cfg.fov_changer) {
        if (fn_matches(A_FN_FOV, g_pc)) { uint8_t fp[8] = {0}; call_pe2(g_pc, A_FN_FOV, fp); }
        s_fov_applied = 0;
    }

    // 4. Vehicle Fly
    if (g_cfg.vehicle_fly && !g_cfg.menu_open && pw && g_cam_ok && fn_matches(A_FN_GETVEHICLE, pw)) {
        uint8_t vp[16] __attribute__((aligned(16))); memset(vp, 0, sizeof vp);
        call_pe2(pw, A_FN_GETVEHICLE, vp);
        uint64_t veh = *(uint64_t *)vp;
        if (plausible(veh) && actor_alive(veh)) {
            double vp_cur[3];
            if (actor_pos_mem(veh, vp_cur)) {
                double sx = g_pad_lx, sy = g_pad_ly;
                if (sx > -0.15 && sx < 0.15) sx = 0.0;
                if (sy > -0.15 && sy < 0.15) sy = 0.0;
                double step = (double)g_cfg.flight_speed_cms * 0.016;
                double nx = vp_cur[0] + (g_cb_f[0]*(-sy) + g_cb_r[0]*sx)*step;
                double ny = vp_cur[1] + (g_cb_f[1]*(-sy) + g_cb_r[1]*sx)*step;
                double nz = vp_cur[2] + (g_cb_f[2]*(-sy) + (g_pad_cross ? 1.0 : (g_pad_l3 ? -1.0 : 0.0)))*step;
                uint8_t tp[0x140] __attribute__((aligned(16))); memset(tp, 0, sizeof tp);
                double *loc = (double *)tp; loc[0]=nx; loc[1]=ny; loc[2]=nz; tp[0x118]=1;
                call_pe2(veh, A_FN_SETLOC, tp);
            }
        }
    }

    // 5. Auto Nearby Chests & Chest Exploit
    static uint64_t chest_next = 0;
    if ((g_cfg.auto_nearby_chests || g_cfg.chest_exploit) && pw && now_ms() >= chest_next) {
        chest_next = now_ms() + (uint64_t)(g_cfg.tp_delay_ms > 100 ? g_cfg.tp_delay_ms : 250);
        double max_r = (double)(g_cfg.chest_exploit ? g_cfg.farm_jump_m : g_cfg.open_radius_m) * 100.0;
        for (int i = 0; i < g_nchests; i++) {
            if (g_chests[i].open) continue;
            double dx = g_chests[i].x - g_me[0], dy = g_chests[i].y - g_me[1], dz = g_chests[i].z - g_me[2];
            double d = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
            if (d <= max_r) {
                if (g_cfg.chest_exploit && d > 250.0) {
                    uint8_t tp[0x140] __attribute__((aligned(16))); memset(tp, 0, sizeof tp);
                    double *l = (double *)tp; l[0]=g_chests[i].x; l[1]=g_chests[i].y; l[2]=g_chests[i].z + 110.0; tp[0x118]=1;
                    call_pe2(pw, A_FN_SETLOC, tp);
                }
                if (g_interact && fn_matches(A_FN_INTERACT, g_interact)) {
                    uint64_t comp = frd64(g_chests[i].obj + ACTOR_ROOT);
                    if (plausible(comp)) {
                        uint8_t ip[64] __attribute__((aligned(16))); memset(ip, 0, sizeof ip);
                        *(uint64_t *)ip = g_chests[i].obj;
                        *(uint64_t *)(ip + 8) = comp;
                        ip[16] = 2;
                        call_pe2(g_interact, A_FN_INTERACT, ip);
                    }
                }
                g_chests[i].open = 1; g_chests_opened++;
                break;
            }
        }
    }

    // 6. Insta Revive & Pilgrim Overdrive
    if (g_cfg.insta_revive && readable(A_FN_FORCEREVIVE, 8)) {
        uint64_t cm = frd64(g_pc + PC_CHEATMANAGER);
        if (plausible(cm) && fn_matches(A_FN_FORCEREVIVE, cm)) call_pe(cm, A_FN_FORCEREVIVE);
    }
    if (g_cfg.pilgrim_overdrive && readable(A_FN_PILGRIM_OD, 8)) {
        uint64_t pc_c = frd64(g_pc + 0x228); (void)pc_c;
    }
}

// ---- Bridge API for menu_ui.cpp ----
void wdb_call_pe2(uint64_t obj, uint64_t fn, void *params) { call_pe2(obj, fn, params); }
int  wdb_readable(uint64_t addr, uint64_t sz) { return readable(addr, sz); }
int  wdb_fn_matches(uint64_t fn, uint64_t obj) { find_super_off(); return fn_matches(fn, obj); }
uint64_t wdb_find_object(const char *name, const char *cls) { return find_object_by_text(name, cls); }
uint64_t wdb_get_pc(void) { return g_pc; }
void wdb_get_cv_size(uint64_t cv, int *sw, int *sh) {
    int w = 1920, h = 1080;
    if (plausible(cv) && fast_ok(cv + 0x30, 8)) {
        float x = f32_at(cv + 0x30), y = f32_at(cv + 0x34);
        if (x >= 320.f && y >= 240.f) { w = (int)x; h = (int)y; }
    }
    if (sw) *sw = w; if (sh) *sh = h;
}
void wdb_log(const char *msg) { logf_("%s", msg ? msg : ""); }

int wdb_collect_players(uint64_t cv, int sw, int sh, WdbPlr *out, int max_n) {
    (void)cv;
    if (!g_cam_ok || !out || max_n <= 0) return 0;
    double S = sw / 1920.0; if (S < 0.6) S = 0.6; if (S > 1.8) S = 1.8;
    int cnt = 0;
    for (int i = 0; i < g_nplr && cnt < max_n; i++) {
        const WPlr *p = &g_plrs[i];
        if (!p->have || !p->alive || p->local) continue;
        WdbPlr ep; memset(&ep, 0, sizeof ep);
        ep.valid = 1; ep.bot = p->bot; ep.bot_known = p->bot_known; ep.dbno = p->dbno;
        ep.vis = p->vis; ep.vis_ok = p->vis_ok; ep.hpk = p->hpk;
        ep.hp = p->hp; ep.hpmax = p->hpmax; ep.sh = p->sh; ep.shmax = p->shmax;
        ep.wx = p->x; ep.wy = p->y; ep.wz = p->z; ep.yaw_deg = p->yaw;
        ep.dist_m = (float)(__builtin_sqrt((double)p->d2) / 100.0);
        snprintf(ep.name, sizeof ep.name, "%s", p->name);

        // Live 16-bone Follow-Rig + Box projection
        uint64_t mesh = frd64(p->pawn + ACTOR_MESH);
        if (plausible(mesh) && actor_alive(mesh)) {
            for (int k = 0; k < WDB_NBONES; k++) {
                double wb[3];
                if (pe_bone(mesh, g_bone_idx[k], wb) && wdb_project(wb[0], wb[1], wb[2], sw, sh, &ep.b2d[k][0], &ep.b2d[k][1]))
                    ep.bn_mask |= (1u << k);
            }
        }
        double hx, hy, fx, fy;
        if (wdb_project(p->x, p->y, p->z + 92.0, sw, sh, &hx, &hy) &&
            wdb_project(p->x, p->y, p->z - 88.0, sw, sh, &fx, &fy) && fy > hy + 2.0) {
            ep.h = fy - hy; ep.w = ep.h * 0.48; ep.sx = (hx + fx) * 0.5; ep.sy = (hy + fy) * 0.5;
            ep.x = ep.sx - ep.w * 0.5; ep.y = hy; ep.on_screen = 1;
            if (g_cfg.box_style == 2) {
                double r = 38.0; int ok3 = 1;
                double cpts[8][3] = {
                    {p->x-r,p->y-r,p->z-88},{p->x+r,p->y-r,p->z-88},{p->x+r,p->y+r,p->z-88},{p->x-r,p->y+r,p->z-88},
                    {p->x-r,p->y-r,p->z+92},{p->x+r,p->y-r,p->z+92},{p->x+r,p->y+r,p->z+92},{p->x-r,p->y+r,p->z+92}
                };
                for (int q = 0; q < 8; q++) if (!wdb_project(cpts[q][0], cpts[q][1], cpts[q][2], sw, sh, &ep.box3d[q][0], &ep.box3d[q][1])) ok3 = 0;
                ep.box3d_ok = ok3;
            }
        }
        out[cnt++] = ep;
    }
    return cnt;
}

int wdb_collect_world(uint64_t cv, int sw, int sh, WdbWorldItem *out, int max_n) {
    (void)cv;
    if (!g_cam_ok || !out || max_n <= 0) return 0;
    double max_uu = (double)(g_cfg.scan_range_m > 30 ? g_cfg.scan_range_m : 200) * 100.0;
    int cnt = 0;
    if (g_cfg.chest_esp || g_cfg.open_radar) {
        for (int i = 0; i < g_nchests && cnt < max_n; i++) {
            double dx = g_chests[i].x - g_cam_loc[0], dy = g_chests[i].y - g_cam_loc[1], dz = g_chests[i].z - g_cam_loc[2];
            double d = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
            if (d > max_uu) continue;
            double sx = 0, sy = 0;
            int vis = wdb_project(g_chests[i].x, g_chests[i].y, g_chests[i].z + 40.0, sw, sh, &sx, &sy);
            if (!vis && !g_cfg.open_radar) continue;
            out[cnt++] = (WdbWorldItem){ 0, g_chests[i].open, g_chests[i].x, g_chests[i].y, g_chests[i].z, sx, sy, 0, 0, 0, (int)(d / 100.0), "Chest" };
        }
    }
    if (g_cfg.vehicle_esp || g_cfg.open_radar) {
        for (int i = 0; i < g_nvehs && cnt < max_n; i++) {
            double dx = g_vehs[i].x - g_cam_loc[0], dy = g_vehs[i].y - g_cam_loc[1], dz = g_vehs[i].z - g_cam_loc[2];
            double d = __builtin_sqrt(dx*dx + dy*dy + dz*dz);
            if (d > max_uu) continue;
            double sx = 0, sy = 0, tx = 0, ty = 0;
            if (!wdb_project(g_vehs[i].x, g_vehs[i].y, g_vehs[i].z + 60.0, sw, sh, &sx, &sy) && !g_cfg.open_radar) continue;
            int ht = wdb_project(g_vehs[i].x, g_vehs[i].y, g_vehs[i].z + 1200.0, sw, sh, &tx, &ty);
            out[cnt++] = (WdbWorldItem){ 1, 0, g_vehs[i].x, g_vehs[i].y, g_vehs[i].z, sx, sy, tx, ty, ht, (int)(d / 100.0), "Vehicle" };
        }
    }
    return cnt;
}

void wdb_pull(WdbState *s) {
    if (!s) return;
    g_cfg.version_str = BUILD_VER;
    g_cfg.ingame = g_ingame; g_cfg.cam_ok = g_cam_ok; g_cfg.live_fps = g_live_fps;
    g_cfg.cam_fov = g_cam_fov; g_cfg.cb_k = g_cb_k;
    g_cfg.cam_x = g_cam_loc[0]; g_cfg.cam_y = g_cam_loc[1]; g_cfg.cam_z = g_cam_loc[2]; g_cfg.cam_yaw = g_cam_rot[1];
    g_cfg.chests_opened = g_chests_opened; g_cfg.clover_rewards = g_clover_rewards;
    g_cfg.pad_buttons = (int)g_pad_buttons;
    int keep_tab = s->active_tab;
    *s = g_cfg;
    s->active_tab = keep_tab;
}
void wdb_push(const WdbState *s) {
    if (!s) return;
    int was_open = g_cfg.menu_open;
    g_cfg = *s;
    if (was_open && !g_cfg.menu_open) g_tapout_until = now_ms() + 350;
}
void wdb_action(const char *cmd) {
    if (!cmd) return;
    if (!strcmp(cmd, "reset_chests")) { g_nvis_chests = 0; for (int i = 0; i < g_nchests; i++) g_chests[i].open = 0; }
    else if (!strcmp(cmd, "tpchest")) {
        uint64_t pw = pawn_fast();
        if (pw && g_nchests > 0) {
            uint8_t tp[0x140] __attribute__((aligned(16))); memset(tp, 0, sizeof tp);
            double *l = (double *)tp; l[0]=g_chests[0].x; l[1]=g_chests[0].y; l[2]=g_chests[0].z + 110.0; tp[0x118]=1;
            call_pe2(pw, A_FN_SETLOC, tp);
        }
    } else if (!strcmp(cmd, "stop")) {
        g_cfg.memory_aim = g_cfg.silent_aim = g_cfg.magic_bullet = g_cfg.bullet_tp = 0;
        g_cfg.speedhack = g_cfg.fast_pickaxe = g_cfg.rapid_fire = g_cfg.instant_reload = 0;
        g_cfg.no_recoil = g_cfg.no_spread = g_cfg.fov_changer = g_cfg.vehicle_fly = 0;
    }
}

int wdb_cfg_save(void) {
    char buf[1024];
    int n = snprintf(buf, sizeof buf,
        "autoload=%d\ntheme=%d\nopen_bind=%d\nwm_on=%d\nfps_show=%d\nopen_radar=%d\n"
        "memory_aim=%d\nsilent_aim=%d\nmagic_bullet=%d\nbullet_tp=%d\naim_fov=%d\nsmoothing=%d\n"
        "esp=%d\nbox_style=%d\nskeleton=%d\nnames=%d\nhealth=%d\ndistance=%d\noutlines=%d\nsnap=%d\n"
        "rgb=%d\nesp_r=%d\nesp_g=%d\nesp_b=%d\ncrosshair=%d\nchest_esp=%d\nvehicle_esp=%d\n"
        "no_recoil=%d\nno_spread=%d\nrapid_fire=%d\ninstant_reload=%d\nspeedhack=%d\nfov_changer=%d\n",
        g_cfg.cfg_autoload, g_cfg.theme, g_cfg.open_bind, g_cfg.wm_on, g_cfg.fps_show, g_cfg.open_radar,
        g_cfg.memory_aim, g_cfg.silent_aim, g_cfg.magic_bullet, g_cfg.bullet_tp, g_cfg.aim_fov, g_cfg.smoothing,
        g_cfg.esp_enabled, g_cfg.box_style, g_cfg.skeleton, g_cfg.names, g_cfg.health_bars, g_cfg.distance, g_cfg.outlines, g_cfg.snaplines,
        g_cfg.rgb_esp, g_cfg.esp_r, g_cfg.esp_g, g_cfg.esp_b, g_cfg.crosshair, g_cfg.chest_esp, g_cfg.vehicle_esp,
        g_cfg.no_recoil, g_cfg.no_spread, g_cfg.rapid_fire, g_cfg.instant_reload, g_cfg.speedhack, g_cfg.fov_changer);
    int fd = sceKernelOpen(CFG_FILE, 0x0001 | 0x0200 | 0x0400, 0666);
    if (fd < 0) { snprintf(g_cfg.cfg_status, sizeof g_cfg.cfg_status, "ERR SAVE"); return 0; }
    int w = (int)sceKernelWrite(fd, buf, (size_t)n); sceKernelClose(fd);
    snprintf(g_cfg.cfg_status, sizeof g_cfg.cfg_status, w == n ? "SAVED" : "ERR");
    Notify(TEX_ICON_SYSTEM, "#GetSmackd 2.0: Config Saved!");
    return w == n;
}
int wdb_cfg_load(void) {
    char buf[1024];
    int fd = sceKernelOpen(CFG_FILE, 0x0000, 0);
    if (fd < 0) { snprintf(g_cfg.cfg_status, sizeof g_cfg.cfg_status, "NONE"); return 0; }
    int r = (int)sceKernelRead(fd, buf, sizeof buf - 1); sceKernelClose(fd);
    if (r <= 0) return 0;
    buf[r] = 0;
    for (char *p = buf; *p; ) {
        while (*p == '\n' || *p == '\r' || *p == ' ') p++;
        if (!*p) break;
        char *eq = strchr(p, '='), *nl = strchr(p, '\n');
        if (!nl) nl = p + strlen(p);
        if (eq && eq < nl) {
            *eq = 0; int v = atoi(eq + 1);
            if (!strcmp(p, "theme")) g_cfg.theme = v;
            else if (!strcmp(p, "open_bind")) g_cfg.open_bind = v;
            else if (!strcmp(p, "memory_aim")) g_cfg.memory_aim = v;
            else if (!strcmp(p, "silent_aim")) g_cfg.silent_aim = v;
            else if (!strcmp(p, "magic_bullet")) g_cfg.magic_bullet = v;
            else if (!strcmp(p, "bullet_tp")) g_cfg.bullet_tp = v;
            else if (!strcmp(p, "aim_fov")) g_cfg.aim_fov = v;
            else if (!strcmp(p, "esp")) g_cfg.esp_enabled = v;
            else if (!strcmp(p, "box_style")) g_cfg.box_style = v;
            else if (!strcmp(p, "skeleton")) g_cfg.skeleton = v;
            else if (!strcmp(p, "rgb")) g_cfg.rgb_esp = v;
            else if (!strcmp(p, "open_radar")) g_cfg.open_radar = v;
            else if (!strcmp(p, "chest_esp")) g_cfg.chest_esp = v;
            else if (!strcmp(p, "vehicle_esp")) g_cfg.vehicle_esp = v;
            else if (!strcmp(p, "no_recoil")) g_cfg.no_recoil = v;
            else if (!strcmp(p, "no_spread")) g_cfg.no_spread = v;
            else if (!strcmp(p, "rapid_fire")) g_cfg.rapid_fire = v;
            else if (!strcmp(p, "instant_reload")) g_cfg.instant_reload = v;
            else if (!strcmp(p, "speedhack")) g_cfg.speedhack = v;
            else if (!strcmp(p, "fov_changer")) g_cfg.fov_changer = v;
        }
        p = *nl ? nl + 1 : nl;
    }
    snprintf(g_cfg.cfg_status, sizeof g_cfg.cfg_status, "LOADED");
    return 1;
}
void wdb_cfg_reset(void) {
    g_cfg.memory_aim = g_cfg.silent_aim = g_cfg.esp_enabled = g_cfg.skeleton = 0;
    g_cfg.speedhack = g_cfg.rapid_fire = g_cfg.instant_reload = g_cfg.no_recoil = g_cfg.no_spread = 0;
    snprintf(g_cfg.cfg_status, sizeof g_cfg.cfg_status, "RESET");
}

// ---- HUD PostRender + Canvas + Input Hooks ----
static uint64_t hud_orig_of(uint64_t vt) {
    for (int i = 0; i < 8; i++) if (g_hpat[i].vt == vt && g_hpat[i].orig) return g_hpat[i].orig;
    for (int i = 0; i < 8; i++) if (g_hpat[i].orig) return g_hpat[i].orig;
    return 0;
}
static int hud_has_vt(uint64_t vt) {
    for (int i = 0; i < 8; i++) if (g_hpat[i].vt == vt) return 1;
    return 0;
}
static void hud_render_hook(void *self) {
    if (!plausible((uint64_t)self)) return;
    uint64_t vt = frd64((uint64_t)self);
    uint64_t orig = hud_orig_of(vt);
    phase_set(PH_HUD, "hud_orig");
    if (orig && readable(orig, 8)) ((hud_render_t)orig)(self);
    uint64_t cv = frd64((uint64_t)self + HUD_CANVAS);
    if (!plausible(cv) || !obj_is_class(cv, "canvas")) { phase_set(PH_IDLE, "hud_nocv"); return; }

    static uint64_t fps_t0 = 0; static int fps_c = 0;
    uint64_t now = now_ms(); fps_c++;
    if (!fps_t0) fps_t0 = now;
    else if (now - fps_t0 >= 500) { g_live_fps = (int)((fps_c * 1000ULL) / (now - fps_t0)); fps_c = 0; fps_t0 = now; }

    int sw, sh; wdb_get_cv_size(cv, &sw, &sh);
    if (g_ingame) { phase_set(PH_HUD, "esp_cam"); esp_prepare_cam(cv, sw, sh); }
    static int first_hud = 0;
    if (!first_hud) { first_hud = 1; logf_("GetSmackd2: first HUD PostRender (%dx%d)", sw, sh); crash_snapshot("first_hud", 0); }
    phase_set(PH_UI, g_cfg.menu_open ? "ui_menu" : "ui_hud");
    g_rendering = 1;
    wdb_ui_render(cv);
    g_rendering = 0;
    phase_set(PH_IDLE, "hud_done");
}

static void pad_install_tapout(void);

static void toggle_menu(const char *src) {
    g_cfg.menu_open = !g_cfg.menu_open;
    if (!g_cfg.menu_open) g_tapout_until = now_ms() + 350;
    logf_("GetSmackd2: menu %s (%s)", g_cfg.menu_open ? "OPEN" : "CLOSE", src);
    crash_snapshot(g_cfg.menu_open ? "menu_open" : "menu_close", 0);
}

static void poll_share_options_gt(void) {
    static int was_down = 0, s_sp_tries = 0;
    static uint64_t s_last_poll = 0, s_last_find = 0;
    if (!g_pc || g_cfg.open_bind != 0) { was_down = 0; return; }
    uint64_t t = now_ms();
    if (t - s_last_poll < 30) return;
    s_last_poll = t;
    if (!readable(A_FN_ISKEYDOWN, 8) || !fn_matches(A_FN_ISKEYDOWN, g_pc)) { was_down = 0; return; }
    if ((!g_fn_sp_l || !g_fn_sp_r) && s_sp_tries < 3 && (t - s_last_find >= 2000)) {
        s_sp_tries++; s_last_find = t;
        if (!g_fn_sp_l) g_fn_sp_l = find_fname_index("Gamepad_Special_Left");
        if (!g_fn_sp_r) g_fn_sp_r = find_fname_index("Gamepad_Special_Right");
    }
    if (!g_fn_sp_l || !g_fn_sp_r) return;
    uint8_t p1[0x20] __attribute__((aligned(16))); memset(p1, 0, sizeof p1); *(uint32_t *)p1 = g_fn_sp_l;
    call_pe2(g_pc, A_FN_ISKEYDOWN, p1);
    uint8_t p2[0x20] __attribute__((aligned(16))); memset(p2, 0, sizeof p2); *(uint32_t *)p2 = g_fn_sp_r;
    call_pe2(g_pc, A_FN_ISKEYDOWN, p2);
    int down = (p1[0x18] && p2[0x18]) ? 1 : 0;
    if (down && !was_down) toggle_menu("Special_LR");
    was_down = down;
}

static void game_tick(void) {
    static uint64_t slow_t = 0;
    uint64_t t = now_ms();
    phase_set(PH_TICK, "poll_keys");
    poll_share_options_gt();
    if (g_cfg.menu_open && !g_pad_hooked) { phase_set(PH_PAD, "tapout_gt"); pad_install_tapout(); }

    uint64_t pw = pawn_fast();
    uint64_t lvl = g_pc ? frd64(g_pc + OBJ_OUTER) : 0;
    uint64_t w   = plausible(lvl) ? frd64(lvl + 0xc8) : 0;
    int now_ig = (plausible(pw) && actor_alive(pw) && plausible(w)) ? 1 : 0;
    if (now_ig != g_ingame) {
        g_ingame = now_ig; g_nplr = 0; g_nchests = 0; g_nvehs = 0; g_silent_ok = 0;
        logf_("GetSmackd2: state -> %s (pc=%lx w=%lx)", g_ingame ? "IN-GAME" : "LOBBY", g_pc, w);
        crash_snapshot(g_ingame ? "enter_game" : "enter_lobby", 0);
    }

    if (t - slow_t > 2000) {
        slow_t = t;
        phase_set(PH_TICK, "resolve_pc");
        if (resolve_pc()) {
            resolve_runtime_assets();
            for (int i = 0; i < 3; i++) {
                static const uint64_t HOFF[3] = { 0x318, 0x328, 0x308 };
                uint64_t h = frd64(g_pc + HOFF[i]);
                if (plausible(h) && g_hud_cls && is_sub_of(frd64(h + OBJ_CLASS), g_hud_cls)) {
                    uint64_t vt = frd64(h);
                    if (!hud_has_vt(vt) && readable(vt + HUD_RENDER_SLOT, 8)) {
                        uint64_t cur = frd64(vt + HUD_RENDER_SLOT);
                        uint64_t orig = 0;
                        if (cur != (uint64_t)&hud_render_hook && patch_qword(vt + HUD_RENDER_SLOT, (uint64_t)&hud_render_hook, &orig)) {
                            for (int s = 0; s < 8; s++) {
                                if (!g_hpat[s].vt) { g_hpat[s].vt = vt; g_hpat[s].slot = vt + HUD_RENDER_SLOT; g_hpat[s].orig = orig; break; }
                            }
                            logf_("GetSmackd2: hooked AHUD::PostRender vt=%lx orig=%lx", vt, orig);
                        }
                    }
                    break;
                }
            }
            uint64_t pcvt = frd64(g_pc);
            if (plausible(pcvt) && readable(pcvt + 0x7e8, 8)) {
                uint64_t gcur = frd64(pcvt + 0x7e8);
                if (gcur != (uint64_t)&gvp_hook && readable(gcur, 8)) {
                    if (!g_gvp_orig) g_gvp_orig = (gvp_t)gcur;
                    patch_qword(pcvt + 0x7e8, (uint64_t)&gvp_hook, 0);
                }
            }
        }
    }

    if (!g_ingame) { phase_set(PH_IDLE, "lobby"); return; }
    phase_set(PH_PLR, "refresh_players");   refresh_players();
    phase_set(PH_WORLD, "refresh_world");   refresh_world();
    phase_set(PH_AIM, "aim_tick");          aim_tick();
    phase_set(PH_MODS, "mods_tick");        mods_tick();
    phase_set(PH_IDLE, "tick_done");
}

static void pe_hook(void *self, void *fn, void *params) {
    if (g_rendering) { ((pe_fn_t)g_pe_stub)(self, fn, params); return; }
    static uint64_t tid[8]; static uint32_t tcnt[8], tcalls = 0;
    uint64_t me = (uint64_t)scePthreadSelf();
    int idx = 0; for (; idx < 8 && tid[idx]; idx++) if (tid[idx] == me) break;
    if (idx < 8) { tid[idx] = me; tcnt[idx]++; }
    if (++tcalls >= 15000) {
        int b = 0; for (int k = 1; k < 8; k++) if (tcnt[k] > tcnt[b]) b = k;
        g_gt = tid[b]; memset(tid, 0, sizeof tid); memset(tcnt, 0, sizeof tcnt); tcalls = 0;
    }
    if (g_gt && me == g_gt && __atomic_exchange_n(&g_busy, 1, __ATOMIC_ACQ_REL) == 0) {
        g_pe_ring[g_pe_ri++ & (PE_RING - 1)] = (typeof(g_pe_ring[0])){ (uint64_t)fn, (uint64_t)self };
        game_tick();
        __atomic_store_n(&g_busy, 0, __ATOMIC_RELEASE);
    }

    if (g_cfg.no_camera_shake && ((uint64_t)fn == A_FN_STARTSHAKE1 || (uint64_t)fn == A_FN_STARTSHAKE2)) return;

    ((pe_fn_t)g_pe_stub)(self, fn, params);
    if (g_gt && me == g_gt) projectile_tp_pe((uint64_t)self);

    // Track Clover Event Rewards (BPS_Event_PrizeEarned) with safe 1-time cached NamePool lookup
    if (g_ingame && plausible((uint64_t)fn)) {
        static uint32_t s_prize_fn = 0; static int s_prize_tries = 0; static uint64_t s_prize_t = 0;
        if (!s_prize_fn && s_prize_tries < 2) {
            uint64_t t = now_ms();
            if (t - s_prize_t >= 5000) { s_prize_t = t; s_prize_tries++; s_prize_fn = find_fname_index("BPS_Event_PrizeEarned"); }
        }
        if (s_prize_fn && (uint32_t)frd64((uint64_t)fn + OBJ_NAME) == s_prize_fn) g_clover_rewards++;
    }
}

// ---- libScePad Reader + Safe 16-byte Stub Tapout ----
static int tapout_active(void) { return g_cfg.menu_open || (g_tapout_until && now_ms() < g_tapout_until); }
static void pad_neutral(OrbisPadData *d) {
    d->buttons = 0;
    d->leftStick.x = 128; d->leftStick.y = 128;
    d->rightStick.x = 128; d->rightStick.y = 128;
    d->analogButtons.l2 = 0; d->analogButtons.r2 = 0;
    d->touch.fingers = 0;
}
static int32_t pad_rs_common(int32_t h, OrbisPadData *d, int32_t ext) {
    int32_t r = p_rs_impl ? p_rs_impl(h, d, ext) : -1;
    if (r == 0 && d && tapout_active()) { pad_neutral(d); g_pad_neutralised++; }
    return r;
}
static int32_t pad_rd_common(int32_t h, OrbisPadData *d, int32_t n, int32_t ext) {
    int32_t r = p_rd_impl ? p_rd_impl(h, d, n, ext) : -1;
    if (r >= 0 && d && tapout_active()) {
        int32_t k = (n > 0 && n <= ORBIS_PAD_MAX_DATA_NUM) ? n : 1;
        for (int32_t i = 0; i < k; i++) pad_neutral(d + i);
        g_pad_neutralised++;
    }
    return r;
}
static int32_t pad_rs_hook(int32_t h, OrbisPadData *d) { return pad_rs_common(h, d, 0); }
static int32_t pad_rsx_hook(int32_t h, OrbisPadData *d) { return pad_rs_common(h, d, 1); }
static int32_t pad_rd_hook(int32_t h, OrbisPadData *d, int32_t n) { return pad_rd_common(h, d, n, 0); }
static int32_t pad_rdx_hook(int32_t h, OrbisPadData *d, int32_t n) { return pad_rd_common(h, d, n, 1); }

typedef struct { uint64_t impl; int kind, ext; } pad_stub_t;
static int pad_parse_stub(uint64_t addr, pad_stub_t *out) {
    if (!addr || !readable(addr, 16)) return 0;
    const uint8_t *p = (const uint8_t *)addr;
    int kind, ext; uint64_t at;
    if (p[0] == 0x31 && p[1] == 0xd2) { kind = 0; ext = 0; at = addr + 2; }
    else if (p[0] == 0x31 && p[1] == 0xc9) { kind = 1; ext = 0; at = addr + 2; }
    else if (p[0] == 0xba && p[1] == 1 && p[2] == 0 && p[3] == 0 && p[4] == 0) { kind = 0; ext = 1; at = addr + 5; }
    else if (p[0] == 0xb9 && p[1] == 1 && p[2] == 0 && p[3] == 0 && p[4] == 0) { kind = 1; ext = 1; at = addr + 5; }
    else return 0;
    if (!readable(at, 5) || *(const uint8_t *)at != 0xe9) return 0;
    int32_t rel; memcpy(&rel, (const void *)(at + 1), 4);
    uint64_t impl = at + 5 + (int64_t)rel;
    if (!readable(impl, 16)) return 0;
    out->impl = impl; out->kind = kind; out->ext = ext;
    return 1;
}
static int pad_write_stub(uint64_t addr, void *hook) {
    if (addr & 7) return 0;
    const uint8_t *p = (const uint8_t *)addr;
    int jmp_end = (p[0] == 0x31) ? 7 : 10;
    if (jmp_end <= 8) {
        if (!patch_qword(addr + 8, (uint64_t)hook, 0)) return 0;
        if (!patch_qword(addr, 0x90900000000225ffULL, 0)) return 0;
    } else {
        uint8_t patch[16]; memset(patch, 0x90, sizeof patch);
        patch[0] = 0xff; patch[1] = 0x25; memcpy(patch + 6, &hook, 8);
        if (!patch_bytes(addr, patch, sizeof patch)) return 0;
    }
    return 1;
}
static void pad_install_tapout(void) {
    if (g_pad_hooked || !p_readstate) return;
    g_pad_hooked = 1;
    uint64_t cand[12]; int nc = 0;
    uint64_t rs0 = (uint64_t)p_readstate, rd0 = (uint64_t)p_read_export;
    for (int i = 0; i < 4; i++) cand[nc++] = rs0 + (uint64_t)i * 0x10;
    if (rd0) for (int i = 0; i < 4; i++) cand[nc++] = rd0 + (uint64_t)i * 0x10;
    if (p_readstate_ext) cand[nc++] = (uint64_t)p_readstate_ext;
    if (p_read_ext) cand[nc++] = (uint64_t)p_read_ext;

    uint64_t impl_state = 0, impl_count = 0;
    pad_stub_t s;
    if (pad_parse_stub(rs0, &s)) { if (s.kind == 0) impl_state = s.impl; else impl_count = s.impl; }
    if (rd0 && pad_parse_stub(rd0, &s)) { if (s.kind == 0) impl_state = s.impl; else impl_count = s.impl; }
    if (!impl_state && !impl_count) { logf_("tapout: no 16-byte pad stub found (rs=%p)", p_readstate); return; }

    int n = 0;
    for (int i = 0; i < nc; i++) {
        int dup = 0; for (int j = 0; j < i; j++) if (cand[j] == cand[i]) dup = 1;
        if (dup || !pad_parse_stub(cand[i], &s)) continue;
        if (s.impl != (s.kind == 0 ? impl_state : impl_count)) continue;
        if (s.kind == 0) p_rs_impl = (int32_t (*)(int32_t, OrbisPadData *, int32_t))s.impl;
        else             p_rd_impl = (int32_t (*)(int32_t, OrbisPadData *, int32_t, int32_t))s.impl;
        void *hook = (s.kind == 0) ? (s.ext ? (void *)&pad_rsx_hook : (void *)&pad_rs_hook)
                                   : (s.ext ? (void *)&pad_rdx_hook : (void *)&pad_rd_hook);
        if (pad_write_stub(cand[i], hook)) n++;
    }
    logf_("tapout: %d stubs patched (rs=%lx rd=%lx)", n, (uint64_t)p_rs_impl, (uint64_t)p_rd_impl);
}

uint32_t wdb_pop_menu_pulse(void) {
    return __atomic_exchange_n(&g_pending_pulse, 0, __ATOMIC_ACQ_REL);
}

static void pad_init_and_tick(void) {
    if (g_pad < 0) {
        OrbisKernelModule mods[256]; size_t n = 0;
        if (sceKernelGetModuleList(mods, 256, &n) == 0) {
            for (size_t i = 0; i < n; i++) {
                OrbisKernelModuleInfo mi; memset(&mi, 0, sizeof mi); mi.size = sizeof mi;
                if (sceKernelGetModuleInfo(mods[i], &mi) == 0 && strstri(mi.name, "libScePad")) {
                    void *p = 0, *pg = 0, *prd = 0, *prse = 0, *prde = 0;
                    if (sceKernelDlsym(mods[i], "scePadReadState", &p) == 0) p_readstate = (int32_t (*)(int32_t, OrbisPadData *))p;
                    if (sceKernelDlsym(mods[i], "scePadGetHandle", &pg) == 0) p_gethandle = (int32_t (*)(OrbisUserServiceUserId, int32_t, int32_t))pg;
                    if (sceKernelDlsym(mods[i], "scePadRead", &prd) == 0) p_read_export = (int32_t (*)(int32_t, OrbisPadData *, int32_t))prd;
                    if (sceKernelDlsym(mods[i], "scePadReadStateExt", &prse) == 0) p_readstate_ext = (int32_t (*)(int32_t, uint32_t, OrbisPadData *))prse;
                    if (sceKernelDlsym(mods[i], "scePadReadExt", &prde) == 0) p_read_ext = (int32_t (*)(int32_t, uint32_t, OrbisPadData *, int32_t))prde;
                    break;
                }
            }
        }
        OrbisUserServiceUserId uid = 0;
        if (p_gethandle && sceUserServiceGetInitialUser(&uid) == 0) g_pad = p_gethandle(uid, 0, 0);
        if (g_pad < 0 || !p_readstate) return;
        logf_("GetSmackd2: pad handle=%d rs=%p", g_pad, p_readstate);
    }

    OrbisPadData d; memset(&d, 0, sizeof d);
    int32_t r = p_rs_impl ? p_rs_impl(g_pad, &d, 0) : p_readstate(g_pad, &d);
    if (r != 0) { g_pad = -1; return; }

    g_pad_buttons = d.buttons;
    g_pad_l2 = ((d.buttons & ORBIS_PAD_BUTTON_L2) || d.analogButtons.l2 > 0x30) ? 1 : 0;
    g_pad_r2 = ((d.buttons & ORBIS_PAD_BUTTON_R2) || d.analogButtons.r2 > 0x30) ? 1 : 0;
    g_pad_lx = ((float)d.leftStick.x - 128.0f) / 128.0f;
    g_pad_ly = ((float)d.leftStick.y - 128.0f) / 128.0f;
    g_pad_cross = (d.buttons & ORBIS_PAD_BUTTON_CROSS) ? 1 : 0;
    g_pad_l3 = (d.buttons & ORBIS_PAD_BUTTON_L3) ? 1 : 0;
    if (g_pad_r2) g_pad_r2_until = now_ms() + 200;

    static uint32_t prev_btn = 0, rep_btn = 0; static uint64_t rep_next = 0;
    static int prev_open = 0;
    uint32_t edge = d.buttons & ~prev_btn; prev_btn = d.buttons;

    // Default Multi-Bind: R1+Square OR L1+Options OR Touchpad+Options OR Intercept(Share)+Options
    int combo_r1sq = ((d.buttons & (ORBIS_PAD_BUTTON_R1 | ORBIS_PAD_BUTTON_SQUARE)) == (ORBIS_PAD_BUTTON_R1 | ORBIS_PAD_BUTTON_SQUARE));
    int combo_l1op = ((d.buttons & (ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_OPTIONS)) == (ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_OPTIONS));
    int combo_tpop = ((d.buttons & ORBIS_PAD_BUTTON_OPTIONS) && (d.buttons & (ORBIS_PAD_BUTTON_TOUCH_PAD | 0x80000000u)));
    int open_hit = 0;
    if (g_cfg.open_bind == 0)      open_hit = (combo_r1sq || combo_l1op || combo_tpop) ? 1 : 0;
    else if (g_cfg.open_bind == 1) open_hit = (d.buttons & ORBIS_PAD_BUTTON_TOUCH_PAD) ? 1 : 0;
    else if (g_cfg.open_bind == 2) open_hit = combo_r1sq ? 1 : 0;
    else if (g_cfg.open_bind == 3) open_hit = combo_l1op ? 1 : 0;

    int toggled = 0;
    if (open_hit && !prev_open) { toggle_menu(combo_r1sq ? "R1+Sq" : (combo_l1op ? "L1+Opts" : "PadCombo")); toggled = 1; }
    prev_open = open_hit;

    if (g_cfg.menu_open && !toggled) {
        const uint32_t rmask = ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT;
        uint32_t pulse = edge, held = d.buttons & rmask; uint64_t now = now_ms();
        if (edge & rmask) { rep_btn = edge & rmask; rep_next = now + 260; }
        else if (held & rep_btn) { if (now >= rep_next) { pulse |= rep_btn; rep_next = now + 75; } }
        else rep_btn = 0;
        if (pulse) __atomic_fetch_or(&g_pending_pulse, pulse, __ATOMIC_RELAXED);
    } else rep_btn = 0;
}

static void *worker_thread(void *arg) {
    (void)arg;
    uint64_t start = now_ms() + START_DELAY_MS;
    static uint64_t last_stall = 0;
    for (;;) {
        sceKernelUsleep(PAD_POLL_MS * 1000);
        if (!g_hooked && now_ms() >= start) {
            uint64_t ch = rd64(A_GOBJECTS), c0 = plausible(ch) ? rd64(ch) : 0;
            if (plausible(c0) && readable(c0, 65536ULL * 24) && readable(A_PROCESSEVENT, 16)) {
                Detour_Construct(&g_det_pe, DetourMode_x64);
                g_pe_stub = Detour_DetourFunction(&g_det_pe, A_PROCESSEVENT, (void *)&pe_hook);
                if (g_pe_stub) {
                    g_hooked = 1;
                    logf_("GetSmackd2: ProcessEvent detour ok (%p)", g_pe_stub);
                    crash_snapshot("hooked", 0);
                }
            }
        }
        int ph = g_phase;
        if (ph != PH_IDLE && g_phase_since && now_ms() - g_phase_since > 1200 && now_ms() - last_stall > 3000) {
            last_stall = now_ms();
            crash_snapshot("watchdog_stall", 1);
        }
        pad_init_and_tick();
    }
    return 0;
}

int32_t attr_public plugin_load(int32_t argc, const char *argv[]) {
    (void)argc; (void)argv;
    sceKernelMkdir(BASE_DIR, 0777);
    boot_mark('A');
    struct proc_info pi;
    if (sys_sdk_proc_info(&pi) != 0) return 0;
    g_supported_title = (!strcmp(pi.titleid, "CUSA07022") || !strcmp(pi.titleid, "CUSA07669") || !strcmp(pi.titleid, "CUSA07822"));
    logf_("==== #GetSmackd %s (%s v%s) ====", BUILD_VER, pi.titleid, pi.version);
    crash_snapshot("boot", 0);
    if (!g_supported_title) { logf_("Title %s unsupported", pi.titleid); return 0; }

    wdb_cfg_load();
    Notify(TEX_ICON_SYSTEM, "#GetSmackd 2.1 Loaded! R1+Square or L1+Options = Menu");
    OrbisPthread t1;
    scePthreadCreate(&t1, NULL, worker_thread, NULL, "getsmackd2_w");
    boot_mark('F');
    return 0;
}

int32_t attr_public plugin_unload(int32_t argc, const char *argv[]) {
    (void)argc; (void)argv;
    for (int i = 0; i < 8; i++) if (g_hpat[i].slot && g_hpat[i].orig) patch_qword(g_hpat[i].slot, g_hpat[i].orig, 0);
    if (g_pc && g_gvp_orig) {
        uint64_t vt = frd64(g_pc);
        if (plausible(vt)) patch_qword(vt + 0x7e8, (uint64_t)g_gvp_orig, 0);
    }
    return 0;
}
s32 attr_module_hidden module_start(s64 argc, const void *args) { (void)argc; (void)args; return 0; }
s32 attr_module_hidden module_stop(s64 argc, const void *args) { (void)argc; (void)args; return 0; }
