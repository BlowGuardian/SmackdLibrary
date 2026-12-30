// smackdthemeshell/src/main.cpp
// C++17 / GoldHEN SceShellUI 1:1 Xbox 360 NXE/Blades/Metro + Stealth Server Shell PRX / PS4 SceShellUI
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <GoldHEN/Common.h>
#include <GoldHEN/Detour.h>
#include <orbis/Pad.h>
#include <orbis/Sysmodule.h>
#include <orbis/libkernel.h>

#include "theme_ipc.hpp"

#define attr_public __attribute__((visibility("default")))

extern "C" {
attr_public const char* g_pluginName = "Smackd Xbox 360 & Stealth Shell";
attr_public const char* g_pluginDesc = "1:1 Xbox 360 NXE/Blades Home Replacement + Stealth Servers + Custom Toasts";
attr_public const char* g_pluginAuth = "Smackd";
attr_public uint32_t g_pluginVersion = 0x00000200;
}

namespace {

// ─── Constants ───────────────────────────────────────────────────────────────

constexpr uint32_t kPageSize     = 0x4000;
constexpr int      kOrbisRdOnly  = 0x0000;
constexpr int      kOrbisWrOnly  = 0x0001;
constexpr int      kOrbisRdWr    = 0x0002;
constexpr int      kOrbisAppend  = 0x0008;
constexpr int      kOrbisCreat   = 0x0200;
constexpr int      kOrbisTrunc   = 0x0400;
constexpr int      kProtRead     = 0x01;
constexpr int      kProtWrite    = 0x02;
constexpr int      kProtExec     = 0x04;
constexpr int      kMapShared    = 0x0001;
constexpr uint32_t kMaxBootLog   = 256u * 1024u;
constexpr uint32_t kMaxGcHandles = 192u;
constexpr float    kSafeX        = 48.0f;
constexpr float    kSafeY        = 28.0f;

#define PAGE_ALIGN(addr) (reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(addr) & ~(static_cast<uintptr_t>(kPageSize) - 1)))

// ─── Crash Breadcrumbs & Async-Safe Crash Dump ───────────────────────────────

volatile const char* g_stage    = "init";
volatile const char* g_action   = "none";
volatile int         g_in_crash = 0;
int                  g_pid      = 0;

struct CrashSigInfo {
    int   si_signo;
    int   si_errno;
    int   si_code;
    void* si_addr;
};

typedef void (*SigInfoHandlerFn)(int, void*, void*);
typedef int  (*SigActionFn)(int, const void*, void*);
typedef void (*SignalResetFn)(int, void*);
typedef int  (*RaiseFn)(int);

SigActionFn   g_fn_sigaction = nullptr;
SignalResetFn g_fn_signal    = nullptr;
RaiseFn       g_fn_raise     = nullptr;

struct RawSigAction {
    union {
        void (*sa_handler)(int);
        SigInfoHandlerFn sa_sigaction;
    };
    int sa_flags;
    uint64_t sa_mask[2];
};

constexpr int kSigSegv     = 11;
constexpr int kSigBus      = 10;
constexpr int kSigIll      = 4;
constexpr int kSigAbrt     = 6;
constexpr int kSigFpe      = 8;
constexpr int kSaSigInfo   = 0x0040;
constexpr int kSaResetHand = 0x0004;

#define SET_TRACE(st, act) do { g_stage = (st); g_action = (act); } while (0)

void WriteHexU64(char* dst, uint64_t v) {
    static const char kHex[] = "0123456789ABCDEF";
    dst[0] = '0'; dst[1] = 'x';
    for (int i = 0; i < 16; ++i) dst[2 + i] = kHex[(v >> ((15 - i) * 4)) & 0xFu];
    dst[18] = '\0';
}

void WriteCrashDump(int sig, void* infoPtr) {
    if (__atomic_exchange_n(&g_in_crash, 1, __ATOMIC_ACQ_REL) != 0) return;
    sceKernelMkdir(SMKD_THEME_DIR, 0777);
    sceKernelMkdir(SMKD_THEME_LOGS_DIR, 0777);
    int fd = sceKernelOpen(SMKD_SHELL_CRASH_LOG, kOrbisWrOnly | kOrbisCreat | kOrbisAppend, 0666);
    if (fd >= 0) {
        char buf[640];
        int p = 0;
        auto appStr = [&](const char* s) {
            if (!s) s = "(null)";
            while (*s && p < static_cast<int>(sizeof(buf)) - 2) buf[p++] = *s++;
        };
        auto appHex = [&](uint64_t val) {
            char h[20];
            WriteHexU64(h, val);
            appStr(h);
        };
        appStr("=== SmackdThemeShell CRASH ===\nsignal=");
        switch (sig) {
            case kSigSegv: appStr("SIGSEGV"); break;
            case kSigBus:  appStr("SIGBUS");  break;
            case kSigIll:  appStr("SIGILL");  break;
            case kSigAbrt: appStr("SIGABRT"); break;
            case kSigFpe:  appStr("SIGFPE");  break;
            default:       appStr("SIG?");    break;
        }
        appStr(" stage=");
        appStr(const_cast<const char*>(g_stage));
        appStr(" action=");
        appStr(const_cast<const char*>(g_action));
        appStr("\n");
        if (infoPtr) {
            const CrashSigInfo* info = reinterpret_cast<const CrashSigInfo*>(infoPtr);
            appStr("code=");
            appHex(static_cast<uint64_t>(info->si_code));
            appStr(" addr=");
            appHex(reinterpret_cast<uint64_t>(info->si_addr));
            appStr("\n");
        }
        appStr("================================\n");
        sceKernelWrite(fd, buf, static_cast<size_t>(p));
        sceKernelFsync(fd);
        sceKernelClose(fd);
    }
}

void CrashSignalHandler(int sig, void* info, void* uctx) {
    (void)uctx;
    WriteCrashDump(sig, info);
    if (g_fn_signal) g_fn_signal(sig, nullptr);
    if (g_fn_raise) g_fn_raise(sig);
}

void InstallCrashHandlers() {
    void* saSym = nullptr;
    void* sigSym = nullptr;
    void* raiseSym = nullptr;
    if (sceKernelDlsym(0x2001, "sigaction", &saSym) == 0 && saSym) g_fn_sigaction = reinterpret_cast<SigActionFn>(saSym);
    if (sceKernelDlsym(0x2001, "signal", &sigSym) == 0 && sigSym) g_fn_signal = reinterpret_cast<SignalResetFn>(sigSym);
    if (sceKernelDlsym(0x2001, "raise", &raiseSym) == 0 && raiseSym) g_fn_raise = reinterpret_cast<RaiseFn>(raiseSym);
    if (!g_fn_sigaction) return;

    RawSigAction sa{};
    sa.sa_sigaction = CrashSignalHandler;
    sa.sa_flags = kSaSigInfo | kSaResetHand;
    g_fn_sigaction(kSigSegv, &sa, nullptr);
    g_fn_sigaction(kSigBus,  &sa, nullptr);
    g_fn_sigaction(kSigIll,  &sa, nullptr);
    g_fn_sigaction(kSigAbrt, &sa, nullptr);
    g_fn_sigaction(kSigFpe,  &sa, nullptr);
}

// ─── File Logging ────────────────────────────────────────────────────────────

int      g_boot_fd    = -1;
uint32_t g_boot_bytes = 0;

void EnsureLogDirs() {
    sceKernelMkdir("/user/data/GoldHEN", 0777);
    sceKernelMkdir("/user/data/GoldHEN/plugins", 0777);
    sceKernelMkdir(SMKD_THEME_DIR, 0777);
    sceKernelMkdir(SMKD_THEME_LOGS_DIR, 0777);
    sceKernelMkdir(SMKD_THEME_PROFILES_DIR, 0777);
    sceKernelMkdir(SMKD_THEME_ASSETS_DIR, 0777);
}

void OpenBootLog() {
    EnsureLogDirs();
    if (g_boot_fd >= 0) return;
    g_boot_fd = sceKernelOpen(SMKD_SHELL_BOOT_LOG, kOrbisWrOnly | kOrbisCreat | kOrbisTrunc, 0666);
    g_boot_bytes = 0;
}

void LogLine(const char* tag, const char* fmt, ...) {
    if (g_boot_fd < 0) return;
    char buf[640];
    uint64_t us = sceKernelGetProcessTime();
    uint32_t sec = static_cast<uint32_t>(us / 1000000ull);
    uint32_t ms  = static_cast<uint32_t>((us / 1000ull) % 1000ull);
    int n = snprintf(buf, sizeof(buf), "[%4u.%03u][%s] ", sec, ms, tag);
    if (n < 0) n = 0;
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(buf + n, sizeof(buf) - static_cast<size_t>(n) - 2, fmt, ap);
    va_end(ap);
    if (m > 0) n += m;
    if (n > static_cast<int>(sizeof(buf)) - 2) n = static_cast<int>(sizeof(buf)) - 2;
    buf[n++] = '\n';
    if (g_boot_bytes + static_cast<uint32_t>(n) > kMaxBootLog) {
        sceKernelClose(g_boot_fd);
        g_boot_fd = sceKernelOpen(SMKD_SHELL_BOOT_LOG, kOrbisWrOnly | kOrbisCreat | kOrbisTrunc, 0666);
        g_boot_bytes = 0;
        if (g_boot_fd < 0) return;
    }
    sceKernelWrite(g_boot_fd, buf, static_cast<size_t>(n));
    sceKernelFsync(g_boot_fd);
    g_boot_bytes += static_cast<uint32_t>(n);
}

void LogEvent(const char* fmt, ...) {
    int fd = sceKernelOpen(SMKD_SHELL_EVENTS_LOG, kOrbisWrOnly | kOrbisCreat | kOrbisAppend, 0666);
    if (fd < 0) return;
    char buf[512];
    uint64_t sec = sceKernelGetProcessTime() / 1000000ull;
    int n = snprintf(buf, sizeof(buf), "[%4llu] ", static_cast<unsigned long long>(sec));
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(buf + n, sizeof(buf) - static_cast<size_t>(n) - 2, fmt, ap);
    va_end(ap);
    if (m > 0) n += m;
    if (n > static_cast<int>(sizeof(buf)) - 2) n = static_cast<int>(sizeof(buf)) - 2;
    buf[n++] = '\n';
    sceKernelWrite(fd, buf, static_cast<size_t>(n));
    sceKernelClose(fd);
}

// ─── Dynamic Mono ABI ────────────────────────────────────────────────────────

struct MonoDomain;
struct MonoAssembly;
struct MonoImage;
struct MonoClass;
struct MonoMethod;
struct MonoMethodSignature;
struct MonoProperty;
struct MonoString;
struct MonoThread;

struct MonoVTable {
    MonoClass* klass;
};

struct MonoObject {
    MonoVTable* vtable;
    void*       synchronisation;
};

struct MonoApi {
    MonoDomain*   (*get_root_domain)(void);
    MonoThread*   (*thread_attach)(MonoDomain*);
    MonoAssembly* (*domain_assembly_open)(MonoDomain*, const char*);
    MonoImage*    (*assembly_get_image)(MonoAssembly*);
    MonoClass*    (*class_from_name)(MonoImage*, const char*, const char*);
    MonoClass*    (*class_get_parent)(MonoClass*);
    MonoMethod*   (*class_get_method_from_name)(MonoClass*, const char*, int);
    MonoMethod*   (*class_get_methods)(MonoClass*, void**);
    MonoProperty* (*class_get_property_from_name)(MonoClass*, const char*);
    MonoProperty* (*class_get_properties)(MonoClass*, void**);
    const char*   (*property_get_name)(MonoProperty*);
    MonoMethod*   (*property_get_get_method)(MonoProperty*);
    MonoMethod*   (*property_get_set_method)(MonoProperty*);
    const char*   (*method_get_name)(MonoMethod*);
    MonoMethodSignature* (*method_signature)(MonoMethod*);
    uint32_t      (*signature_get_param_count)(MonoMethodSignature*);
    MonoObject*   (*runtime_invoke)(MonoMethod*, void*, void**, MonoObject**);
    MonoObject*   (*object_new)(MonoDomain*, MonoClass*);
    void          (*runtime_object_init)(MonoObject*);
    MonoString*   (*string_new)(MonoDomain*, const char*);
    void*         (*object_unbox)(MonoObject*);
    uint32_t      (*gchandle_new)(MonoObject*, int);
    void          (*gchandle_free)(uint32_t);
    void*         (*aot_get_method)(MonoDomain*, MonoMethod*);
    void*         (*compile_method)(MonoMethod*);
};

MonoApi g_mono{};
int     g_mono_handle = -1;

typedef int32_t (*GetModuleListInternalFn)(OrbisKernelModule*, size_t, size_t*);

bool ResolveMonoApi() {
    SET_TRACE("S2:mono_resolve", "scan_modules");
    OrbisKernelModule handles[512];
    size_t count = 0;

    GetModuleListInternalFn getListInt = nullptr;
    void* sym = nullptr;
    if (sceKernelDlsym(0x2001, "sceKernelGetModuleListInternal", &sym) == 0 && sym) {
        getListInt = reinterpret_cast<GetModuleListInternalFn>(sym);
    }

    int rc = -1;
    if (getListInt) {
        rc = getListInt(handles, 512, &count);
        LogLine("BOOT", "sceKernelGetModuleListInternal rc=0x%08X count=%u", static_cast<unsigned>(rc), static_cast<unsigned>(count));
    }
    if (rc != 0 || count == 0) {
        rc = sceKernelGetModuleList(handles, 512, &count);
        LogLine("BOOT", "sceKernelGetModuleList rc=0x%08X count=%u", static_cast<unsigned>(rc), static_cast<unsigned>(count));
    }
    if (rc != 0 || count == 0) return false;

    for (size_t i = 0; i < count && i < 512; ++i) {
        OrbisKernelModuleInfo info{};
        info.size = sizeof(info);
        if (sceKernelGetModuleInfo(handles[i], &info) != 0) continue;
        void* p = nullptr;
        if (sceKernelDlsym(handles[i], "mono_get_root_domain", &p) == 0 && p) {
            g_mono_handle = handles[i];
            g_mono.get_root_domain = reinterpret_cast<MonoDomain*(*)(void)>(p);
            LogLine("BOOT", "Found Mono in module 0x%X (%s)", handles[i], info.name);
            break;
        }
    }
    if (g_mono_handle < 0) {
        LogLine("ERR", "mono_get_root_domain not found");
        return false;
    }

    auto res = [&](const char* name, auto& fn, bool required) -> bool {
        void* p = nullptr;
        if (sceKernelDlsym(g_mono_handle, name, &p) == 0 && p) {
            fn = reinterpret_cast<decltype(fn)>(p);
            return true;
        }
        LogLine(required ? "ERR" : "WARN", "dlsym(%s) missing", name);
        return !required;
    };

    bool ok = true;
    ok &= res("mono_thread_attach",               g_mono.thread_attach, true);
    ok &= res("mono_domain_assembly_open",        g_mono.domain_assembly_open, true);
    ok &= res("mono_assembly_get_image",          g_mono.assembly_get_image, true);
    ok &= res("mono_class_from_name",             g_mono.class_from_name, true);
    ok &= res("mono_class_get_method_from_name",  g_mono.class_get_method_from_name, true);
    ok &= res("mono_class_get_property_from_name",g_mono.class_get_property_from_name, true);
    ok &= res("mono_property_get_get_method",     g_mono.property_get_get_method, true);
    ok &= res("mono_property_get_set_method",     g_mono.property_get_set_method, true);
    ok &= res("mono_runtime_invoke",              g_mono.runtime_invoke, true);
    ok &= res("mono_object_new",                  g_mono.object_new, true);
    ok &= res("mono_runtime_object_init",         g_mono.runtime_object_init, true);
    ok &= res("mono_string_new",                  g_mono.string_new, true);
    ok &= res("mono_gchandle_new",                g_mono.gchandle_new, true);
    ok &= res("mono_gchandle_free",               g_mono.gchandle_free, true);
    res("mono_class_get_parent",      g_mono.class_get_parent, false);
    res("mono_class_get_methods",     g_mono.class_get_methods, false);
    res("mono_class_get_properties",  g_mono.class_get_properties, false);
    res("mono_property_get_name",     g_mono.property_get_name, false);
    res("mono_method_get_name",       g_mono.method_get_name, false);
    res("mono_method_signature",      g_mono.method_signature, false);
    res("mono_signature_get_param_count", g_mono.signature_get_param_count, false);
    res("mono_object_unbox",          g_mono.object_unbox, false);
    res("mono_aot_get_method",        g_mono.aot_get_method, false);
    res("mono_compile_method",        g_mono.compile_method, false);
    return ok;
}

// ─── Config & Game Library Parser ────────────────────────────────────────────

struct RGBA {
    float r, g, b, a;
};

RGBA HexToRgba(uint32_t argb) {
    float a = static_cast<float>((argb >> 24) & 0xFFu) / 255.0f;
    float r = static_cast<float>((argb >> 16) & 0xFFu) / 255.0f;
    float g = static_cast<float>((argb >> 8) & 0xFFu) / 255.0f;
    float b = static_cast<float>(argb & 0xFFu) / 255.0f;
    return {r, g, b, a};
}

struct ShellTheme {
    uint32_t revision       = 0;
    char     preset_name[48] = "NiNJA NXE";

