// smackdthemeshell/src/main.cpp
// C++17 / GoldHEN SceShellUI theme, custom notification & HUD overlay PRX / PS4 SceShellUI
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <GoldHEN/Common.h>
#include <GoldHEN/Detour.h>
#include <orbis/Sysmodule.h>
#include <orbis/libkernel.h>

#include "theme_ipc.hpp"

#define attr_public __attribute__((visibility("default")))

extern "C" {
attr_public const char* g_pluginName = "Smackd Theme Shell";
attr_public const char* g_pluginDesc = "Live custom notifications, Xbox 360 / Stealth HUD & theme shell overlay";
attr_public const char* g_pluginAuth = "Smackd";
attr_public uint32_t g_pluginVersion = 0x00000100;
}

namespace {

// ─── Constants ───────────────────────────────────────────────────────────────

constexpr uint32_t kPageSize  = 0x4000;
constexpr int      kOrbisRdOnly  = 0x0000;
constexpr int      kOrbisRdWr    = 0x0002;
constexpr int      kOrbisWrOnly  = 0x0001;
constexpr int      kOrbisAppend  = 0x0008;
constexpr int      kOrbisCreat   = 0x0200;
constexpr int      kOrbisTrunc   = 0x0400;
constexpr int      kProtRead     = 0x01;
constexpr int      kProtWrite    = 0x02;
constexpr int      kProtExec     = 0x04;
constexpr int      kMapShared    = 0x0001;
constexpr uint32_t kMaxBootLog   = 256u * 1024u;
constexpr uint32_t kMaxGcHandles = 96u;
constexpr float    kSafeX        = 48.0f;
constexpr float    kSafeY        = 28.0f;

#define PAGE_ALIGN(addr) (reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(addr) & ~(static_cast<uintptr_t>(kPageSize) - 1)))

// ─── Crash Breadcrumbs & Async-Safe Crash Dump ───────────────────────────────

volatile const char* g_stage  = "init";
volatile const char* g_action = "none";
volatile int         g_in_crash = 0;
int                  g_pid = 0;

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

constexpr int kSigSegv = 11;
constexpr int kSigBus  = 10;
constexpr int kSigIll  = 4;
constexpr int kSigAbrt = 6;
constexpr int kSigFpe  = 8;
constexpr int kSaSigInfo   = 0x0040;
constexpr int kSaResetHand = 0x0004;

#define SET_TRACE(st, act) do { g_stage = (st); g_action = (act); } while (0)

void WriteHexU64(char* dst, uint64_t v) {
    static const char kHex[] = "0123456789ABCDEF";
    dst[0] = '0';
    dst[1] = 'x';
    for (int i = 0; i < 16; ++i) {
        dst[2 + i] = kHex[(v >> ((15 - i) * 4)) & 0xFu];
    }
    dst[18] = '\0';
}

void WriteCrashDump(int sig, void* infoPtr) {
    if (__atomic_exchange_n(&g_in_crash, 1, __ATOMIC_ACQ_REL) != 0) {
        return;
    }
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
        appStr("=== SmackdThemeShell CRASH ===\n");
        appStr("signal=");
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

int g_boot_fd = -1;
uint32_t g_boot_bytes = 0;

void EnsureLogDirs() {
    sceKernelMkdir("/user/data/GoldHEN", 0777);
    sceKernelMkdir("/user/data/GoldHEN/plugins", 0777);
    sceKernelMkdir(SMKD_THEME_DIR, 0777);
    sceKernelMkdir(SMKD_THEME_LOGS_DIR, 0777);
    sceKernelMkdir(SMKD_THEME_PROFILES_DIR, 0777);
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

// ─── Dynamic Mono ABI (resolved via sceKernelDlsym at runtime) ──────────────

struct MonoDomain;
struct MonoAssembly;
struct MonoImage;
struct MonoClass;
struct MonoMethod;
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

// In Sony's Mono 3.x/4.x, parent pointer sits in MonoClass. We resolve parent via
// mono_class_get_parent if available instead of guessing a struct offset.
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

    // Try sceKernelGetModuleListInternal via libkernel handle 0x2001 first so we see system PRXs too.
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
        LogLine("ERR", "mono_get_root_domain not found in any loaded module");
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
    ok &= res("mono_thread_attach",              g_mono.thread_attach, true);
    ok &= res("mono_domain_assembly_open",       g_mono.domain_assembly_open, true);
    ok &= res("mono_assembly_get_image",         g_mono.assembly_get_image, true);
    ok &= res("mono_class_from_name",            g_mono.class_from_name, true);
    ok &= res("mono_class_get_method_from_name", g_mono.class_get_method_from_name, true);
    ok &= res("mono_class_get_property_from_name", g_mono.class_get_property_from_name, true);
    ok &= res("mono_property_get_get_method",    g_mono.property_get_get_method, true);
    ok &= res("mono_property_get_set_method",    g_mono.property_get_set_method, true);
    ok &= res("mono_runtime_invoke",             g_mono.runtime_invoke, true);
    ok &= res("mono_object_new",                 g_mono.object_new, true);
    ok &= res("mono_runtime_object_init",        g_mono.runtime_object_init, true);
    ok &= res("mono_string_new",                 g_mono.string_new, true);
    ok &= res("mono_gchandle_new",               g_mono.gchandle_new, true);
    ok &= res("mono_gchandle_free",              g_mono.gchandle_free, true);
    // Optional helpers
    res("mono_class_get_parent",      g_mono.class_get_parent, false);
    res("mono_class_get_methods",     g_mono.class_get_methods, false);
    res("mono_class_get_properties",  g_mono.class_get_properties, false);
    res("mono_property_get_name",     g_mono.property_get_name, false);
    res("mono_method_get_name",       g_mono.method_get_name, false);
    res("mono_object_unbox",          g_mono.object_unbox, false);
    res("mono_aot_get_method",        g_mono.aot_get_method, false);
    res("mono_compile_method",        g_mono.compile_method, false);
    return ok;
}

// ─── Theme Configuration (parsed from /user/data/SmackdThemes/theme.cfg) ────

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
    char     preset_name[48] = "Xbox 360 NXE";

    // Notification
    int      notif_style    = SMKD_NOTIF_XBOX360_PILL;
    int      notif_pos      = SMKD_POS_BOTTOM_CENTER;
    int      notif_dur_ms   = 4500;
    int      notif_w        = 620;
    int      notif_h        = 92;
    int      notif_border_w = 2;
    float    notif_opacity  = 0.94f;
    int      notif_suppress = 1;
    uint32_t notif_bg       = 0xF014171Eu;
    uint32_t notif_border   = 0xFF107C10u;
    uint32_t notif_accent   = 0xFF28B828u;
    uint32_t notif_title_c  = 0xFFFFFFFFu;
    uint32_t notif_body_c   = 0xFFD4E6D4u;
    char     notif_badge[16]  = "360";
    char     notif_prefix[48] = "Achievement Unlocked";

    // Status Bar
    int      bar_mode       = SMKD_BAR_TOP;
    int      bar_h          = 46;
    float    bar_opacity    = 0.88f;
    int      bar_show_clock = 1;
    int      bar_show_tag   = 1;
    uint32_t bar_bg         = 0xE810141Bu;
    uint32_t bar_accent     = 0xFF107C10u;
    uint32_t bar_text       = 0xFFF2FFF2u;
    char     bar_left[64]   = "XBOX 360 NXE  |  PS4 GoldHEN";
    char     bar_right[64]  = "Smackd Live";

    // Guide / Stealth Blade Overlay
    int      guide_mode     = SMKD_GUIDE_COMBO_TOGGLE;
    int      guide_side     = 0; // 0 = left, 1 = right
    int      guide_w        = 440;
    uint32_t guide_bg       = 0xEE11151Cu;
    uint32_t guide_border   = 0xFF28B828u;
    uint32_t guide_accent   = 0xFF107C10u;
    uint32_t guide_text     = 0xFFFFFFFFu;
    char     guide_title[48]    = "Xbox 360 Guide";
    char     guide_subtitle[64] = "Gamertag: Smackd  |  GoldHEN Active";

    // Frame & Screen Tint
    int      frame_mode     = SMKD_FRAME_TOP_BOT;
    int      frame_thick    = 4;
    uint32_t frame_color    = 0xFF9D4EDDu;
    uint32_t tint_color     = 0xFF0A0618u;
    float    tint_opacity   = 0.08f;

    // Home Dashboard (TopMenu) Skin + Floating Stealth Status Card
    int      dash_card      = 1;
    uint32_t dash_bg        = 0xD8070810u;
    uint32_t dash_accent    = 0xFF9D4EDDu;
    float    dash_opacity   = 0.72f;

    // Preferred scene
    char     scene_target[32] = "auto";
};

ShellTheme g_theme{};

uint32_t ParseU32(const char* s) {
    if (!s) return 0;
    uint32_t v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10u + static_cast<uint32_t>(*s - '0');
        ++s;
    }
    return v;
}

