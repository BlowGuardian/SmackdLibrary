// smackdthemeshell/src/main.cpp
// C++17 / GoldHEN SceShellUI 1:1 Xbox 360 NXE/Blades + NiNJA Stealth Shell PRX / PS4 SceShellUI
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
#include <orbis/SystemService.h>
#include <orbis/libkernel.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_SIMD
#define STBI_ASSERT(x) ((void)(x))
#include "stb_image.h"

#include "theme_ipc.hpp"

#define attr_public __attribute__((visibility("default")))

extern "C" {
attr_public const char* g_pluginName = "Smackd Xbox 360 & NiNJA Shell";
attr_public const char* g_pluginDesc = "1:1 Xbox 360 NXE/Blades Home + NiNJA Stealth + Real PS4 Accounts/Games + XNotify Toasts";
attr_public const char* g_pluginAuth = "Smackd";
attr_public uint32_t g_pluginVersion = 0x00000300;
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
constexpr uint32_t kMaxGcHandles = 256u;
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
    char buf[768];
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
struct MonoType;
struct MonoThread;
struct MonoClassField;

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
    const char*   (*class_get_name)(MonoClass*);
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
    MonoType*     (*signature_get_params)(MonoMethodSignature*, void**);
    MonoType*     (*signature_get_return_type)(MonoMethodSignature*);
    int           (*signature_is_instance)(MonoMethodSignature*);
    char*         (*type_get_name)(MonoType*);
    MonoClassField* (*class_get_field_from_name)(MonoClass*, const char*);
    void          (*field_static_get_value)(MonoVTable*, MonoClassField*, void*);
    MonoVTable*   (*class_vtable)(MonoDomain*, MonoClass*);
    MonoObject*   (*runtime_invoke)(MonoMethod*, void*, void**, MonoObject**);
    MonoObject*   (*object_new)(MonoDomain*, MonoClass*);
    void          (*runtime_object_init)(MonoObject*);
    MonoString*   (*string_new)(MonoDomain*, const char*);
    MonoString*   (*object_to_string)(MonoObject*, MonoObject**);
    char*         (*string_to_utf8)(MonoString*);
    void          (*free)(void*);
    void*         (*object_unbox)(MonoObject*);
    uint32_t      (*gchandle_new)(MonoObject*, int);
    void          (*gchandle_free)(uint32_t);
    void*         (*aot_get_method)(MonoDomain*, MonoMethod*);
    void*         (*compile_method)(MonoMethod*);
    MonoObject*   (*array_new)(MonoDomain*, MonoClass*, uintptr_t);
    char*         (*array_addr_with_size)(MonoObject*, int, uintptr_t);
    MonoClass*    (*get_byte_class)(void);
};

MonoApi g_mono{};
int     g_mono_handle = -1;

typedef int32_t (*GetModuleListInternalFn)(OrbisKernelModule*, size_t, size_t*);
typedef int32_t (*LoadStartModuleFn)(const char*, size_t, const void*, uint32_t, void*, int32_t*);

LoadStartModuleFn g_fn_load_start_module = nullptr;

bool ResolveMonoApi() {
    SET_TRACE("S2:mono_resolve", "scan_modules");
    OrbisKernelModule handles[512];
    size_t count = 0;

    void* lsmSym = nullptr;
    if (sceKernelDlsym(0x2001, "sceKernelLoadStartModule", &lsmSym) == 0 && lsmSym) {
        g_fn_load_start_module = reinterpret_cast<LoadStartModuleFn>(lsmSym);
    }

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
    res("mono_class_get_parent",        g_mono.class_get_parent, false);
    res("mono_class_get_name",          g_mono.class_get_name, false);
    res("mono_class_get_methods",       g_mono.class_get_methods, false);
    res("mono_class_get_properties",    g_mono.class_get_properties, false);
    res("mono_property_get_name",       g_mono.property_get_name, false);
    res("mono_method_get_name",         g_mono.method_get_name, false);
    res("mono_method_signature",        g_mono.method_signature, false);
    res("mono_signature_get_param_count", g_mono.signature_get_param_count, false);
    res("mono_signature_get_params",    g_mono.signature_get_params, false);
    res("mono_signature_get_return_type", g_mono.signature_get_return_type, false);
    res("mono_signature_is_instance",   g_mono.signature_is_instance, false);
    res("mono_type_get_name",           g_mono.type_get_name, false);
    res("mono_class_get_field_from_name", g_mono.class_get_field_from_name, false);
    res("mono_field_static_get_value",  g_mono.field_static_get_value, false);
    res("mono_class_vtable",            g_mono.class_vtable, false);
    res("mono_object_to_string",        g_mono.object_to_string, false);
    res("mono_string_to_utf8",          g_mono.string_to_utf8, false);
    res("mono_free",                    g_mono.free, false);
    res("mono_object_unbox",            g_mono.object_unbox, false);
    res("mono_aot_get_method",          g_mono.aot_get_method, false);
    res("mono_compile_method",          g_mono.compile_method, false);
    res("mono_array_new",               g_mono.array_new, false);
    res("mono_array_addr_with_size",    g_mono.array_addr_with_size, false);
    res("mono_get_byte_class",          g_mono.get_byte_class, false);
    return ok;
}

void LogMonoException(const char* ctx, MonoObject* exc) {
    if (!exc) return;
    const char* clsName = (exc->vtable && exc->vtable->klass && g_mono.class_get_name)
        ? g_mono.class_get_name(exc->vtable->klass) : "?";
    if (g_mono.object_to_string && g_mono.string_to_utf8) {
        MonoObject* strExc = nullptr;
        MonoString* ms = g_mono.object_to_string(exc, &strExc);
        if (ms && !strExc) {
            char* utf8 = g_mono.string_to_utf8(ms);
            if (utf8) {
                for (char* q = utf8; *q; ++q) {
                    if (*q == '\r' || *q == '\n') *q = ' ';
                }
                LogLine("EXC", "%s (%s): %.512s", ctx, clsName, utf8);
                if (g_mono.free) g_mono.free(utf8);
                return;
            }
        }
    }
    LogLine("EXC", "%s (%s)", ctx, clsName);
}

// ─── Config, Games, & PS4 Accounts / Trophy->Gamerscore ──────────────────────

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
    char     bar_left[64]   = "NiNJA STEALTH v3.8  |  KV: UNBANNED  |  LIFETIME";
    char     bar_right[64]  = "Player (0G)";

    int      guide_mode     = SMKD_GUIDE_COMBO_TOGGLE;
    int      guide_side     = 0;
    int      guide_w        = 480;
    uint32_t guide_bg       = 0xF6121024u;
    uint32_t guide_border   = 0xFF00F0FFu;
    uint32_t guide_accent   = 0xFF9D4EDDu;
    uint32_t guide_text     = 0xFFFFFFFFu;
    char     guide_title[48]    = "NiNJA Guide";
    char     guide_subtitle[64] = "NiNJA Stealth";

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
    char     gamertag[32]   = "Player";
    int      gamerscore     = 0;

    char     scene_target[32] = "auto";
};

ShellTheme g_theme{};
ShellTheme g_pending_theme{};

struct ShellGame {
    char title_id[16];
    char title[64];
    char icon_path[128];
};

struct ShellAccount {
    int32_t user_id;
    char    username[32];
    int     gamerscore;
    int     plat;
    int     gold;
    int     silver;
    int     bronze;
};

constexpr int kMaxShellGames    = 32;
constexpr int kMaxShellAccounts = 24;

ShellGame    g_games[kMaxShellGames];
int          g_game_count = 0;

ShellAccount g_accounts[kMaxShellAccounts];
int          g_account_count = 0;
int          g_cur_account   = 0;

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
        else if (strcmp(k, "x360_style") == 0)     next.x360_style = ClampInt(ParseInt(v), 0, 2);
        else if (strcmp(k, "stealth_server") == 0) next.stealth_server = ClampInt(ParseInt(v), 0, 1);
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
        char buf[8192];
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
                if (g_games[g_game_count].icon_path[0] == '\0' && g_games[g_game_count].title_id[0] != '\0') {
                    snprintf(g_games[g_game_count].icon_path, sizeof(g_games[0].icon_path),
                             "/user/appmeta/%s/icon0.png", g_games[g_game_count].title_id);
                }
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
            snprintf(g_games[i].icon_path, sizeof(g_games[i].icon_path), "/user/appmeta/%s/icon0.png", kDefTid[i]);
        }
        g_game_count = 5;
    }
}

// ─── Dynamic System & UserService Symbols ────────────────────────────────────

typedef int32_t (*LncInitFn)(void);
typedef int32_t (*LncLaunchAppFn)(const char* titleId, const char** argv, LncAppParam* param);
typedef int32_t (*UserGetFgFn)(int32_t* uid);
typedef int32_t (*UserGetInitialFn)(int32_t* uid);
struct UserLoginIdList { int32_t userId[4]; };
typedef int32_t (*UserGetLoginListFn)(UserLoginIdList* list);
typedef int32_t (*UserGetNameFn)(int32_t uid, char* name, size_t size);

LncInitFn          g_lnc_init       = nullptr;
LncLaunchAppFn     g_lnc_launch     = nullptr;
LncLaunchAppFn     g_sys_launch     = nullptr;
UserGetFgFn        g_user_fg        = nullptr;
UserGetInitialFn   g_user_init      = nullptr;
UserGetLoginListFn g_user_login_lst = nullptr;
UserGetNameFn      g_user_get_name  = nullptr;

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

void* LoadAndFindSym(const char* sprxPath, const char* symName) {
    void* p = FindSymbolAcrossModules(symName);
    if (p) return p;
    if (!g_fn_load_start_module) return nullptr;
    int32_t mod = g_fn_load_start_module(sprxPath, 0, nullptr, 0, nullptr, nullptr);
    if (mod >= 0) {
        if (sceKernelDlsym(mod, symName, &p) == 0 && p) return p;
    }
    return nullptr;
}

void ResolveSystemAndUserApis() {
    g_lnc_init   = reinterpret_cast<LncInitFn>(LoadAndFindSym("/system/common/lib/libSceSystemService.sprx", "sceLncUtilInitialize"));
    g_lnc_launch = reinterpret_cast<LncLaunchAppFn>(LoadAndFindSym("/system/common/lib/libSceSystemService.sprx", "sceLncUtilLaunchApp"));
    if (!g_lnc_launch) {
        g_lnc_init   = reinterpret_cast<LncInitFn>(LoadAndFindSym("/system/priv/lib/libSceLncUtil.sprx", "sceLncUtilInitialize"));
        g_lnc_launch = reinterpret_cast<LncLaunchAppFn>(LoadAndFindSym("/system/priv/lib/libSceLncUtil.sprx", "sceLncUtilLaunchApp"));
    }
    g_sys_launch     = reinterpret_cast<LncLaunchAppFn>(LoadAndFindSym("/system/common/lib/libSceSystemService.sprx", "sceSystemServiceLaunchApp"));
    g_user_fg        = reinterpret_cast<UserGetFgFn>(LoadAndFindSym("/system/common/lib/libSceUserService.sprx", "sceUserServiceGetForegroundUser"));
    g_user_init      = reinterpret_cast<UserGetInitialFn>(LoadAndFindSym("/system/common/lib/libSceUserService.sprx", "sceUserServiceGetInitialUser"));
    g_user_login_lst = reinterpret_cast<UserGetLoginListFn>(LoadAndFindSym("/system/common/lib/libSceUserService.sprx", "sceUserServiceGetLoginUserIdList"));
    g_user_get_name  = reinterpret_cast<UserGetNameFn>(LoadAndFindSym("/system/common/lib/libSceUserService.sprx", "sceUserServiceGetUserName"));
    LogLine("BOOT", "System/User APIs: lnc_init=%p lnc=%p sys=%p fg=%p list=%p name=%p",
            reinterpret_cast<void*>(g_lnc_init), reinterpret_cast<void*>(g_lnc_launch),
            reinterpret_cast<void*>(g_sys_launch), reinterpret_cast<void*>(g_user_fg),
            reinterpret_cast<void*>(g_user_login_lst), reinterpret_cast<void*>(g_user_get_name));
}

void LoadAccountsAndSyncUser() {
    g_account_count = 0;
    int fd = sceKernelOpen(SMKD_THEME_ACCOUNTS_PATH, kOrbisRdOnly, 0);
    if (fd >= 0) {
        char buf[4096];
        int64_t n = sceKernelRead(fd, buf, sizeof(buf) - 1);
        sceKernelClose(fd);
        if (n > 0) {
            buf[n] = '\0';
            char* cur = buf;
            while (cur && *cur && g_account_count < kMaxShellAccounts) {
                while (*cur == '\r' || *cur == '\n') ++cur;
                if (!*cur) break;
                char* nl = cur;
                while (*nl && *nl != '\r' && *nl != '\n') ++nl;
                char saved = *nl;
                *nl = '\0';
                char* line = cur;
                cur = saved ? (nl + 1) : nl;

                // Format: userId|username|gamerscore|plat|gold|silver|bronze
                char* parts[7] = {};
                int pcnt = 0;
                parts[pcnt++] = line;
                for (char* q = line; *q && pcnt < 7; ++q) {
                    if (*q == '|') { *q = '\0'; parts[pcnt++] = q + 1; }
                }
                if (pcnt >= 3 && parts[1][0] != '\0') {
                    ShellAccount& a = g_accounts[g_account_count];
                    a.user_id    = static_cast<int32_t>(ParseHex32(parts[0], static_cast<uint32_t>(ParseInt(parts[0]))));
                    CopyStr(a.username, sizeof(a.username), parts[1]);
                    a.gamerscore = ClampInt(ParseInt(parts[2]), 0, 999999);
                    a.plat       = (pcnt >= 4) ? ClampInt(ParseInt(parts[3]), 0, 99999) : 0;
                    a.gold       = (pcnt >= 5) ? ClampInt(ParseInt(parts[4]), 0, 99999) : 0;
                    a.silver     = (pcnt >= 6) ? ClampInt(ParseInt(parts[5]), 0, 99999) : 0;
                    a.bronze     = (pcnt >= 7) ? ClampInt(ParseInt(parts[6]), 0, 99999) : 0;
                    ++g_account_count;
                }
            }
        }
    }

    // Merge live logged-in PS4 users from sceUserService
    if (g_user_login_lst && g_user_get_name) {
        UserLoginIdList lst{};
        if (g_user_login_lst(&lst) == 0) {
            for (int i = 0; i < 4 && g_account_count < kMaxShellAccounts; ++i) {
                int32_t uid = lst.userId[i];
                if (uid <= 0) continue;
                bool exists = false;
                for (int j = 0; j < g_account_count; ++j) {
                    if (g_accounts[j].user_id == uid) { exists = true; break; }
                }
                if (!exists) {
                    char uname[32]{};
                    if (g_user_get_name(uid, uname, sizeof(uname)) == 0 && uname[0]) {
                        ShellAccount& a = g_accounts[g_account_count++];
                        a.user_id = uid;
                        CopyStr(a.username, sizeof(a.username), uname);
                        a.gamerscore = g_theme.gamerscore;
                        a.plat = a.gold = a.silver = a.bronze = 0;
                    }
                }
            }
        }
    }

    // Fallback to foreground/initial user or theme config if accounts_index.txt is not written yet
    if (g_account_count == 0) {
        int32_t uid = 0x10000000;
        if (g_user_fg) g_user_fg(&uid);
        else if (g_user_init) g_user_init(&uid);
        char uname[32]{};
        if (uid > 0 && g_user_get_name && g_user_get_name(uid, uname, sizeof(uname)) == 0 && uname[0]) {
            ShellAccount& a = g_accounts[g_account_count++];
            a.user_id = uid;
            CopyStr(a.username, sizeof(a.username), uname);
            a.gamerscore = g_theme.gamerscore;
        } else {
            ShellAccount& a = g_accounts[g_account_count++];
            a.user_id = 0x10000000;
            CopyStr(a.username, sizeof(a.username), g_theme.gamertag[0] ? g_theme.gamertag : "Player");
            a.gamerscore = g_theme.gamerscore;
        }
    }

    // Match active index to theme gamertag or foreground user
    int matched = -1;
    for (int i = 0; i < g_account_count; ++i) {
        if (strcmp(g_accounts[i].username, g_theme.gamertag) == 0) { matched = i; break; }
    }
    if (matched < 0 && g_user_fg) {
        int32_t fuid = -1;
        if (g_user_fg(&fuid) == 0 && fuid > 0) {
            for (int i = 0; i < g_account_count; ++i) {
                if (g_accounts[i].user_id == fuid) { matched = i; break; }
            }
        }
    }
    g_cur_account = (matched >= 0) ? matched : ClampInt(g_cur_account, 0, g_account_count - 1);
}