    int      notif_style    = SMKD_NOTIF_STEALTH_BAR;
    int      notif_pos      = SMKD_POS_TOP_RIGHT;
    int      notif_dur_ms   = 4500;
    int      notif_w        = 640;
    int      notif_h        = 98;
    int      notif_border_w = 2;
    float    notif_opacity  = 0.96f;
    int      notif_suppress = 1;
    uint32_t notif_bg       = 0xF5121024u;
    uint32_t notif_border   = 0xFF9D4EDDu;
    uint32_t notif_accent   = 0xFF00F0FFu;
    uint32_t notif_title_c  = 0xFFFFFFFFu;
    uint32_t notif_body_c   = 0xFFE8EEF8u;
    char     notif_badge[16]  = "NiNJA";
    char     notif_prefix[48] = "NiNJA Live";

    int      bar_mode       = SMKD_BAR_TOP;
    int      bar_h          = 48;
    float    bar_opacity    = 0.94f;
    int      bar_show_clock = 1;
    int      bar_show_tag   = 1;
    uint32_t bar_bg         = 0xF2121024u;
    uint32_t bar_accent     = 0xFF9D4EDDu;
    uint32_t bar_text       = 0xFFFFFFFFu;
    char     bar_left[64]   = "NiNJA STEALTH v3.8  |  KV: UNBANNED  |  DAYS: LIFETIME";
    char     bar_right[64]  = "Smackd (12450G)";

    int      guide_mode     = SMKD_GUIDE_COMBO_TOGGLE;
    int      guide_side     = 0;
    int      guide_w        = 480;
    uint32_t guide_bg       = 0xF6121024u;
    uint32_t guide_border   = 0xFF00F0FFu;
    uint32_t guide_accent   = 0xFF9D4EDDu;
    uint32_t guide_text     = 0xFFFFFFFFu;
    char     guide_title[48]    = "NiNJA Guide";
    char     guide_subtitle[64] = "Smackd  |  12450G  |  NiNJA";

    int      frame_mode     = SMKD_FRAME_TOP_BOT;
    int      frame_thick    = 3;
    uint32_t frame_color    = 0xFF9D4EDDu;
    uint32_t tint_color     = 0x00121024u;
    float    tint_opacity   = 0.08f;

    int      dash_card      = 1;
    uint32_t dash_bg        = 0xF2121024u;
    uint32_t dash_accent    = 0xFF9D4EDDu;
    float    dash_opacity   = 0.88f;

    int      x360_style     = SMKD_X360_NXE;
    int      stealth_server = SMKD_STEALTH_NINJA;
    char     gamertag[24]   = "Smackd";
    int      gamerscore     = 12450;

    char     scene_target[32] = "auto";
};

ShellTheme g_theme{};
ShellTheme g_pending_theme{};

struct ShellGame {
    char title_id[16];
    char title[64];
    char icon_path[128];
};

constexpr int kMaxShellGames = 8;
ShellGame g_games[kMaxShellGames];
int       g_game_count = 0;

uint32_t ParseU32(const char* s) {
    if (!s) return 0;
    uint32_t v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10u + static_cast<uint32_t>(*s - '0'); ++s; }
    return v;
}

int ParseInt(const char* s) {
    if (!s) return 0;
    bool neg = false;
    if (*s == '-') { neg = true; ++s; } else if (*s == '+') { ++s; }
    int v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); ++s; }
    return neg ? -v : v;
}

float ParseFloat(const char* s) {
    if (!s) return 0.0f;
    bool neg = false;
    if (*s == '-') { neg = true; ++s; } else if (*s == '+') { ++s; }
    float v = 0.0f;
    while (*s >= '0' && *s <= '9') { v = v * 10.0f + static_cast<float>(*s - '0'); ++s; }
    if (*s == '.') {
        ++s;
        float scale = 0.1f;
        while (*s >= '0' && *s <= '9') { v += static_cast<float>(*s - '0') * scale; scale *= 0.1f; ++s; }
    }
    return neg ? -v : v;
}

uint32_t ParseHex32(const char* s, uint32_t fallback) {
    if (!s || !*s) return fallback;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    else if (s[0] == '#') s += 1;
    uint32_t v = 0;
    int digits = 0;
    while (*s) {
        char c = *s++;
        uint32_t d = 0;
        if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') d = 10u + static_cast<uint32_t>(c - 'a');
        else if (c >= 'A' && c <= 'F') d = 10u + static_cast<uint32_t>(c - 'A');
        else break;
        v = (v << 4) | d;
        ++digits;
    }
    return digits > 0 ? v : fallback;
}

int ClampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
float ClampFloat(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

void CopyStr(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    strncpy(dst, src, cap - 1);
    dst[cap - 1] = '\0';
}

bool LoadThemeConfig(ShellTheme& out) {
    int fd = sceKernelOpen(SMKD_THEME_CFG_PATH, kOrbisRdOnly, 0);
    if (fd < 0) return false;
    char buf[4096];
    int64_t n = sceKernelRead(fd, buf, sizeof(buf) - 1);
    sceKernelClose(fd);
    if (n <= 0) return false;
    buf[n] = '\0';

    ShellTheme next = out;
    char* cur = buf;
    while (cur && *cur) {
        while (*cur == '\r' || *cur == '\n') ++cur;
        if (!*cur) break;
        char* nl = cur;
        while (*nl && *nl != '\r' && *nl != '\n') ++nl;
        char saved = *nl;
        *nl = '\0';
        char* line = cur;
        cur = saved ? (nl + 1) : nl;

        if (line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char* k = line;
        const char* v = eq + 1;

        if      (strcmp(k, "revision") == 0)       next.revision = ParseU32(v);
        else if (strcmp(k, "preset_name") == 0)    CopyStr(next.preset_name, sizeof(next.preset_name), v);
        else if (strcmp(k, "notif_style") == 0)    next.notif_style = ClampInt(ParseInt(v), 0, 3);
        else if (strcmp(k, "notif_pos") == 0)      next.notif_pos = ClampInt(ParseInt(v), 0, 5);
        else if (strcmp(k, "notif_dur_ms") == 0)   next.notif_dur_ms = ClampInt(ParseInt(v), 1500, 15000);
        else if (strcmp(k, "notif_w") == 0)        next.notif_w = ClampInt(ParseInt(v), 360, 1100);
        else if (strcmp(k, "notif_h") == 0)        next.notif_h = ClampInt(ParseInt(v), 64, 220);
        else if (strcmp(k, "notif_border_w") == 0) next.notif_border_w = ClampInt(ParseInt(v), 0, 8);
        else if (strcmp(k, "notif_opacity") == 0)  next.notif_opacity = ClampFloat(ParseFloat(v), 0.1f, 1.0f);
        else if (strcmp(k, "notif_suppress") == 0) next.notif_suppress = ParseInt(v) ? 1 : 0;
        else if (strcmp(k, "notif_bg") == 0)       next.notif_bg = ParseHex32(v, next.notif_bg);
        else if (strcmp(k, "notif_border") == 0)   next.notif_border = ParseHex32(v, next.notif_border);
        else if (strcmp(k, "notif_accent") == 0)   next.notif_accent = ParseHex32(v, next.notif_accent);
        else if (strcmp(k, "notif_title_c") == 0)  next.notif_title_c = ParseHex32(v, next.notif_title_c);
        else if (strcmp(k, "notif_body_c") == 0)   next.notif_body_c = ParseHex32(v, next.notif_body_c);
        else if (strcmp(k, "notif_badge") == 0)    CopyStr(next.notif_badge, sizeof(next.notif_badge), v);
        else if (strcmp(k, "notif_prefix") == 0)   CopyStr(next.notif_prefix, sizeof(next.notif_prefix), v);
        else if (strcmp(k, "bar_mode") == 0)       next.bar_mode = ClampInt(ParseInt(v), 0, 2);
        else if (strcmp(k, "bar_h") == 0)          next.bar_h = ClampInt(ParseInt(v), 28, 96);
        else if (strcmp(k, "bar_opacity") == 0)    next.bar_opacity = ClampFloat(ParseFloat(v), 0.1f, 1.0f);
        else if (strcmp(k, "bar_show_clock") == 0) next.bar_show_clock = ParseInt(v) ? 1 : 0;
        else if (strcmp(k, "bar_show_tag") == 0)   next.bar_show_tag = ParseInt(v) ? 1 : 0;
        else if (strcmp(k, "bar_bg") == 0)         next.bar_bg = ParseHex32(v, next.bar_bg);
        else if (strcmp(k, "bar_accent") == 0)     next.bar_accent = ParseHex32(v, next.bar_accent);
        else if (strcmp(k, "bar_text") == 0)       next.bar_text = ParseHex32(v, next.bar_text);
        else if (strcmp(k, "bar_left") == 0)       CopyStr(next.bar_left, sizeof(next.bar_left), v);
        else if (strcmp(k, "bar_right") == 0)      CopyStr(next.bar_right, sizeof(next.bar_right), v);
        else if (strcmp(k, "guide_mode") == 0)     next.guide_mode = ClampInt(ParseInt(v), 0, 2);
        else if (strcmp(k, "guide_side") == 0)     next.guide_side = ParseInt(v) ? 1 : 0;
        else if (strcmp(k, "guide_w") == 0)        next.guide_w = ClampInt(ParseInt(v), 320, 680);
        else if (strcmp(k, "guide_bg") == 0)       next.guide_bg = ParseHex32(v, next.guide_bg);
        else if (strcmp(k, "guide_border") == 0)   next.guide_border = ParseHex32(v, next.guide_border);
        else if (strcmp(k, "guide_accent") == 0)   next.guide_accent = ParseHex32(v, next.guide_accent);
        else if (strcmp(k, "guide_text") == 0)     next.guide_text = ParseHex32(v, next.guide_text);
        else if (strcmp(k, "guide_title") == 0)    CopyStr(next.guide_title, sizeof(next.guide_title), v);
        else if (strcmp(k, "guide_subtitle") == 0) CopyStr(next.guide_subtitle, sizeof(next.guide_subtitle), v);
        else if (strcmp(k, "frame_mode") == 0)     next.frame_mode = ClampInt(ParseInt(v), 0, 2);
        else if (strcmp(k, "frame_thick") == 0)    next.frame_thick = ClampInt(ParseInt(v), 1, 16);
        else if (strcmp(k, "frame_color") == 0)    next.frame_color = ParseHex32(v, next.frame_color);
        else if (strcmp(k, "tint_color") == 0)     next.tint_color = ParseHex32(v, next.tint_color);
        else if (strcmp(k, "tint_opacity") == 0)   next.tint_opacity = ClampFloat(ParseFloat(v), 0.0f, 0.45f);
        else if (strcmp(k, "dash_card") == 0)      next.dash_card = ClampInt(ParseInt(v), 0, 2);
        else if (strcmp(k, "dash_bg") == 0)        next.dash_bg = ParseHex32(v, next.dash_bg);
        else if (strcmp(k, "dash_accent") == 0)    next.dash_accent = ParseHex32(v, next.dash_accent);
        else if (strcmp(k, "dash_opacity") == 0)   next.dash_opacity = ClampFloat(ParseFloat(v), 0.0f, 0.95f);
        else if (strcmp(k, "x360_style") == 0)     next.x360_style = ClampInt(ParseInt(v), 0, 3);
        else if (strcmp(k, "stealth_server") == 0) next.stealth_server = ClampInt(ParseInt(v), 0, 5);
        else if (strcmp(k, "gamertag") == 0)       CopyStr(next.gamertag, sizeof(next.gamertag), v);
        else if (strcmp(k, "gamerscore") == 0)     next.gamerscore = ClampInt(ParseInt(v), 0, 999999);
        else if (strcmp(k, "scene_target") == 0)   CopyStr(next.scene_target, sizeof(next.scene_target), v);
    }
    out = next;
    return true;
}

void LoadGamesIndex() {
    g_game_count = 0;
    int fd = sceKernelOpen(SMKD_THEME_GAMES_PATH, kOrbisRdOnly, 0);
    if (fd >= 0) {
        char buf[4096];
        int64_t n = sceKernelRead(fd, buf, sizeof(buf) - 1);
        sceKernelClose(fd);
        if (n > 0) {
            buf[n] = '\0';
            char* cur = buf;
            while (cur && *cur && g_game_count < kMaxShellGames) {
                while (*cur == '\r' || *cur == '\n') ++cur;
                if (!*cur) break;
                char* nl = cur;
                while (*nl && *nl != '\r' && *nl != '\n') ++nl;
                char saved = *nl;
                *nl = '\0';
                char* line = cur;
                cur = saved ? (nl + 1) : nl;

                char* s1 = strchr(line, '|');
                if (!s1) continue;
                *s1 = '\0';
                char* s2 = strchr(s1 + 1, '|');
                if (s2) *s2 = '\0';
                CopyStr(g_games[g_game_count].title_id, sizeof(g_games[0].title_id), line);
                CopyStr(g_games[g_game_count].title,    sizeof(g_games[0].title),    s1 + 1);
                CopyStr(g_games[g_game_count].icon_path,sizeof(g_games[0].icon_path), s2 ? (s2 + 1) : "");
                ++g_game_count;
            }
        }
    }
    if (g_game_count == 0) {
        static const char* kDefTid[5] = { "CUSA07022", "CUSA00419", "CUSA02290", "SMKD00004", "SMKD00005" };
        static const char* kDefNom[5] = { "Fortnite", "Grand Theft Auto V", "Call of Duty: BO3", "#GetSmackd FN Loader", "#GetSmackd Themes" };
        for (int i = 0; i < 5; ++i) {
            CopyStr(g_games[i].title_id, sizeof(g_games[i].title_id), kDefTid[i]);
            CopyStr(g_games[i].title,    sizeof(g_games[i].title),    kDefNom[i]);
            g_games[i].icon_path[0] = '\0';
        }
        g_game_count = 5;
    }
}

// ─── PUI Infrastructure ──────────────────────────────────────────────────────

struct PUIColor { float r, g, b, a; };

MonoDomain* g_domain     = nullptr;
MonoImage*  g_pui_image  = nullptr;
MonoImage*  g_app_image  = nullptr;
const char* g_pui_ns     = nullptr;
char        g_scene_name[32] = "none";

MonoClass* g_cls_widget      = nullptr;
MonoClass* g_cls_panel       = nullptr;
MonoClass* g_cls_label       = nullptr;
MonoClass* g_cls_imagebox    = nullptr;
MonoClass* g_cls_imageasset  = nullptr;

MonoMethod* g_set_x          = nullptr;
MonoMethod* g_set_y          = nullptr;
MonoMethod* g_set_w          = nullptr;
MonoMethod* g_set_h          = nullptr;
MonoMethod* g_set_vis        = nullptr;
MonoMethod* g_set_alpha      = nullptr;
MonoMethod* g_set_text       = nullptr;
MonoMethod* g_set_bg_color   = nullptr;
MonoMethod* g_set_text_color = nullptr;
MonoMethod* g_set_halign     = nullptr;
MonoMethod* g_set_valign     = nullptr;
MonoMethod* g_set_img        = nullptr;
MonoMethod* g_asset_ctor     = nullptr;
MonoMethod* g_add_child      = nullptr;

uint32_t g_gc_handles[kMaxGcHandles];
uint32_t g_gc_count = 0;

// ─── Full 1:1 Xbox 360 Home Replacement Widgets (attached to TopMenu) ────────

MonoObject* g_topmenu_root_w = nullptr;
MonoObject* g_x360_root      = nullptr; // 1920x1080 opaque root inside TopMenu
MonoObject* g_x360_bg_panel  = nullptr;
MonoObject* g_x360_bg_img    = nullptr;
MonoObject* g_x360_wave_bar  = nullptr;
MonoObject* g_x360_orb_panel = nullptr;
MonoObject* g_x360_orb_img   = nullptr;
MonoObject* g_x360_hdr_title = nullptr;
MonoObject* g_x360_hdr_sub   = nullptr;
MonoObject* g_x360_card_rim  = nullptr;
MonoObject* g_x360_card_bg   = nullptr;
MonoObject* g_x360_card_gt   = nullptr;
MonoObject* g_x360_card_kv   = nullptr;
MonoObject* g_x360_crest_img = nullptr;

// NXE / Metro Channels (Left stack)
constexpr int kNumChannels = 4;
MonoObject* g_chan_bg[kNumChannels]  = {};
MonoObject* g_chan_bar[kNumChannels] = {};
MonoObject* g_chan_lbl[kNumChannels] = {};

// 5 Horizontal NXE / Blades Cards
constexpr int kNumCards = 5;
MonoObject* g_card_rim[kNumCards]   = {};
MonoObject* g_card_bg[kNumCards]    = {};
MonoObject* g_card_hdr[kNumCards]   = {};
MonoObject* g_card_img[kNumCards]   = {};
MonoObject* g_card_title[kNumCards] = {};
MonoObject* g_card_sub[kNumCards]   = {};

// 5 Vertical Classic Blades Tabs (when SMKD_X360_BLADES active)
MonoObject* g_blade_tab[kNumCards]     = {};
MonoObject* g_blade_accent[kNumCards]  = {};
MonoObject* g_blade_lbl[kNumCards]     = {};

MonoObject* g_x360_footer_bg  = nullptr;
MonoObject* g_x360_footer_lbl = nullptr;

// SystemOverlay Widgets (Toasts + Persistent Bar + Guide Blade + Safe Frame)
MonoObject* g_root_overlay   = nullptr;
MonoObject* g_tint_panel     = nullptr;
MonoObject* g_frame_t        = nullptr;
MonoObject* g_frame_b        = nullptr;
MonoObject* g_frame_l        = nullptr;
MonoObject* g_frame_r        = nullptr;

MonoObject* g_bar_bg         = nullptr;
MonoObject* g_bar_accent     = nullptr;
MonoObject* g_bar_left_lbl   = nullptr;
MonoObject* g_bar_right_lbl  = nullptr;

MonoObject* g_guide_border   = nullptr;
MonoObject* g_guide_bg       = nullptr;
MonoObject* g_guide_accent   = nullptr;
MonoObject* g_guide_title    = nullptr;
MonoObject* g_guide_sub      = nullptr;
MonoObject* g_guide_rows[5]  = {};
MonoObject* g_guide_foot     = nullptr;

MonoObject* g_notif_border   = nullptr;
MonoObject* g_notif_bg       = nullptr;
MonoObject* g_notif_accent   = nullptr;
MonoObject* g_notif_badge_bg = nullptr;
MonoObject* g_notif_badge_lb = nullptr;
MonoObject* g_notif_trophy   = nullptr;
MonoObject* g_notif_title_lb = nullptr;
MonoObject* g_notif_body_lb  = nullptr;
MonoObject* g_notif_prog     = nullptr;

// Live Interactive State inside Xbox 360 Home
bool g_main_hook_ok   = false;
bool g_widgets_ready  = false;
bool g_guide_open     = false;
bool g_stock_ps4_view = false;
int  g_cur_channel    = 1; // Default to Game Library (or 0 My Xbox)
int  g_cur_card       = 0;
volatile uint32_t g_want_launch_card = 0;
char g_cur_bg_loaded[128]    = "";
char g_cur_orb_loaded[128]   = "";
char g_cur_crest_loaded[128] = "";

// Pending state flags set by WorkerMain or PadHook, executed safely on UI thread
volatile uint32_t g_want_layout_apply = 0;
volatile uint32_t g_want_nav_refresh  = 0;
volatile uint32_t g_want_toast_show   = 0;
char              g_pending_toast_t[64]{};
char              g_pending_toast_b[256]{};
char              g_pending_toast_g[16]{};

void GcPin(MonoObject* obj) {
    if (!obj || g_gc_count >= kMaxGcHandles) return;
    g_gc_handles[g_gc_count++] = g_mono.gchandle_new(obj, 1);
}

void InvokeFloat(MonoMethod* m, MonoObject* obj, float val) {
    if (!m || !obj) return;
    void* args[] = { &val };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(m, obj, args, &exc);
}

void InvokeBool(MonoMethod* m, MonoObject* obj, bool val) {
    if (!m || !obj) return;
    uint32_t b = val ? 1u : 0u;
    void* args[] = { &b };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(m, obj, args, &exc);
}

void InvokeInt(MonoMethod* m, MonoObject* obj, int32_t val) {
    if (!m || !obj) return;
    void* args[] = { &val };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(m, obj, args, &exc);
}

void SetRect(MonoObject* obj, float x, float y, float w, float h) {
    InvokeFloat(g_set_x, obj, x);
    InvokeFloat(g_set_y, obj, y);
    InvokeFloat(g_set_w, obj, w);
    InvokeFloat(g_set_h, obj, h);
}

void SetVisible(MonoObject* obj, bool v) { InvokeBool(g_set_vis, obj, v); }
void SetAlpha(MonoObject* obj, float a)  { InvokeFloat(g_set_alpha, obj, ClampFloat(a, 0.0f, 1.0f)); }

void SetPanelColor(MonoObject* panel, uint32_t argb) {
    if (!g_set_bg_color || !panel) return;
    RGBA c = HexToRgba(argb);
    PUIColor pc{c.r, c.g, c.b, c.a};
    void* args[] = { &pc };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(g_set_bg_color, panel, args, &exc);
    if (exc) {
        LogLine("WARN", "BackgroundColor exception; disabling setter");
        g_set_bg_color = nullptr;
    }
}

void SetLabelColor(MonoObject* label, uint32_t argb) {
    if (!g_set_text_color || !label) return;
    RGBA c = HexToRgba(argb);
    PUIColor pc{c.r, c.g, c.b, c.a};
    void* args[] = { &pc };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(g_set_text_color, label, args, &exc);
    if (exc) {
        LogLine("WARN", "TextColor exception; disabling setter");
        g_set_text_color = nullptr;
    }
}

void SetLabelText(MonoObject* label, const char* text) {
    if (!g_set_text || !label || !text) return;
    MonoString* ms = g_mono.string_new(g_domain, text);
    if (!ms) return;
    void* args[] = { ms };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(g_set_text, label, args, &exc);
}

bool SetImageFile(MonoObject* imgBox, const char* path) {
    if (!imgBox || !path || !path[0] || !g_cls_imageasset || !g_asset_ctor || !g_set_img) return false;
    OrbisKernelStat st{};
    if (sceKernelStat(path, &st) != 0 || st.st_size <= 0) return false;
    MonoObject* asset = g_mono.object_new(g_domain, g_cls_imageasset);
    if (!asset) return false;
    MonoString* ms = g_mono.string_new(g_domain, path);
    if (!ms) return false;
    void* ctorArgs[] = { ms };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(g_asset_ctor, asset, ctorArgs, &exc);
    if (exc) {
        LogLine("WARN", "ImageAsset(%s) threw exception; fallback panels active", path);
        g_asset_ctor = nullptr;
        return false;
    }
    void* setArgs[] = { asset };
    exc = nullptr;
    g_mono.runtime_invoke(g_set_img, imgBox, setArgs, &exc);
    if (exc) {
        LogLine("WARN", "ImageBox.Image setter threw exception");
        g_set_img = nullptr;
        return false;
    }
    return true;
}

MonoObject* NewPanel() {
    if (!g_cls_panel) return nullptr;
    MonoObject* obj = g_mono.object_new(g_domain, g_cls_panel);
    if (!obj) return nullptr;
    g_mono.runtime_object_init(obj);
    GcPin(obj);
    return obj;
}

MonoObject* NewLabel(const char* text) {
    if (!g_cls_label) return nullptr;
    MonoObject* obj = g_mono.object_new(g_domain, g_cls_label);
    if (!obj) return nullptr;
    g_mono.runtime_object_init(obj);
    GcPin(obj);
    if (text) SetLabelText(obj, text);
    return obj;
}

MonoObject* NewImageBox() {
    if (!g_cls_imagebox) return nullptr;
    MonoObject* obj = g_mono.object_new(g_domain, g_cls_imagebox);
    if (!obj) return nullptr;
    g_mono.runtime_object_init(obj);
    GcPin(obj);
    return obj;
}

MonoMethod* FindMethodHierarchy(MonoClass* cls, const char* name, int nargs) {
    while (cls) {
        MonoMethod* m = g_mono.class_get_method_from_name(cls, name, nargs);
        if (m) return m;
        cls = g_mono.class_get_parent ? g_mono.class_get_parent(cls) : nullptr;
    }
    return nullptr;
}

bool AddChild(MonoObject* parent, MonoObject* child) {
    if (!parent || !child) return false;
    if (!g_add_child && parent->vtable && parent->vtable->klass) {
        static const char* kNames[] = {"AppendChild", "AddChildLast", "AddChild", nullptr};
        for (int i = 0; kNames[i]; ++i) {
            g_add_child = FindMethodHierarchy(parent->vtable->klass, kNames[i], 1);
            if (g_add_child) {
                LogLine("BOOT", "AddChild method = %s", kNames[i]);
                break;
            }
        }
    }
    if (!g_add_child) return false;
    void* args[] = { child };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(g_add_child, parent, args, &exc);
    return exc == nullptr;
}

MonoAssembly* TryOpenAssembly(const char* const* names) {
    for (int i = 0; names[i]; ++i) {
        MonoAssembly* a = g_mono.domain_assembly_open(g_domain, names[i]);
        if (a) return a;
    }
    return nullptr;
}

void PatchCheckRunningOnMainThread() {
    static const char* kNs[]  = {"Sce.PlayStation.PUI", "Sce.PlayStation.PUI.UI2", "Sce.PlayStation.HighLevel.UI2", "Sce.Vsh.ShellUI.AppSystem", nullptr};
    static const char* kCls[] = {"UISystem", "Application", "UIContext", nullptr};
    static const char* kMth[] = {"CheckRunningOnMainThread", "checkRunningOnMainThread", nullptr};
    MonoImage* imgs[] = {g_pui_image, g_app_image, nullptr};
    int patched = 0;
    for (int ii = 0; imgs[ii]; ++ii) {
        for (int ni = 0; kNs[ni]; ++ni) {
            for (int ci = 0; kCls[ci]; ++ci) {
                MonoClass* cls = g_mono.class_from_name(imgs[ii], kNs[ni], kCls[ci]);
                if (!cls) continue;
                for (int mi = 0; kMth[mi]; ++mi) {
                    MonoMethod* m = g_mono.class_get_method_from_name(cls, kMth[mi], -1);
                    if (!m) continue;
                    void* fn = g_mono.aot_get_method ? g_mono.aot_get_method(g_domain, m) : nullptr;
                    if (!fn && g_mono.compile_method) fn = g_mono.compile_method(m);
                    if (!fn) continue;
                    void* page = PAGE_ALIGN(fn);
                    sceKernelMprotect(page, kPageSize, kProtRead | kProtWrite | kProtExec);
                    *reinterpret_cast<volatile uint8_t*>(fn) = 0xC3; // ret
                    sceKernelMprotect(page, kPageSize, kProtRead | kProtExec);
                    LogLine("BOOT", "Patched %s.%s.%s -> ret", kNs[ni], kCls[ci], kMth[mi]);
                    ++patched;
                }
            }
        }
    }
    if (patched == 0) LogLine("WARN", "CheckRunningOnMainThread not found in PUI/App");
}

MonoObject* FindSceneRoots() {
    SET_TRACE("S4:scene_find", "lookup_layermanager");
    static const char* kLmNs[] = {"Sce.Vsh.ShellUI.AppSystem", "Sce.PlayStation.PUI", "Sce.PlayStation.PUI.UI2", "Sce.PlayStation.HighLevel.UI2", "", nullptr};
    static const char* kLmNames[] = {"LayerManager", "SceneManager", nullptr};
    MonoImage* imgs[] = {g_app_image, g_pui_image, nullptr};
    MonoClass* lmCls = nullptr;
    for (int ii = 0; imgs[ii] && !lmCls; ++ii) {
        for (int mn = 0; kLmNames[mn] && !lmCls; ++mn) {
            for (int ni = 0; kLmNs[ni] && !lmCls; ++ni) {
                lmCls = g_mono.class_from_name(imgs[ii], kLmNs[ni], kLmNames[mn]);
            }
        }
    }
    if (!lmCls) return nullptr;
    MonoMethod* findScene = g_mono.class_get_method_from_name(lmCls, "FindContainerSceneByPath", 1);
    if (!findScene) findScene = g_mono.class_get_method_from_name(lmCls, "FindScene", 1);
    if (!findScene) return nullptr;

    static const char* kCandidates[] = {"SystemOverlay", "TopMenu", nullptr};
    MonoObject* sysRoot = nullptr;
    for (int i = 0; kCandidates[i]; ++i) {
        MonoString* ms = g_mono.string_new(g_domain, kCandidates[i]);
        void* args[] = { ms };
        MonoObject* exc = nullptr;
        MonoObject* sc = g_mono.runtime_invoke(findScene, nullptr, args, &exc);
        if (!sc) continue;
        MonoClass* scCls = sc->vtable ? sc->vtable->klass : nullptr;
        MonoProperty* rootProp = scCls ? g_mono.class_get_property_from_name(scCls, "RootWidget") : nullptr;
        MonoMethod* getRoot = rootProp ? g_mono.property_get_get_method(rootProp) : nullptr;
        if (!getRoot) continue;
        MonoObject* rExc = nullptr;
        MonoObject* root = g_mono.runtime_invoke(getRoot, sc, nullptr, &rExc);
        LogLine("BOOT", "Scene '%s' sc=%p RootWidget=%p", kCandidates[i], static_cast<void*>(sc), static_cast<void*>(root));
        if (strcmp(kCandidates[i], "SystemOverlay") == 0) {
            sysRoot = root;
            CopyStr(g_scene_name, sizeof(g_scene_name), "SystemOverlay");
        } else if (strcmp(kCandidates[i], "TopMenu") == 0) {
            g_topmenu_root_w = root;
        }
    }
    return sysRoot ? sysRoot : g_topmenu_root_w;
}

bool CachePuiClassesAndProps() {
    SET_TRACE("S3:pui_lookup", "open_assemblies");
    static const char* kPuiNames[] = {"Sce.PlayStation.PUI", "Sce.PlayStation.PUI.dll", "Sce.PlayStation.HighLevel.UI2", "Sce.PlayStation.HighLevel.UI2.dll", nullptr};
    static const char* kAppNames[] = {"app", "app.exe", nullptr};
    static const char* kNs[]       = {"Sce.PlayStation.PUI.UI2", "Sce.PlayStation.HighLevel.UI2", nullptr};

    MonoAssembly* puiAsm = TryOpenAssembly(kPuiNames);
    if (!puiAsm) {
        const char* sb = sceKernelGetFsSandboxRandomWord();
        if (sb && sb[0]) {
            char p1[256], p2[256];
            snprintf(p1, sizeof(p1), "/%s/common/lib/Sce.PlayStation.PUI.dll", sb);
            snprintf(p2, sizeof(p2), "/%s/common/lib/Sce.PlayStation.HighLevel.UI2.dll", sb);
            const char* sbPaths[] = {p1, p2, nullptr};
            puiAsm = TryOpenAssembly(sbPaths);
        }
    }
    if (!puiAsm) return false;
    g_pui_image = g_mono.assembly_get_image(puiAsm);
    MonoAssembly* appAsm = TryOpenAssembly(kAppNames);
    g_app_image = appAsm ? g_mono.assembly_get_image(appAsm) : nullptr;

    for (int i = 0; kNs[i]; ++i) {
        g_cls_label = g_mono.class_from_name(g_pui_image, kNs[i], "Label");
        if (g_cls_label) { g_pui_ns = kNs[i]; break; }
    }
    if (!g_cls_label) return false;
    g_cls_widget     = g_mono.class_from_name(g_pui_image, g_pui_ns, "Widget");
    g_cls_panel      = g_mono.class_from_name(g_pui_image, g_pui_ns, "Panel");
    g_cls_imagebox   = g_mono.class_from_name(g_pui_image, g_pui_ns, "ImageBox");
    g_cls_imageasset = g_mono.class_from_name(g_pui_image, g_pui_ns, "ImageAsset");
    if (!g_cls_imageasset) g_cls_imageasset = g_mono.class_from_name(g_pui_image, "Sce.PlayStation.PUI", "ImageAsset");

    PatchCheckRunningOnMainThread();

    MonoClass* wCls = g_cls_widget ? g_cls_widget : g_cls_label;
    auto propSet = [&](MonoClass* c, const char* n) -> MonoMethod* {
        if (!c) return nullptr;
        MonoProperty* p = g_mono.class_get_property_from_name(c, n);
        return p ? g_mono.property_get_set_method(p) : nullptr;
    };
    g_set_x     = propSet(wCls, "X");
    g_set_y     = propSet(wCls, "Y");
    g_set_w     = propSet(wCls, "Width");
    g_set_h     = propSet(wCls, "Height");
    g_set_vis   = propSet(wCls, "Visible");
    if (!g_set_vis) g_set_vis = propSet(wCls, "IsVisible");
    g_set_alpha = propSet(wCls, "Alpha");
    if (!g_set_alpha) g_set_alpha = propSet(wCls, "Opacity");

    g_set_text       = propSet(g_cls_label, "Text");
    g_set_halign     = propSet(g_cls_label, "HorizontalAlignment");
    g_set_valign     = propSet(g_cls_label, "VerticalAlignment");
    g_set_text_color = propSet(g_cls_label, "TextColor");
    if (!g_set_text_color) g_set_text_color = propSet(g_cls_label, "Color");

    MonoClass* bgCls = g_cls_panel ? g_cls_panel : wCls;
    g_set_bg_color = propSet(bgCls, "BackgroundColor");
    if (!g_set_bg_color && g_cls_widget) g_set_bg_color = propSet(g_cls_widget, "BackgroundColor");

    if (g_cls_imagebox) g_set_img = propSet(g_cls_imagebox, "Image");
    if (g_cls_imageasset) g_asset_ctor = g_mono.class_get_method_from_name(g_cls_imageasset, ".ctor", 1);

    LogLine("BOOT", "PUI ns=%s imgBox=%p imgAsset=%p ctor=%p imgSet=%p",
            g_pui_ns, static_cast<void*>(g_cls_imagebox), static_cast<void*>(g_cls_imageasset),
            reinterpret_cast<void*>(g_asset_ctor), reinterpret_cast<void*>(g_set_img));
    return g_set_x && g_set_y && g_set_w && g_set_h && g_set_vis;
}

// ─── Stealth Metadata Lookup (matches theme_config.cpp) ──────────────────────

struct ShellStealthInfo {
    const char* name;
    const char* short_tag;
    const char* kv_line;
    const char* bg_file;
    const char* crest_file;
    const char* orb_file;
    uint32_t    primary;
    uint32_t    secondary;
    uint32_t    panel_bg;
};

const ShellStealthInfo& GetStealthInfo(int srv) {
    static const ShellStealthInfo kSrv[6] = {
        {"Retail Xbox Live",     "360",    "XBOX LIVE CONNECTED  |  RETAIL DASHBOARD",          "bg_nxe.png",      "x360_orb.png",       "x360_orb.png",   0xFF28B828u, 0xFF7FBA00u, 0xF4122416u},
        {"NiNJA Stealth (XBLS)", "NiNJA",  "NiNJA STEALTH v3.8  |  KV: UNBANNED  |  LIFETIME",  "bg_ninja.png",    "crest_ninja.png",    "orb_ninja.png",  0xFF9D4EDDu, 0xFF00F0FFu, 0xF4131028u},
        {"Teapot Live Stealth",  "TEAPOT", "TEAPOT LIVE v4.2  |  KV: UNBANNED  |  BYPASS: ON",  "bg_teapot.png",   "crest_teapot.png",   "orb_teapot.png", 0xFFFFB800u, 0xFFFF2E63u, 0xF41E1814u},
        {"Proto Stealth",        "PROTO",  "PROTO XBLS  |  CLEAN BYPASS  |  NO BLOAT",          "bg_proto.png",    "crest_proto.png",    "x360_orb.png",   0xFF22C55Eu, 0xFFE2E8F0u, 0xF4102216u},
        {"xbGuard Stealth",      "GUARD",  "xbGuard LIVE  |  KV DAYS: 420  |  XOSC: SPOOFED",   "bg_xbguard.png",  "crest_xbguard.png",  "x360_orb.png",   0xFF38BDF8u, 0xFF2563EBu, 0xF40E1A30u},
        {"Tethered Live",        "TETHR",  "TETHERED LIVE  |  SPOOF: ON  |  PROTECTIONS: OK",   "bg_tethered.png", "crest_tethered.png", "x360_orb.png",   0xFFFF3B5Cu, 0xFFE2E8F0u, 0xF4221018u},
    };
    return kSrv[ClampInt(srv, 0, 5)];
}

// ─── Notification Queue ──────────────────────────────────────────────────────

SmkdNotifyQueue* g_queue_map      = nullptr;
int              g_queue_fd       = -1;
uint32_t         g_last_write_idx = 0;

struct ToastState {
    bool     active   = false;
    uint64_t start_us = 0;
    uint64_t dur_us   = 4500000ull;
    char     title[64]{};
    char     body[256]{};
    char     badge[16]{};
};

ToastState g_toast{};

void ComputeToastPos(float w, float h, float& outX, float& outY) {
    const float marginX = kSafeX + 8.0f;
    float topY = (g_theme.bar_mode == SMKD_BAR_TOP) ? (kSafeY + static_cast<float>(g_theme.bar_h) + 22.0f) : (kSafeY + 18.0f);
    float botY = (g_theme.bar_mode == SMKD_BAR_BOTTOM) ? (1080.0f - kSafeY - static_cast<float>(g_theme.bar_h) - h - 22.0f) : (1080.0f - kSafeY - h - 22.0f);
    switch (g_theme.notif_pos) {
        case SMKD_POS_TOP_LEFT:      outX = marginX; outY = topY; break;
        case SMKD_POS_TOP_CENTER:    outX = (1920.0f - w) * 0.5f; outY = topY; break;
        case SMKD_POS_TOP_RIGHT:     outX = 1920.0f - w - marginX; outY = topY; break;
        case SMKD_POS_BOTTOM_LEFT:   outX = marginX; outY = botY; break;
        case SMKD_POS_BOTTOM_CENTER: outX = (1920.0f - w) * 0.5f; outY = botY; break;
        case SMKD_POS_BOTTOM_RIGHT:
        default:                     outX = 1920.0f - w - marginX; outY = botY; break;
    }
}

void ShowToastUiThread(const char* title, const char* body, const char* badge) {
    if (!g_widgets_ready) return;
    SET_TRACE("S9:show_toast", "render_toast");
    const ShellTheme& t = g_theme;
    g_toast.active = true;
    g_toast.start_us = sceKernelGetProcessTime();
    g_toast.dur_us   = static_cast<uint64_t>(t.notif_dur_ms) * 1000ull;
    CopyStr(g_toast.title, sizeof(g_toast.title), (title && title[0]) ? title : t.notif_prefix);
    CopyStr(g_toast.body,  sizeof(g_toast.body),  body ? body : "");
    CopyStr(g_toast.badge, sizeof(g_toast.badge), (badge && badge[0]) ? badge : t.notif_badge);

    float w = static_cast<float>(t.notif_w);
    float h = static_cast<float>(t.notif_h);
    float bw = static_cast<float>(t.notif_border_w);
    float x = 0.0f, y = 0.0f;
    ComputeToastPos(w, h, x, y);

    if (g_notif_border) {
        SetRect(g_notif_border, x - bw, y - bw, w + bw * 2.0f, h + bw * 2.0f);
        SetPanelColor(g_notif_border, t.notif_border);
        SetVisible(g_notif_border, bw > 0.0f);
    }
    if (g_notif_bg) {
        SetRect(g_notif_bg, x, y, w, h);
        SetPanelColor(g_notif_bg, (t.notif_bg & 0x00FFFFFFu) | 0xF5000000u);
        SetVisible(g_notif_bg, true);
    }

    float textX = x + 22.0f;
    float badgeSz = h - 20.0f;
    if (t.notif_style == SMKD_NOTIF_XBOX360_PILL) {
        SetRect(g_notif_accent, x, y, w, 4.0f);
        SetPanelColor(g_notif_accent, t.notif_accent);
        SetVisible(g_notif_accent, true);

        SetRect(g_notif_badge_bg, x + 14.0f, y + 10.0f, badgeSz, badgeSz);
        SetPanelColor(g_notif_badge_bg, t.notif_accent);
        SetVisible(g_notif_badge_bg, true);

        SetRect(g_notif_badge_lb, x + 14.0f, y + 10.0f, badgeSz, badgeSz);
        SetLabelColor(g_notif_badge_lb, 0xFFFFFFFFu);
        SetLabelText(g_notif_badge_lb, g_toast.badge);
        SetVisible(g_notif_badge_lb, true);

        if (g_notif_trophy) {
            SetRect(g_notif_trophy, x + 14.0f, y + 10.0f, badgeSz, badgeSz);
            SetVisible(g_notif_trophy, true);
        }
        textX = x + 28.0f + badgeSz;
    } else {
        SetRect(g_notif_accent, x, y, 8.0f, h);
        SetPanelColor(g_notif_accent, t.notif_accent);
        SetVisible(g_notif_accent, true);

        SetRect(g_notif_badge_bg, x + 18.0f, y + 14.0f, 92.0f, 30.0f);
        SetPanelColor(g_notif_badge_bg, t.notif_accent);
        SetVisible(g_notif_badge_bg, true);

        SetRect(g_notif_badge_lb, x + 18.0f, y + 14.0f, 92.0f, 30.0f);
        SetLabelColor(g_notif_badge_lb, 0xFF07080Eu);
        SetLabelText(g_notif_badge_lb, g_toast.badge);
        SetVisible(g_notif_badge_lb, true);

        if (g_notif_trophy) SetVisible(g_notif_trophy, false);
        textX = x + 22.0f;
    }

    float titleX = (t.notif_style == SMKD_NOTIF_XBOX360_PILL) ? textX : (x + 122.0f);
    SetRect(g_notif_title_lb, titleX, y + 10.0f, (x + w) - titleX - 16.0f, 36.0f);
    SetLabelColor(g_notif_title_lb, 0xFFFFFFFFu);
    SetLabelText(g_notif_title_lb, g_toast.title);
    SetVisible(g_notif_title_lb, true);

    SetRect(g_notif_body_lb, textX, y + 48.0f, (x + w) - textX - 16.0f, h - 56.0f);
    SetLabelColor(g_notif_body_lb, 0xFFF0F4FCu);
    SetLabelText(g_notif_body_lb, g_toast.body);
    SetVisible(g_notif_body_lb, true);

    SetRect(g_notif_prog, x, y + h - 4.0f, w, 4.0f);
    SetPanelColor(g_notif_prog, t.notif_accent);
    SetVisible(g_notif_prog, true);

    LogEvent("TOAST title='%s' body='%s'", g_toast.title, g_toast.body);
}

void HideToastIfExpiredUiThread() {
    if (!g_toast.active) return;
    uint64_t now = sceKernelGetProcessTime();
    uint64_t elapsed = (now >= g_toast.start_us) ? (now - g_toast.start_us) : 0;
    if (elapsed >= g_toast.dur_us) {
        g_toast.active = false;
        SetVisible(g_notif_border, false);
        SetVisible(g_notif_bg, false);
        SetVisible(g_notif_accent, false);
        SetVisible(g_notif_badge_bg, false);
        SetVisible(g_notif_badge_lb, false);
        SetVisible(g_notif_trophy, false);
        SetVisible(g_notif_title_lb, false);
        SetVisible(g_notif_body_lb, false);
        SetVisible(g_notif_prog, false);
    }
}

// ─── Render 1:1 Xbox 360 Home + Guide + Bar Widgets (UI Thread Only) ────────

void UpdateXbox360HomeUiThread() {
    if (!g_x360_root) return;
    const ShellTheme& t = g_theme;
    const ShellStealthInfo& srv = GetStealthInfo(t.stealth_server);
    const bool showHome = (t.x360_style != SMKD_X360_OVERLAY_ONLY) && !g_stock_ps4_view;

    SetVisible(g_x360_root, showHome);
    if (!showHome) return;

    const bool isBlades = (t.x360_style == SMKD_X360_BLADES);
    const uint32_t acc = srv.primary;
    const uint32_t sec = srv.secondary;

    // 1. Wallpaper Panel + Optional PNG Wallpaper ImageBox
    SetRect(g_x360_bg_panel, 0.0f, 0.0f, 1920.0f, 1080.0f);
    SetPanelColor(g_x360_bg_panel, (srv.panel_bg & 0x00FFFFFFu) | 0xFF000000u);
    SetVisible(g_x360_bg_panel, true);

    const char* wantBg = isBlades ? "bg_blades.png" : srv.bg_file;
    char bgFull[192];
    snprintf(bgFull, sizeof(bgFull), "%s/%s", SMKD_THEME_ASSETS_DIR, wantBg);
    if (g_x360_bg_img && strcmp(g_cur_bg_loaded, bgFull) != 0) {
        if (SetImageFile(g_x360_bg_img, bgFull)) {
            CopyStr(g_cur_bg_loaded, sizeof(g_cur_bg_loaded), bgFull);
        }
    }
    if (g_x360_bg_img) {
        SetRect(g_x360_bg_img, 0.0f, 0.0f, 1920.0f, 1080.0f);
        SetVisible(g_x360_bg_img, g_cur_bg_loaded[0] != '\0');
    }

    // Glowing horizon swoosh bar
    SetRect(g_x360_wave_bar, 0.0f, 640.0f, 1920.0f, 6.0f);
    SetPanelColor(g_x360_wave_bar, sec);
    SetVisible(g_x360_wave_bar, !isBlades);

    // 2. Top-Left Xbox 360 Orb + Header
    SetRect(g_x360_orb_panel, kSafeX + 12.0f, kSafeY + 72.0f, 76.0f, 76.0f);
    SetPanelColor(g_x360_orb_panel, acc);
    SetVisible(g_x360_orb_panel, true);

    char orbFull[192];
    snprintf(orbFull, sizeof(orbFull), "%s/%s", SMKD_THEME_ASSETS_DIR, srv.orb_file);
    if (g_x360_orb_img && strcmp(g_cur_orb_loaded, orbFull) != 0) {
        if (SetImageFile(g_x360_orb_img, orbFull)) CopyStr(g_cur_orb_loaded, sizeof(g_cur_orb_loaded), orbFull);
    }
    if (g_x360_orb_img) {
        SetRect(g_x360_orb_img, kSafeX + 12.0f, kSafeY + 72.0f, 76.0f, 76.0f);
        SetVisible(g_x360_orb_img, g_cur_orb_loaded[0] != '\0');
    }

    char hdrT[96];
    snprintf(hdrT, sizeof(hdrT), "%s  //  %s",
             isBlades ? "XBOX 360 BLADES" : (t.x360_style == SMKD_X360_METRO ? "XBOX 360 METRO" : "XBOX 360 NXE"),
             srv.name);
    SetRect(g_x360_hdr_title, kSafeX + 104.0f, kSafeY + 74.0f, 880.0f, 40.0f);
    SetLabelColor(g_x360_hdr_title, 0xFFFFFFFFu);
    SetLabelText(g_x360_hdr_title, hdrT);
    SetVisible(g_x360_hdr_title, true);

    SetRect(g_x360_hdr_sub, kSafeX + 104.0f, kSafeY + 114.0f, 880.0f, 32.0f);
    SetLabelColor(g_x360_hdr_sub, sec);
    SetLabelText(g_x360_hdr_sub, srv.kv_line);
    SetVisible(g_x360_hdr_sub, true);

    // 3. Top-Right Xbox 360 Gamercard + Stealth Crest (HIGH-CONTRAST ALWAYS READABLE!)
    const float gx = 1320.0f, gy = kSafeY + 70.0f, gw = 552.0f, gh = 112.0f;
    SetRect(g_x360_card_rim, gx - 3.0f, gy - 3.0f, gw + 6.0f, gh + 6.0f);
    SetPanelColor(g_x360_card_rim, acc);
    SetVisible(g_x360_card_rim, true);

    SetRect(g_x360_card_bg, gx, gy, gw, gh);
    SetPanelColor(g_x360_card_bg, 0xFA0D1119u); // High contrast matte slate
    SetVisible(g_x360_card_bg, true);

    char crestFull[192];
    snprintf(crestFull, sizeof(crestFull), "%s/%s", SMKD_THEME_ASSETS_DIR, srv.crest_file);
    if (g_x360_crest_img && strcmp(g_cur_crest_loaded, crestFull) != 0) {
        if (SetImageFile(g_x360_crest_img, crestFull)) CopyStr(g_cur_crest_loaded, sizeof(g_cur_crest_loaded), crestFull);
    }
    if (g_x360_crest_img) {
        SetRect(g_x360_crest_img, gx + 14.0f, gy + 14.0f, 84.0f, 84.0f);
        SetVisible(g_x360_crest_img, g_cur_crest_loaded[0] != '\0');
    }

    char gtTxt[64];
    snprintf(gtTxt, sizeof(gtTxt), "%s   |   %d G", t.gamertag, t.gamerscore);
    SetRect(g_x360_card_gt, gx + 114.0f, gy + 18.0f, gw - 130.0f, 38.0f);
    SetLabelColor(g_x360_card_gt, 0xFFFFFFFFu);
    SetLabelText(g_x360_card_gt, gtTxt);
    SetVisible(g_x360_card_gt, true);

    SetRect(g_x360_card_kv, gx + 114.0f, gy + 60.0f, gw - 130.0f, 34.0f);
    SetLabelColor(g_x360_card_kv, sec);
    SetLabelText(g_x360_card_kv, srv.kv_line);
    SetVisible(g_x360_card_kv, true);

    // 4. Layout: Classic Blades Tabs vs NXE / Metro Channels
    static const char* kChanNames[kNumChannels] = { "My Xbox", "Game Library", "Stealth Live", "System" };
    for (int i = 0; i < kNumChannels; ++i) {
        bool act = (i == g_cur_channel);
        float cy = 248.0f + static_cast<float>(i) * 86.0f;
        SetRect(g_chan_bg[i], kSafeX + 12.0f, cy, 310.0f, 70.0f);
        SetPanelColor(g_chan_bg[i], act ? acc : 0xEB101622u);
        SetVisible(g_chan_bg[i], !isBlades);

        SetRect(g_chan_bar[i], kSafeX + 12.0f, cy, 8.0f, 70.0f);
        SetPanelColor(g_chan_bar[i], act ? 0xFFFFFFFFu : sec);
        SetVisible(g_chan_bar[i], !isBlades);

        SetRect(g_chan_lbl[i], kSafeX + 34.0f, cy + 12.0f, 276.0f, 46.0f);
        SetLabelColor(g_chan_lbl[i], act ? 0xFF07090Fu : 0xFFFFFFFFu);
        SetLabelText(g_chan_lbl[i], kChanNames[i]);
        SetVisible(g_chan_lbl[i], !isBlades);
    }

    static const char* kBladeNames[kNumCards] = { "Xbox Live", "Games", "Stealth", "Media", "System" };
    static const uint32_t kBladeCols[kNumCards] = { 0xFFF26522u, 0xFF7FBA00u, 0xFF9D4EDDu, 0xFF38BDF8u, 0xFF64748Bu };
    for (int i = 0; i < kNumCards; ++i) {
        bool act = (i == (g_cur_channel % kNumCards));
        float bx = kSafeX + 16.0f + static_cast<float>(i) * 190.0f;
        SetRect(g_blade_tab[i], bx, 214.0f, 178.0f, 54.0f);
        SetPanelColor(g_blade_tab[i], act ? 0xFA161C24u : 0xDF10141Au);
        SetVisible(g_blade_tab[i], isBlades);

        SetRect(g_blade_accent[i], bx, 214.0f, 178.0f, 7.0f);
        SetPanelColor(g_blade_accent[i], (i == 2) ? acc : kBladeCols[i]);
        SetVisible(g_blade_accent[i], isBlades);

        SetRect(g_blade_lbl[i], bx + 12.0f, 224.0f, 154.0f, 38.0f);
        SetLabelColor(g_blade_lbl[i], 0xFFFFFFFFu);
        SetLabelText(g_blade_lbl[i], kBladeNames[i]);
        SetVisible(g_blade_lbl[i], isBlades);
    }

    // 5. Horizontal 3D Game / Stealth Cards Row (center card zooms larger!)
    const float startX = isBlades ? (kSafeX + 20.0f) : 410.0f;
    for (int i = 0; i < kNumCards; ++i) {
        bool foc = (i == g_cur_card);
        float cw = foc ? 350.0f : 235.0f;
        float ch = foc ? 430.0f : 310.0f;
        float cx = startX + static_cast<float>(i) * 260.0f + ((i > g_cur_card) ? 105.0f : 0.0f);
        if (cx + cw > 1885.0f) {
            SetVisible(g_card_rim[i], false);
            SetVisible(g_card_bg[i], false);
            SetVisible(g_card_hdr[i], false);
            SetVisible(g_card_img[i], false);
            SetVisible(g_card_title[i], false);
            SetVisible(g_card_sub[i], false);
            continue;
        }
        float cy = foc ? 270.0f : 336.0f;

        SetRect(g_card_rim[i], cx - 3.0f, cy - 3.0f, cw + 6.0f, ch + 6.0f);
        SetPanelColor(g_card_rim[i], foc ? sec : 0xFF283244u);
        SetVisible(g_card_rim[i], true);

        SetRect(g_card_bg[i], cx, cy, cw, ch);
        SetPanelColor(g_card_bg[i], foc ? 0xFA141B26u : 0xF210141Eu);
        SetVisible(g_card_bg[i], true);

        SetRect(g_card_hdr[i], cx, cy, cw, foc ? 10.0f : 6.0f);
        SetPanelColor(g_card_hdr[i], foc ? acc : 0xFF334155u);
        SetVisible(g_card_hdr[i], true);

        const char* cardTitle = "Empty Slot";
        const char* cardSub   = "GoldHEN Ready";
        if (g_cur_channel == 2) {
            // Stealth Server Info Cards
            static const char* kSTitle[5] = { "KV Status", "Bypass / XOSC", "Stealth UI", "Gold Spoof", "Protection" };
            static const char* kSSub[5]   = { "KV: UNBANNED", "Challenge: CLEAN", "1:1 Custom Active", "Spoof: ENABLED", "Anti-Ban Active" };
            cardTitle = kSTitle[i];
            cardSub   = kSSub[i];
            SetVisible(g_card_img[i], false);
        } else if (i < g_game_count) {
            cardTitle = g_games[i].title;
            cardSub   = foc ? "[Cross] Play Game" : g_games[i].title_id;
            bool imgOk = (g_games[i].icon_path[0] != '\0') && SetImageFile(g_card_img[i], g_games[i].icon_path);
            if (imgOk) {
                SetRect(g_card_img[i], cx + 16.0f, cy + 20.0f, cw - 32.0f, cw - 32.0f);
                SetVisible(g_card_img[i], true);
            } else {
                SetVisible(g_card_img[i], false);
            }
        } else {
            SetVisible(g_card_img[i], false);
        }

        SetRect(g_card_title[i], cx + 16.0f, cy + ch - 96.0f, cw - 32.0f, 44.0f);
        SetLabelColor(g_card_title[i], 0xFFFFFFFFu);
        SetLabelText(g_card_title[i], cardTitle);
        SetVisible(g_card_title[i], true);

        SetRect(g_card_sub[i], cx + 16.0f, cy + ch - 48.0f, cw - 32.0f, 32.0f);
        SetLabelColor(g_card_sub[i], foc ? sec : 0xFFB8C4D8u);
        SetLabelText(g_card_sub[i], cardSub);
        SetVisible(g_card_sub[i], true);
    }

    // 6. Bottom Xbox 360 Legend Bar
    SetRect(g_x360_footer_bg, kSafeX, 956.0f, 1920.0f - kSafeX * 2.0f, 48.0f);
    SetPanelColor(g_x360_footer_bg, 0xF20D1119u);
    SetVisible(g_x360_footer_bg, true);

    SetRect(g_x360_footer_lbl, kSafeX + 20.0f, 962.0f, 1800.0f, 36.0f);
    SetLabelColor(g_x360_footer_lbl, 0xFFFFFFFFu);
    SetLabelText(g_x360_footer_lbl,
                 "[L1+Left/Right] Browse Cards  |  [L1+Up/Down] Switch Channels  |  [L1+X] Play Game  |  [L1+R1+Options] 360 Guide  |  [L1+R1+Square] Stock PS4");
    SetVisible(g_x360_footer_lbl, true);
}

void ApplyLayoutToWidgetsUiThread() {
    if (!g_widgets_ready) return;
    SET_TRACE("S8:apply_theme", "update_pui_widgets");
    const ShellTheme& t = g_theme;

    UpdateXbox360HomeUiThread();

    // Overlay Tint
    if (g_tint_panel) {
        if (t.tint_opacity > 0.005f && t.x360_style == SMKD_X360_OVERLAY_ONLY) {
            SetRect(g_tint_panel, 0.0f, 0.0f, 1920.0f, 1080.0f);
            SetPanelColor(g_tint_panel, t.tint_color);
            SetAlpha(g_tint_panel, t.tint_opacity);
            SetVisible(g_tint_panel, true);
        } else {
            SetVisible(g_tint_panel, false);
        }
    }

    // Safe-zone Frame
    const float ft = static_cast<float>(t.frame_thick);
    bool showTB = (t.frame_mode == SMKD_FRAME_TOP_BOT || t.frame_mode == SMKD_FRAME_FULL);
    bool showLR = (t.frame_mode == SMKD_FRAME_FULL);
    SetRect(g_frame_t, kSafeX * 0.5f, kSafeY * 0.5f, 1920.0f - kSafeX, ft);
    SetPanelColor(g_frame_t, t.frame_color); SetVisible(g_frame_t, showTB);
    SetRect(g_frame_b, kSafeX * 0.5f, 1080.0f - kSafeY * 0.5f - ft, 1920.0f - kSafeX, ft);
    SetPanelColor(g_frame_b, t.frame_color); SetVisible(g_frame_b, showTB);
    SetRect(g_frame_l, kSafeX * 0.5f, kSafeY * 0.5f, ft, 1080.0f - kSafeY);
    SetPanelColor(g_frame_l, t.frame_color); SetVisible(g_frame_l, showLR);
    SetRect(g_frame_r, 1920.0f - kSafeX * 0.5f - ft, kSafeY * 0.5f, ft, 1080.0f - kSafeY);
    SetPanelColor(g_frame_r, t.frame_color); SetVisible(g_frame_r, showLR);

    // Persistent Top/Bottom Status Bar
    bool showBar = (t.bar_mode != SMKD_BAR_OFF);
    float barH = static_cast<float>(t.bar_h);
    float barY = (t.bar_mode == SMKD_BAR_BOTTOM) ? (1080.0f - kSafeY - barH) : kSafeY;
    float accY = (t.bar_mode == SMKD_BAR_BOTTOM) ? barY : (barY + barH - 4.0f);
    SetRect(g_bar_bg, kSafeX, barY, 1920.0f - kSafeX * 2.0f, barH);
    SetPanelColor(g_bar_bg, (t.bar_bg & 0x00FFFFFFu) | 0xF2000000u);
    SetVisible(g_bar_bg, showBar);

    SetRect(g_bar_accent, kSafeX, accY, 1920.0f - kSafeX * 2.0f, 4.0f);
    SetPanelColor(g_bar_accent, t.bar_accent);
    SetVisible(g_bar_accent, showBar);

    SetRect(g_bar_left_lbl, kSafeX + 20.0f, barY, 1140.0f, barH);
    SetLabelColor(g_bar_left_lbl, 0xFFFFFFFFu);
    SetLabelText(g_bar_left_lbl, t.bar_left);
    SetVisible(g_bar_left_lbl, showBar);

    SetRect(g_bar_right_lbl, 1200.0f, barY, 1920.0f - kSafeX - 20.0f - 1200.0f, barH);
    SetLabelColor(g_bar_right_lbl, 0xFFFFFFFFu);
    SetLabelText(g_bar_right_lbl, t.bar_right);
    SetVisible(g_bar_right_lbl, showBar);

    // Guide / Stealth Blade Overlay
    bool showGuide = (t.guide_mode == SMKD_GUIDE_ALWAYS_ON) ||
                     (t.guide_mode == SMKD_GUIDE_COMBO_TOGGLE && g_guide_open);
    float gw = static_cast<float>(t.guide_w);
    float gx = t.guide_side ? (1920.0f - gw - kSafeX) : kSafeX;
    float gy = (t.bar_mode == SMKD_BAR_TOP) ? (kSafeY + barH + 16.0f) : (kSafeY + 16.0f);
    float gh = 450.0f;

    SetRect(g_guide_border, gx - 3.0f, gy - 3.0f, gw + 6.0f, gh + 6.0f);
    SetPanelColor(g_guide_border, t.guide_border); SetVisible(g_guide_border, showGuide);
    SetRect(g_guide_bg, gx, gy, gw, gh);
    SetPanelColor(g_guide_bg, (t.guide_bg & 0x00FFFFFFu) | 0xF6000000u); SetVisible(g_guide_bg, showGuide);
    SetRect(g_guide_accent, gx, gy, gw, 58.0f);
    SetPanelColor(g_guide_accent, t.guide_accent); SetVisible(g_guide_accent, showGuide);

    SetRect(g_guide_title, gx + 18.0f, gy + 8.0f, gw - 36.0f, 44.0f);
    SetLabelColor(g_guide_title, 0xFFFFFFFFu); SetLabelText(g_guide_title, t.guide_title); SetVisible(g_guide_title, showGuide);

    SetRect(g_guide_sub, gx + 18.0f, gy + 66.0f, gw - 36.0f, 34.0f);
    SetLabelColor(g_guide_sub, t.guide_border); SetLabelText(g_guide_sub, t.guide_subtitle); SetVisible(g_guide_sub, showGuide);

    const ShellStealthInfo& srv = GetStealthInfo(t.stealth_server);
    char r0[96], r1[96], r2[96], r3[96], r4[96];
    snprintf(r0, sizeof(r0), "Stealth: %s", srv.name);
    snprintf(r1, sizeof(r1), "KV Status: UNBANNED   |   Spoof: ON");
    snprintf(r2, sizeof(r2), "Dashboard: %s", (t.x360_style == SMKD_X360_BLADES) ? "Classic Blades" : "Xbox 360 NXE");
    snprintf(r3, sizeof(r3), "Gamertag: %s (%dG)", t.gamertag, t.gamerscore);
    snprintf(r4, sizeof(r4), "L1+R1+Square: Toggle Stock PS4 Home");
    const char* rows[5] = { r0, r1, r2, r3, r4 };
    for (int i = 0; i < 5; ++i) {
        SetRect(g_guide_rows[i], gx + 18.0f, gy + 118.0f + static_cast<float>(i) * 48.0f, gw - 36.0f, 38.0f);
        SetLabelColor(g_guide_rows[i], 0xFFFFFFFFu);
        SetLabelText(g_guide_rows[i], rows[i]);
        SetVisible(g_guide_rows[i], showGuide);
    }
    SetRect(g_guide_foot, gx + 18.0f, gy + gh - 44.0f, gw - 36.0f, 32.0f);
    SetLabelColor(g_guide_foot, t.guide_border);
    SetVisible(g_guide_foot, showGuide);
}

bool BuildWidgetTreeUiThread(MonoObject* sysRoot) {
    SET_TRACE("S5:widget_tree", "create_widgets");
    auto makePanel = [&](MonoObject* parent) -> MonoObject* {
        MonoObject* p = NewPanel();
        if (p) AddChild(parent, p);
        return p;
    };
    auto makeLabel = [&](MonoObject* parent, const char* txt, int halign, int valign) -> MonoObject* {
        MonoObject* l = NewLabel(txt);
        if (l) {
            InvokeInt(g_set_halign, l, halign);
            InvokeInt(g_set_valign, l, valign);
            AddChild(parent, l);
        }
        return l;
    };
    auto makeImg = [&](MonoObject* parent) -> MonoObject* {
        MonoObject* im = NewImageBox();
        if (im) AddChild(parent, im);
        return im;
    };

    // 1. TopMenu Full 1:1 Xbox 360 Home Replacement Container
    if (g_topmenu_root_w) {
        g_x360_root = NewPanel();
        if (g_x360_root && AddChild(g_topmenu_root_w, g_x360_root)) {
            SetRect(g_x360_root, 0.0f, 0.0f, 1920.0f, 1080.0f);
            SetPanelColor(g_x360_root, 0xFF0A0F14u);

            g_x360_bg_panel  = makePanel(g_x360_root);
            g_x360_bg_img    = makeImg(g_x360_root);
            g_x360_wave_bar  = makePanel(g_x360_root);
            g_x360_orb_panel = makePanel(g_x360_root);
            g_x360_orb_img   = makeImg(g_x360_root);
            g_x360_hdr_title = makeLabel(g_x360_root, "", 0, 1);
            g_x360_hdr_sub   = makeLabel(g_x360_root, "", 0, 1);

            g_x360_card_rim   = makePanel(g_x360_root);
            g_x360_card_bg    = makePanel(g_x360_root);
            g_x360_crest_img  = makeImg(g_x360_root);
            g_x360_card_gt    = makeLabel(g_x360_root, "", 0, 1);
            g_x360_card_kv    = makeLabel(g_x360_root, "", 0, 1);

            for (int i = 0; i < kNumChannels; ++i) {
                g_chan_bg[i]  = makePanel(g_x360_root);
                g_chan_bar[i] = makePanel(g_x360_root);
                g_chan_lbl[i] = makeLabel(g_x360_root, "", 0, 1);
            }
            for (int i = 0; i < kNumCards; ++i) {
                g_blade_tab[i]    = makePanel(g_x360_root);
                g_blade_accent[i] = makePanel(g_x360_root);
                g_blade_lbl[i]    = makeLabel(g_x360_root, "", 1, 1);

                g_card_rim[i]   = makePanel(g_x360_root);
                g_card_bg[i]    = makePanel(g_x360_root);
                g_card_hdr[i]   = makePanel(g_x360_root);
                g_card_img[i]   = makeImg(g_x360_root);
                g_card_title[i] = makeLabel(g_x360_root, "", 0, 1);
                g_card_sub[i]   = makeLabel(g_x360_root, "", 0, 1);
            }
            g_x360_footer_bg  = makePanel(g_x360_root);
            g_x360_footer_lbl = makeLabel(g_x360_root, "", 0, 1);
            LogLine("BOOT", "1:1 Xbox 360 Home attached to TopMenu");
        }
    }

    // 2. SystemOverlay Container (Status Bar, Guide Blade, Toasts)
    g_root_overlay = NewPanel();
    if (!g_root_overlay || !AddChild(sysRoot, g_root_overlay)) return false;
    SetRect(g_root_overlay, 0.0f, 0.0f, 1920.0f, 1080.0f);
    SetPanelColor(g_root_overlay, 0x00000000u);

    g_tint_panel = makePanel(g_root_overlay);
    g_frame_t    = makePanel(g_root_overlay);
    g_frame_b    = makePanel(g_root_overlay);
    g_frame_l    = makePanel(g_root_overlay);
    g_frame_r    = makePanel(g_root_overlay);

    g_bar_bg        = makePanel(g_root_overlay);
    g_bar_accent    = makePanel(g_root_overlay);
    g_bar_left_lbl  = makeLabel(g_root_overlay, "", 0, 1);
    g_bar_right_lbl = makeLabel(g_root_overlay, "", 2, 1);

    g_guide_border = makePanel(g_root_overlay);
    g_guide_bg     = makePanel(g_root_overlay);
    g_guide_accent = makePanel(g_root_overlay);
    g_guide_title  = makeLabel(g_root_overlay, "", 0, 1);
    g_guide_sub    = makeLabel(g_root_overlay, "", 0, 1);
    for (int i = 0; i < 5; ++i) g_guide_rows[i] = makeLabel(g_root_overlay, "", 0, 1);
    g_guide_foot = makeLabel(g_root_overlay, "L1 + R1 + Options -> Close Guide", 0, 1);

    g_notif_border   = makePanel(g_root_overlay);
    g_notif_bg       = makePanel(g_root_overlay);
    g_notif_accent   = makePanel(g_root_overlay);
    g_notif_badge_bg = makePanel(g_root_overlay);
    g_notif_badge_lb = makeLabel(g_root_overlay, "360", 1, 1);
    g_notif_trophy   = makeImg(g_root_overlay);
    if (g_notif_trophy) {
        char tp[192];
        snprintf(tp, sizeof(tp), "%s/x360_trophy.png", SMKD_THEME_ASSETS_DIR);
        SetImageFile(g_notif_trophy, tp);
    }
    g_notif_title_lb = makeLabel(g_root_overlay, "", 0, 1);
    g_notif_body_lb  = makeLabel(g_root_overlay, "", 0, 1);
    g_notif_prog     = makePanel(g_root_overlay);

    SetVisible(g_notif_border, false);
    SetVisible(g_notif_bg, false);
    SetVisible(g_notif_accent, false);
    SetVisible(g_notif_badge_bg, false);
    SetVisible(g_notif_badge_lb, false);
    SetVisible(g_notif_trophy, false);
    SetVisible(g_notif_title_lb, false);
    SetVisible(g_notif_body_lb, false);
    SetVisible(g_notif_prog, false);

    g_widgets_ready = true;
    LogLine("BOOT", "Widget tree built cleanly (gc=%u/%u)", g_gc_count, kMaxGcHandles);
    return true;
}

// ─── Safe Main UI Thread Dispatcher (Detours UISystem.Update if AOT available) ─

MonoObject* g_sys_root = nullptr;
volatile int g_ui_hook_lock = 0;

void OnUiThreadTick() {
    if (__atomic_exchange_n(&g_ui_hook_lock, 1, __ATOMIC_ACQ_REL) != 0) return;
    if (!g_widgets_ready && g_sys_root) {
        if (BuildWidgetTreeUiThread(g_sys_root)) {
            ApplyLayoutToWidgetsUiThread();
            ShowToastUiThread(g_theme.notif_prefix, "Xbox 360 & Stealth Shell Active", g_theme.notif_badge);
        }
    }
    if (g_widgets_ready) {
        if (__atomic_exchange_n(&g_want_layout_apply, 0u, __ATOMIC_ACQ_REL) != 0u) {
            g_theme = g_pending_theme;
            ApplyLayoutToWidgetsUiThread();
        }
        if (__atomic_exchange_n(&g_want_nav_refresh, 0u, __ATOMIC_ACQ_REL) != 0u) {
            UpdateXbox360HomeUiThread();
        }
        if (__atomic_exchange_n(&g_want_toast_show, 0u, __ATOMIC_ACQ_REL) != 0u) {
            ShowToastUiThread(g_pending_toast_t, g_pending_toast_b, g_pending_toast_g);
        }
        HideToastIfExpiredUiThread();
    }
    __atomic_store_n(&g_ui_hook_lock, 0, __ATOMIC_RELEASE);
}

typedef void (*UiUpdate0Fn)(void);
typedef void (*UiUpdate1Fn)(int32_t);
Detour      g_det_ui{};
UiUpdate0Fn g_orig_ui0 = nullptr;
UiUpdate1Fn g_orig_ui1 = nullptr;

void Hook_UiUpdate0(void) {
    if (g_orig_ui0) g_orig_ui0();
    OnUiThreadTick();
}

void Hook_UiUpdate1(int32_t elapsed) {
    if (g_orig_ui1) g_orig_ui1(elapsed);
    OnUiThreadTick();
}

bool TryInstallMainUiHook() {
    if (!g_mono.aot_get_method || !g_mono.method_signature || !g_mono.signature_get_param_count) {
        return false;
    }
    static const char* kNs[]  = {"Sce.PlayStation.PUI", "Sce.Vsh.ShellUI.AppSystem", "Sce.PlayStation.HighLevel.UI2", nullptr};
    static const char* kCls[] = {"UISystem", "LayerManager", "Application", nullptr};
    static const char* kMth[] = {"PreUpdate", "Update", "OnUpdate", nullptr};
    MonoImage* imgs[] = {g_pui_image, g_app_image, nullptr};

    for (int ii = 0; imgs[ii]; ++ii) {
        for (int ni = 0; kNs[ni]; ++ni) {
            for (int ci = 0; kCls[ci]; ++ci) {
                MonoClass* cls = g_mono.class_from_name(imgs[ii], kNs[ni], kCls[ci]);
                if (!cls) continue;
                for (int mi = 0; kMth[mi]; ++mi) {
                    MonoMethod* m = g_mono.class_get_method_from_name(cls, kMth[mi], -1);
                    if (!m) continue;
                    MonoMethodSignature* sig = g_mono.method_signature(m);
                    uint32_t pcnt = sig ? g_mono.signature_get_param_count(sig) : 99;
                    if (pcnt > 1) continue;
                    void* fn = g_mono.aot_get_method(g_domain, m);
                    if (!fn) continue;
                    const uint8_t* p = reinterpret_cast<const uint8_t*>(fn);
                    if (p[0] == 0xE9) {
                        int32_t rel = 0;
                        memcpy(&rel, p + 1, sizeof(rel));
                        fn = const_cast<uint8_t*>(p + 5 + rel);
                        p = reinterpret_cast<const uint8_t*>(fn);
                    }
                    bool bad = false;
                    for (int k = 0; k < 14; ++k) {
                        if (p[k] == 0xEB || (p[k] >= 0x70 && p[k] <= 0x7F)) { bad = true; break; }
                    }
                    if (bad) continue;

                    Detour_Construct(&g_det_ui, DetourMode_x64);
                    void* hookFn = (pcnt == 0) ? reinterpret_cast<void*>(&Hook_UiUpdate0)
                                               : reinterpret_cast<void*>(&Hook_UiUpdate1);
                    void* orig = Detour_DetourFunction(&g_det_ui, reinterpret_cast<uint64_t>(fn), hookFn);
                    if (orig) {
                        if (pcnt == 0) g_orig_ui0 = reinterpret_cast<UiUpdate0Fn>(orig);
                        else           g_orig_ui1 = reinterpret_cast<UiUpdate1Fn>(orig);
                        g_main_hook_ok = true;
                        LogLine("BOOT", "Main UI thread hook INSTALLED on %s.%s.%s (argc=%u)",
                                kNs[ni], kCls[ci], kMth[mi], pcnt);
                        return true;
                    }
                }
            }
        }
    }
    LogLine("WARN", "No 0/1-arg AOT UI update hook matched; using safe low-freq fallback");
    return false;
}

// ─── Notification Detour & Pad Control ───────────────────────────────────────

bool OpenOrInitNotifyQueue() {
    if (g_queue_map) return true;
    int fd = sceKernelOpen(SMKD_THEME_QUEUE_PATH, kOrbisRdWr | kOrbisCreat, 0666);
    if (fd < 0) return false;
    SmkdNotifyQueue blank{};
    int64_t sz = sceKernelLseek(fd, 0, 2);
    if (sz < static_cast<int64_t>(sizeof(SmkdNotifyQueue))) {
        sceKernelLseek(fd, 0, 0);
        blank.magic = SMKD_QUEUE_MAGIC;
        blank.version = SMKD_QUEUE_VERSION;
        sceKernelWrite(fd, &blank, sizeof(blank));
        sceKernelFsync(fd);
    }
    void* addr = nullptr;
    int rc = sceKernelMmap(nullptr, sizeof(SmkdNotifyQueue), kProtRead | kProtWrite, kMapShared, fd, 0, &addr);
    if (rc < 0 || !addr || addr == reinterpret_cast<void*>(-1)) {
        sceKernelClose(fd);
        return false;
    }
    g_queue_fd = fd;
    g_queue_map = static_cast<SmkdNotifyQueue*>(addr);
    if (g_queue_map->magic != SMKD_QUEUE_MAGIC || g_queue_map->version != SMKD_QUEUE_VERSION) {
        memset(g_queue_map, 0, sizeof(SmkdNotifyQueue));
        g_queue_map->magic = SMKD_QUEUE_MAGIC;
        g_queue_map->version = SMKD_QUEUE_VERSION;
    }
    g_last_write_idx = g_queue_map->write_idx;
    return true;
}

void PushQueueSlot(const char* title, const char* body, const char* badge) {
    if (!g_queue_map) return;
    uint32_t idx = g_queue_map->write_idx;
    SmkdNotifySlot& s = g_queue_map->slots[idx % SMKD_QUEUE_CAP];
    CopyStr(s.title, sizeof(s.title), title ? title : "");
    CopyStr(s.body,  sizeof(s.body),  body ? body : "");
    CopyStr(s.badge, sizeof(s.badge), badge ? badge : "");
    s.flags = (title && title[0]) ? 1u : 0u;
    __atomic_store_n(&s.seq, idx + 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_queue_map->write_idx, idx + 1u, __ATOMIC_RELEASE);
}

typedef int32_t (*SendNotifFn)(int32_t device, OrbisNotificationRequest* req, size_t size, int32_t blocking);
Detour      g_det_notif{};
SendNotifFn g_orig_notif = nullptr;
bool        g_detour_ok  = false;

int32_t Hook_SendNotificationRequest(int32_t device, OrbisNotificationRequest* req, size_t size, int32_t blocking) {
    if (req && req->message[0]) {
        PushQueueSlot("", req->message, "");
        if (g_theme.notif_suppress) return 0;
    }
    if (g_orig_notif) return g_orig_notif(device, req, size, blocking);
    return 0;
}

bool SafeInstallNotifDetour() {
    SET_TRACE("S6:detour", "resolve_sceKernelSendNotificationRequest");
    void* fn = reinterpret_cast<void*>(&sceKernelSendNotificationRequest);
    const uint8_t* p = reinterpret_cast<const uint8_t*>(fn);
    if (p && p[0] == 0xE9) {
        int32_t rel = 0;
        memcpy(&rel, p + 1, sizeof(rel));
        fn = const_cast<uint8_t*>(p + 5 + rel);
        p = reinterpret_cast<const uint8_t*>(fn);
    }
    for (int i = 0; i < 14; ++i) {
        if (p[i] == 0xEB || (p[i] >= 0x70 && p[i] <= 0x7F)) {
            LogLine("WARN", "Skipping ShellUI notif detour (short branch at +%d)", i);
            return false;
        }
    }
    Detour_Construct(&g_det_notif, DetourMode_x64);
    g_orig_notif = reinterpret_cast<SendNotifFn>(
        Detour_DetourFunction(&g_det_notif, reinterpret_cast<uint64_t>(fn),
                              reinterpret_cast<void*>(&Hook_SendNotificationRequest))
    );
    g_detour_ok = (g_orig_notif != nullptr);
    LogLine("BOOT", "ShellUI notif detour %s", g_detour_ok ? "INSTALLED" : "FAILED");
    return g_detour_ok;
}

typedef int32_t (*PadReadStateFn)(int32_t handle, OrbisPadData* data);
typedef int32_t (*LncLaunchAppFn)(const char* titleId, const char** argv, void* param);
struct LncParam { uint32_t size; uint32_t user_id; uint32_t app_opt; uint64_t crash_report; uint32_t check_flag; };
typedef int32_t (*UserGetFgFn)(int32_t* uid);

Detour         g_det_pad{};
PadReadStateFn g_orig_pad   = nullptr;
LncLaunchAppFn g_lnc_launch = nullptr;
UserGetFgFn    g_user_fg    = nullptr;
bool           g_pad_ok     = false;
uint32_t       g_prev_pad   = 0;

void* FindSymbolAcrossModules(const char* name) {
    OrbisKernelModule handles[512];
    size_t count = 0;
    GetModuleListInternalFn getListInt = nullptr;
    void* sym = nullptr;
    if (sceKernelDlsym(0x2001, "sceKernelGetModuleListInternal", &sym) == 0 && sym) {
        getListInt = reinterpret_cast<GetModuleListInternalFn>(sym);
    }
    int rc = getListInt ? getListInt(handles, 512, &count) : sceKernelGetModuleList(handles, 512, &count);
    if (rc != 0) return nullptr;
    for (size_t i = 0; i < count && i < 512; ++i) {
        void* p = nullptr;
        if (sceKernelDlsym(handles[i], name, &p) == 0 && p) return p;
    }
    return nullptr;
}

void LaunchCurrentCardGame() {
    if (!g_lnc_launch || g_cur_card < 0 || g_cur_card >= g_game_count) return;
    const char* tid = g_games[g_cur_card].title_id;
    if (!tid || !tid[0]) return;
    int32_t uid = 0x10000000;
    if (g_user_fg) g_user_fg(&uid);
    LncParam pm{};
    pm.size = sizeof(pm);
    pm.user_id = static_cast<uint32_t>(uid);
    LogEvent("LAUNCH_GAME %s (%s)", tid, g_games[g_cur_card].title);
    g_lnc_launch(tid, nullptr, &pm);
}

int32_t Hook_PadReadState(int32_t handle, OrbisPadData* data) {
    int32_t rc = g_orig_pad ? g_orig_pad(handle, data) : 0;
    if (rc == 0 && data) {
        uint32_t b = data->buttons;
        uint32_t edge = b & ~g_prev_pad;
        g_prev_pad = b;

        const bool l1 = (b & ORBIS_PAD_BUTTON_L1) != 0;
        const bool r1 = (b & ORBIS_PAD_BUTTON_R1) != 0;

        if (l1 && r1 && (edge & ORBIS_PAD_BUTTON_OPTIONS)) {
            g_guide_open = !g_guide_open;
            __atomic_store_n(&g_want_layout_apply, 1u, __ATOMIC_RELEASE);
        } else if (l1 && r1 && (edge & ORBIS_PAD_BUTTON_SQUARE)) {
            g_stock_ps4_view = !g_stock_ps4_view;
            __atomic_store_n(&g_want_layout_apply, 1u, __ATOMIC_RELEASE);
        } else if (l1 && !r1 && g_theme.x360_style != SMKD_X360_OVERLAY_ONLY && !g_stock_ps4_view) {
            bool navChanged = false;
            if (edge & ORBIS_PAD_BUTTON_RIGHT) { g_cur_card = (g_cur_card + 1) % kNumCards; navChanged = true; }
            if (edge & ORBIS_PAD_BUTTON_LEFT)  { g_cur_card = (g_cur_card - 1 + kNumCards) % kNumCards; navChanged = true; }
            if (edge & ORBIS_PAD_BUTTON_DOWN)  { g_cur_channel = (g_cur_channel + 1) % kNumChannels; navChanged = true; }
            if (edge & ORBIS_PAD_BUTTON_UP)    { g_cur_channel = (g_cur_channel - 1 + kNumChannels) % kNumChannels; navChanged = true; }
            if (navChanged) {
                __atomic_store_n(&g_want_nav_refresh, 1u, __ATOMIC_RELEASE);
            }
            if (edge & ORBIS_PAD_BUTTON_CROSS) {
                __atomic_store_n(&g_want_launch_card, 1u, __ATOMIC_RELEASE);
            }
        }
    }
    return rc;
}

void SafeInstallPadHook() {
    g_lnc_launch = reinterpret_cast<LncLaunchAppFn>(FindSymbolAcrossModules("sceLncUtilLaunchApp"));
    g_user_fg    = reinterpret_cast<UserGetFgFn>(FindSymbolAcrossModules("sceUserServiceGetForegroundUser"));
    void* fn = FindSymbolAcrossModules("scePadReadState");
    if (!fn) {
        LogLine("WARN", "scePadReadState not found in SceShellUI");
        return;
    }
    const uint8_t* p = reinterpret_cast<const uint8_t*>(fn);
    if (p[0] == 0xE9) {
        int32_t rel = 0;
        memcpy(&rel, p + 1, sizeof(rel));
        fn = const_cast<uint8_t*>(p + 5 + rel);
        p = reinterpret_cast<const uint8_t*>(fn);
    }
    for (int i = 0; i < 14; ++i) {
        if (p[i] == 0xEB || (p[i] >= 0x70 && p[i] <= 0x7F)) {
            LogLine("WARN", "Skipping Pad detour (short branch at +%d)", i);
            return;
        }
    }
    Detour_Construct(&g_det_pad, DetourMode_x64);
    g_orig_pad = reinterpret_cast<PadReadStateFn>(
        Detour_DetourFunction(&g_det_pad, reinterpret_cast<uint64_t>(fn),
                              reinterpret_cast<void*>(&Hook_PadReadState))
    );
    g_pad_ok = (g_orig_pad != nullptr);
    LogLine("BOOT", "ShellUI Pad detour %s (lnc=%p)", g_pad_ok ? "INSTALLED" : "FAILED",
            reinterpret_cast<void*>(g_lnc_launch));
}

// ─── Alive Status File & Single-Instance Lock ────────────────────────────────

SmkdShellLock* g_lock_map = nullptr;
int            g_lock_fd  = -1;

bool AcquireShellLock() {
    EnsureLogDirs();
    int fd = sceKernelOpen(SMKD_SHELL_LOCK_PATH, kOrbisRdWr | kOrbisCreat, 0666);
    if (fd < 0) return true;
    int64_t sz = sceKernelLseek(fd, 0, 2);
    if (sz < static_cast<int64_t>(sizeof(SmkdShellLock))) {
        SmkdShellLock blank{};
        sceKernelLseek(fd, 0, 0);
        sceKernelWrite(fd, &blank, sizeof(blank));
        sceKernelFsync(fd);
    }
    void* addr = nullptr;
    int rc = sceKernelMmap(nullptr, sizeof(SmkdShellLock), kProtRead | kProtWrite, kMapShared, fd, 0, &addr);
    if (rc < 0 || !addr || addr == reinterpret_cast<void*>(-1)) {
        sceKernelClose(fd);
        return true;
    }
    OrbisKernelTimeval tv{};
    sceKernelGettimeofday(&tv);
    auto* lk = static_cast<SmkdShellLock*>(addr);
    if (lk->magic == SMKD_SHELL_LOCK_MAGIC && lk->pid == g_pid &&
        tv.tv_sec > 0 && lk->unix_sec > 0 && (tv.tv_sec - lk->unix_sec) <= 8) {
        __atomic_store_n(&lk->want_reload, 1u, __ATOMIC_RELEASE);
        sceKernelMunmap(lk, sizeof(SmkdShellLock));
        sceKernelClose(fd);
        return false;
    }
    lk->magic = SMKD_SHELL_LOCK_MAGIC;
    lk->pid = g_pid;
    lk->unix_sec = static_cast<int64_t>(tv.tv_sec);
    lk->want_reload = 0;
    lk->instance_gen += 1u;
    g_lock_fd = fd;
    g_lock_map = lk;
    return true;
}

void WriteAliveStatus(bool monoOk, bool widgetsOk) {
    OrbisKernelTimeval tv{};
    sceKernelGettimeofday(&tv);
    if (g_lock_map) g_lock_map->unix_sec = static_cast<int64_t>(tv.tv_sec);

    int fd = sceKernelOpen(SMKD_THEME_ALIVE_PATH, kOrbisWrOnly | kOrbisCreat | kOrbisTrunc, 0666);
    if (fd < 0) return;
    char buf[448];
    uint64_t hb = sceKernelGetProcessTime() / 1000000ull;
    int n = snprintf(buf, sizeof(buf),
                     "pid=%d\nmono=%d\nwidgets=%d\ndetour=%d\nscene=%s\nrev=%u\npreset=%s\nheartbeat=%llu\nunix_ts=%lld\n",
                     g_pid, monoOk ? 1 : 0, widgetsOk ? 1 : 0, g_detour_ok ? 1 : 0,
                     g_scene_name, g_theme.revision, g_theme.preset_name,
                     static_cast<unsigned long long>(hb),
                     static_cast<long long>(tv.tv_sec));
    if (n > 0) sceKernelWrite(fd, buf, static_cast<size_t>(n));
    sceKernelClose(fd);
}

// ─── Main Worker Thread (PURE C I/O ONLY after UI Hook installed!) ───────────

volatile bool g_running = true;

void* WorkerMain(void* arg) {
    (void)arg;
    InstallCrashHandlers();
    struct proc_info pi{};
    if (sys_sdk_proc_info(&pi) == 0) g_pid = pi.pid;
    if (!AcquireShellLock()) return nullptr;

    OpenBootLog();
    LogLine("BOOT", "SmackdThemeShell v2 started in pid=%d", g_pid);

    sceKernelUsleep(700000);
    LoadThemeConfig(g_theme);
    g_pending_theme = g_theme;
    LoadGamesIndex();
    OpenOrInitNotifyQueue();

    bool monoOk = ResolveMonoApi();
    if (monoOk) {
        g_domain = g_mono.get_root_domain();
        if (g_domain && g_mono.thread_attach(g_domain)) {
            if (CachePuiClassesAndProps()) {
                g_sys_root = FindSceneRoots();
                if (!TryInstallMainUiHook() && g_sys_root) {
                    // Safe fallback: build once on attach
                    if (BuildWidgetTreeUiThread(g_sys_root)) {
                        ApplyLayoutToWidgetsUiThread();
                        ShowToastUiThread(g_theme.notif_prefix, "Xbox 360 & Stealth Shell Active", g_theme.notif_badge);
                    }
                }
            }
        }
    }

    SafeInstallNotifDetour();
    SafeInstallPadHook();
    WriteAliveStatus(monoOk, g_widgets_ready);

    uint32_t lastRev = g_theme.revision;
    uint32_t tick = 0;

    while (g_running) {
        SET_TRACE("S7:poll_loop", "pure_c_io");

        bool forceReload = false;
        if (g_lock_map && __atomic_exchange_n(&g_lock_map->want_reload, 0u, __ATOMIC_ACQ_REL) != 0u) {
            forceReload = true;
        }

        // 1. Hot-reload theme.cfg (pure POSIX I/O)
        if (forceReload || (tick % 8u) == 0u) {
            ShellTheme candidate = g_pending_theme;
            if (LoadThemeConfig(candidate) && (forceReload || candidate.revision != lastRev)) {
                lastRev = candidate.revision;
                g_pending_theme = candidate;
                LoadGamesIndex();
                if (g_main_hook_ok) {
                    __atomic_store_n(&g_want_layout_apply, 1u, __ATOMIC_RELEASE);
                } else {
                    g_theme = g_pending_theme;
                    ApplyLayoutToWidgetsUiThread();
                }
                LogEvent("CONFIG_RELOAD rev=%u preset=%s", candidate.revision, candidate.preset_name);
            }
        }

        // 2. Guide Blade toggle file (pure POSIX I/O)
        if ((tick % 5u) == 0u) {
            int tfd = sceKernelOpen(SMKD_THEME_TOGGLE_PATH, kOrbisRdOnly, 0);
            if (tfd >= 0) {
                sceKernelClose(tfd);
                sceKernelUnlink(SMKD_THEME_TOGGLE_PATH);
                g_guide_open = !g_guide_open;
                if (g_main_hook_ok) {
                    __atomic_store_n(&g_want_layout_apply, 1u, __ATOMIC_RELEASE);
                } else {
                    ApplyLayoutToWidgetsUiThread();
                }
            }
        }

        // 3. Shared notification queue (pure mmap read)
        if (g_queue_map && g_widgets_ready) {
            uint32_t widx = __atomic_load_n(&g_queue_map->write_idx, __ATOMIC_ACQUIRE);
            if (widx != g_last_write_idx) {
                if (widx - g_last_write_idx > SMKD_QUEUE_CAP) g_last_write_idx = widx - 1u;
                const SmkdNotifySlot& s = g_queue_map->slots[g_last_write_idx % SMKD_QUEUE_CAP];
                uint32_t seq = __atomic_load_n(&s.seq, __ATOMIC_ACQUIRE);
                if (seq != 0) {
                    if (g_main_hook_ok) {
                        CopyStr(g_pending_toast_t, sizeof(g_pending_toast_t), s.flags ? s.title : g_theme.notif_prefix);
                        CopyStr(g_pending_toast_b, sizeof(g_pending_toast_b), s.body);
                        CopyStr(g_pending_toast_g, sizeof(g_pending_toast_g), s.badge);
                        __atomic_store_n(&g_want_toast_show, 1u, __ATOMIC_RELEASE);
                    } else {
                        ShowToastUiThread(s.flags ? s.title : g_theme.notif_prefix, s.body, s.badge);
                    }
                }
                ++g_last_write_idx;
            }
        }

        // 4. Fallback expiry check if no main UI hook was installed
        if (!g_main_hook_ok && g_widgets_ready) {
            if (__atomic_exchange_n(&g_want_layout_apply, 0u, __ATOMIC_ACQ_REL) != 0u) {
                ApplyLayoutToWidgetsUiThread();
            }
            if (__atomic_exchange_n(&g_want_nav_refresh, 0u, __ATOMIC_ACQ_REL) != 0u) {
                UpdateXbox360HomeUiThread();
            }
            HideToastIfExpiredUiThread();
        }
        if (__atomic_exchange_n(&g_want_launch_card, 0u, __ATOMIC_ACQ_REL) != 0u) {
            LaunchCurrentCardGame();
        }

        // 5. Pure POSIX heartbeat every 2s
        if ((tick % 60u) == 0u) {
            WriteAliveStatus(monoOk, g_widgets_ready);
        }

        ++tick;
        sceKernelUsleep(33000);
    }

    if (g_lock_map) {
        g_lock_map->pid = 0;
        sceKernelMunmap(g_lock_map, sizeof(SmkdShellLock));
        g_lock_map = nullptr;
    }
    if (g_lock_fd >= 0) { sceKernelClose(g_lock_fd); g_lock_fd = -1; }
    if (g_queue_map) { sceKernelMunmap(g_queue_map, sizeof(SmkdNotifyQueue)); g_queue_map = nullptr; }
    if (g_queue_fd >= 0) { sceKernelClose(g_queue_fd); g_queue_fd = -1; }
    if (g_boot_fd >= 0) { sceKernelClose(g_boot_fd); g_boot_fd = -1; }
    return nullptr;
}

} // namespace

extern "C" {

int module_start(size_t argc, const void* argp) {
    (void)argc; (void)argp;
    OrbisPthread thr;
    if (scePthreadCreate(&thr, nullptr, WorkerMain, nullptr, "smkd_theme_shell") == 0) {
        scePthreadDetach(thr);
    }
    return 0;
}

int module_stop(size_t argc, const void* argp) {
    (void)argc; (void)argp;
    g_running = false;
    sceKernelUsleep(100000);
    if (g_main_hook_ok) { Detour_Destroy(&g_det_ui); g_main_hook_ok = false; }
    if (g_detour_ok)    { Detour_Destroy(&g_det_notif); g_detour_ok = false; }
    if (g_pad_ok)       { Detour_Destroy(&g_det_pad); g_pad_ok = false; }
    for (uint32_t i = 0; i < g_gc_count; ++i) {
        if (g_gc_handles[i] && g_mono.gchandle_free) g_mono.gchandle_free(g_gc_handles[i]);
    }
    g_gc_count = 0;
    return 0;
}

attr_public int32_t plugin_load(int32_t argc, const char* argv[])   { (void)argc; (void)argv; return 0; }
attr_public int32_t plugin_unload(int32_t argc, const char* argv[]) { (void)argc; (void)argv; return 0; }

} // extern "C"