int ParseInt(const char* s) {
    if (!s) return 0;
    bool neg = false;
    if (*s == '-') { neg = true; ++s; }
    else if (*s == '+') { ++s; }
    int v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        ++s;
    }
    return neg ? -v : v;
}

float ParseFloat(const char* s) {
    if (!s) return 0.0f;
    bool neg = false;
    if (*s == '-') { neg = true; ++s; }
    else if (*s == '+') { ++s; }
    float v = 0.0f;
    while (*s >= '0' && *s <= '9') {
        v = v * 10.0f + static_cast<float>(*s - '0');
        ++s;
    }
    if (*s == '.') {
        ++s;
        float scale = 0.1f;
        while (*s >= '0' && *s <= '9') {
            v += static_cast<float>(*s - '0') * scale;
            scale *= 0.1f;
            ++s;
        }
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

int ClampInt(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

float ClampFloat(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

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
        else if (strcmp(k, "dash_opacity") == 0)   next.dash_opacity = ClampFloat(ParseFloat(v), 0.0f, 0.90f);
        else if (strcmp(k, "scene_target") == 0)   CopyStr(next.scene_target, sizeof(next.scene_target), v);
    }

    out = next;
    return true;
}

// ─── PUI Widget Infrastructure ───────────────────────────────────────────────

struct PUIColor {
    float r, g, b, a;
};

MonoDomain* g_domain     = nullptr;
MonoImage*  g_pui_image  = nullptr;
MonoImage*  g_app_image  = nullptr;
const char* g_pui_ns     = nullptr;
char        g_scene_name[32] = "none";

MonoClass* g_cls_widget = nullptr;
MonoClass* g_cls_panel  = nullptr;
MonoClass* g_cls_label  = nullptr;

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
MonoMethod* g_add_child      = nullptr;
MonoMethod* g_prepend_child  = nullptr;

uint32_t g_gc_handles[kMaxGcHandles];
uint32_t g_gc_count = 0;

// TopMenu Dashboard Skin Widgets (Home Screen only)
MonoObject* g_topmenu_root_w = nullptr;
MonoObject* g_topmenu_skin   = nullptr;
MonoObject* g_dash_bg_panel  = nullptr;
MonoObject* g_dash_card_rim  = nullptr;
MonoObject* g_dash_card_bg   = nullptr;
MonoObject* g_dash_card_top  = nullptr;
MonoObject* g_dash_card_h    = nullptr;
MonoObject* g_dash_card_r1   = nullptr;
MonoObject* g_dash_card_r2   = nullptr;
MonoObject* g_dash_card_ft   = nullptr;
bool        g_dash_behind_ok = false;

// Widgets (SystemOverlay)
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
MonoObject* g_notif_title_lb = nullptr;
MonoObject* g_notif_body_lb  = nullptr;
MonoObject* g_notif_prog     = nullptr;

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

void SetVisible(MonoObject* obj, bool v) {
    InvokeBool(g_set_vis, obj, v);
}

void SetAlpha(MonoObject* obj, float a) {
    InvokeFloat(g_set_alpha, obj, ClampFloat(a, 0.0f, 1.0f));
}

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
        static const char* kNames[] = {"AppendChild", "InsertChildBelow", "AddChildLast", "AddChildFirst", "AddChild", nullptr};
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

bool AddChildBehind(MonoObject* parent, MonoObject* child) {
    if (!parent || !child) return false;
    if (!g_prepend_child && parent->vtable && parent->vtable->klass) {
        static const char* kPre[] = {"PrependChild", "AddChildFirst", nullptr};
        for (int i = 0; kPre[i]; ++i) {
            g_prepend_child = FindMethodHierarchy(parent->vtable->klass, kPre[i], 1);
            if (g_prepend_child) {
                LogLine("BOOT", "PrependChild method = %s", kPre[i]);
                break;
            }
        }
    }
    if (g_prepend_child) {
        void* args[] = { child };
        MonoObject* exc = nullptr;
        g_mono.runtime_invoke(g_prepend_child, parent, args, &exc);
        if (!exc) return true;
    }
    return false;
}

MonoAssembly* TryOpenAssembly(const char* const* names) {
    for (int i = 0; names[i]; ++i) {
        MonoAssembly* a = g_mono.domain_assembly_open(g_domain, names[i]);
        if (a) return a;
    }
    return nullptr;
}

bool PatchMainThreadCheck(MonoImage* image, const char* ns) {
    static const char* kCls[] = {"UISystem", "Application", "UIContext", nullptr};
    static const char* kMth[] = {"CheckRunningOnMainThread", "checkRunningOnMainThread", "IsMainThread", nullptr};
    for (int ci = 0; kCls[ci]; ++ci) {
        MonoClass* cls = g_mono.class_from_name(image, ns, kCls[ci]);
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
            LogLine("BOOT", "Patched %s.%s.%s -> ret", ns, kCls[ci], kMth[mi]);
            return true;
        }
    }
    return false;
}

MonoObject* FindBestSceneRoot() {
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
    if (!lmCls) {
        LogLine("ERR", "LayerManager/SceneManager class not found");
        return nullptr;
    }
    MonoMethod* findScene = g_mono.class_get_method_from_name(lmCls, "FindContainerSceneByPath", 1);
    if (!findScene) findScene = g_mono.class_get_method_from_name(lmCls, "FindScene", 1);
    if (!findScene) findScene = g_mono.class_get_method_from_name(lmCls, "GetScene", 1);
    if (!findScene) {
        LogLine("ERR", "No FindContainerSceneByPath/FindScene method");
        return nullptr;
    }

    // Probe candidate scenes in priority order: SystemOverlay/Overlay sits on top of BOTH TopMenu and Games.
    const char* candidates[10] = {};
    int cidx = 0;
    if (g_theme.scene_target[0] && strcmp(g_theme.scene_target, "auto") != 0) {
        candidates[cidx++] = g_theme.scene_target;
    }
    static const char* kDefaults[] = {"SystemOverlay", "Overlay", "Game", "System", "TopMenu", "Dialog", nullptr};
    for (int i = 0; kDefaults[i]; ++i) candidates[cidx++] = kDefaults[i];
    candidates[cidx] = nullptr;

    MonoObject* chosenScene = nullptr;
    MonoObject* topMenuScene = nullptr;
    for (int i = 0; candidates[i]; ++i) {
        MonoString* ms = g_mono.string_new(g_domain, candidates[i]);
        void* args[] = { ms };
        MonoObject* exc = nullptr;
        MonoObject* sc = g_mono.runtime_invoke(findScene, nullptr, args, &exc);
        LogLine("BOOT", "Scene '%s' -> %p", candidates[i], static_cast<void*>(sc));
        if (sc && strcmp(candidates[i], "TopMenu") == 0) {
            topMenuScene = sc;
        }
        if (sc && !chosenScene) {
            chosenScene = sc;
            CopyStr(g_scene_name, sizeof(g_scene_name), candidates[i]);
        }
    }
    if (!chosenScene) return nullptr;

    MonoClass* scCls = chosenScene->vtable ? chosenScene->vtable->klass : nullptr;
    if (!scCls) return nullptr;
    MonoProperty* rootProp = g_mono.class_get_property_from_name(scCls, "RootWidget");
    if (!rootProp) {
        LogLine("ERR", "Chosen scene has no RootWidget property");
        return nullptr;
    }
    MonoMethod* getRoot = g_mono.property_get_get_method(rootProp);
    if (!getRoot) return nullptr;
    MonoObject* exc = nullptr;
    MonoObject* root = g_mono.runtime_invoke(getRoot, chosenScene, nullptr, &exc);
    if (topMenuScene && topMenuScene != chosenScene) {
        MonoObject* tmExc = nullptr;
        g_topmenu_root_w = g_mono.runtime_invoke(getRoot, topMenuScene, nullptr, &tmExc);
        LogLine("BOOT", "TopMenu RootWidget=%p", static_cast<void*>(g_topmenu_root_w));
    }
    LogLine("BOOT", "Chosen scene='%s' RootWidget=%p", g_scene_name, static_cast<void*>(root));
    return root;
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
    if (!puiAsm) {
        LogLine("ERR", "Failed to open PUI assembly");
        return false;
    }
    g_pui_image = g_mono.assembly_get_image(puiAsm);
    MonoAssembly* appAsm = TryOpenAssembly(kAppNames);
    g_app_image = appAsm ? g_mono.assembly_get_image(appAsm) : nullptr;

    for (int i = 0; kNs[i]; ++i) {
        g_cls_label = g_mono.class_from_name(g_pui_image, kNs[i], "Label");
        if (g_cls_label) {
            g_pui_ns = kNs[i];
            break;
        }
    }
    if (!g_cls_label) {
        LogLine("ERR", "PUI Label class not found");
        return false;
    }
    g_cls_widget = g_mono.class_from_name(g_pui_image, g_pui_ns, "Widget");
    g_cls_panel  = g_mono.class_from_name(g_pui_image, g_pui_ns, "Panel");
    LogLine("BOOT", "PUI ns=%s Widget=%p Panel=%p Label=%p",
            g_pui_ns, static_cast<void*>(g_cls_widget), static_cast<void*>(g_cls_panel), static_cast<void*>(g_cls_label));

    if (!PatchMainThreadCheck(g_pui_image, g_pui_ns) && g_app_image) {
        for (int i = 0; kNs[i]; ++i) {
            if (PatchMainThreadCheck(g_app_image, kNs[i])) break;
        }
    }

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

    LogLine("BOOT", "Setters: x=%p y=%p w=%p h=%p vis=%p alpha=%p bg=%p tc=%p text=%p",
            reinterpret_cast<void*>(g_set_x), reinterpret_cast<void*>(g_set_y),
            reinterpret_cast<void*>(g_set_w), reinterpret_cast<void*>(g_set_h),
            reinterpret_cast<void*>(g_set_vis), reinterpret_cast<void*>(g_set_alpha),
            reinterpret_cast<void*>(g_set_bg_color), reinterpret_cast<void*>(g_set_text_color),
            reinterpret_cast<void*>(g_set_text));
    return g_set_x && g_set_y && g_set_w && g_set_h && g_set_vis;
}

bool BuildWidgetTree(MonoObject* sceneRoot) {
    SET_TRACE("S5:widget_tree", "create_widgets");
    g_root_overlay = NewPanel();
    if (!g_root_overlay) return false;
    SetRect(g_root_overlay, 0.0f, 0.0f, 1920.0f, 1080.0f);
    SetPanelColor(g_root_overlay, 0x00000000u);
    if (!AddChild(sceneRoot, g_root_overlay)) {
        LogLine("ERR", "Failed to attach root_overlay to scene RootWidget");
        return false;
    }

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

    // 1. Tint + 4 screen frame borders
    g_tint_panel = makePanel(g_root_overlay);
    g_frame_t    = makePanel(g_root_overlay);
    g_frame_b    = makePanel(g_root_overlay);
    g_frame_l    = makePanel(g_root_overlay);
    g_frame_r    = makePanel(g_root_overlay);

    // 2. Status bar
    g_bar_bg        = makePanel(g_root_overlay);
    g_bar_accent    = makePanel(g_root_overlay);
    g_bar_left_lbl  = makeLabel(g_root_overlay, "", 0, 1);
    g_bar_right_lbl = makeLabel(g_root_overlay, "", 2, 1);

    // 3. Guide / Stealth blade panel
    g_guide_border = makePanel(g_root_overlay);
    g_guide_bg     = makePanel(g_root_overlay);
    g_guide_accent = makePanel(g_root_overlay);
    g_guide_title  = makeLabel(g_root_overlay, "", 0, 1);
    g_guide_sub    = makeLabel(g_root_overlay, "", 0, 1);
    for (int i = 0; i < 5; ++i) {
        g_guide_rows[i] = makeLabel(g_root_overlay, "", 0, 1);
    }
    g_guide_foot = makeLabel(g_root_overlay, "Press L1 + R1 + Options to toggle Guide", 0, 1);

    // 4. Custom Notification Toaster (on top of everything)
    g_notif_border   = makePanel(g_root_overlay);
    g_notif_bg       = makePanel(g_root_overlay);
    g_notif_accent   = makePanel(g_root_overlay);
    g_notif_badge_bg = makePanel(g_root_overlay);
    g_notif_badge_lb = makeLabel(g_root_overlay, "GH", 1, 1);
    g_notif_title_lb = makeLabel(g_root_overlay, "", 0, 1);
    g_notif_body_lb  = makeLabel(g_root_overlay, "", 0, 1);
    g_notif_prog     = makePanel(g_root_overlay);

    SetVisible(g_notif_border, false);
    SetVisible(g_notif_bg, false);
    SetVisible(g_notif_accent, false);
    SetVisible(g_notif_badge_bg, false);
    SetVisible(g_notif_badge_lb, false);
    SetVisible(g_notif_title_lb, false);
    SetVisible(g_notif_body_lb, false);
    SetVisible(g_notif_prog, false);

    // 5. Optional TopMenu Home Dashboard Skin + Floating Stealth Status Card
    if (g_topmenu_root_w) {
        MonoObject* backLayer = NewPanel();
        if (backLayer) {
            SetRect(backLayer, 0.0f, 0.0f, 1920.0f, 1080.0f);
            SetPanelColor(backLayer, 0x00000000u);
            g_dash_behind_ok = AddChildBehind(g_topmenu_root_w, backLayer);
            if (!g_dash_behind_ok) {
                AddChild(g_topmenu_root_w, backLayer);
            }
            g_dash_bg_panel = makePanel(backLayer);
            LogLine("BOOT", "TopMenu backdrop attached (behind=%d)", g_dash_behind_ok ? 1 : 0);
        }

        g_topmenu_skin = NewPanel();
        if (g_topmenu_skin && AddChild(g_topmenu_root_w, g_topmenu_skin)) {
            SetRect(g_topmenu_skin, 0.0f, 0.0f, 1920.0f, 1080.0f);
            SetPanelColor(g_topmenu_skin, 0x00000000u);
            g_dash_card_rim = makePanel(g_topmenu_skin);
            g_dash_card_bg  = makePanel(g_topmenu_skin);
            g_dash_card_top = makePanel(g_topmenu_skin);
            g_dash_card_h   = makeLabel(g_topmenu_skin, "", 0, 1);
            g_dash_card_r1  = makeLabel(g_topmenu_skin, "", 0, 1);
            g_dash_card_r2  = makeLabel(g_topmenu_skin, "", 0, 1);
            g_dash_card_ft  = makeLabel(g_topmenu_skin, "L1+R1+Options: Toggle Blade", 0, 1);
            LogLine("BOOT", "TopMenu Stealth Status Card attached");
        }
    }

    LogLine("BOOT", "Widget tree built (gc=%u/%u)", g_gc_count, kMaxGcHandles);
    return true;
}

bool g_guide_open = false;

void ApplyLayoutToWidgets() {
    SET_TRACE("S8:apply_theme", "update_pui_widgets");
    const ShellTheme& t = g_theme;

    // Tint
    if (g_tint_panel) {
        if (t.tint_opacity > 0.005f) {
            SetRect(g_tint_panel, 0.0f, 0.0f, 1920.0f, 1080.0f);
            SetPanelColor(g_tint_panel, t.tint_color);
            SetAlpha(g_tint_panel, t.tint_opacity);
            SetVisible(g_tint_panel, true);
        } else {
            SetVisible(g_tint_panel, false);
        }
    }

    // TopMenu Home Backdrop & Stealth Card
    if (g_dash_bg_panel) {
        float effOp = g_dash_behind_ok ? t.dash_opacity : (t.dash_opacity * 0.22f);
        if (effOp > 0.01f) {
            SetRect(g_dash_bg_panel, 0.0f, 0.0f, 1920.0f, 1080.0f);
            SetPanelColor(g_dash_bg_panel, t.dash_bg);
            SetAlpha(g_dash_bg_panel, effOp);
            SetVisible(g_dash_bg_panel, true);
        } else {
            SetVisible(g_dash_bg_panel, false);
        }
    }

    const float barH = static_cast<float>(t.bar_h);
    const float safeTopY = (t.bar_mode == SMKD_BAR_TOP) ? (kSafeY + barH + 14.0f) : (kSafeY + 12.0f);
    const bool showCard = (t.dash_card != 0 && g_topmenu_skin != nullptr);
    const float cw = (t.dash_card == 2) ? 380.0f : 500.0f;
    const float ch = (t.dash_card == 2) ? 104.0f : 186.0f;
    const float cx = 1920.0f - cw - kSafeX;
    const float cy = safeTopY + 10.0f;
    if (g_dash_card_rim) {
        SetRect(g_dash_card_rim, cx - 2.0f, cy - 2.0f, cw + 4.0f, ch + 4.0f);
        SetPanelColor(g_dash_card_rim, t.dash_accent);
        SetVisible(g_dash_card_rim, showCard);
    }
    if (g_dash_card_bg) {
        SetRect(g_dash_card_bg, cx, cy, cw, ch);
        SetPanelColor(g_dash_card_bg, (t.dash_bg & 0x00FFFFFFu) | 0xEA000000u);
        SetAlpha(g_dash_card_bg, 0.94f);
        SetVisible(g_dash_card_bg, showCard);
    }
    if (g_dash_card_top) {
        SetRect(g_dash_card_top, cx, cy, cw, 6.0f);
        SetPanelColor(g_dash_card_top, t.dash_accent);
        SetVisible(g_dash_card_top, showCard);
    }
    if (g_dash_card_h) {
        SetRect(g_dash_card_h, cx + 18.0f, cy + 16.0f, cw - 36.0f, 34.0f);
        SetLabelColor(g_dash_card_h, t.dash_accent);
        SetLabelText(g_dash_card_h, t.preset_name);
        SetVisible(g_dash_card_h, showCard);
    }
    if (g_dash_card_r1) {
        SetRect(g_dash_card_r1, cx + 18.0f, cy + 56.0f, cw - 36.0f, 32.0f);
        SetLabelColor(g_dash_card_r1, t.bar_text);
        SetLabelText(g_dash_card_r1, t.bar_left);
        SetVisible(g_dash_card_r1, showCard);
    }
    if (g_dash_card_r2) {
        SetRect(g_dash_card_r2, cx + 18.0f, cy + 94.0f, cw - 36.0f, 32.0f);
        SetLabelColor(g_dash_card_r2, t.guide_text);
        SetLabelText(g_dash_card_r2, t.guide_subtitle);
        SetVisible(g_dash_card_r2, showCard && t.dash_card == 1);
    }
    if (g_dash_card_ft) {
        SetRect(g_dash_card_ft, cx + 18.0f, cy + ch - 40.0f, cw - 36.0f, 28.0f);
        SetLabelColor(g_dash_card_ft, t.notif_title_c);
        SetVisible(g_dash_card_ft, showCard && t.dash_card == 1);
    }

    // Frame borders (inside TV overscan safe margin so always visible!)
    const float ft = static_cast<float>(t.frame_thick);
    bool showTB = (t.frame_mode == SMKD_FRAME_TOP_BOT || t.frame_mode == SMKD_FRAME_FULL);
    bool showLR = (t.frame_mode == SMKD_FRAME_FULL);
    if (g_frame_t) {
        SetRect(g_frame_t, kSafeX * 0.5f, kSafeY * 0.5f, 1920.0f - kSafeX, ft);
        SetPanelColor(g_frame_t, t.frame_color);
        SetVisible(g_frame_t, showTB);
    }
    if (g_frame_b) {
        SetRect(g_frame_b, kSafeX * 0.5f, 1080.0f - kSafeY * 0.5f - ft, 1920.0f - kSafeX, ft);
        SetPanelColor(g_frame_b, t.frame_color);
        SetVisible(g_frame_b, showTB);
    }
    if (g_frame_l) {
        SetRect(g_frame_l, kSafeX * 0.5f, kSafeY * 0.5f, ft, 1080.0f - kSafeY);
        SetPanelColor(g_frame_l, t.frame_color);
        SetVisible(g_frame_l, showLR);
    }
    if (g_frame_r) {
        SetRect(g_frame_r, 1920.0f - kSafeX * 0.5f - ft, kSafeY * 0.5f, ft, 1080.0f - kSafeY);
        SetPanelColor(g_frame_r, t.frame_color);
        SetVisible(g_frame_r, showLR);
    }

    // Status Bar (TV safe-zone pill strip)
    bool showBar = (t.bar_mode != SMKD_BAR_OFF);
    float barY = (t.bar_mode == SMKD_BAR_BOTTOM) ? (1080.0f - kSafeY - barH) : kSafeY;
    float accY = (t.bar_mode == SMKD_BAR_BOTTOM) ? barY : (barY + barH - 4.0f);
    if (g_bar_bg) {
        SetRect(g_bar_bg, kSafeX, barY, 1920.0f - kSafeX * 2.0f, barH);
        SetPanelColor(g_bar_bg, t.bar_bg);
        SetAlpha(g_bar_bg, t.bar_opacity);
        SetVisible(g_bar_bg, showBar);
    }
    if (g_bar_accent) {
        SetRect(g_bar_accent, kSafeX, accY, 1920.0f - kSafeX * 2.0f, 4.0f);
        SetPanelColor(g_bar_accent, t.bar_accent);
        SetVisible(g_bar_accent, showBar);
    }
    if (g_bar_left_lbl) {
        SetRect(g_bar_left_lbl, kSafeX + 20.0f, barY, 1140.0f, barH);
        SetLabelColor(g_bar_left_lbl, t.bar_text);
        SetLabelText(g_bar_left_lbl, t.bar_left);
        SetVisible(g_bar_left_lbl, showBar);
    }
    if (g_bar_right_lbl) {
        SetRect(g_bar_right_lbl, 1160.0f, barY, 1920.0f - kSafeX - 20.0f - 1160.0f, barH);
        SetLabelColor(g_bar_right_lbl, t.bar_text);
        SetVisible(g_bar_right_lbl, showBar);
    }

    // Guide / Stealth Blade Overlay (inside TV safe zone)
    bool showGuide = (t.guide_mode == SMKD_GUIDE_ALWAYS_ON) ||
                     (t.guide_mode == SMKD_GUIDE_COMBO_TOGGLE && g_guide_open);
    float gw = static_cast<float>(t.guide_w);
    float gx = t.guide_side ? (1920.0f - gw - kSafeX) : kSafeX;
    float gy = safeTopY + 8.0f;
    float gh = 436.0f;
    if (g_guide_border) {
        SetRect(g_guide_border, gx - 2.0f, gy - 2.0f, gw + 4.0f, gh + 4.0f);
        SetPanelColor(g_guide_border, t.guide_border);
        SetVisible(g_guide_border, showGuide);
    }
    if (g_guide_bg) {
        SetRect(g_guide_bg, gx, gy, gw, gh);
        SetPanelColor(g_guide_bg, t.guide_bg);
        SetVisible(g_guide_bg, showGuide);
    }
    if (g_guide_accent) {
        SetRect(g_guide_accent, gx, gy, gw, 56.0f);
        SetPanelColor(g_guide_accent, t.guide_accent);
        SetVisible(g_guide_accent, showGuide);
    }
    if (g_guide_title) {
        SetRect(g_guide_title, gx + 18.0f, gy + 6.0f, gw - 36.0f, 44.0f);
        SetLabelColor(g_guide_title, 0xFFFFFFFFu);
        SetLabelText(g_guide_title, t.guide_title);
        SetVisible(g_guide_title, showGuide);
    }
    if (g_guide_sub) {
        SetRect(g_guide_sub, gx + 18.0f, gy + 64.0f, gw - 36.0f, 34.0f);
        SetLabelColor(g_guide_sub, t.guide_text);
        SetLabelText(g_guide_sub, t.guide_subtitle);
        SetVisible(g_guide_sub, showGuide);
    }
    const char* rowText[5] = {
        "Theme: Active Preset Loaded",
        "GoldHEN: Kernel & PRX Runtime OK",
        "Notifications: Custom Skinned Toaster ON",
        "Scene: Attached to SceShellUI PUI",
        "Logs: /user/data/SmackdThemes/logs/"
    };
    char row0[96];
    snprintf(row0, sizeof(row0), "Preset: %s (rev %u)", t.preset_name, t.revision);
    rowText[0] = row0;
    char row3[96];
    snprintf(row3, sizeof(row3), "PUI Layer: %s  |  Style: #%d", g_scene_name, t.notif_style);
    rowText[3] = row3;

    for (int i = 0; i < 5; ++i) {
        if (g_guide_rows[i]) {
            SetRect(g_guide_rows[i], gx + 18.0f, gy + 116.0f + static_cast<float>(i) * 44.0f, gw - 36.0f, 36.0f);
            SetLabelColor(g_guide_rows[i], t.guide_text);
            SetLabelText(g_guide_rows[i], rowText[i]);
            SetVisible(g_guide_rows[i], showGuide);
        }
    }
    if (g_guide_foot) {
        SetRect(g_guide_foot, gx + 18.0f, gy + gh - 42.0f, gw - 36.0f, 30.0f);
        SetLabelColor(g_guide_foot, t.guide_border);
        SetVisible(g_guide_foot, showGuide);
    }
}

void UpdateRightBarText() {
    if (!g_bar_right_lbl || g_theme.bar_mode == SMKD_BAR_OFF) return;
    char right[96];
    uint64_t up = sceKernelGetProcessTime() / 1000000ull;
    unsigned mins = static_cast<unsigned>((up / 60ull) % 60ull);
    unsigned hrs  = static_cast<unsigned>(up / 3600ull);
    if (g_theme.bar_show_clock && g_theme.bar_show_tag) {
        snprintf(right, sizeof(right), "%s  |  UP %02u:%02u", g_theme.bar_right, hrs, mins);
    } else if (g_theme.bar_show_clock) {
        snprintf(right, sizeof(right), "UP %02u:%02u", hrs, mins);
    } else if (g_theme.bar_show_tag) {
        snprintf(right, sizeof(right), "%s", g_theme.bar_right);
    } else {
        right[0] = '\0';
    }
    SetLabelText(g_bar_right_lbl, right);
}

// ─── Notification Queue & Toaster Renderer ───────────────────────────────────

SmkdNotifyQueue* g_queue_map = nullptr;
int              g_queue_fd  = -1;
uint32_t         g_last_write_idx = 0;

struct ToastState {
    bool     active = false;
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

void ShowToast(const char* title, const char* body, const char* badge) {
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
        SetPanelColor(g_notif_bg, t.notif_bg);
        SetVisible(g_notif_bg, true);
    }

    float textX = x + 20.0f;
    if (t.notif_style == SMKD_NOTIF_XBOX360_PILL) {
        float badgeSz = h - 24.0f;
        if (g_notif_accent) {
            SetRect(g_notif_accent, x, y, w, 4.0f);
            SetPanelColor(g_notif_accent, t.notif_accent);
            SetVisible(g_notif_accent, true);
        }
        if (g_notif_badge_bg) {
            SetRect(g_notif_badge_bg, x + 14.0f, y + 12.0f, badgeSz, badgeSz);
            SetPanelColor(g_notif_badge_bg, t.notif_accent);
            SetVisible(g_notif_badge_bg, true);
        }
        if (g_notif_badge_lb) {
            SetRect(g_notif_badge_lb, x + 14.0f, y + 12.0f, badgeSz, badgeSz);
            SetLabelColor(g_notif_badge_lb, 0xFFFFFFFFu);
            SetLabelText(g_notif_badge_lb, g_toast.badge);
            SetVisible(g_notif_badge_lb, true);
        }
        textX = x + 28.0f + badgeSz;
    } else if (t.notif_style == SMKD_NOTIF_STEALTH_BAR) {
        if (g_notif_accent) {
            SetRect(g_notif_accent, x, y, 8.0f, h);
            SetPanelColor(g_notif_accent, t.notif_accent);
            SetVisible(g_notif_accent, true);
        }
        if (g_notif_badge_bg) {
            SetRect(g_notif_badge_bg, x + 18.0f, y + 14.0f, 88.0f, 28.0f);
            SetPanelColor(g_notif_badge_bg, t.notif_accent);
            SetVisible(g_notif_badge_bg, true);
        }
        if (g_notif_badge_lb) {
            SetRect(g_notif_badge_lb, x + 18.0f, y + 14.0f, 88.0f, 28.0f);
            SetLabelColor(g_notif_badge_lb, 0xFFFFFFFFu);
            SetLabelText(g_notif_badge_lb, g_toast.badge);
            SetVisible(g_notif_badge_lb, true);
        }
        textX = x + 22.0f;
    } else {
        if (g_notif_accent) {
            SetRect(g_notif_accent, x, y, 6.0f, h);
            SetPanelColor(g_notif_accent, t.notif_accent);
            SetVisible(g_notif_accent, true);
        }
        if (g_notif_badge_bg) SetVisible(g_notif_badge_bg, false);
        if (g_notif_badge_lb) SetVisible(g_notif_badge_lb, false);
        textX = x + 22.0f;
    }

    float titleX = (t.notif_style == SMKD_NOTIF_STEALTH_BAR) ? (x + 116.0f) : textX;
    float titleW = (x + w) - titleX - 16.0f;
    if (g_notif_title_lb) {
        SetRect(g_notif_title_lb, titleX, y + 10.0f, titleW, 34.0f);
        SetLabelColor(g_notif_title_lb, t.notif_title_c);
        SetLabelText(g_notif_title_lb, g_toast.title);
        SetVisible(g_notif_title_lb, true);
    }
    if (g_notif_body_lb) {
        SetRect(g_notif_body_lb, textX, y + 46.0f, (x + w) - textX - 16.0f, h - 54.0f);
        SetLabelColor(g_notif_body_lb, t.notif_body_c);
        SetLabelText(g_notif_body_lb, g_toast.body);
        SetVisible(g_notif_body_lb, true);
    }
    if (g_notif_prog) {
        SetRect(g_notif_prog, x, y + h - 4.0f, w, 4.0f);
        SetPanelColor(g_notif_prog, t.notif_accent);
        SetVisible(g_notif_prog, true);
    }

    LogEvent("TOAST title='%s' body='%s'", g_toast.title, g_toast.body);
}

void TickToast() {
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
        SetVisible(g_notif_title_lb, false);
        SetVisible(g_notif_body_lb, false);
        SetVisible(g_notif_prog, false);
    }
}