const ShellAccount& ActiveAccount() {
    static const ShellAccount kFallback{0x10000000, "Player", 0, 0, 0, 0, 0};
    if (g_account_count <= 0) return kFallback;
    return g_accounts[ClampInt(g_cur_account, 0, g_account_count - 1)];
}

// ─── PUI Infrastructure ──────────────────────────────────────────────────────

struct PUIColor { float r, g, b, a; };

MonoDomain* g_domain     = nullptr;
MonoImage*  g_corlib     = nullptr;
MonoImage*  g_pui_image  = nullptr;
MonoImage*  g_app_image  = nullptr;
const char* g_pui_ns     = nullptr;
char        g_scene_name[32] = "none";

MonoClass* g_cls_widget      = nullptr;
MonoClass* g_cls_panel       = nullptr;
MonoClass* g_cls_label       = nullptr;
MonoClass* g_cls_imagebox    = nullptr;
MonoClass* g_cls_imageasset  = nullptr;
MonoClass* g_cls_memstream   = nullptr;
MonoClass* g_cls_tex2d       = nullptr;

MonoMethod* g_set_x          = nullptr;
MonoMethod* g_set_y          = nullptr;
MonoMethod* g_set_w          = nullptr;
MonoMethod* g_set_h          = nullptr;
MonoMethod* g_set_vis        = nullptr;
MonoMethod* g_get_vis        = nullptr;
MonoMethod* g_set_alpha      = nullptr;
MonoMethod* g_set_text       = nullptr;
MonoMethod* g_set_bg_color   = nullptr;
MonoMethod* g_set_text_color = nullptr;
MonoMethod* g_set_halign     = nullptr;
MonoMethod* g_set_valign     = nullptr;
MonoMethod* g_set_img        = nullptr;
MonoMethod* g_set_img_scale  = nullptr;
MonoMethod* g_asset_ctor_str = nullptr;
MonoMethod* g_asset_ctor_bytes = nullptr;
MonoMethod* g_asset_ctor_stream = nullptr;
MonoMethod* g_asset_ctor_tex = nullptr;
MonoMethod* g_tex2d_ctor_str = nullptr;
MonoMethod* g_tex2d_ctor_rgba = nullptr;
MonoMethod* g_tex2d_set_px   = nullptr;
MonoMethod* g_memstream_ctor = nullptr;
MonoMethod* g_add_child      = nullptr;
int32_t     g_pixel_fmt_rgba = 1;

MonoObject* g_topmenu_scene    = nullptr;
MonoObject* g_sysoverlay_scene = nullptr;
MonoObject* g_quickmenu_scene  = nullptr;
MonoMethod* g_get_scene_vis    = nullptr;
MonoMethod* g_lm_get_active_sc = nullptr;
volatile uint32_t g_topmenu_focused = 0;

uint32_t g_gc_handles[kMaxGcHandles];
uint32_t g_gc_count = 0;

// ─── Full 1:1 Xbox 360 Home Replacement Widgets (attached to TopMenu) ────────

MonoObject* g_topmenu_root_w = nullptr;
MonoObject* g_x360_root      = nullptr;
MonoObject* g_x360_bg_panel  = nullptr;
MonoObject* g_x360_bg_img    = nullptr;
MonoObject* g_x360_wave_bar  = nullptr;
MonoObject* g_x360_hdr_bg    = nullptr;
MonoObject* g_x360_orb_panel = nullptr;
MonoObject* g_x360_orb_img   = nullptr;
MonoObject* g_x360_hdr_title = nullptr;
MonoObject* g_x360_hdr_sub   = nullptr;
MonoObject* g_x360_card_rim  = nullptr;
MonoObject* g_x360_card_bg   = nullptr;
MonoObject* g_x360_card_gt   = nullptr;
MonoObject* g_x360_card_kv   = nullptr;
MonoObject* g_x360_card_tr   = nullptr;
MonoObject* g_x360_crest_img = nullptr;

// Channels: My Xbox | Game Library | Accounts | Stealth Live
constexpr int kNumChannels = 4;
MonoObject* g_chan_bg[kNumChannels]  = {};
MonoObject* g_chan_bar[kNumChannels] = {};
MonoObject* g_chan_lbl[kNumChannels] = {};

// 5 Visible Horizontal NXE / Blades Cards (windowed over all games/accounts)
constexpr int kNumCards = 5;
MonoObject* g_card_rim[kNumCards]   = {};
MonoObject* g_card_bg[kNumCards]    = {};
MonoObject* g_card_hdr[kNumCards]   = {};
MonoObject* g_card_img[kNumCards]   = {};
MonoObject* g_card_title[kNumCards] = {};
MonoObject* g_card_sub[kNumCards]   = {};

// 5 Classic Blades Tabs (when SMKD_X360_BLADES active)
MonoObject* g_blade_tab[kNumCards]    = {};
MonoObject* g_blade_accent[kNumCards] = {};
MonoObject* g_blade_lbl[kNumCards]    = {};
MonoObject* g_blades_stage_bg         = nullptr;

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
bool g_overlay_ready  = false;
bool g_topmenu_ready  = false;
bool g_widgets_ready  = false;
bool g_guide_open     = false;
bool g_stock_ps4_view = false;
int  g_cur_channel    = 1; // 0: My Xbox, 1: Game Library, 2: Accounts, 3: Stealth Live
int  g_cur_card       = 0;
volatile uint32_t g_want_launch_card   = 0;
volatile uint32_t g_want_switch_acct   = 0;
char g_cur_bg_loaded[128]    = "";
char g_cur_orb_loaded[128]   = "";
char g_cur_crest_loaded[128] = "";
char g_cur_card_img[kNumCards][128] = {};
char g_failed_bg_path[128]   = "";
char g_failed_orb_path[128]  = "";
char g_failed_crest_path[128]= "";
char g_failed_card_img[kNumCards][128] = {};
int  g_cur_notif_img_srv     = -1;
int  g_img_log_count         = 0;

// Pending state flags executed safely on UI thread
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

void InvokeFloat(MonoMethod* m, MonoObject* obj, float val, const char* tag) {
    if (!m || !obj) return;
    void* args[] = { &val };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(m, obj, args, &exc);
    if (exc) LogMonoException(tag, exc);
}

void InvokeBool(MonoMethod* m, MonoObject* obj, bool val, const char* tag) {
    if (!m || !obj) return;
    uint8_t b = val ? 1u : 0u;
    void* args[] = { &b };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(m, obj, args, &exc);
    if (exc) LogMonoException(tag, exc);
}

void InvokeInt(MonoMethod* m, MonoObject* obj, int32_t val, const char* tag) {
    if (!m || !obj) return;
    void* args[] = { &val };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(m, obj, args, &exc);
    if (exc) LogMonoException(tag, exc);
}

void SetRect(MonoObject* obj, float x, float y, float w, float h) {
    InvokeFloat(g_set_x, obj, x, "SetX");
    InvokeFloat(g_set_y, obj, y, "SetY");
    InvokeFloat(g_set_w, obj, w, "SetWidth");
    InvokeFloat(g_set_h, obj, h, "SetHeight");
}

void SetVisible(MonoObject* obj, bool v) { InvokeBool(g_set_vis, obj, v, "SetVisible"); }
void SetAlpha(MonoObject* obj, float a)  { InvokeFloat(g_set_alpha, obj, ClampFloat(a, 0.0f, 1.0f), "SetAlpha"); }

void SetPanelColor(MonoObject* panel, uint32_t argb) {
    if (!g_set_bg_color || !panel) return;
    RGBA c = HexToRgba(argb);
    PUIColor pc{c.r, c.g, c.b, c.a};
    void* args[] = { &pc };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(g_set_bg_color, panel, args, &exc);
    if (exc) LogMonoException("BackgroundColor", exc);
}

void SetLabelColor(MonoObject* label, uint32_t argb) {
    if (!g_set_text_color || !label) return;
    RGBA c = HexToRgba(argb);
    PUIColor pc{c.r, c.g, c.b, c.a};
    void* args[] = { &pc };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(g_set_text_color, label, args, &exc);
    if (exc) LogMonoException("TextColor", exc);
}

void SetLabelText(MonoObject* label, const char* text) {
    if (!g_set_text || !label || !text) return;
    MonoString* ms = g_mono.string_new(g_domain, text);
    if (!ms) return;
    void* args[] = { ms };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(g_set_text, label, args, &exc);
    if (exc) LogMonoException("Label.Text", exc);
}

MonoObject* TryCreateImageAssetFromString(const char* strArg) {
    if (!g_cls_imageasset || !g_asset_ctor_str || !strArg) return nullptr;
    MonoObject* asset = g_mono.object_new(g_domain, g_cls_imageasset);
    if (!asset) return nullptr;
    MonoString* ms = g_mono.string_new(g_domain, strArg);
    if (!ms) return nullptr;
    void* ctorArgs[] = { ms };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(g_asset_ctor_str, asset, ctorArgs, &exc);
    if (exc) {
        LogMonoException(strArg, exc);
        return nullptr;
    }
    return asset;
}

MonoObject* TryCreateImageAssetFromBytes(const char* path, size_t fileSize) {
    if (!g_cls_imageasset || (!g_asset_ctor_bytes && (!g_asset_ctor_stream || !g_memstream_ctor))) return nullptr;
    if (!g_mono.array_new || !g_mono.array_addr_with_size || !g_mono.get_byte_class) return nullptr;
    if (fileSize == 0 || fileSize > 8u * 1024u * 1024u) return nullptr;

    int fd = sceKernelOpen(path, kOrbisRdOnly, 0);
    if (fd < 0) return nullptr;

    MonoObject* byteArr = g_mono.array_new(g_domain, g_mono.get_byte_class(), static_cast<uintptr_t>(fileSize));
    if (!byteArr) {
        sceKernelClose(fd);
        return nullptr;
    }
    char* dst = g_mono.array_addr_with_size(byteArr, 1, 0);
    size_t total = 0;
    while (total < fileSize) {
        int64_t r = sceKernelRead(fd, dst + total, fileSize - total);
        if (r <= 0) break;
        total += static_cast<size_t>(r);
    }
    sceKernelClose(fd);
    if (total == 0) return nullptr;

    if (g_asset_ctor_bytes) {
        MonoObject* asset = g_mono.object_new(g_domain, g_cls_imageasset);
        if (asset) {
            void* args[] = { byteArr };
            MonoObject* exc = nullptr;
            g_mono.runtime_invoke(g_asset_ctor_bytes, asset, args, &exc);
            if (!exc) return asset;
            LogMonoException("ImageAsset(byte[])", exc);
        }
    }

    if (g_asset_ctor_stream && g_cls_memstream && g_memstream_ctor) {
        MonoObject* msObj = g_mono.object_new(g_domain, g_cls_memstream);
        if (msObj) {
            void* msArgs[] = { byteArr };
            MonoObject* msExc = nullptr;
            g_mono.runtime_invoke(g_memstream_ctor, msObj, msArgs, &msExc);
            if (msExc) {
                LogMonoException("MemoryStream(byte[])", msExc);
            } else {
                MonoObject* asset = g_mono.object_new(g_domain, g_cls_imageasset);
                if (asset) {
                    void* args[] = { msObj };
                    MonoObject* exc = nullptr;
                    g_mono.runtime_invoke(g_asset_ctor_stream, asset, args, &exc);
                    if (!exc) return asset;
                    LogMonoException("ImageAsset(Stream)", exc);
                }
            }
        }
    }
    return nullptr;
}

