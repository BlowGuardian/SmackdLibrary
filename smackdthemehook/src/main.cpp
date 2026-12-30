// smackdthemehook/src/main.cpp
// C++17 / GoldHEN [default] plugin: auto-loads SmackdThemeShell into SceShellUI & forwards game notifications / PS4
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
#include <orbis/libkernel.h>

#include "theme_ipc.hpp"

#define attr_public __attribute__((visibility("default")))

extern "C" {
attr_public const char* g_pluginName = "Smackd Theme Hook";
attr_public const char* g_pluginDesc = "Forwards in-game notifications & Guide toggle to SmackdThemeShell";
attr_public const char* g_pluginAuth = "Smackd";
attr_public uint32_t g_pluginVersion = 0x00000100;
}

namespace {

constexpr int kOrbisRdOnly = 0x0000;
constexpr int kOrbisWrOnly = 0x0001;
constexpr int kOrbisRdWr   = 0x0002;
constexpr int kOrbisAppend = 0x0008;
constexpr int kOrbisCreat  = 0x0200;
constexpr int kOrbisTrunc  = 0x0400;
constexpr int kProtRead    = 0x01;
constexpr int kProtWrite   = 0x02;
constexpr int kMapShared   = 0x0001;

volatile const char* g_stage  = "init";
volatile const char* g_action = "none";
volatile int         g_in_crash = 0;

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

void CrashSignalHandler(int sig, void* info, void* uctx) {
    (void)info;
    (void)uctx;
    if (__atomic_exchange_n(&g_in_crash, 1, __ATOMIC_ACQ_REL) == 0) {
        int fd = sceKernelOpen(SMKD_HOOK_CRASH_LOG, kOrbisWrOnly | kOrbisCreat | kOrbisAppend, 0666);
        if (fd >= 0) {
            char buf[512];
            int p = 0;
            auto app = [&](const char* s) {
                if (!s) s = "(null)";
                while (*s && p < static_cast<int>(sizeof(buf)) - 2) buf[p++] = *s++;
            };
            app("=== SmackdThemeHook CRASH ===\nstage=");
            app(const_cast<const char*>(g_stage));
            app(" action=");
            app(const_cast<const char*>(g_action));
            app("\n=============================\n");
            sceKernelWrite(fd, buf, static_cast<size_t>(p));
            sceKernelClose(fd);
        }
    }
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
    sa.sa_flags = 0x0044; // SA_SIGINFO | SA_RESETHAND
    g_fn_sigaction(11, &sa, nullptr); // SIGSEGV
    g_fn_sigaction(10, &sa, nullptr); // SIGBUS
    g_fn_sigaction(4,  &sa, nullptr); // SIGILL
    g_fn_sigaction(6,  &sa, nullptr); // SIGABRT
}

void LogLine(const char* fmt, ...) {
    sceKernelMkdir(SMKD_THEME_DIR, 0777);
    sceKernelMkdir(SMKD_THEME_LOGS_DIR, 0777);
    int fd = sceKernelOpen(SMKD_HOOK_LOG, kOrbisWrOnly | kOrbisCreat | kOrbisAppend, 0666);
    if (fd < 0) return;
    char buf[512];
    uint64_t sec = sceKernelGetProcessTime() / 1000000ull;
    int n = snprintf(buf, sizeof(buf), "[%4llu] ", static_cast<unsigned long long>(sec));
    if (n < 0) n = 0;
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

// IPC queue
SmkdNotifyQueue* g_queue_map = nullptr;
int              g_queue_fd  = -1;
int              g_suppress_stock = 1;

bool EnsureQueue() {
    if (g_queue_map) return true;
    int fd = sceKernelOpen(SMKD_THEME_QUEUE_PATH, kOrbisRdWr | kOrbisCreat, 0666);
    if (fd < 0) return false;
    int64_t sz = sceKernelLseek(fd, 0, 2);
    if (sz < static_cast<int64_t>(sizeof(SmkdNotifyQueue))) {
        SmkdNotifyQueue blank{};
        blank.magic = SMKD_QUEUE_MAGIC;
        blank.version = SMKD_QUEUE_VERSION;
        sceKernelLseek(fd, 0, 0);
        sceKernelWrite(fd, &blank, sizeof(blank));
    }
    void* addr = nullptr;
    int rc = sceKernelMmap(nullptr, sizeof(SmkdNotifyQueue), kProtRead | kProtWrite, kMapShared, fd, 0, &addr);
    if (rc < 0 || !addr || addr == reinterpret_cast<void*>(-1)) {
        sceKernelClose(fd);
        return false;
    }
    g_queue_fd = fd;
    g_queue_map = static_cast<SmkdNotifyQueue*>(addr);
    if (g_queue_map->magic != SMKD_QUEUE_MAGIC) {
        memset(g_queue_map, 0, sizeof(SmkdNotifyQueue));
        g_queue_map->magic = SMKD_QUEUE_MAGIC;
        g_queue_map->version = SMKD_QUEUE_VERSION;
    }
    return true;
}

void ReadSuppressSetting() {
    int fd = sceKernelOpen(SMKD_THEME_CFG_PATH, kOrbisRdOnly, 0);
    if (fd < 0) return;
    char buf[2048];
    int64_t n = sceKernelRead(fd, buf, sizeof(buf) - 1);
    sceKernelClose(fd);
    if (n <= 0) return;
    buf[n] = '\0';
    const char* p = strstr(buf, "notif_suppress=");
    if (p) {
        const char* v = p + 15;
        g_suppress_stock = (*v != '0') ? 1 : 0;
    }
}

bool IsShellAliveRecent() {
    OrbisKernelStat st{};
    if (sceKernelStat(SMKD_THEME_ALIVE_PATH, &st) != 0) return false;
    OrbisKernelTimeval tv{};
    if (sceKernelGettimeofday(&tv) != 0) return false;
    if (tv.tv_sec > 0 && st.st_mtim.tv_sec > 0 && (tv.tv_sec - st.st_mtim.tv_sec) <= 6) {
        return true;
    }
    return false;
}

void EnsureShellLoaded() {
    g_stage = "ensure_shell";
    g_action = "check_alive";
    if (IsShellAliveRecent()) {
        LogLine("SmackdThemeShell already active in SceShellUI");
        return;
    }
    OrbisKernelStat st{};
    if (sceKernelStat(SMKD_SHELL_PRX_PATH, &st) != 0) {
        LogLine("SmackdThemeShell.prx missing at %s", SMKD_SHELL_PRX_PATH);
        return;
    }
    sceKernelChmod(SMKD_SHELL_PRX_PATH, 0777);
    g_action = "sys_sdk_proc_prx_load";
    int rc = sys_sdk_proc_prx_load(const_cast<char*>("SceShellUI"), const_cast<char*>(SMKD_SHELL_PRX_PATH));
    LogLine("sys_sdk_proc_prx_load(SceShellUI) -> 0x%08X", static_cast<unsigned>(rc));
}

void* UnwrapDetourTarget(void* fn, const char* sym) {
    if (!fn) return nullptr;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(fn);
    if (p[0] == 0xE9) {
        int32_t rel = 0;
        memcpy(&rel, p + 1, sizeof(rel));
        fn = const_cast<uint8_t*>(p + 5 + rel);
        p = reinterpret_cast<const uint8_t*>(fn);
    }
    if (p[0] == 0xC3) {
        LogLine("Refusing detour %s: immediate ret stub", sym);
        return nullptr;
    }
    return fn;
}

typedef int32_t (*SendNotifFn)(int32_t, OrbisNotificationRequest*, size_t, int32_t);
typedef int32_t (*PadReadStateFn)(int32_t, OrbisPadData*);

Detour         g_det_notif{};
Detour         g_det_pad{};
SendNotifFn    g_orig_notif = nullptr;
PadReadStateFn g_orig_pad   = nullptr;
bool           g_notif_hooked = false;
bool           g_pad_hooked   = false;
bool           g_combo_held   = false;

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

int32_t Hook_SendNotificationRequest(int32_t device, OrbisNotificationRequest* req, size_t size, int32_t blocking) {
    if (req && req->message[0] && !IsSystemJsonNotification(req->message) && EnsureQueue()) {
        uint32_t idx = __atomic_load_n(&g_queue_map->write_idx, __ATOMIC_ACQUIRE);
        SmkdNotifySlot& s = g_queue_map->slots[idx % SMKD_QUEUE_CAP];
        s.title[0] = '\0';
        s.badge[0] = '\0';
        strncpy(s.body, req->message, sizeof(s.body) - 1);
        s.body[sizeof(s.body) - 1] = '\0';
        s.flags = 0;
        __atomic_store_n(&s.seq, idx + 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&g_queue_map->write_idx, idx + 1u, __ATOMIC_RELEASE);
        if (g_queue_fd >= 0) sceKernelFsync(g_queue_fd);

        ReadSuppressSetting();
        if (g_suppress_stock && IsShellAliveRecent()) {
            return 0;
        }
    }
    if (g_orig_notif) return g_orig_notif(device, req, size, blocking);
    return 0;
}

int32_t Hook_PadReadState(int32_t handle, OrbisPadData* data) {
    int32_t rc = g_orig_pad ? g_orig_pad(handle, data) : -1;
    if (rc == 0 && data) {
        constexpr uint32_t kCombo = ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1 | ORBIS_PAD_BUTTON_OPTIONS;
        bool down = (data->buttons & kCombo) == kCombo;
        if (down && !g_combo_held) {
            g_combo_held = true;
            int fd = sceKernelOpen(SMKD_THEME_TOGGLE_PATH, kOrbisWrOnly | kOrbisCreat | kOrbisTrunc, 0666);
            if (fd >= 0) sceKernelClose(fd);
        } else if (!down) {
            g_combo_held = false;
        }
    }
    return rc;
}

void* Worker(void* arg) {
    (void)arg;
    InstallCrashHandlers();

    // Avoid interfering with SmackdThemeShell inside SceShellUI or studio pad input
    bool isShellUi = false;
    bool isSmkdApp = false;
    struct proc_info pi{};
    if (sys_sdk_proc_info(&pi) == 0) {
        LogLine("Hook attached to pid=%d title=%s name=%s", pi.pid, pi.titleid, pi.name);
        isShellUi = (strcmp(pi.name, "SceShellUI") == 0);
        isSmkdApp = (strcmp(pi.titleid, "SMKD00004") == 0 || strcmp(pi.titleid, "SMKD00005") == 0);
    }

    ReadSuppressSetting();
    EnsureQueue();
    EnsureShellLoaded();

    if (isShellUi) {
        LogLine("Inside SceShellUI; delegating notif/pad hooks to SmackdThemeShell");
        return nullptr;
    }

    g_stage = "detour_notif";
    void* nTarget = UnwrapDetourTarget(reinterpret_cast<void*>(&sceKernelSendNotificationRequest), "sceKernelSendNotificationRequest");
    if (nTarget) {
        Detour_Construct(&g_det_notif, DetourMode_x64);
        g_orig_notif = reinterpret_cast<SendNotifFn>(
            Detour_DetourFunction(&g_det_notif, reinterpret_cast<uint64_t>(nTarget),
                                  reinterpret_cast<void*>(&Hook_SendNotificationRequest))
        );
        g_notif_hooked = (g_orig_notif != nullptr);
        LogLine("sceKernelSendNotificationRequest hook: %s", g_notif_hooked ? "OK" : "FAIL");
    }

    if (isSmkdApp) {
        LogLine("Inside Smackd homebrew (%s); skipping pad hook", pi.titleid);
        return nullptr;
    }

    g_stage = "detour_pad";
    void* pTarget = UnwrapDetourTarget(reinterpret_cast<void*>(&scePadReadState), "scePadReadState");
    if (pTarget) {
        Detour_Construct(&g_det_pad, DetourMode_x64);
        g_orig_pad = reinterpret_cast<PadReadStateFn>(
            Detour_DetourFunction(&g_det_pad, reinterpret_cast<uint64_t>(pTarget),
                                  reinterpret_cast<void*>(&Hook_PadReadState))
        );
        g_pad_hooked = (g_orig_pad != nullptr);
        LogLine("scePadReadState hook: %s", g_pad_hooked ? "OK" : "FAIL");
    }

    return nullptr;
}

} // namespace

extern "C" {

int module_start(size_t argc, const void* argp) {
    (void)argc;
    (void)argp;
    OrbisPthread thr;
    if (scePthreadCreate(&thr, nullptr, Worker, nullptr, "smkd_theme_hook") == 0) {
        scePthreadDetach(thr);
    }
    return 0;
}

int module_stop(size_t argc, const void* argp) {
    (void)argc;
    (void)argp;
    if (g_notif_hooked) { Detour_Destroy(&g_det_notif); g_notif_hooked = false; }
    if (g_pad_hooked)   { Detour_Destroy(&g_det_pad);   g_pad_hooked = false; }
    if (g_queue_map) {
        sceKernelMunmap(g_queue_map, sizeof(SmkdNotifyQueue));
        g_queue_map = nullptr;
    }
    if (g_queue_fd >= 0) {
        sceKernelClose(g_queue_fd);
        g_queue_fd = -1;
    }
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