bool OpenOrInitNotifyQueue() {
    if (g_queue_map) return true;
    int fd = sceKernelOpen(SMKD_THEME_QUEUE_PATH, kOrbisRdWr | kOrbisCreat, 0666);
    if (fd < 0) return false;

    SmkdNotifyQueue blank{};
    int64_t sz = sceKernelLseek(fd, 0, 2 /* SEEK_END */);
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

// ─── SceShellUI Notification Detour ──────────────────────────────────────────

typedef int32_t (*SendNotifFn)(int32_t device, OrbisNotificationRequest* req, size_t size, int32_t blocking);
Detour      g_det_notif{};
SendNotifFn g_orig_notif = nullptr;
bool        g_detour_ok  = false;

int32_t Hook_SendNotificationRequest(int32_t device, OrbisNotificationRequest* req, size_t size, int32_t blocking) {
    if (req && req->message[0]) {
        PushQueueSlot("", req->message, "");
        if (g_theme.notif_suppress) {
            return 0;
        }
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
    }
    p = reinterpret_cast<const uint8_t*>(fn);
    // Guard against short conditional/relative jumps in first 16 bytes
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

// ─── Alive Status File & Single-Instance Lock ────────────────────────────────

SmkdShellLock* g_lock_map = nullptr;
int            g_lock_fd  = -1;

bool AcquireShellLock() {
    EnsureLogDirs();
    int fd = sceKernelOpen(SMKD_SHELL_LOCK_PATH, kOrbisRdWr | kOrbisCreat, 0666);
    if (fd < 0) return true; // Fail open only if mmap impossible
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
        return false; // Existing instance is live in SceShellUI!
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

void TouchShellLock() {
    if (!g_lock_map) return;
    OrbisKernelTimeval tv{};
    if (sceKernelGettimeofday(&tv) == 0) {
        g_lock_map->unix_sec = static_cast<int64_t>(tv.tv_sec);
    }
}

void WriteAliveStatus(bool monoOk, bool widgetsOk) {
    TouchShellLock();
    int fd = sceKernelOpen(SMKD_THEME_ALIVE_PATH, kOrbisWrOnly | kOrbisCreat | kOrbisTrunc, 0666);
    if (fd < 0) return;
    char buf[448];
    uint64_t hb = sceKernelGetProcessTime() / 1000000ull;
    OrbisKernelTimeval tv{};
    sceKernelGettimeofday(&tv);
    int n = snprintf(buf, sizeof(buf),
                     "pid=%d\nmono=%d\nwidgets=%d\ndetour=%d\nscene=%s\nrev=%u\npreset=%s\nheartbeat=%llu\nunix_ts=%lld\n",
                     g_pid, monoOk ? 1 : 0, widgetsOk ? 1 : 0, g_detour_ok ? 1 : 0,
                     g_scene_name, g_theme.revision, g_theme.preset_name,
                     static_cast<unsigned long long>(hb),
                     static_cast<long long>(tv.tv_sec));
    if (n > 0) sceKernelWrite(fd, buf, static_cast<size_t>(n));
    sceKernelClose(fd);
}

// ─── Main Worker Thread ──────────────────────────────────────────────────────

volatile bool g_running = true;

void* WorkerMain(void* arg) {
    (void)arg;
    InstallCrashHandlers();
    struct proc_info pi{};
    if (sys_sdk_proc_info(&pi) == 0) {
        g_pid = pi.pid;
    }
    if (!AcquireShellLock()) {
        // An existing SmackdThemeShell instance is already running in this SceShellUI PID.
        return nullptr;
    }
    OpenBootLog();
    LogLine("BOOT", "SmackdThemeShell started in pid=%d (single-instance lock acquired)", g_pid);

    sceKernelUsleep(800000); // settle delay
    LoadThemeConfig(g_theme);
    OpenOrInitNotifyQueue();

    bool monoOk = ResolveMonoApi();
    bool widgetsOk = false;
    if (monoOk) {
        g_domain = g_mono.get_root_domain();
        if (g_domain && g_mono.thread_attach(g_domain)) {
            if (CachePuiClassesAndProps()) {
                MonoObject* sceneRoot = FindBestSceneRoot();
                if (sceneRoot) {
                    widgetsOk = BuildWidgetTree(sceneRoot);
                    if (widgetsOk) {
                        ApplyLayoutToWidgets();
                        UpdateRightBarText();
                    }
                }
            }
        } else {
            LogLine("ERR", "mono_get_root_domain/thread_attach failed");
        }
    }

    SafeInstallNotifDetour();
    WriteAliveStatus(monoOk, widgetsOk);

    if (widgetsOk) {
        ShowToast(g_theme.notif_prefix, "Smackd Theme Shell Active", g_theme.notif_badge);
    }

    uint32_t lastRev = g_theme.revision;
    uint32_t tick = 0;

    while (g_running) {
        SET_TRACE("S7:poll_loop", "tick");

        bool forceReload = false;
        if (g_lock_map && __atomic_exchange_n(&g_lock_map->want_reload, 0u, __ATOMIC_ACQ_REL) != 0u) {
            forceReload = true;
        }

        // 1. Hot-reload theme.cfg every ~250ms (or immediately on reload request)
        if (forceReload || (tick % 8u) == 0u) {
            ShellTheme candidate = g_theme;
            if (LoadThemeConfig(candidate) && (forceReload || candidate.revision != lastRev)) {
                g_theme = candidate;
                lastRev = candidate.revision;
                if (widgetsOk) {
                    ApplyLayoutToWidgets();
                    UpdateRightBarText();
                }
                LogEvent("CONFIG_RELOAD rev=%u preset=%s", g_theme.revision, g_theme.preset_name);
            }
        }

        // 2. Check IPC guide toggle trigger file
        if ((tick % 5u) == 0u) {
            int tfd = sceKernelOpen(SMKD_THEME_TOGGLE_PATH, kOrbisRdOnly, 0);
            if (tfd >= 0) {
                sceKernelClose(tfd);
                sceKernelUnlink(SMKD_THEME_TOGGLE_PATH);
                g_guide_open = !g_guide_open;
                if (widgetsOk) ApplyLayoutToWidgets();
            }
        }

        // 3. Drain shared notification queue
        if (g_queue_map && widgetsOk) {
            uint32_t widx = __atomic_load_n(&g_queue_map->write_idx, __ATOMIC_ACQUIRE);
            if (widx != g_last_write_idx) {
                if (widx - g_last_write_idx > SMKD_QUEUE_CAP) {
                    g_last_write_idx = widx - 1u;
                }
                const SmkdNotifySlot& s = g_queue_map->slots[g_last_write_idx % SMKD_QUEUE_CAP];
                uint32_t seq = __atomic_load_n(&s.seq, __ATOMIC_ACQUIRE);
                if (seq != 0) {
                    ShowToast(s.flags ? s.title : g_theme.notif_prefix, s.body, s.badge);
                }
                ++g_last_write_idx;
            }
        }

        // 4. Discrete toast expiry hide (zero 30Hz Mono property writes)
        if (widgetsOk) TickToast();

        // 5. Heartbeat every ~2s (clock Mono text only every ~6s)
        if ((tick % 60u) == 0u) {
            WriteAliveStatus(monoOk, widgetsOk);
        }
        if ((tick % 180u) == 0u && widgetsOk) {
            UpdateRightBarText();
        }

        ++tick;
        sceKernelUsleep(33000); // ~30Hz
    }

    if (g_lock_map) {
        g_lock_map->pid = 0;
        sceKernelMunmap(g_lock_map, sizeof(SmkdShellLock));
        g_lock_map = nullptr;
    }
    if (g_lock_fd >= 0) {
        sceKernelClose(g_lock_fd);
        g_lock_fd = -1;
    }

    if (g_queue_map) {
        sceKernelMunmap(g_queue_map, sizeof(SmkdNotifyQueue));
        g_queue_map = nullptr;
    }
    if (g_queue_fd >= 0) {
        sceKernelClose(g_queue_fd);
        g_queue_fd = -1;
    }
    if (g_boot_fd >= 0) {
        sceKernelClose(g_boot_fd);
        g_boot_fd = -1;
    }
    return nullptr;
}

} // namespace

extern "C" {

int module_start(size_t argc, const void* argp) {
    (void)argc;
    (void)argp;
    OrbisPthread thr;
    if (scePthreadCreate(&thr, nullptr, WorkerMain, nullptr, "smkd_theme_shell") == 0) {
        scePthreadDetach(thr);
    }
    return 0;
}

int module_stop(size_t argc, const void* argp) {
    (void)argc;
    (void)argp;
    g_running = false;
    sceKernelUsleep(100000);
    if (g_detour_ok) {
        Detour_Destroy(&g_det_notif);
        g_detour_ok = false;
    }
    for (uint32_t i = 0; i < g_gc_count; ++i) {
        if (g_gc_handles[i] && g_mono.gchandle_free) {
            g_mono.gchandle_free(g_gc_handles[i]);
        }
    }
    g_gc_count = 0;
    return 0;
}

attr_public int32_t plugin_load(int32_t argc, const char* argv[]) {
    (void)argc;
    (void)argv;
    return 0;
}

attr_public int32_t plugin_unload(int32_t argc, const char* argv[]) {
    (void)argc;
    (void)argv;
    return 0;
}

} // extern "C"