MonoObject* TryCreateImageAssetFromTexture(const char* path, size_t fileSize) {
    if (!g_cls_imageasset || !g_asset_ctor_tex || !g_cls_tex2d) return nullptr;

    // 1. Try Texture2D(string filename, bool mipmap)
    if (g_tex2d_ctor_str) {
        char uri[256];
        if (strncmp(path, "file://", 7) == 0) CopyStr(uri, sizeof(uri), path);
        else snprintf(uri, sizeof(uri), "file://%s", path);
        const char* candidates[2] = { uri, path };
        for (int i = 0; i < 2; ++i) {
            MonoObject* tex = g_mono.object_new(g_domain, g_cls_tex2d);
            if (!tex) break;
            MonoString* ms = g_mono.string_new(g_domain, candidates[i]);
            if (!ms) break;
            uint8_t mip = 0;
            void* args[] = { ms, &mip };
            MonoObject* exc = nullptr;
            g_mono.runtime_invoke(g_tex2d_ctor_str, tex, args, &exc);
            if (!exc) {
                MonoObject* asset = g_mono.object_new(g_domain, g_cls_imageasset);
                if (asset) {
                    void* aArgs[] = { tex };
                    MonoObject* aExc = nullptr;
                    g_mono.runtime_invoke(g_asset_ctor_tex, asset, aArgs, &aExc);
                    if (!aExc) return asset;
                    LogMonoException("ImageAsset(Tex2D_str)", aExc);
                }
            } else {
                LogMonoException("Texture2D(str)", exc);
            }
        }
    }

    // 2. Decode PNG via stb_image -> Texture2D(w, h, false, PixelFormat.Rgba) + SetPixels
    if (g_tex2d_ctor_rgba && g_tex2d_set_px && g_mono.array_new && g_mono.array_addr_with_size && g_mono.get_byte_class) {
        if (fileSize == 0 || fileSize > 8u * 1024u * 1024u) return nullptr;
        uint8_t* raw = static_cast<uint8_t*>(malloc(fileSize));
        if (!raw) return nullptr;
        int fd = sceKernelOpen(path, kOrbisRdOnly, 0);
        if (fd < 0) { free(raw); return nullptr; }
        size_t total = 0;
        while (total < fileSize) {
            int64_t r = sceKernelRead(fd, raw + total, fileSize - total);
            if (r <= 0) break;
            total += static_cast<size_t>(r);
        }
        sceKernelClose(fd);
        int w = 0, h = 0, comp = 0;
        uint8_t* rgba = (total > 0) ? stbi_load_from_memory(raw, static_cast<int>(total), &w, &h, &comp, 4) : nullptr;
        free(raw);
        if (!rgba || w <= 0 || h <= 0) {
            if (rgba) stbi_image_free(rgba);
            return nullptr;
        }
        const size_t pxBytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
        MonoObject* byteArr = g_mono.array_new(g_domain, g_mono.get_byte_class(), static_cast<uintptr_t>(pxBytes));
        if (!byteArr) {
            stbi_image_free(rgba);
            return nullptr;
        }
        memcpy(g_mono.array_addr_with_size(byteArr, 1, 0), rgba, pxBytes);
        stbi_image_free(rgba);

        MonoObject* tex = g_mono.object_new(g_domain, g_cls_tex2d);
        if (!tex) return nullptr;
        int32_t iw = static_cast<int32_t>(w), ih = static_cast<int32_t>(h);
        uint8_t mip = 0;
        int32_t fmt = g_pixel_fmt_rgba;
        void* ctorArgs[] = { &iw, &ih, &mip, &fmt };
        MonoObject* exc = nullptr;
        g_mono.runtime_invoke(g_tex2d_ctor_rgba, tex, ctorArgs, &exc);
        if (exc) {
            LogMonoException("Texture2D(rgba)", exc);
            return nullptr;
        }
        int32_t level = 0;
        void* pxArgs1[] = { byteArr };
        void* pxArgs2[] = { &level, byteArr };
        MonoMethodSignature* spSig = g_mono.method_signature ? g_mono.method_signature(g_tex2d_set_px) : nullptr;
        uint32_t spCnt = spSig && g_mono.signature_get_param_count ? g_mono.signature_get_param_count(spSig) : 2u;
        MonoObject* pxExc = nullptr;
        g_mono.runtime_invoke(g_tex2d_set_px, tex, (spCnt == 1u) ? pxArgs1 : pxArgs2, &pxExc);
        if (pxExc) {
            LogMonoException("Texture2D.SetPixels", pxExc);
            return nullptr;
        }
        MonoObject* asset = g_mono.object_new(g_domain, g_cls_imageasset);
        if (asset) {
            void* aArgs[] = { tex };
            MonoObject* aExc = nullptr;
            g_mono.runtime_invoke(g_asset_ctor_tex, asset, aArgs, &aExc);
            if (!aExc) return asset;
            LogMonoException("ImageAsset(Tex2D_rgba)", aExc);
        }
    }
    return nullptr;
}

bool SetImageFile(MonoObject* imgBox, const char* path, int scaleType = 2) {
    if (!imgBox || !path || !path[0] || !g_cls_imageasset || !g_set_img) return false;
    OrbisKernelStat st{};
    if (sceKernelStat(path, &st) != 0 || st.st_size <= 0) {
        if (g_img_log_count < 12) {
            ++g_img_log_count;
            LogLine("IMG", "Missing asset file: %s", path);
        }
        return false;
    }

    const char* method = "none";
    MonoObject* asset = nullptr;
    if (g_asset_ctor_str) {
        char uri[256];
        if (strncmp(path, "file://", 7) == 0) {
            CopyStr(uri, sizeof(uri), path);
        } else {
            snprintf(uri, sizeof(uri), "file://%s", path);
        }
        asset = TryCreateImageAssetFromString(uri);
        if (asset) method = "str_uri";
        if (!asset && strncmp(path, "file://", 7) != 0) {
            asset = TryCreateImageAssetFromString(path);
            if (asset) method = "str_raw";
        }
    }
    if (!asset) {
        asset = TryCreateImageAssetFromBytes(path, static_cast<size_t>(st.st_size));
        if (asset) method = "bytes";
    }
    if (!asset) {
        asset = TryCreateImageAssetFromTexture(path, static_cast<size_t>(st.st_size));
        if (asset) method = "tex2d";
    }
    if (!asset) {
        if (g_img_log_count < 12) {
            ++g_img_log_count;
            LogLine("IMG", "FAIL load %s (size=%lld)", path, static_cast<long long>(st.st_size));
        }
        return false;
    }

    if (g_set_img_scale) {
        InvokeInt(g_set_img_scale, imgBox, scaleType, "ImageScaleType");
    }
    void* setArgs[] = { asset };
    MonoObject* exc = nullptr;
    g_mono.runtime_invoke(g_set_img, imgBox, setArgs, &exc);
    if (exc) {
        LogMonoException("ImageBox.Image", exc);
        return false;
    }
    if (g_img_log_count < 12) {
        ++g_img_log_count;
        LogLine("IMG", "OK %s via %s (%lld bytes)", path, method, static_cast<long long>(st.st_size));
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
    if (exc) {
        LogMonoException("AddChild", exc);
        return false;
    }
    return true;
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
                    *reinterpret_cast<volatile uint8_t*>(fn) = 0xC3;
                    sceKernelMprotect(page, kPageSize, kProtRead | kProtExec);
                    LogLine("BOOT", "Patched %s.%s.%s -> ret", kNs[ni], kCls[ci], kMth[mi]);
                    ++patched;
                }
            }
        }
    }
    if (patched == 0) LogLine("BOOT", "CheckRunningOnMainThread inlined; relying on real main UI hook");
}

MonoObject* g_sys_root = nullptr;
MonoClass*  g_lm_cls   = nullptr;
bool        g_scene_props_logged = false;

bool ReadBoolProp(MonoMethod* getter, MonoObject* obj, bool fallback) {
    if (!getter || !obj || !g_mono.object_unbox) return fallback;
    MonoObject* exc = nullptr;
    MonoObject* boxed = g_mono.runtime_invoke(getter, obj, nullptr, &exc);
    if (exc || !boxed) return fallback;
    uint8_t* p = static_cast<uint8_t*>(g_mono.object_unbox(boxed));
    return p ? (*p != 0) : fallback;
}

void UpdateTopMenuFocusState() {
    if (!g_topmenu_ready || !g_topmenu_root_w) {
        __atomic_store_n(&g_topmenu_focused, 0u, __ATOMIC_RELEASE);
        return;
    }
    bool focused = true;
    if (g_get_vis && !ReadBoolProp(g_get_vis, g_topmenu_root_w, true)) {
        focused = false;
    }
    if (focused && g_topmenu_scene && g_get_scene_vis && !ReadBoolProp(g_get_scene_vis, g_topmenu_scene, true)) {
        focused = false;
    }
    if (focused && g_quickmenu_scene && g_get_scene_vis && ReadBoolProp(g_get_scene_vis, g_quickmenu_scene, false)) {
        focused = false;
    }
    if (focused && g_lm_get_active_sc) {
        MonoObject* exc = nullptr;
        MonoObject* active = g_mono.runtime_invoke(g_lm_get_active_sc, nullptr, nullptr, &exc);
        if (!exc && active && g_topmenu_scene && active != g_topmenu_scene) {
            focused = false;
        }
    }
    __atomic_store_n(&g_topmenu_focused, focused ? 1u : 0u, __ATOMIC_RELEASE);
}

MonoObject* FindSceneRoots() {
    SET_TRACE("S4:scene_find", "lookup_layermanager");
    static const char* kLmNs[] = {"Sce.Vsh.ShellUI.AppSystem", "Sce.PlayStation.PUI", "Sce.PlayStation.PUI.UI2", "Sce.PlayStation.HighLevel.UI2", "", nullptr};
    static const char* kLmNames[] = {"LayerManager", "SceneManager", nullptr};
    MonoImage* imgs[] = {g_app_image, g_pui_image, nullptr};
    MonoClass* lmCls = g_lm_cls;
    for (int ii = 0; imgs[ii] && !lmCls; ++ii) {
        for (int mn = 0; kLmNames[mn] && !lmCls; ++mn) {
            for (int ni = 0; kLmNs[ni] && !lmCls; ++ni) {
                lmCls = g_mono.class_from_name(imgs[ii], kLmNs[ni], kLmNames[mn]);
            }
        }
    }
    if (!lmCls) return g_sys_root;
    g_lm_cls = lmCls;
    if (!g_lm_get_active_sc) {
        static const char* kActiveProps[] = {"ActiveScene", "FocusedScene", "FocusScene", "CurrentScene", "TopScene", nullptr};
        for (int i = 0; kActiveProps[i] && !g_lm_get_active_sc; ++i) {
            MonoProperty* p = g_mono.class_get_property_from_name(lmCls, kActiveProps[i]);
            if (p) g_lm_get_active_sc = g_mono.property_get_get_method(p);
        }
    }

    MonoMethod* findScene = g_mono.class_get_method_from_name(lmCls, "FindContainerSceneByPath", 1);
    if (!findScene) findScene = g_mono.class_get_method_from_name(lmCls, "FindScene", 1);
    if (!findScene) return g_sys_root;

    static const char* kCandidates[] = {"SystemOverlay", "Notice", "TopMenu", "QuickMenu", nullptr};
    for (int i = 0; kCandidates[i]; ++i) {
        MonoString* ms = g_mono.string_new(g_domain, kCandidates[i]);
        void* args[] = { ms };
        MonoObject* exc = nullptr;
        MonoObject* sc = g_mono.runtime_invoke(findScene, nullptr, args, &exc);
        if (exc) { LogMonoException(kCandidates[i], exc); continue; }
        if (!sc) continue;
        MonoClass* scCls = sc->vtable ? sc->vtable->klass : nullptr;
        if (scCls && !g_get_scene_vis) {
            MonoProperty* vp = g_mono.class_get_property_from_name(scCls, "Visible");
            if (!vp) vp = g_mono.class_get_property_from_name(scCls, "IsVisible");
            if (vp) g_get_scene_vis = g_mono.property_get_get_method(vp);
        }
        if (scCls && !g_scene_props_logged && g_mono.class_get_properties && g_mono.property_get_name) {
            g_scene_props_logged = true;
            void* iter = nullptr;
            MonoProperty* pr = nullptr;
            while ((pr = g_mono.class_get_properties(scCls, &iter)) != nullptr) {
                const char* pn = g_mono.property_get_name(pr);
                if (pn) LogLine("DIAG", "Scene prop: %s", pn);
            }
        }
        MonoProperty* rootProp = scCls ? g_mono.class_get_property_from_name(scCls, "RootWidget") : nullptr;
        MonoMethod* getRoot = rootProp ? g_mono.property_get_get_method(rootProp) : nullptr;
        if (!getRoot) continue;
        MonoObject* rExc = nullptr;
        MonoObject* root = g_mono.runtime_invoke(getRoot, sc, nullptr, &rExc);
        if (rExc) { LogMonoException("RootWidget", rExc); continue; }
        if (!root) continue;

        if (strcmp(kCandidates[i], "SystemOverlay") == 0 && !g_sys_root) {
            g_sys_root = root;
            g_sysoverlay_scene = sc;
            CopyStr(g_scene_name, sizeof(g_scene_name), "SystemOverlay");
            LogLine("BOOT", "Scene 'SystemOverlay' sc=%p RootWidget=%p", static_cast<void*>(sc), static_cast<void*>(root));
        } else if (strcmp(kCandidates[i], "Notice") == 0 && !g_sys_root) {
            g_sys_root = root;
            CopyStr(g_scene_name, sizeof(g_scene_name), "Notice");
            LogLine("BOOT", "Scene 'Notice' sc=%p RootWidget=%p", static_cast<void*>(sc), static_cast<void*>(root));
        } else if (strcmp(kCandidates[i], "TopMenu") == 0 && !g_topmenu_root_w) {
            g_topmenu_root_w = root;
            g_topmenu_scene  = sc;
            LogLine("BOOT", "Scene 'TopMenu' sc=%p RootWidget=%p", static_cast<void*>(sc), static_cast<void*>(root));
        } else if (strcmp(kCandidates[i], "QuickMenu") == 0 && !g_quickmenu_scene) {
            g_quickmenu_scene = sc;
            LogLine("BOOT", "Scene 'QuickMenu' sc=%p", static_cast<void*>(sc));
        }
    }
    return g_sys_root ? g_sys_root : g_topmenu_root_w;
}

void InspectImageAssetCtors() {
    if (!g_cls_imageasset) return;
    if (g_mono.class_get_methods && g_mono.method_get_name && g_mono.method_signature &&
        g_mono.signature_get_param_count && g_mono.signature_get_params && g_mono.type_get_name) {
        void* iter = nullptr;
        MonoMethod* m = nullptr;
        while ((m = g_mono.class_get_methods(g_cls_imageasset, &iter)) != nullptr) {
            const char* mname = g_mono.method_get_name(m);
            if (!mname || strcmp(mname, ".ctor") != 0) continue;
            MonoMethodSignature* sig = g_mono.method_signature(m);
            if (!sig) continue;
            uint32_t pcnt = g_mono.signature_get_param_count(sig);
            if (pcnt == 1) {
                void* piter = nullptr;
                MonoType* pt = g_mono.signature_get_params(sig, &piter);
                char* pname = pt ? g_mono.type_get_name(pt) : nullptr;
                LogLine("BOOT", "ImageAsset.ctor(1): %s", pname ? pname : "?");
                if (pname) {
                    if (strcmp(pname, "System.String") == 0) g_asset_ctor_str = m;
                    else if (strcmp(pname, "System.Byte[]") == 0) g_asset_ctor_bytes = m;
                    else if (strstr(pname, "Stream") != nullptr) g_asset_ctor_stream = m;
                    else if (strstr(pname, "Graphics.Texture") != nullptr) g_asset_ctor_tex = m;
                    if (g_mono.free) g_mono.free(pname);
                }
            }
        }
    }
    if (!g_asset_ctor_str) {
        g_asset_ctor_str = g_mono.class_get_method_from_name(g_cls_imageasset, ".ctor", 1);
    }

    static const char* kCorlibNames[] = {"mscorlib", "mscorlib.dll", "System.Private.CoreLib", nullptr};
    MonoAssembly* corAsm = TryOpenAssembly(kCorlibNames);
    if (corAsm) {
        g_corlib = g_mono.assembly_get_image(corAsm);
        if (g_corlib) {
            g_cls_memstream = g_mono.class_from_name(g_corlib, "System.IO", "MemoryStream");
            if (g_cls_memstream) {
                g_memstream_ctor = g_mono.class_get_method_from_name(g_cls_memstream, ".ctor", 1);
            }
        }
    }

    static const char* kCoreNames[] = {"Sce.PlayStation.Core", "Sce.PlayStation.Core.dll", nullptr};
    MonoAssembly* coreAsm = TryOpenAssembly(kCoreNames);
    MonoImage* coreImg = coreAsm ? g_mono.assembly_get_image(coreAsm) : nullptr;
    MonoImage* searchImgs[] = {coreImg, g_pui_image, nullptr};
    for (int i = 0; i < 2 && !g_cls_tex2d; ++i) {
        if (!searchImgs[i]) continue;
        g_cls_tex2d = g_mono.class_from_name(searchImgs[i], "Sce.PlayStation.Core.Graphics", "Texture2D");
        if (g_cls_tex2d && g_mono.class_get_field_from_name && g_mono.field_static_get_value && g_mono.class_vtable) {
            MonoClass* pfCls = g_mono.class_from_name(searchImgs[i], "Sce.PlayStation.Core.Graphics", "PixelFormat");
            if (pfCls) {
                MonoClassField* fld = g_mono.class_get_field_from_name(pfCls, "Rgba");
                MonoVTable* vt = g_mono.class_vtable(g_domain, pfCls);
                if (fld && vt) {
                    int32_t val = 1;
                    g_mono.field_static_get_value(vt, fld, &val);
                    g_pixel_fmt_rgba = val;
                }
            }
        }
    }
    if (g_cls_tex2d && g_mono.class_get_methods && g_mono.method_get_name && g_mono.method_signature && g_mono.signature_get_param_count) {
        void* iter = nullptr;
        MonoMethod* m = nullptr;
        while ((m = g_mono.class_get_methods(g_cls_tex2d, &iter)) != nullptr) {
            const char* mn = g_mono.method_get_name(m);
            if (!mn) continue;
            MonoMethodSignature* sig = g_mono.method_signature(m);
            uint32_t pc = sig ? g_mono.signature_get_param_count(sig) : 99u;
            if (strcmp(mn, ".ctor") == 0 && pc == 2 && !g_tex2d_ctor_str && g_mono.signature_get_params && g_mono.type_get_name) {
                void* pi = nullptr;
                MonoType* t0 = g_mono.signature_get_params(sig, &pi);
                char* n0 = t0 ? g_mono.type_get_name(t0) : nullptr;
                if (n0 && strcmp(n0, "System.String") == 0) g_tex2d_ctor_str = m;
                if (n0 && g_mono.free) g_mono.free(n0);
            } else if (strcmp(mn, ".ctor") == 0 && pc == 4 && !g_tex2d_ctor_rgba) {
                g_tex2d_ctor_rgba = m;
            } else if (strcmp(mn, "SetPixels") == 0 && (pc == 1 || pc == 2) && !g_tex2d_set_px) {
                g_tex2d_set_px = m;
            }
        }
        LogLine("BOOT", "Texture2D=%p ctorStr=%p ctorRgba=%p setPx=%p fmtRgba=%d",
                static_cast<void*>(g_cls_tex2d), reinterpret_cast<void*>(g_tex2d_ctor_str),
                reinterpret_cast<void*>(g_tex2d_ctor_rgba), reinterpret_cast<void*>(g_tex2d_set_px),
                g_pixel_fmt_rgba);
    }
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
    {
        MonoProperty* vp = wCls ? g_mono.class_get_property_from_name(wCls, "Visible") : nullptr;
        if (!vp && wCls) vp = g_mono.class_get_property_from_name(wCls, "IsVisible");
        g_get_vis = vp ? g_mono.property_get_get_method(vp) : nullptr;
    }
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

    if (g_cls_imagebox) {
        g_set_img       = propSet(g_cls_imagebox, "Image");
        g_set_img_scale = propSet(g_cls_imagebox, "ImageScaleType");
    }
    InspectImageAssetCtors();

    LogLine("BOOT", "PUI ns=%s imgBox=%p imgAsset=%p strCtor=%p byteCtor=%p streamCtor=%p imgSet=%p",
            g_pui_ns, static_cast<void*>(g_cls_imagebox), static_cast<void*>(g_cls_imageasset),
            reinterpret_cast<void*>(g_asset_ctor_str), reinterpret_cast<void*>(g_asset_ctor_bytes),
            reinterpret_cast<void*>(g_asset_ctor_stream), reinterpret_cast<void*>(g_set_img));
    return g_set_x && g_set_y && g_set_w && g_set_h && g_set_vis;
}

// ─── Stealth Metadata Lookup (Stock Retail Xbox 360 vs NiNJA Stealth ONLY) ──

struct ShellStealthInfo {
    const char* name;
    const char* short_tag;
    const char* kv_line;
    const char* bg_file;
    const char* crest_file;
    const char* orb_file;
    uint32_t    primary;
    uint32_t    secondary;
    uint32_t    chan_active;
    uint32_t    panel_bg;
};

const ShellStealthInfo& GetStealthInfo(int srv) {
    static const ShellStealthInfo kSrv[2] = {
        {
            "Retail Xbox 360",
            "360",
            "XBOX LIVE CONNECTED  |  RETAIL XBOX 360",
            "bg_nxe.png",
            "x360_orb.png",
            "x360_orb.png",
            0xFF28B828u, // Bright Xbox Green
            0xFF81B818u, // NXE Lime
            0xFF107C10u, // Deep Emerald (high contrast w/ white text)
            0xFA141923u  // High-contrast dark slate over NXE floor
        },
        {
            "NiNJA Stealth (XBLS)",
            "NiNJA",
            "NiNJA STEALTH v3.8  |  KV: UNBANNED  |  LIFETIME",
            "bg_ninja.png",
            "crest_ninja.png",
            "orb_ninja.png",
            0xFF9D4EDDu, // NiNJA Royal Purple
            0xFF00F0FFu, // NiNJA Cyan
            0xFF5E2B97u, // Deep NiNJA Purple (high contrast w/ white text)
            0xFA141022u  // High-contrast obsidian purple
        },
    };
    return kSrv[ClampInt(srv, 0, 1)];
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
    if (!g_overlay_ready) return;
    SET_TRACE("S9:show_toast", "render_toast");
    const ShellTheme& t = g_theme;
    const ShellStealthInfo& srv = GetStealthInfo(t.stealth_server);
    g_toast.active = true;
    g_toast.start_us = sceKernelGetProcessTime();
    g_toast.dur_us   = static_cast<uint64_t>(t.notif_dur_ms) * 1000ull;

    const char* defaultTitle = (t.stealth_server == SMKD_STEALTH_NINJA) ? "NiNJA Live" : "Achievement unlocked";
    CopyStr(g_toast.title, sizeof(g_toast.title), (title && title[0]) ? title : (t.notif_prefix[0] ? t.notif_prefix : defaultTitle));
    CopyStr(g_toast.body,  sizeof(g_toast.body),  body ? body : "");
    CopyStr(g_toast.badge, sizeof(g_toast.badge), (badge && badge[0]) ? badge : srv.short_tag);

    float w = static_cast<float>(t.notif_w);
    float h = static_cast<float>(t.notif_h);
    float bw = static_cast<float>(t.notif_border_w > 0 ? t.notif_border_w : 2);
    float x = 0.0f, y = 0.0f;
    ComputeToastPos(w, h, x, y);

    if (g_root_overlay) {
        SetVisible(g_root_overlay, true);
        SetAlpha(g_root_overlay, 1.0f);
    }

    const uint32_t pillBg     = (t.stealth_server == SMKD_STEALTH_NINJA) ? 0xF5121020u : 0xF514161Au;
    const uint32_t pillBorder = srv.primary;
    const uint32_t pillAccent = srv.secondary;

    if (g_notif_border) {
        SetRect(g_notif_border, x - bw, y - bw, w + bw * 2.0f, h + bw * 2.0f);
        SetPanelColor(g_notif_border, pillBorder);
        SetVisible(g_notif_border, true);
    }
    if (g_notif_bg) {
        SetRect(g_notif_bg, x, y, w, h);
        SetPanelColor(g_notif_bg, pillBg);
        SetVisible(g_notif_bg, true);
    }

    const float badgeSz = h - 22.0f;
    SetRect(g_notif_accent, x, y, 8.0f, h);
    SetPanelColor(g_notif_accent, pillAccent);
    SetVisible(g_notif_accent, true);

    SetRect(g_notif_badge_bg, x + 18.0f, y + 11.0f, badgeSz, badgeSz);
    SetPanelColor(g_notif_badge_bg, (t.stealth_server == SMKD_STEALTH_NINJA) ? 0xFF3E1F64u : 0xFF107C10u);
    SetVisible(g_notif_badge_bg, true);

    // Load authentic Trophy (Retail) or NiNJA crest (fallback Trophy) into the toast emblem
    bool iconLoaded = false;
    if (g_notif_trophy) {
        if (g_cur_notif_img_srv != t.stealth_server) {
            char iconPath[192];
            if (t.stealth_server == SMKD_STEALTH_NINJA) {
                snprintf(iconPath, sizeof(iconPath), "%s/crest_ninja.png", SMKD_THEME_ASSETS_DIR);
                iconLoaded = SetImageFile(g_notif_trophy, iconPath, 2);
            }
            if (!iconLoaded) {
                snprintf(iconPath, sizeof(iconPath), "%s/x360_trophy.png", SMKD_THEME_ASSETS_DIR);
                iconLoaded = SetImageFile(g_notif_trophy, iconPath, 2);
            }
            if (iconLoaded) g_cur_notif_img_srv = t.stealth_server;
        } else {
            iconLoaded = true;
        }
        SetRect(g_notif_trophy, x + 24.0f, y + 17.0f, badgeSz - 12.0f, badgeSz - 12.0f);
        SetVisible(g_notif_trophy, iconLoaded);
    }

    if (!iconLoaded) {
        SetRect(g_notif_badge_lb, x + 18.0f, y + 11.0f, badgeSz, badgeSz);
        SetLabelColor(g_notif_badge_lb, 0xFFFFFFFFu);
        SetLabelText(g_notif_badge_lb, g_toast.badge);
        SetVisible(g_notif_badge_lb, true);
    } else {
        SetVisible(g_notif_badge_lb, false);
    }

    const float textX = x + 32.0f + badgeSz;
    SetRect(g_notif_title_lb, textX, y + 10.0f, (x + w) - textX - 18.0f, 36.0f);
    SetLabelColor(g_notif_title_lb, 0xFFFFFFFFu);
    SetLabelText(g_notif_title_lb, g_toast.title);
    SetVisible(g_notif_title_lb, true);

    SetRect(g_notif_body_lb, textX, y + 48.0f, (x + w) - textX - 18.0f, h - 56.0f);
    SetLabelColor(g_notif_body_lb, 0xFFCBD5E1u);
    SetLabelText(g_notif_body_lb, g_toast.body);
    SetVisible(g_notif_body_lb, true);

    SetRect(g_notif_prog, x, y + h - 4.0f, w, 4.0f);
    SetPanelColor(g_notif_prog, pillAccent);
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
    if (!g_topmenu_ready || !g_x360_root) return;
    const ShellTheme& t = g_theme;
    const ShellStealthInfo& srv = GetStealthInfo(t.stealth_server);
    const ShellAccount& acct = ActiveAccount();
    const bool showHome = (t.x360_style != SMKD_X360_OVERLAY_ONLY) && !g_stock_ps4_view;

    SetVisible(g_x360_root, showHome);
    if (!showHome) return;

    const bool isBlades = (t.x360_style == SMKD_X360_BLADES);
    const uint32_t acc = srv.primary;
    const uint32_t sec = srv.secondary;

    // 1. Wallpaper Panel + Real PNG Wallpaper
    SetRect(g_x360_bg_panel, 0.0f, 0.0f, 1920.0f, 1080.0f);
    SetPanelColor(g_x360_bg_panel, (srv.panel_bg & 0x00FFFFFFu) | 0xFF000000u);
    SetVisible(g_x360_bg_panel, true);

    const char* wantBg = (t.stealth_server == SMKD_STEALTH_NINJA)
        ? (isBlades ? "bg_blades.png" : "bg_ninja.png")
        : (isBlades ? "bg_blades.png" : "bg_nxe.png");
    char bgFull[192];
    snprintf(bgFull, sizeof(bgFull), "%s/%s", SMKD_THEME_ASSETS_DIR, wantBg);
    if (g_x360_bg_img && strcmp(g_cur_bg_loaded, bgFull) != 0 && strcmp(g_failed_bg_path, bgFull) != 0) {
        if (SetImageFile(g_x360_bg_img, bgFull, 0)) {
            CopyStr(g_cur_bg_loaded, sizeof(g_cur_bg_loaded), bgFull);
            g_failed_bg_path[0] = '\0';
        } else {
            CopyStr(g_failed_bg_path, sizeof(g_failed_bg_path), bgFull);
        }
    }
    if (g_x360_bg_img) {
        SetRect(g_x360_bg_img, 0.0f, 0.0f, 1920.0f, 1080.0f);
        SetVisible(g_x360_bg_img, g_cur_bg_loaded[0] != '\0');
    }

    // NXE horizon bar
    SetRect(g_x360_wave_bar, 0.0f, 646.0f, 1920.0f, 5.0f);
    SetPanelColor(g_x360_wave_bar, acc);
    SetVisible(g_x360_wave_bar, !isBlades);

    // 2. Top-Left Xbox 360 Orb + Dark Contrast Header Pill
    SetRect(g_x360_hdr_bg, kSafeX, kSafeY + 64.0f, 760.0f, 102.0f);
    SetPanelColor(g_x360_hdr_bg, 0xEE10141Cu);
    SetVisible(g_x360_hdr_bg, true);

    SetRect(g_x360_orb_panel, kSafeX + 14.0f, kSafeY + 75.0f, 80.0f, 80.0f);
    SetPanelColor(g_x360_orb_panel, (t.stealth_server == SMKD_STEALTH_NINJA) ? 0xFF3E1F64u : 0xFF141923u);
    SetVisible(g_x360_orb_panel, true);

    char orbFull[192];
    snprintf(orbFull, sizeof(orbFull), "%s/%s", SMKD_THEME_ASSETS_DIR, srv.orb_file);
    if (g_x360_orb_img && strcmp(g_cur_orb_loaded, orbFull) != 0 && strcmp(g_failed_orb_path, orbFull) != 0) {
        if (SetImageFile(g_x360_orb_img, orbFull, 2)) {
            CopyStr(g_cur_orb_loaded, sizeof(g_cur_orb_loaded), orbFull);
            g_failed_orb_path[0] = '\0';
        } else if (strcmp(srv.orb_file, "x360_orb.png") != 0) {
            char fbOrb[192];
            snprintf(fbOrb, sizeof(fbOrb), "%s/x360_orb.png", SMKD_THEME_ASSETS_DIR);
            if (SetImageFile(g_x360_orb_img, fbOrb, 2)) CopyStr(g_cur_orb_loaded, sizeof(g_cur_orb_loaded), fbOrb);
            else CopyStr(g_failed_orb_path, sizeof(g_failed_orb_path), orbFull);
        } else {
            CopyStr(g_failed_orb_path, sizeof(g_failed_orb_path), orbFull);
        }
    }
    if (g_x360_orb_img) {
        SetRect(g_x360_orb_img, kSafeX + 14.0f, kSafeY + 75.0f, 80.0f, 80.0f);
        SetVisible(g_x360_orb_img, g_cur_orb_loaded[0] != '\0');
    }

    char hdrT[96];
    snprintf(hdrT, sizeof(hdrT), "%s  //  %s",
             isBlades ? "XBOX 360 BLADES" : "XBOX 360 NXE", srv.name);
    SetRect(g_x360_hdr_title, kSafeX + 110.0f, kSafeY + 74.0f, 630.0f, 42.0f);
    SetLabelColor(g_x360_hdr_title, 0xFFFFFFFFu);
    SetLabelText(g_x360_hdr_title, hdrT);
    SetVisible(g_x360_hdr_title, true);

    SetRect(g_x360_hdr_sub, kSafeX + 110.0f, kSafeY + 116.0f, 630.0f, 34.0f);
    SetLabelColor(g_x360_hdr_sub, sec);
    SetLabelText(g_x360_hdr_sub, srv.kv_line);
    SetVisible(g_x360_hdr_sub, true);

    // 3. Top-Right Real PS4 Gamercard (Account Name + Trophy->Gamerscore G + Trophy Breakdown)
    const float gx = 1272.0f, gy = kSafeY + 64.0f, gw = 600.0f, gh = 118.0f;
    SetRect(g_x360_card_rim, gx - 3.0f, gy - 3.0f, gw + 6.0f, gh + 6.0f);
    SetPanelColor(g_x360_card_rim, acc);
    SetVisible(g_x360_card_rim, true);

    SetRect(g_x360_card_bg, gx, gy, gw, gh);
    SetPanelColor(g_x360_card_bg, 0xFA10141Eu);
    SetVisible(g_x360_card_bg, true);

    char crestFull[192];
    snprintf(crestFull, sizeof(crestFull), "%s/%s", SMKD_THEME_ASSETS_DIR, srv.crest_file);
    if (g_x360_crest_img && strcmp(g_cur_crest_loaded, crestFull) != 0 && strcmp(g_failed_crest_path, crestFull) != 0) {
        if (SetImageFile(g_x360_crest_img, crestFull, 2)) {
            CopyStr(g_cur_crest_loaded, sizeof(g_cur_crest_loaded), crestFull);
            g_failed_crest_path[0] = '\0';
        } else {
            char fbCrest[192];
            snprintf(fbCrest, sizeof(fbCrest), "%s/x360_orb.png", SMKD_THEME_ASSETS_DIR);
            if (SetImageFile(g_x360_crest_img, fbCrest, 2)) CopyStr(g_cur_crest_loaded, sizeof(g_cur_crest_loaded), fbCrest);
            else CopyStr(g_failed_crest_path, sizeof(g_failed_crest_path), crestFull);
        }
    }
    if (g_x360_crest_img) {
        SetRect(g_x360_crest_img, gx + 14.0f, gy + 16.0f, 84.0f, 84.0f);
        SetVisible(g_x360_crest_img, g_cur_crest_loaded[0] != '\0');
    }

    char gtTxt[64];
    snprintf(gtTxt, sizeof(gtTxt), "%s   |   %d G", acct.username, acct.gamerscore);
    SetRect(g_x360_card_gt, gx + 114.0f, gy + 12.0f, gw - 130.0f, 38.0f);
    SetLabelColor(g_x360_card_gt, 0xFFFFFFFFu);
    SetLabelText(g_x360_card_gt, gtTxt);
    SetVisible(g_x360_card_gt, true);

    char trTxt[80];
    snprintf(trTxt, sizeof(trTxt), "Trophies: P:%d  G:%d  S:%d  B:%d   [L1+Triangle Switch]",
             acct.plat, acct.gold, acct.silver, acct.bronze);
    SetRect(g_x360_card_tr, gx + 114.0f, gy + 50.0f, gw - 130.0f, 30.0f);
    SetLabelColor(g_x360_card_tr, 0xFFE2E8F0u);
    SetLabelText(g_x360_card_tr, trTxt);
    SetVisible(g_x360_card_tr, true);

    SetRect(g_x360_card_kv, gx + 114.0f, gy + 82.0f, gw - 130.0f, 28.0f);
    SetLabelColor(g_x360_card_kv, sec);
    SetLabelText(g_x360_card_kv, srv.name);
    SetVisible(g_x360_card_kv, true);

    // 4. NXE Channels vs Classic 2005 Blades Tabs
    static const char* kChanNames[kNumChannels] = { "My Xbox", "Game Library", "Accounts", "Stealth Live" };
    for (int i = 0; i < kNumChannels; ++i) {
        bool act = (i == g_cur_channel);
        float cy = 248.0f + static_cast<float>(i) * 86.0f;
        SetRect(g_chan_bg[i], kSafeX + 12.0f, cy, 310.0f, 70.0f);
        SetPanelColor(g_chan_bg[i], act ? srv.chan_active : 0xF5141923u);
        SetVisible(g_chan_bg[i], !isBlades);

        SetRect(g_chan_bar[i], kSafeX + 12.0f, cy, 10.0f, 70.0f);
        SetPanelColor(g_chan_bar[i], act ? 0xFFFFFFFFu : acc);
        SetVisible(g_chan_bar[i], !isBlades);

        SetRect(g_chan_lbl[i], kSafeX + 34.0f, cy + 12.0f, 276.0f, 46.0f);
        SetLabelColor(g_chan_lbl[i], 0xFFFFFFFFu);
        SetLabelText(g_chan_lbl[i], kChanNames[i]);
        SetVisible(g_chan_lbl[i], !isBlades);
    }

    static const char* kBladeNames[kNumCards] = { "My Xbox", "Games", "Accounts", "Stealth", "System" };
    static const uint32_t kBladeCols[kNumCards] = { 0xFFF26522u, 0xFF7FBA00u, 0xFF38BDF8u, 0xFF9D4EDDu, 0xFF64748Bu };
    for (int i = 0; i < kNumCards; ++i) {
        bool act = (i == g_cur_channel);
        float bx = kSafeX + 16.0f + static_cast<float>(i) * 210.0f;
        SetRect(g_blade_tab[i], bx, 212.0f, 198.0f, 58.0f);
        SetPanelColor(g_blade_tab[i], act ? 0xFA1B2230u : 0xF010141Au);
        SetVisible(g_blade_tab[i], isBlades);

        SetRect(g_blade_accent[i], bx, 212.0f, 198.0f, 8.0f);
        SetPanelColor(g_blade_accent[i], (i == 3 && t.stealth_server == SMKD_STEALTH_NINJA) ? acc : kBladeCols[i]);
        SetVisible(g_blade_accent[i], isBlades);

        SetRect(g_blade_lbl[i], bx + 12.0f, 224.0f, 174.0f, 38.0f);
        SetLabelColor(g_blade_lbl[i], 0xFFFFFFFFu);
        SetLabelText(g_blade_lbl[i], kBladeNames[i]);
        SetVisible(g_blade_lbl[i], isBlades);
    }

    if (g_blades_stage_bg) {
        SetRect(g_blades_stage_bg, kSafeX + 12.0f, 278.0f, 1920.0f - (kSafeX + 12.0f) * 2.0f, 540.0f);
        SetPanelColor(g_blades_stage_bg, 0xEC10151Eu);
        SetVisible(g_blades_stage_bg, isBlades);
    }

    // 5. Horizontal Windowed Cards (Game Library / Accounts / Stealth / My Xbox)
    const int totalItems = (g_cur_channel == 2) ? g_account_count :
                           (g_cur_channel == 3) ? 5 :
                           (g_game_count > 0 ? g_game_count : 1);
    const int clampedFocus = ClampInt(g_cur_card, 0, totalItems - 1);
    int winStart = 0;
    if (totalItems > kNumCards) {
        winStart = ClampInt(clampedFocus - 2, 0, totalItems - kNumCards);
    }

    const float startX = isBlades ? (kSafeX + 36.0f) : 410.0f;
    for (int slot = 0; slot < kNumCards; ++slot) {
        int itemIdx = winStart + slot;
        if (itemIdx >= totalItems) {
            SetVisible(g_card_rim[slot], false);
            SetVisible(g_card_bg[slot], false);
            SetVisible(g_card_hdr[slot], false);
            SetVisible(g_card_img[slot], false);
            SetVisible(g_card_title[slot], false);
            SetVisible(g_card_sub[slot], false);
            continue;
        }
        bool foc = (itemIdx == clampedFocus);
        float cw = foc ? 340.0f : 225.0f;
        float ch = foc ? 430.0f : 310.0f;
        float cx = startX + static_cast<float>(slot) * 248.0f + ((slot > (clampedFocus - winStart)) ? 105.0f : 0.0f);
        if (cx + cw > 1885.0f) {
            SetVisible(g_card_rim[slot], false);
            SetVisible(g_card_bg[slot], false);
            SetVisible(g_card_hdr[slot], false);
            SetVisible(g_card_img[slot], false);
            SetVisible(g_card_title[slot], false);
            SetVisible(g_card_sub[slot], false);
            continue;
        }
        float cy = isBlades ? (foc ? 302.0f : 362.0f) : (foc ? 276.0f : 338.0f);

        SetRect(g_card_rim[slot], cx - 3.0f, cy - 3.0f, cw + 6.0f, ch + 6.0f);
        SetPanelColor(g_card_rim[slot], foc ? sec : 0xFF2E3A4Eu);
        SetVisible(g_card_rim[slot], true);

        SetRect(g_card_bg[slot], cx, cy, cw, ch);
        SetPanelColor(g_card_bg[slot], foc ? 0xFF1B2230u : 0xFF141923u);
        SetVisible(g_card_bg[slot], true);

        SetRect(g_card_hdr[slot], cx, cy, cw, foc ? 10.0f : 6.0f);
        SetPanelColor(g_card_hdr[slot], foc ? acc : 0xFF334155u);
        SetVisible(g_card_hdr[slot], true);

        char titleBuf[72] = "";
        char subBuf[72]   = "";
        const char* wantImg = "";

        if (g_cur_channel == 2 && itemIdx < g_account_count) {
            // Accounts channel (Account Switcher)
            const ShellAccount& a = g_accounts[itemIdx];
            snprintf(titleBuf, sizeof(titleBuf), "%s (%d G)", a.username, a.gamerscore);
            if (itemIdx == g_cur_account) {
                snprintf(subBuf, sizeof(subBuf), "SIGNED IN  |  P:%d G:%d S:%d B:%d", a.plat, a.gold, a.silver, a.bronze);
            } else {
                snprintf(subBuf, sizeof(subBuf), foc ? "[L1+X] Sign In  |  P:%d G:%d" : "Local PS4 Profile", a.plat, a.gold);
            }
            wantImg = orbFull;
        } else if (g_cur_channel == 3) {
            // Stealth Live channel
            static const char* kSTitle[5] = { "Stealth Mode", "KV Status", "Spoof / XOSC", "XNotify Style", "Dashboard" };
            CopyStr(titleBuf, sizeof(titleBuf), kSTitle[itemIdx]);
            if (itemIdx == 0)      CopyStr(subBuf, sizeof(subBuf), srv.name);
            else if (itemIdx == 1) CopyStr(subBuf, sizeof(subBuf), (t.stealth_server == SMKD_STEALTH_NINJA) ? "KV: UNBANNED (LIFETIME)" : "Stock Retail Mode");
            else if (itemIdx == 2) CopyStr(subBuf, sizeof(subBuf), (t.stealth_server == SMKD_STEALTH_NINJA) ? "XOSC: CLEAN / ACTIVE" : "Standard PS4 Shell");
            else if (itemIdx == 3) CopyStr(subBuf, sizeof(subBuf), (t.stealth_server == SMKD_STEALTH_NINJA) ? "NiNJA Royal XNotify" : "Xbox 360 Achievement Pill");
            else                   CopyStr(subBuf, sizeof(subBuf), isBlades ? "Classic 2005 Blades" : "Xbox 360 NXE 2008");
            wantImg = crestFull;
        } else if (itemIdx < g_game_count) {
            // Game Library / My Xbox
            CopyStr(titleBuf, sizeof(titleBuf), g_games[itemIdx].title);
            if (foc) CopyStr(subBuf, sizeof(subBuf), "[L1+Cross] Launch Title");
            else     CopyStr(subBuf, sizeof(subBuf), g_games[itemIdx].title_id);
            wantImg = g_games[itemIdx].icon_path;
        }

        bool imgOk = false;
        if (wantImg && wantImg[0]) {
            if (strcmp(g_cur_card_img[slot], wantImg) == 0) {
                imgOk = true;
            } else if (strcmp(g_failed_card_img[slot], wantImg) != 0) {
                if (SetImageFile(g_card_img[slot], wantImg, 2)) {
                    CopyStr(g_cur_card_img[slot], sizeof(g_cur_card_img[slot]), wantImg);
                    g_failed_card_img[slot][0] = '\0';
                    imgOk = true;
                } else {
                    CopyStr(g_failed_card_img[slot], sizeof(g_failed_card_img[slot]), wantImg);
                    g_cur_card_img[slot][0] = '\0';
                }
            }
        }
        if (imgOk) {
            float imgSz = cw - 36.0f;
            if (imgSz > ch - 122.0f) imgSz = ch - 122.0f;
            SetRect(g_card_img[slot], cx + (cw - imgSz) * 0.5f, cy + 18.0f, imgSz, imgSz);
            SetVisible(g_card_img[slot], true);
        } else {
            SetVisible(g_card_img[slot], false);
        }

        SetRect(g_card_title[slot], cx + 16.0f, cy + ch - 96.0f, cw - 32.0f, 44.0f);
        SetLabelColor(g_card_title[slot], 0xFFFFFFFFu);
        SetLabelText(g_card_title[slot], titleBuf);
        SetVisible(g_card_title[slot], true);

        SetRect(g_card_sub[slot], cx + 16.0f, cy + ch - 48.0f, cw - 32.0f, 32.0f);
        SetLabelColor(g_card_sub[slot], foc ? sec : 0xFFCBD5E1u);
        SetLabelText(g_card_sub[slot], subBuf);
        SetVisible(g_card_sub[slot], true);
    }

    // 6. Bottom Legend Bar
    SetRect(g_x360_footer_bg, kSafeX, 956.0f, 1920.0f - kSafeX * 2.0f, 48.0f);
    SetPanelColor(g_x360_footer_bg, 0xF50D1119u);
    SetVisible(g_x360_footer_bg, true);

    SetRect(g_x360_footer_lbl, kSafeX + 20.0f, 962.0f, 1800.0f, 36.0f);
    SetLabelColor(g_x360_footer_lbl, 0xFFFFFFFFu);
    SetLabelText(g_x360_footer_lbl,
                 "[L1+Left/Right] Cards  |  [L1+Up/Down] Channels  |  [L1+X] Launch / Sign In  |  [L1+Triangle] Switch User  |  [L1+R1+Options] Guide  |  [L1+R1+Square] Stock PS4");
    SetVisible(g_x360_footer_lbl, true);
}

void ApplyLayoutToWidgetsUiThread() {
    SET_TRACE("S8:apply_theme", "update_pui_widgets");
    const ShellTheme& t = g_theme;
    const ShellStealthInfo& srv = GetStealthInfo(t.stealth_server);
    const ShellAccount& acct = ActiveAccount();

    UpdateXbox360HomeUiThread();

    if (!g_overlay_ready) return;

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
    SetPanelColor(g_frame_t, srv.primary); SetVisible(g_frame_t, showTB);
    SetRect(g_frame_b, kSafeX * 0.5f, 1080.0f - kSafeY * 0.5f - ft, 1920.0f - kSafeX, ft);
    SetPanelColor(g_frame_b, srv.primary); SetVisible(g_frame_b, showTB);
    SetRect(g_frame_l, kSafeX * 0.5f, kSafeY * 0.5f, ft, 1080.0f - kSafeY);
    SetPanelColor(g_frame_l, srv.primary); SetVisible(g_frame_l, showLR);
    SetRect(g_frame_r, 1920.0f - kSafeX * 0.5f - ft, kSafeY * 0.5f, ft, 1080.0f - kSafeY);
    SetPanelColor(g_frame_r, srv.primary); SetVisible(g_frame_r, showLR);

    // Persistent Top/Bottom Status Bar
    bool showBar = (t.bar_mode != SMKD_BAR_OFF);
    float barH = static_cast<float>(t.bar_h);
    float barY = (t.bar_mode == SMKD_BAR_BOTTOM) ? (1080.0f - kSafeY - barH) : kSafeY;
    float accY = (t.bar_mode == SMKD_BAR_BOTTOM) ? barY : (barY + barH - 4.0f);
    SetRect(g_bar_bg, kSafeX, barY, 1920.0f - kSafeX * 2.0f, barH);
    SetPanelColor(g_bar_bg, 0xF212151Eu);
    SetVisible(g_bar_bg, showBar);

    SetRect(g_bar_accent, kSafeX, accY, 1920.0f - kSafeX * 2.0f, 4.0f);
    SetPanelColor(g_bar_accent, srv.primary);
    SetVisible(g_bar_accent, showBar);

    SetRect(g_bar_left_lbl, kSafeX + 20.0f, barY, 1140.0f, barH);
    SetLabelColor(g_bar_left_lbl, 0xFFFFFFFFu);
    SetLabelText(g_bar_left_lbl, srv.kv_line);
    SetVisible(g_bar_left_lbl, showBar);

    char barRight[80];
    snprintf(barRight, sizeof(barRight), "%s  (%dG)", acct.username, acct.gamerscore);
    SetRect(g_bar_right_lbl, 1200.0f, barY, 1920.0f - kSafeX - 20.0f - 1200.0f, barH);
    SetLabelColor(g_bar_right_lbl, 0xFFFFFFFFu);
    SetLabelText(g_bar_right_lbl, barRight);
    SetVisible(g_bar_right_lbl, showBar);

    // Guide / Stealth Blade Overlay
    bool showGuide = (t.guide_mode == SMKD_GUIDE_ALWAYS_ON) ||
                     (t.guide_mode == SMKD_GUIDE_COMBO_TOGGLE && g_guide_open);
    float gw = static_cast<float>(t.guide_w);
    float gx = t.guide_side ? (1920.0f - gw - kSafeX) : kSafeX;
    float gy = (t.bar_mode == SMKD_BAR_TOP) ? (kSafeY + barH + 16.0f) : (kSafeY + 16.0f);
    float gh = 450.0f;

    SetRect(g_guide_border, gx - 3.0f, gy - 3.0f, gw + 6.0f, gh + 6.0f);
    SetPanelColor(g_guide_border, srv.secondary); SetVisible(g_guide_border, showGuide);
    SetRect(g_guide_bg, gx, gy, gw, gh);
    SetPanelColor(g_guide_bg, 0xF7141923u); SetVisible(g_guide_bg, showGuide);
    SetRect(g_guide_accent, gx, gy, gw, 58.0f);
    SetPanelColor(g_guide_accent, srv.chan_active); SetVisible(g_guide_accent, showGuide);

    SetRect(g_guide_title, gx + 18.0f, gy + 8.0f, gw - 36.0f, 44.0f);
    SetLabelColor(g_guide_title, 0xFFFFFFFFu);
    SetLabelText(g_guide_title, (t.stealth_server == SMKD_STEALTH_NINJA) ? "NiNJA Guide" : "Xbox 360 Guide");
    SetVisible(g_guide_title, showGuide);

    char gSub[80];
    snprintf(gSub, sizeof(gSub), "%s  |  %d G  |  %s", acct.username, acct.gamerscore, srv.short_tag);
    SetRect(g_guide_sub, gx + 18.0f, gy + 66.0f, gw - 36.0f, 34.0f);
    SetLabelColor(g_guide_sub, srv.secondary);
    SetLabelText(g_guide_sub, gSub);
    SetVisible(g_guide_sub, showGuide);

    char r0[96], r1[96], r2[96], r3[96], r4[96];
    snprintf(r0, sizeof(r0), "Stealth: %s", srv.name);
    snprintf(r1, sizeof(r1), "Status: %s", (t.stealth_server == SMKD_STEALTH_NINJA) ? "KV UNBANNED | XOSC OK" : "Retail Live Active");
    snprintf(r2, sizeof(r2), "Dashboard: %s", (t.x360_style == SMKD_X360_BLADES) ? "Classic 2005 Blades" : "Xbox 360 NXE 2008");
    snprintf(r3, sizeof(r3), "Trophies: P:%d G:%d S:%d B:%d", acct.plat, acct.gold, acct.silver, acct.bronze);
    snprintf(r4, sizeof(r4), "L1+Triangle: Switch User  |  L1+R1+Square: PS4");
    const char* rows[5] = { r0, r1, r2, r3, r4 };
    for (int i = 0; i < 5; ++i) {
        SetRect(g_guide_rows[i], gx + 18.0f, gy + 118.0f + static_cast<float>(i) * 48.0f, gw - 36.0f, 38.0f);
        SetLabelColor(g_guide_rows[i], 0xFFFFFFFFu);
        SetLabelText(g_guide_rows[i], rows[i]);
        SetVisible(g_guide_rows[i], showGuide);
    }
    SetRect(g_guide_foot, gx + 18.0f, gy + gh - 44.0f, gw - 36.0f, 32.0f);
    SetLabelColor(g_guide_foot, srv.secondary);
    SetVisible(g_guide_foot, showGuide);
}

bool BuildTopMenuWidgetsUiThread(MonoObject* topMenuRoot) {
    if (!topMenuRoot || g_topmenu_ready) return g_topmenu_ready;
    SET_TRACE("S5a:topmenu_tree", "create_widgets");
    auto makePanel = [&](MonoObject* parent) -> MonoObject* {
        MonoObject* p = NewPanel();
        if (p) AddChild(parent, p);
        return p;
    };
    auto makeLabel = [&](MonoObject* parent, const char* txt, int halign, int valign) -> MonoObject* {
        MonoObject* l = NewLabel(txt);
        if (l) {
            InvokeInt(g_set_halign, l, halign, "HAlign");
            InvokeInt(g_set_valign, l, valign, "VAlign");
            AddChild(parent, l);
        }
        return l;
    };
    auto makeImg = [&](MonoObject* parent) -> MonoObject* {
        MonoObject* im = NewImageBox();
        if (im) AddChild(parent, im);
        return im;
    };

    g_x360_root = NewPanel();
    if (!g_x360_root || !AddChild(topMenuRoot, g_x360_root)) return false;

    SetRect(g_x360_root, 0.0f, 0.0f, 1920.0f, 1080.0f);
    SetPanelColor(g_x360_root, 0xFF0A0F14u);

    g_x360_bg_panel  = makePanel(g_x360_root);
    g_x360_bg_img    = makeImg(g_x360_root);
    g_x360_wave_bar  = makePanel(g_x360_root);
    g_blades_stage_bg = makePanel(g_x360_root);
    g_x360_hdr_bg    = makePanel(g_x360_root);
    g_x360_orb_panel = makePanel(g_x360_root);
    g_x360_orb_img   = makeImg(g_x360_root);
    g_x360_hdr_title = makeLabel(g_x360_root, "", 0, 1);
    g_x360_hdr_sub   = makeLabel(g_x360_root, "", 0, 1);

    g_x360_card_rim   = makePanel(g_x360_root);
    g_x360_card_bg    = makePanel(g_x360_root);
    g_x360_crest_img  = makeImg(g_x360_root);
    g_x360_card_gt    = makeLabel(g_x360_root, "", 0, 1);
    g_x360_card_tr    = makeLabel(g_x360_root, "", 0, 1);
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

    g_topmenu_ready = true;
    LogLine("BOOT", "1:1 Xbox 360 Home attached to TopMenu (gc=%u/%u)", g_gc_count, kMaxGcHandles);
    return true;
}

bool BuildOverlayWidgetsUiThread(MonoObject* sysRoot) {
    if (!sysRoot || g_overlay_ready) return g_overlay_ready;
    SET_TRACE("S5b:overlay_tree", "create_widgets");
    auto makePanel = [&](MonoObject* parent) -> MonoObject* {
        MonoObject* p = NewPanel();
        if (p) AddChild(parent, p);
        return p;
    };
    auto makeLabel = [&](MonoObject* parent, const char* txt, int halign, int valign) -> MonoObject* {
        MonoObject* l = NewLabel(txt);
        if (l) {
            InvokeInt(g_set_halign, l, halign, "HAlign");
            InvokeInt(g_set_valign, l, valign, "VAlign");
            AddChild(parent, l);
        }
        return l;
    };
    auto makeImg = [&](MonoObject* parent) -> MonoObject* {
        MonoObject* im = NewImageBox();
        if (im) AddChild(parent, im);
        return im;
    };

    g_root_overlay = NewPanel();
    if (!g_root_overlay || !AddChild(sysRoot, g_root_overlay)) return false;
    SetRect(g_root_overlay, 0.0f, 0.0f, 1920.0f, 1080.0f);
    SetPanelColor(g_root_overlay, 0x00000000u);
    SetVisible(g_root_overlay, true);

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

    g_overlay_ready = true;
    g_widgets_ready = true;
    LogLine("BOOT", "Overlay widget tree built cleanly (gc=%u/%u)", g_gc_count, kMaxGcHandles);
    return true;
}

// ─── Safe Main UI Thread Dispatcher (Detours UISystem.BeginRender / Update) ───

volatile int      g_ui_hook_lock   = 0;
volatile uint32_t g_ui_frame_count = 0;

void OnUiThreadTick() {
    if (__atomic_exchange_n(&g_ui_hook_lock, 1, __ATOMIC_ACQ_REL) != 0) return;
    uint32_t f = ++g_ui_frame_count;

    // Retry scene lookup on UI thread if TopMenu or SystemOverlay wasn't ready at boot
    if ((!g_sys_root || !g_topmenu_root_w) && (f % 30u) == 1u) {
        FindSceneRoots();
    }
    if ((f % 4u) == 1u) {
        UpdateTopMenuFocusState();
    }

    bool needApply = false;
    if (g_sys_root && !g_overlay_ready) {
        if (BuildOverlayWidgetsUiThread(g_sys_root)) {
            needApply = true;
            ShowToastUiThread(g_theme.notif_prefix, "Xbox 360 & NiNJA Shell Active", g_theme.notif_badge);
        }
    }
    if (g_topmenu_root_w && !g_topmenu_ready) {
        if (BuildTopMenuWidgetsUiThread(g_topmenu_root_w)) {
            needApply = true;
        }
    }

    if (__atomic_exchange_n(&g_want_layout_apply, 0u, __ATOMIC_ACQ_REL) != 0u) {
        g_theme = g_pending_theme;
        g_cur_notif_img_srv = -1;
        needApply = true;
    }
    if (needApply) {
        ApplyLayoutToWidgetsUiThread();
    }
    if (__atomic_exchange_n(&g_want_nav_refresh, 0u, __ATOMIC_ACQ_REL) != 0u) {
        UpdateXbox360HomeUiThread();
    }
    if (__atomic_exchange_n(&g_want_toast_show, 0u, __ATOMIC_ACQ_REL) != 0u) {
        ShowToastUiThread(g_pending_toast_t, g_pending_toast_b, g_pending_toast_g);
    }
    if (g_overlay_ready) {
        HideToastIfExpiredUiThread();
    }
    __atomic_store_n(&g_ui_hook_lock, 0, __ATOMIC_RELEASE);
}

typedef void (*UiUpdate0Fn)(void);
typedef void (*UiUpdate1Fn)(uint64_t);
typedef void (*UiUpdate2Fn)(uint64_t, uint64_t);

Detour      g_det_ui{};
UiUpdate0Fn g_orig_ui0 = nullptr;
UiUpdate1Fn g_orig_ui1 = nullptr;
UiUpdate2Fn g_orig_ui2 = nullptr;

void Hook_UiUpdate0(void) {
    if (g_orig_ui0) g_orig_ui0();
    OnUiThreadTick();
}

void Hook_UiUpdate1(uint64_t a0) {
    if (g_orig_ui1) g_orig_ui1(a0);
    OnUiThreadTick();
}

void Hook_UiUpdate2(uint64_t a0, uint64_t a1) {
    if (g_orig_ui2) g_orig_ui2(a0, a1);
    OnUiThreadTick();
}

void FormatBytesHex(const uint8_t* p, size_t n, char* out, size_t cap) {
    if (!out || cap == 0) return;
    static const char kH[] = "0123456789ABCDEF";
    size_t pos = 0;
    for (size_t i = 0; i < n && pos + 3 < cap; ++i) {
        if (i > 0 && pos + 1 < cap) out[pos++] = ' ';
        out[pos++] = kH[(p[i] >> 4) & 0xFu];
        out[pos++] = kH[p[i] & 0xFu];
    }
    out[pos] = '\0';
}

bool DecodeModRM(const uint8_t* code, size_t maxLen, size_t& off, bool& usesRipRel, uint8_t& outReg) {
    if (off >= maxLen) return false;
    uint8_t modrm = code[off++];
    uint8_t mod = (modrm >> 6) & 3u;
    outReg = (modrm >> 3) & 7u;
    uint8_t rm = modrm & 7u;
    if (mod == 0u && rm == 5u) {
        usesRipRel = true;
        off += 4u;
    } else if (mod != 3u && rm == 4u) {
        if (off >= maxLen) return false;
        uint8_t sib = code[off++];
        if (mod == 0u && (sib & 7u) == 5u) off += 4u;
    }
    if (mod == 1u) off += 1u;
    else if (mod == 2u) off += 4u;
    return off <= maxLen;
}

bool InspectPrologueForDetour(const uint8_t* code, size_t patchBytes, char* hexOut, size_t hexCap, char* reasonOut, size_t reasonCap) {
    if (!code) {
        CopyStr(hexOut, hexCap, "(null)");
        CopyStr(reasonOut, reasonCap, "null_ptr");
        return false;
    }
    FormatBytesHex(code, 20, hexOut, hexCap);
    constexpr size_t kMaxScan = 28;
    size_t off = 0;
    while (off < patchBytes) {
        bool op66 = false;
        bool rexW = false;
        while (off < kMaxScan) {
            uint8_t b = code[off];
            if (b == 0x66) { op66 = true; ++off; }
            else if (b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 ||
                     b == 0x26 || b == 0x2E || b == 0x36 || b == 0x3E || b == 0x64 || b == 0x65) { ++off; }
            else break;
        }
        if (off < kMaxScan && (code[off] & 0xF0u) == 0x40u) {
            rexW = (code[off] & 0x08u) != 0u;
            ++off;
        }
        if (off >= kMaxScan) {
            CopyStr(reasonOut, reasonCap, "truncated");
            return false;
        }
        uint8_t op = code[off++];
        if (op == 0xC3 || op == 0xC2 || op == 0xCB || op == 0xCA) {
            snprintf(reasonOut, reasonCap, "ret_at_+%u", static_cast<unsigned>(off - 1));
            return false;
        }
        if (op == 0xCC || op == 0xCD || op == 0xF4) {
            snprintf(reasonOut, reasonCap, "trap_at_+%u", static_cast<unsigned>(off - 1));
            return false;
        }
        if (op == 0xE8 || op == 0xE9 || op == 0xEB || (op >= 0xE0 && op <= 0xE3) || (op >= 0x70 && op <= 0x7F)) {
            snprintf(reasonOut, reasonCap, "rel_branch_0x%02X_at_+%u", op, static_cast<unsigned>(off - 1));
            return false;
        }
        if (op == 0xC4 || op == 0xC5 || op == 0x62) {
            snprintf(reasonOut, reasonCap, "vex_0x%02X_at_+%u", op, static_cast<unsigned>(off - 1));
            return false;
        }

        if (op == 0x0F) {
            if (off >= kMaxScan) { CopyStr(reasonOut, reasonCap, "truncated_0F"); return false; }
            uint8_t op2 = code[off++];
            if (op2 >= 0x80 && op2 <= 0x8F) {
                snprintf(reasonOut, reasonCap, "jcc32_0F_%02X_at_+%u", op2, static_cast<unsigned>(off - 2));
                return false;
            }
            if (op2 == 0x05 || op2 == 0x07 || op2 == 0x0B) {
                snprintf(reasonOut, reasonCap, "sys_0F_%02X_at_+%u", op2, static_cast<unsigned>(off - 2));
                return false;
            }
            bool hasMod = (op2 == 0x1F) || (op2 >= 0x10 && op2 <= 0x17) ||
                          (op2 >= 0x28 && op2 <= 0x2F) || (op2 >= 0x40 && op2 <= 0x4F) ||
                          (op2 == 0x6E || op2 == 0x6F || op2 == 0x7E || op2 == 0x7F || op2 == 0xD6) ||
                          (op2 >= 0x90 && op2 <= 0x9F) || (op2 >= 0xB0 && op2 <= 0xBF) ||
                          (op2 == 0xA3 || op2 == 0xA5 || op2 == 0xAB || op2 == 0xAD || op2 == 0xAF);
            if (!hasMod) {
                snprintf(reasonOut, reasonCap, "unknown_0F_%02X", op2);
                return false;
            }
            bool ripRel = false;
            uint8_t reg = 0;
            if (!DecodeModRM(code, kMaxScan, off, ripRel, reg)) {
                CopyStr(reasonOut, reasonCap, "modrm_oob_0F");
                return false;
            }
            if (ripRel) {
                snprintf(reasonOut, reasonCap, "rip_rel_0F_%02X", op2);
                return false;
            }
            if (op2 == 0xBA) off += 1u;
        } else if ((op >= 0x50 && op <= 0x5F) || (op >= 0x90 && op <= 0x99) || (op >= 0x9C && op <= 0x9F)) {
            // 1-byte register/stack/flag op
        } else if ((op >= 0xB0 && op <= 0xB7) || op == 0x6A || op == 0xA8 ||
                   op == 0x04 || op == 0x0C || op == 0x14 || op == 0x1C ||
                   op == 0x24 || op == 0x2C || op == 0x34 || op == 0x3C) {
            off += 1u;
        } else if (op >= 0xB8 && op <= 0xBF) {
            off += rexW ? 8u : (op66 ? 2u : 4u);
        } else if (op == 0x68 || op == 0xA9 || op == 0x05 || op == 0x0D || op == 0x15 ||
                   op == 0x1D || op == 0x25 || op == 0x2D || op == 0x35 || op == 0x3D) {
            off += op66 ? 2u : 4u;
        } else {
            bool hasMod = (op == 0x63 || op == 0x69 || op == 0x6B ||
                           (op >= 0x80 && op <= 0x8B) || op == 0x8D || op == 0x8E || op == 0x8F ||
                           (op >= 0xC0 && op <= 0xC1) || op == 0xC6 || op == 0xC7 ||
                           (op >= 0xD0 && op <= 0xD3) || op == 0xF6 || op == 0xF7 || op == 0xFE || op == 0xFF ||
                           (op <= 0x3B && (op & 7u) <= 3u));
            if (!hasMod) {
                snprintf(reasonOut, reasonCap, "unknown_op_0x%02X", op);
                return false;
            }
            bool ripRel = false;
            uint8_t reg = 0;
            if (!DecodeModRM(code, kMaxScan, off, ripRel, reg)) {
                CopyStr(reasonOut, reasonCap, "modrm_oob");
                return false;
            }
            if (ripRel) {
                snprintf(reasonOut, reasonCap, "rip_rel_op_0x%02X", op);
                return false;
            }
            if (op == 0xFF && (reg == 2u || reg == 4u || reg == 5u)) {
                snprintf(reasonOut, reasonCap, "indirect_br_0xFF/%u", reg);
                return false;
            }
            if (op == 0x6B || op == 0x80 || op == 0x82 || op == 0x83 || op == 0xC0 || op == 0xC1 || op == 0xC6) {
                off += 1u;
            } else if (op == 0x69 || op == 0x81 || op == 0xC7) {
                off += op66 ? 2u : 4u;
            } else if (op == 0xF6 && reg <= 1u) {
                off += 1u;
            } else if (op == 0xF7 && reg <= 1u) {
                off += op66 ? 2u : 4u;
            }
        }
        if (off > kMaxScan) {
            CopyStr(reasonOut, reasonCap, "insn_overrun");
            return false;
        }
    }
    snprintf(reasonOut, reasonCap, "safe_%ub", static_cast<unsigned>(off));
    return true;
}

bool IsSafeIntOrPtrTypeName(const char* tname) {
    if (!tname) return false;
    return strcmp(tname, "System.Int32") == 0 || strcmp(tname, "System.UInt32") == 0 ||
           strcmp(tname, "System.Int64") == 0 || strcmp(tname, "System.UInt64") == 0 ||
           strcmp(tname, "System.IntPtr") == 0 || strcmp(tname, "System.UIntPtr") == 0 ||
           strcmp(tname, "System.Boolean") == 0 || strcmp(tname, "System.Object") == 0 ||
           strcmp(tname, "System.String") == 0;
}

bool TryHookMethod(MonoMethod* m, const char* ns, const char* clsName, const char* mthName) {
    if (!m || !g_mono.method_signature || !g_mono.signature_get_param_count) return false;
    MonoMethodSignature* sig = g_mono.method_signature(m);
    uint32_t pcnt = sig ? g_mono.signature_get_param_count(sig) : 99u;
    int isInst = (sig && g_mono.signature_is_instance) ? g_mono.signature_is_instance(sig) : 0;
    uint32_t abiArgs = pcnt + (isInst ? 1u : 0u);

    // Inspect return & parameter types to prevent XMM/struct ABI corruption
    bool sigSafe = (abiArgs <= 2u);
    char sigDesc[192] = "";
    if (sig && g_mono.signature_get_return_type && g_mono.type_get_name) {
        MonoType* rt = g_mono.signature_get_return_type(sig);
        char* rn = rt ? g_mono.type_get_name(rt) : nullptr;
        CopyStr(sigDesc, sizeof(sigDesc), rn ? rn : "?");
        if (rn && strcmp(rn, "System.Void") != 0) sigSafe = false;
        if (rn && g_mono.free) g_mono.free(rn);
    } else {
        CopyStr(sigDesc, sizeof(sigDesc), "void?");
    }
    if (sig && pcnt > 0 && g_mono.signature_get_params && g_mono.type_get_name) {
        void* piter = nullptr;
        MonoType* pt = nullptr;
        size_t pos = strlen(sigDesc);
        if (pos + 2 < sizeof(sigDesc)) { sigDesc[pos++] = '('; sigDesc[pos] = '\0'; }
        uint32_t idx = 0;
        while ((pt = g_mono.signature_get_params(sig, &piter)) != nullptr) {
            char* pn = g_mono.type_get_name(pt);
            if (pn) {
                if (!IsSafeIntOrPtrTypeName(pn)) sigSafe = false;
                snprintf(sigDesc + strlen(sigDesc), sizeof(sigDesc) - strlen(sigDesc), "%s%s", idx ? "," : "", pn);
                if (g_mono.free) g_mono.free(pn);
            }
            ++idx;
        }
        if (strlen(sigDesc) + 2 < sizeof(sigDesc)) strcat(sigDesc, ")");
    } else {
        if (strlen(sigDesc) + 3 < sizeof(sigDesc)) strcat(sigDesc, "()");
    }

    void* fn = g_mono.aot_get_method ? g_mono.aot_get_method(g_domain, m) : nullptr;
    if (!fn && g_mono.compile_method) fn = g_mono.compile_method(m);
    if (!fn) {
        LogLine("BOOT", "Hook candidate %s.%s.%s sig=%s pcnt=%u inst=%d -> no code ptr",
                ns, clsName, mthName, sigDesc, pcnt, isInst);
        return false;
    }

    const uint8_t* p = reinterpret_cast<const uint8_t*>(fn);
    for (int hop = 0; hop < 3 && p && p[0] == 0xE9; ++hop) {
        int32_t rel = 0;
        memcpy(&rel, p + 1, sizeof(rel));
        fn = const_cast<uint8_t*>(p + 5 + rel);
        p = reinterpret_cast<const uint8_t*>(fn);
    }

    char hexBuf[96]{};
    char reason[48]{};
    bool proSafe = InspectPrologueForDetour(p, 14, hexBuf, sizeof(hexBuf), reason, sizeof(reason));
    LogLine("BOOT", "Hook candidate %s.%s.%s sig=%s inst=%d fn=%p bytes=[%s] pro=%s sigSafe=%d",
            ns, clsName, mthName, sigDesc, isInst, fn, hexBuf, reason, sigSafe ? 1 : 0);

    if (!sigSafe || !proSafe) {
        return false;
    }

    Detour_Construct(&g_det_ui, DetourMode_x64);
    void* hookFn = (abiArgs == 0u) ? reinterpret_cast<void*>(&Hook_UiUpdate0) :
                   (abiArgs == 1u) ? reinterpret_cast<void*>(&Hook_UiUpdate1) :
                                     reinterpret_cast<void*>(&Hook_UiUpdate2);
    void* orig = Detour_DetourFunction(&g_det_ui, reinterpret_cast<uint64_t>(fn), hookFn);
    if (!orig) {
        LogLine("WARN", "Detour_DetourFunction failed on %s.%s.%s (%p)", ns, clsName, mthName, fn);
        return false;
    }
    if (abiArgs == 0u)      g_orig_ui0 = reinterpret_cast<UiUpdate0Fn>(orig);
    else if (abiArgs == 1u) g_orig_ui1 = reinterpret_cast<UiUpdate1Fn>(orig);
    else                    g_orig_ui2 = reinterpret_cast<UiUpdate2Fn>(orig);

    g_main_hook_ok = true;
    LogLine("BOOT", "Main UI thread hook INSTALLED on %s.%s.%s (pcnt=%u inst=%d fn=%p)",
            ns, clsName, mthName, pcnt, isInst, fn);
    return true;
}

bool TryInstallMainUiHook() {
    struct HookTarget { const char* ns; const char* cls; const char* mth; };
    static const HookTarget kTargets[] = {
        {"Sce.PlayStation.PUI",           "UISystem",     "BeginRender"},
        {"Sce.PlayStation.PUI",           "UISystem",     "EndRender"},
        {"Sce.PlayStation.PUI",           "Application",  "Update"},
        {"Sce.PlayStation.HighLevel.UI2", "UISystem",     "BeginRender"},
        {"Sce.PlayStation.HighLevel.UI2", "UISystem",     "EndRender"},
        {"Sce.Vsh.ShellUI.AppSystem",     "LayerManager", "Update"},
        {"Sce.Vsh.ShellUI.AppMain",       "AppMain",      "Update"},
        {"Sce.PlayStation.PUI",           "UISystem",     "Update"},
        {"Sce.PlayStation.HighLevel.UI2", "UISystem",     "Update"},
    };
    MonoImage* imgs[] = {g_pui_image, g_app_image, nullptr};

    for (const auto& t : kTargets) {
        for (int ii = 0; imgs[ii]; ++ii) {
            MonoClass* cls = g_mono.class_from_name(imgs[ii], t.ns, t.cls);
            if (!cls) continue;
            if (g_mono.class_get_methods && g_mono.method_get_name) {
                void* iter = nullptr;
                MonoMethod* m = nullptr;
                while ((m = g_mono.class_get_methods(cls, &iter)) != nullptr) {
                    const char* mn = g_mono.method_get_name(m);
                    if (mn && strcmp(mn, t.mth) == 0) {
                        if (TryHookMethod(m, t.ns, t.cls, t.mth)) return true;
                    }
                }
            } else {
                for (int argc = 0; argc <= 2; ++argc) {
                    MonoMethod* m = g_mono.class_get_method_from_name(cls, t.mth, argc);
                    if (m && TryHookMethod(m, t.ns, t.cls, t.mth)) return true;
                }
            }
        }
    }

    // Diagnostic dump if nothing matched cleanly
    if (g_mono.class_get_methods && g_mono.method_get_name) {
        MonoClass* uiCls = g_pui_image ? g_mono.class_from_name(g_pui_image, "Sce.PlayStation.PUI", "UISystem") : nullptr;
        if (uiCls) {
            void* iter = nullptr;
            MonoMethod* m = nullptr;
            while ((m = g_mono.class_get_methods(uiCls, &iter)) != nullptr) {
                LogLine("DIAG", "UISystem method: %s", g_mono.method_get_name(m));
            }
        }
    }
    LogLine("WARN", "No detour-safe main UI hook found; using safe WorkerMain UI fallback");
    return false;
}

// ─── Notification Detour & Queue Sync ────────────────────────────────────────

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
    if (!OpenOrInitNotifyQueue()) return;
    uint32_t idx = __atomic_load_n(&g_queue_map->write_idx, __ATOMIC_ACQUIRE);
    SmkdNotifySlot& s = g_queue_map->slots[idx % SMKD_QUEUE_CAP];
    CopyStr(s.title, sizeof(s.title), title ? title : "");
    CopyStr(s.body,  sizeof(s.body),  body ? body : "");
    CopyStr(s.badge, sizeof(s.badge), badge ? badge : "");
    s.flags = (title && title[0]) ? 1u : 0u;
    __atomic_store_n(&s.seq, idx + 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_queue_map->write_idx, idx + 1u, __ATOMIC_RELEASE);
    if (g_queue_fd >= 0) sceKernelFsync(g_queue_fd);
}

bool IsSystemJsonNotification(const char* msg) {
    if (!msg || !msg[0]) return true;
    const char* p = msg;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (*p == '\0') return true;
    if (*p == '{' || *p == '[') return true;
    if (strstr(p, "\"extraData\"") != nullptr) return true;
    if (strstr(p, "\"RequestShare\"") != nullptr) return true;
    return false;
}

typedef int32_t (*SendNotifFn)(int32_t device, OrbisNotificationRequest* req, size_t size, int32_t blocking);
Detour      g_det_notif{};
SendNotifFn g_orig_notif = nullptr;
bool        g_detour_ok  = false;

int32_t Hook_SendNotificationRequest(int32_t device, OrbisNotificationRequest* req, size_t size, int32_t blocking) {
    if (req && req->message[0] && !IsSystemJsonNotification(req->message)) {
        PushQueueSlot("", req->message, "");
        if (g_theme.notif_suppress && g_overlay_ready) return 0;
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
    if (!p || p[0] == 0xC3) {
        LogLine("WARN", "Skipping ShellUI notif detour (invalid stub)");
        return false;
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

// ─── Pad Control, Game Launch & Account Switcher ─────────────────────────────

typedef int32_t (*PadReadStateFn)(int32_t handle, OrbisPadData* data);
Detour         g_det_pad{};
PadReadStateFn g_orig_pad   = nullptr;
bool           g_pad_ok     = false;
uint32_t       g_prev_pad   = 0;

void LaunchCurrentCardGame() {
    if (g_cur_card < 0 || g_cur_card >= g_game_count) return;
    const char* tid = g_games[g_cur_card].title_id;
    if (!tid || !tid[0]) return;
    if (!g_lnc_launch && !g_sys_launch) {
        ResolveSystemAndUserApis();
    }
    if (g_lnc_init) g_lnc_init();

    int32_t uid = ActiveAccount().user_id;
    if (uid <= 0 && g_user_fg) g_user_fg(&uid);
    if (uid <= 0 && g_user_init) g_user_init(&uid);

    LncAppParam pm{};
    pm.size = sizeof(pm);
    pm.user_id = static_cast<uint32_t>(uid > 0 ? uid : 0x10000000);
    pm.app_opt = 0;
    pm.crash_report = 0;
    pm.LaunchAppCheck_flag = LaunchApp_SkipSystemUpdate;

    int32_t rc = -1;
    if (g_lnc_launch) {
        rc = g_lnc_launch(tid, nullptr, &pm);
        LogEvent("LAUNCH_GAME %s (%s) uid=0x%X lnc=0x%08X", tid, g_games[g_cur_card].title,
                 static_cast<unsigned>(pm.user_id), static_cast<unsigned>(rc));
    }
    if (rc < 0 && g_sys_launch) {
        rc = g_sys_launch(tid, nullptr, &pm);
        LogEvent("LAUNCH_GAME_SYS %s sys=0x%08X", tid, static_cast<unsigned>(rc));
    }
}

void CycleActiveAccount(int targetIdx = -1) {
    if (g_account_count <= 0) return;
    if (targetIdx >= 0 && targetIdx < g_account_count) {
        g_cur_account = targetIdx;
    } else {
        g_cur_account = (g_cur_account + 1) % g_account_count;
    }
    const ShellAccount& a = ActiveAccount();
    CopyStr(g_pending_toast_t, sizeof(g_pending_toast_t), "Signed in");
    snprintf(g_pending_toast_b, sizeof(g_pending_toast_b), "%s  |  %d G (P:%d G:%d S:%d B:%d)",
             a.username, a.gamerscore, a.plat, a.gold, a.silver, a.bronze);
    CopyStr(g_pending_toast_g, sizeof(g_pending_toast_g), GetStealthInfo(g_theme.stealth_server).short_tag);
    __atomic_store_n(&g_want_toast_show, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_want_layout_apply, 1u, __ATOMIC_RELEASE);
    LogEvent("SWITCH_ACCOUNT %s (%dG)", a.username, a.gamerscore);
}

int32_t Hook_PadReadState(int32_t handle, OrbisPadData* data) {
    int32_t rc = g_orig_pad ? g_orig_pad(handle, data) : 0;
    if (rc == 0 && data) {
        uint32_t b = data->buttons;
        uint32_t edge = b & ~g_prev_pad;
        g_prev_pad = b;

        const bool l1 = (b & ORBIS_PAD_BUTTON_L1) != 0;
        const bool r1 = (b & ORBIS_PAD_BUTTON_R1) != 0;
        const bool topFocused = (__atomic_load_n(&g_topmenu_focused, __ATOMIC_ACQUIRE) != 0);

        if (l1 && r1 && (edge & ORBIS_PAD_BUTTON_OPTIONS)) {
            g_guide_open = !g_guide_open;
            __atomic_store_n(&g_want_layout_apply, 1u, __ATOMIC_RELEASE);
            data->buttons &= ~ORBIS_PAD_BUTTON_OPTIONS;
        } else if (l1 && r1 && topFocused && g_topmenu_ready && (edge & ORBIS_PAD_BUTTON_SQUARE)) {
            g_stock_ps4_view = !g_stock_ps4_view;
            __atomic_store_n(&g_want_layout_apply, 1u, __ATOMIC_RELEASE);
            data->buttons &= ~ORBIS_PAD_BUTTON_SQUARE;
        } else if (l1 && !r1 && topFocused && g_topmenu_ready &&
                   g_theme.x360_style != SMKD_X360_OVERLAY_ONLY && !g_stock_ps4_view) {
            const int maxCards = (g_cur_channel == 2) ? (g_account_count > 0 ? g_account_count : 1) :
                                 (g_cur_channel == 3) ? 5 :
                                 (g_game_count > 0 ? g_game_count : 1);
            bool navChanged = false;
            if (edge & ORBIS_PAD_BUTTON_RIGHT) { g_cur_card = (g_cur_card + 1) % maxCards; navChanged = true; }
            if (edge & ORBIS_PAD_BUTTON_LEFT)  { g_cur_card = (g_cur_card - 1 + maxCards) % maxCards; navChanged = true; }
            if (edge & ORBIS_PAD_BUTTON_DOWN)  { g_cur_channel = (g_cur_channel + 1) % kNumChannels; g_cur_card = 0; navChanged = true; }
            if (edge & ORBIS_PAD_BUTTON_UP)    { g_cur_channel = (g_cur_channel - 1 + kNumChannels) % kNumChannels; g_cur_card = 0; navChanged = true; }
            if (navChanged) {
                __atomic_store_n(&g_want_nav_refresh, 1u, __ATOMIC_RELEASE);
            }
            if (edge & ORBIS_PAD_BUTTON_TRIANGLE) {
                __atomic_store_n(&g_want_switch_acct, 1u, __ATOMIC_RELEASE);
            }
            if (edge & ORBIS_PAD_BUTTON_CROSS) {
                if (g_cur_channel == 2) {
                    __atomic_store_n(&g_want_switch_acct, static_cast<uint32_t>(g_cur_card + 100), __ATOMIC_RELEASE);
                } else if (g_cur_channel == 0 || g_cur_channel == 1) {
                    __atomic_store_n(&g_want_launch_card, 1u, __ATOMIC_RELEASE);
                }
            }
            data->buttons &= ~(ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT |
                               ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN |
                               ORBIS_PAD_BUTTON_CROSS | ORBIS_PAD_BUTTON_TRIANGLE);
        }
    }
    return rc;
}

void SafeInstallPadHook() {
    ResolveSystemAndUserApis();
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
    if (!p || p[0] == 0xC3) {
        LogLine("WARN", "Skipping Pad detour (invalid stub)");
        return;
    }
    Detour_Construct(&g_det_pad, DetourMode_x64);
    g_orig_pad = reinterpret_cast<PadReadStateFn>(
        Detour_DetourFunction(&g_det_pad, reinterpret_cast<uint64_t>(fn),
                              reinterpret_cast<void*>(&Hook_PadReadState))
    );
    g_pad_ok = (g_orig_pad != nullptr);
    LogLine("BOOT", "ShellUI Pad detour %s (lnc=%p sys=%p)", g_pad_ok ? "INSTALLED" : "FAILED",
            reinterpret_cast<void*>(g_lnc_launch), reinterpret_cast<void*>(g_sys_launch));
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

// ─── Queue Sync Helper (handles cross-process mmap + write()) ────────────────

void PollNotifyQueue() {
    if (!g_queue_map || !g_widgets_ready) return;

    // Read queue file directly so non-mmap write() from PushCustomNotification is always seen immediately
    SmkdNotifyQueue diskQ{};
    bool readDisk = false;
    uint32_t widx = __atomic_load_n(&g_queue_map->write_idx, __ATOMIC_ACQUIRE);
    int fd = sceKernelOpen(SMKD_THEME_QUEUE_PATH, kOrbisRdOnly, 0);
    if (fd >= 0) {
        int64_t r = sceKernelRead(fd, &diskQ, sizeof(diskQ));
        sceKernelClose(fd);
        if (r == static_cast<int64_t>(sizeof(diskQ)) &&
            diskQ.magic == SMKD_QUEUE_MAGIC && diskQ.version == SMKD_QUEUE_VERSION) {
            widx = diskQ.write_idx;
            readDisk = true;
        }
    }

    if (widx != g_last_write_idx) {
        if (widx - g_last_write_idx > SMKD_QUEUE_CAP) g_last_write_idx = widx - 1u;
        const SmkdNotifySlot& s = readDisk ? diskQ.slots[g_last_write_idx % SMKD_QUEUE_CAP]
                                           : g_queue_map->slots[g_last_write_idx % SMKD_QUEUE_CAP];
        uint32_t seq = readDisk ? s.seq : __atomic_load_n(&s.seq, __ATOMIC_ACQUIRE);
        if (seq != 0 && !IsSystemJsonNotification(s.body)) {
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

// ─── Main Worker Thread (PURE C I/O ONLY once Main UI Hook is installed!) ─────

volatile bool g_running = true;

void* WorkerMain(void* arg) {
    (void)arg;
    InstallCrashHandlers();
    struct proc_info pi{};
    if (sys_sdk_proc_info(&pi) == 0) g_pid = pi.pid;
    if (!AcquireShellLock()) return nullptr;

    OpenBootLog();
    LogLine("BOOT", "SmackdThemeShell v3 started in pid=%d", g_pid);

    sceKernelUsleep(700000);
    LoadThemeConfig(g_theme);
    g_pending_theme = g_theme;
    LoadGamesIndex();
    OpenOrInitNotifyQueue();
    SafeInstallPadHook(); // Also resolves UserService & LncUtil before LoadAccountsAndSyncUser
    LoadAccountsAndSyncUser();

    bool monoOk = ResolveMonoApi();
    if (monoOk) {
        g_domain = g_mono.get_root_domain();
        if (g_domain && g_mono.thread_attach(g_domain)) {
            if (CachePuiClassesAndProps()) {
                FindSceneRoots();
                TryInstallMainUiHook();
            }
        }
    }

    SafeInstallNotifDetour();
    WriteAliveStatus(monoOk, g_widgets_ready);

    uint32_t lastRev = g_theme.revision;
    uint32_t tick = 0;

    while (g_running) {
        SET_TRACE("S7:poll_loop", "pure_c_io");

        bool forceReload = false;
        if (g_lock_map && __atomic_exchange_n(&g_lock_map->want_reload, 0u, __ATOMIC_ACQ_REL) != 0u) {
            forceReload = true;
        }

        // 1. Hot-reload theme.cfg + games_index.txt + accounts_index.txt (pure POSIX I/O)
        if (forceReload || (tick % 8u) == 0u) {
            ShellTheme candidate = g_pending_theme;
            if (LoadThemeConfig(candidate) && (forceReload || candidate.revision != lastRev)) {
                lastRev = candidate.revision;
                g_pending_theme = candidate;
                LoadGamesIndex();
                LoadAccountsAndSyncUser();
                __atomic_store_n(&g_want_layout_apply, 1u, __ATOMIC_RELEASE);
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
                __atomic_store_n(&g_want_layout_apply, 1u, __ATOMIC_RELEASE);
            }
        }

        // 3. Shared notification queue (both mmap + file read)
        if ((tick % 2u) == 0u) {
            PollNotifyQueue();
        }

        // 4. Fallback if no main UI hook was installed
        if (!g_main_hook_ok) {
            if ((!g_sys_root || !g_topmenu_root_w) && (tick % 30u) == 1u) {
                FindSceneRoots();
            }
            if ((tick % 4u) == 1u) {
                UpdateTopMenuFocusState();
            }
            if (g_sys_root && !g_overlay_ready && BuildOverlayWidgetsUiThread(g_sys_root)) {
                ApplyLayoutToWidgetsUiThread();
                ShowToastUiThread(g_theme.notif_prefix, "Xbox 360 & NiNJA Shell Active", g_theme.notif_badge);
            }
            if (g_topmenu_root_w && !g_topmenu_ready && BuildTopMenuWidgetsUiThread(g_topmenu_root_w)) {
                ApplyLayoutToWidgetsUiThread();
            }
            if (__atomic_exchange_n(&g_want_layout_apply, 0u, __ATOMIC_ACQ_REL) != 0u) {
                g_theme = g_pending_theme;
                g_cur_notif_img_srv = -1;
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

        // 4. Game Launch & Account Switcher actions from Pad hook
        uint32_t sw = __atomic_exchange_n(&g_want_switch_acct, 0u, __ATOMIC_ACQ_REL);
        if (sw != 0u) {
            CycleActiveAccount((sw >= 100u) ? static_cast<int>(sw - 100u) : -1);
        }
        if (__atomic_exchange_n(&g_want_launch_card, 0u, __ATOMIC_ACQ_REL) != 0u) {
            LaunchCurrentCardGame();
        }

        // 5. Pure POSIX heartbeat every 1.5s
        if ((tick % 45u) == 0u) {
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
