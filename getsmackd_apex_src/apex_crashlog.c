// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_crashlog.c
// C11 / apex_crashlog.c / PS4 Orbis PRX / #GetSmackd Apex Legends

#include "apex_crashlog.h"
#include "apex_state.h"
#include <Common.h>
#include <orbis/libkernel.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define APEX_BOOT_LOG_PATH      APEX_DATA_DIR "/boot.log"
#define APEX_BOOT_PREV_PATH     APEX_DATA_DIR "/boot_prev.log"
#define APEX_CRASH_LOG_PATH     APEX_DATA_DIR "/crash.log"
#define APEX_CRUMB_CAP          16
#define APEX_CRUMB_LEN          256

#define ORBIS_O_RDONLY          0x0000
#define ORBIS_O_WRONLY          0x0001
#define ORBIS_O_CREAT           0x0200
#define ORBIS_O_TRUNC           0x0400
#define ORBIS_O_APPEND          0x0008

// FreeBSD / Orbis x86_64 signal constants (verified dynamically via dlsym sigaction)
#define ORBIS_SIGILL            4
#define ORBIS_SIGABRT           6
#define ORBIS_SIGFPE            8
#define ORBIS_SIGBUS            10
#define ORBIS_SIGSEGV           11
#define ORBIS_SIGSYS            12
#define ORBIS_SA_RESETHAND      0x0004
#define ORBIS_SA_SIGINFO        0x0040
#define ORBIS_SIG_DFL           ((void (*)(int))0)

typedef struct OrbisSigset {
    uint32_t bits[4];
} OrbisSigset;

typedef struct OrbisSigaction {
    union {
        void (*sa_handler)(int);
        void (*sa_sigaction)(int, void*, void*);
    } handler;
    int         sa_flags;
    OrbisSigset sa_mask;
} OrbisSigaction;

typedef int (*fn_sigaction_t)(int sig, const OrbisSigaction* act, OrbisSigaction* oact);
typedef int (*fn_raise_t)(int sig);
typedef int64_t (*fn_kread_t)(int fd, void* buf, size_t nbytes);
typedef int32_t (*fn_mod_list_t)(OrbisKernelModule* list, size_t max_num, size_t* actual_num);
typedef int32_t (*fn_mod_info_t)(OrbisKernelModule handle, OrbisKernelModuleInfo* info);
typedef int32_t (*fn_vq_t)(const void* addr, int32_t cmd, ApexVirtualQueryInfo* info, size_t len);

typedef struct SavedSig {
    int            sig;
    const char*    name;
    OrbisSigaction prev;
    int            installed;
} SavedSig;

static SavedSig g_sigs[] = {
    { ORBIS_SIGILL,  "SIGILL",  {{0}, 0, {{0}}}, 0 },
    { ORBIS_SIGABRT, "SIGABRT", {{0}, 0, {{0}}}, 0 },
    { ORBIS_SIGFPE,  "SIGFPE",  {{0}, 0, {{0}}}, 0 },
    { ORBIS_SIGBUS,  "SIGBUS",  {{0}, 0, {{0}}}, 0 },
    { ORBIS_SIGSEGV, "SIGSEGV", {{0}, 0, {{0}}}, 0 },
    { ORBIS_SIGSYS,  "SIGSYS",  {{0}, 0, {{0}}}, 0 },
};

static char          g_crumbs[APEX_CRUMB_CAP][APEX_CRUMB_LEN];
static uint32_t      g_crumb_write = 0;
static uint64_t      g_t0_us       = 0;
static uintptr_t     g_target_base = 0;
static char          g_target_tid[16] = "unknown";
static volatile int  g_in_crash    = 0;
static fn_sigaction_t p_sigaction  = NULL;
static fn_raise_t     p_raise      = NULL;
static fn_kread_t     p_kread      = NULL;
static fn_mod_list_t  p_mod_list   = NULL;
static fn_mod_info_t  p_mod_info   = NULL;
static fn_vq_t        p_vq         = NULL;

static void raw_append(const char* path, const char* buf, size_t len) {
    sceKernelMkdir(GOLDHEN_PATH, 0777);
    sceKernelMkdir(APEX_DATA_DIR, 0777);
    int fd = sceKernelOpen(path, ORBIS_O_WRONLY | ORBIS_O_CREAT | ORBIS_O_APPEND, 0666);
    if (fd < 0) return;
    if (buf && len > 0) {
        sceKernelWrite(fd, buf, len);
    }
    sceKernelClose(fd);
}

static void raw_append_str(const char* path, const char* s) {
    if (!s || !s[0]) return;
    raw_append(path, s, strlen(s));
}

static int safe_read_u64(uint64_t addr, uint64_t* out) {
    if (!out || addr < 0x10000ULL || addr >= 0x7FFFFFFF0000ULL) return 0;
    if (p_vq) {
        ApexVirtualQueryInfo info;
        memset(&info, 0, sizeof(info));
        if (p_vq((const void*)(uintptr_t)addr, 0, &info, sizeof(info)) != 0) return 0;
        if ((info.protection & 1) == 0) return 0;
        if (addr < info.start || addr + 8ULL > info.end) return 0;
    }
    *out = *(const volatile uint64_t*)(uintptr_t)addr;
    return 1;
}

static uint64_t u64_at_off(const void* base, size_t off) {
    uint64_t v = 0;
    if (base) memcpy(&v, (const uint8_t*)base + off, sizeof(v));
    return v;
}

static uint32_t u32_at_off(const void* base, size_t off) {
    uint32_t v = 0;
    if (base) memcpy(&v, (const uint8_t*)base + off, sizeof(v));
    return v;
}

static const char* sig_label(int sig) {
    for (size_t i = 0; i < sizeof(g_sigs) / sizeof(g_sigs[0]); ++i) {
        if (g_sigs[i].sig == sig) return g_sigs[i].name;
    }
    return "UNKNOWN";
}

static void dump_modules_for_rip(const char* path, uint64_t rip, uint64_t si_addr) {
    if (!p_mod_list || !p_mod_info) {
        raw_append_str(path, "  modules: dlsym unavailable\n");
        return;
    }
    OrbisKernelModule mods[256];
    size_t count = 0;
    if (p_mod_list(mods, 256, &count) != 0) {
        raw_append_str(path, "  modules: sceKernelGetModuleList failed\n");
        return;
    }
    char line[256];
    snprintf(line, sizeof(line), "  modules_total=%u\n", (unsigned)count);
    raw_append_str(path, line);
    for (size_t i = 0; i < count; ++i) {
        OrbisKernelModuleInfo mi;
        memset(&mi, 0, sizeof(mi));
        mi.size = sizeof(mi);
        if (p_mod_info(mods[i], &mi) != 0) continue;
        int matched = 0;
        for (uint32_t s = 0; s < mi.segmentCount && s < 4; ++s) {
            uintptr_t seg_start = (uintptr_t)mi.segmentInfo[s].address;
            uint32_t  seg_size  = mi.segmentInfo[s].size;
            if ((rip >= (uint64_t)seg_start && rip < (uint64_t)seg_start + (uint64_t)seg_size) ||
                (si_addr >= (uint64_t)seg_start && si_addr < (uint64_t)seg_start + (uint64_t)seg_size)) {
                snprintf(line, sizeof(line), "  MATCH[%zu]: %s seg[%u] base=0x%llX size=0x%X off_rip=+0x%llX off_si=+0x%llX\n",
                         i, mi.name, (unsigned)s, (unsigned long long)seg_start, (unsigned)seg_size,
                         (unsigned long long)(rip - (uint64_t)seg_start),
                         (unsigned long long)(si_addr - (uint64_t)seg_start));
                raw_append_str(path, line);
                matched = 1;
            }
        }
        if (!matched) {
            uintptr_t seg0 = mi.segmentCount > 0 ? (uintptr_t)mi.segmentInfo[0].address : 0;
            uint32_t  sz0  = mi.segmentCount > 0 ? mi.segmentInfo[0].size : 0;
            snprintf(line, sizeof(line), "  mod[%zu]: %-28s base=0x%llX size=0x%X\n",
                     i, mi.name, (unsigned long long)seg0, (unsigned)sz0);
            raw_append_str(path, line);
        }
    }
}

static void crash_signal_handler(int sig, void* info, void* uctx) {
    if (g_in_crash) {
        return;
    }
    g_in_crash = 1;

    uint64_t now_ms = (g_t0_us > 0) ? ((sceKernelGetProcessTime() - g_t0_us) / 1000ULL) : 0ULL;
    uint32_t si_code = info ? u32_at_off(info, 8) : 0;
    uint64_t si_addr = info ? u64_at_off(info, 24) : 0;

    // FreeBSD amd64 ucontext_t: uc_mcontext starts at +0x10
    uint64_t mc_rdi = 0, mc_rsi = 0, mc_rdx = 0, mc_rcx = 0, mc_rax = 0, mc_rbx = 0;
    uint64_t mc_rbp = 0, mc_r8 = 0, mc_r9 = 0, mc_r12 = 0, mc_r13 = 0, mc_r14 = 0, mc_r15 = 0;
    uint64_t mc_addr = 0, mc_rip = 0, mc_rsp = 0, mc_rflags = 0;
    if (uctx) {
        const uint8_t* mc = (const uint8_t*)uctx + 0x10;
        mc_rdi    = u64_at_off(mc, 0x08);
        mc_rsi    = u64_at_off(mc, 0x10);
        mc_rdx    = u64_at_off(mc, 0x18);
        mc_rcx    = u64_at_off(mc, 0x20);
        mc_r8     = u64_at_off(mc, 0x28);
        mc_r9     = u64_at_off(mc, 0x30);
        mc_rax    = u64_at_off(mc, 0x38);
        mc_rbx    = u64_at_off(mc, 0x40);
        mc_rbp    = u64_at_off(mc, 0x48);
        mc_r12    = u64_at_off(mc, 0x60);
        mc_r13    = u64_at_off(mc, 0x68);
        mc_r14    = u64_at_off(mc, 0x70);
        mc_r15    = u64_at_off(mc, 0x78);
        mc_addr   = u64_at_off(mc, 0x88);
        mc_rip    = u64_at_off(mc, 0xA0);
        mc_rflags = u64_at_off(mc, 0xB0);
        mc_rsp    = u64_at_off(mc, 0xB8);
    }

    char buf[512];
    snprintf(buf, sizeof(buf),
             "\n==== CRASH %s (%s sig=%d code=0x%X t=%llums) ====\n"
             "  title=%s eboot_base=0x%llX si_addr=0x%llX mc_addr=0x%llX\n"
             "  RIP=0x%llX RSP=0x%llX RBP=0x%llX RFLAGS=0x%llX\n"
             "  RAX=0x%llX RBX=0x%llX RCX=0x%llX RDX=0x%llX\n"
             "  RDI=0x%llX RSI=0x%llX R8=0x%llX  R9=0x%llX\n"
             "  R12=0x%llX R13=0x%llX R14=0x%llX R15=0x%llX\n",
             APEX_VERSION_STR, sig_label(sig), sig, (unsigned)si_code, (unsigned long long)now_ms,
             g_target_tid, (unsigned long long)g_target_base,
             (unsigned long long)si_addr, (unsigned long long)mc_addr,
             (unsigned long long)mc_rip, (unsigned long long)mc_rsp,
             (unsigned long long)mc_rbp, (unsigned long long)mc_rflags,
             (unsigned long long)mc_rax, (unsigned long long)mc_rbx,
             (unsigned long long)mc_rcx, (unsigned long long)mc_rdx,
             (unsigned long long)mc_rdi, (unsigned long long)mc_rsi,
             (unsigned long long)mc_r8,  (unsigned long long)mc_r9,
             (unsigned long long)mc_r12, (unsigned long long)mc_r13,
             (unsigned long long)mc_r14, (unsigned long long)mc_r15);
    raw_append_str(APEX_CRASH_LOG_PATH, buf);
    raw_append_str(APEX_BOOT_LOG_PATH, buf);

    if (g_target_base != 0 && mc_rip >= (uint64_t)g_target_base) {
        snprintf(buf, sizeof(buf), "  eboot_rel_rip=+0x%llX\n",
                 (unsigned long long)(mc_rip - (uint64_t)g_target_base));
        raw_append_str(APEX_CRASH_LOG_PATH, buf);
    }

    if (info) {
        raw_append_str(APEX_CRASH_LOG_PATH, "  siginfo_qwords:\n");
        for (size_t off = 0; off < 64; off += 16) {
            snprintf(buf, sizeof(buf), "    +0x%02zX: %016llX %016llX\n",
                     off, (unsigned long long)u64_at_off(info, off),
                     (unsigned long long)u64_at_off(info, off + 8));
            raw_append_str(APEX_CRASH_LOG_PATH, buf);
        }
    }

    if (uctx) {
        raw_append_str(APEX_CRASH_LOG_PATH, "  uctx_qwords:\n");
        for (size_t off = 0; off < 0x160; off += 16) {
            snprintf(buf, sizeof(buf), "    +0x%03zX: %016llX %016llX\n",
                     off, (unsigned long long)u64_at_off(uctx, off),
                     (unsigned long long)u64_at_off(uctx, off + 8));
            raw_append_str(APEX_CRASH_LOG_PATH, buf);
        }
    }

    dump_modules_for_rip(APEX_CRASH_LOG_PATH, mc_rip, si_addr);

    // Safe frame pointer unwind (only when sceKernelVirtualQuery resolved)
    if (p_vq && mc_rbp != 0) {
        raw_append_str(APEX_CRASH_LOG_PATH, "  backtrace:\n");
        uint64_t fp = mc_rbp;
        for (int depth = 0; depth < 12; ++depth) {
            uint64_t next_fp = 0, ret_ip = 0;
            if (!safe_read_u64(fp, &next_fp) || !safe_read_u64(fp + 8ULL, &ret_ip)) break;
            snprintf(buf, sizeof(buf), "    [%d] ret=0x%llX fp=0x%llX\n",
                     depth, (unsigned long long)ret_ip, (unsigned long long)next_fp);
            raw_append_str(APEX_CRASH_LOG_PATH, buf);
            if (next_fp <= fp || next_fp - fp > 0x100000ULL) break;
            fp = next_fp;
        }
    }

    raw_append_str(APEX_CRASH_LOG_PATH, "  breadcrumbs:\n");
    uint32_t total = g_crumb_write;
    uint32_t start = (total > APEX_CRUMB_CAP) ? (total - APEX_CRUMB_CAP) : 0;
    for (uint32_t i = start; i < total; ++i) {
        const char* item = g_crumbs[i % APEX_CRUMB_CAP];
        if (item[0]) {
            raw_append_str(APEX_CRASH_LOG_PATH, "    ");
            raw_append_str(APEX_CRASH_LOG_PATH, item);
        }
    }
    raw_append_str(APEX_CRASH_LOG_PATH, "==== END CRASH ====\n");

    // Re-raise with default action
    OrbisSigaction dfl;
    memset(&dfl, 0, sizeof(dfl));
    dfl.handler.sa_handler = ORBIS_SIG_DFL;
    if (p_sigaction) p_sigaction(sig, &dfl, NULL);
    if (p_raise) p_raise(sig);
}

void apex_crashlog_reset(void) {
    sceKernelMkdir(GOLDHEN_PATH, 0777);
    sceKernelMkdir(APEX_DATA_DIR, 0777);
    g_t0_us = sceKernelGetProcessTime();
    g_crumb_write = 0;
    memset(g_crumbs, 0, sizeof(g_crumbs));

    // Preserve up to 4KB of prior boot.log in boot_prev.log for post-crash inspection
    if (!p_kread) {
        int32_t kmod = sceKernelLoadStartModule("libkernel.sprx", 0, NULL, 0, NULL, NULL);
        if (kmod < 0) kmod = 0x2001;
        sceKernelDlsym(kmod, "sceKernelRead", (void**)&p_kread);
    }
    if (p_kread) {
        int prev = sceKernelOpen(APEX_BOOT_LOG_PATH, ORBIS_O_RDONLY, 0);
        if (prev >= 0) {
            char tmp[16384];
            int64_t n = p_kread(prev, tmp, sizeof(tmp));
            sceKernelClose(prev);
            if (n > 0) {
                int outp = sceKernelOpen(APEX_BOOT_PREV_PATH, ORBIS_O_WRONLY | ORBIS_O_CREAT | ORBIS_O_TRUNC, 0666);
                if (outp >= 0) {
                    sceKernelWrite(outp, tmp, (size_t)n);
                    sceKernelClose(outp);
                }
            }
        }
    }

    int fd = sceKernelOpen(APEX_BOOT_LOG_PATH, ORBIS_O_WRONLY | ORBIS_O_CREAT | ORBIS_O_TRUNC, 0666);
    if (fd >= 0) {
        char hdr[160];
        snprintf(hdr, sizeof(hdr), "=== %s %s Boot Trace ===\n", APEX_FULL_TITLE, APEX_VERSION_STR);
        sceKernelWrite(fd, hdr, strlen(hdr));
        sceKernelClose(fd);
    }
}

void apex_crashlog_step(const char* stage, const char* detail) {
    if (g_t0_us == 0) g_t0_us = sceKernelGetProcessTime();
    uint64_t ms = (sceKernelGetProcessTime() - g_t0_us) / 1000ULL;
    char line[APEX_CRUMB_LEN];
    int n = 0;
    if (detail && detail[0]) {
        n = snprintf(line, sizeof(line), "[%5llums] %s: %s\n",
                     (unsigned long long)ms, stage ? stage : "STEP", detail);
    } else {
        n = snprintf(line, sizeof(line), "[%5llums] %s\n",
                     (unsigned long long)ms, stage ? stage : "STEP");
    }
    if (n < 0 || n >= (int)sizeof(line)) {
        line[sizeof(line) - 2] = '\n';
        line[sizeof(line) - 1] = '\0';
    }
    uint32_t slot = g_crumb_write++;
    snprintf(g_crumbs[slot % APEX_CRUMB_CAP], APEX_CRUMB_LEN, "%s", line);
    raw_append_str(APEX_BOOT_LOG_PATH, line);
}

void apex_crashlog_set_target(uintptr_t eboot_base, const char* title_id) {
    g_target_base = eboot_base;
    if (title_id && title_id[0]) {
        snprintf(g_target_tid, sizeof(g_target_tid), "%s", title_id);
    }
}

int apex_crashlog_install(void) {
    int32_t kmod = sceKernelLoadStartModule("libkernel.sprx", 0, NULL, 0, NULL, NULL);
    if (kmod < 0) kmod = 0x2001;

    if (!p_vq) {
        sceKernelDlsym(kmod, "sceKernelVirtualQuery", (void**)&p_vq);
    }
    if (!p_kread) {
        sceKernelDlsym(kmod, "sceKernelRead", (void**)&p_kread);
    }
    if (!p_mod_list) {
        sceKernelDlsym(kmod, "sceKernelGetModuleList", (void**)&p_mod_list);
    }
    if (!p_mod_info) {
        sceKernelDlsym(kmod, "sceKernelGetModuleInfo", (void**)&p_mod_info);
    }
    if (!p_sigaction) {
        sceKernelDlsym(kmod, "sigaction", (void**)&p_sigaction);
    }
    if (!p_raise) {
        int32_t cmod = sceKernelLoadStartModule("libSceLibcInternal.sprx", 0, NULL, 0, NULL, NULL);
        if (cmod >= 0) sceKernelDlsym(cmod, "raise", (void**)&p_raise);
    }
    if (!p_sigaction) {
        apex_crashlog_step("SIG_RESOLVE_MISS", "sigaction dlsym returned NULL");
        return -1;
    }

    int installed_cnt = 0;
    OrbisSigaction act;
    memset(&act, 0, sizeof(act));
    act.handler.sa_sigaction = crash_signal_handler;
    act.sa_flags = ORBIS_SA_SIGINFO | ORBIS_SA_RESETHAND;

    for (size_t i = 0; i < sizeof(g_sigs) / sizeof(g_sigs[0]); ++i) {
        if (g_sigs[i].installed) {
            installed_cnt++;
            continue;
        }
        if (p_sigaction(g_sigs[i].sig, &act, &g_sigs[i].prev) == 0) {
            g_sigs[i].installed = 1;
            installed_cnt++;
        }
    }

    char msg[64];
    snprintf(msg, sizeof(msg), "installed=%d vq=%d", installed_cnt, p_vq ? 1 : 0);
    apex_crashlog_step("SIG_INSTALLED", msg);
    return (installed_cnt > 0) ? 0 : -1;
}

void apex_crashlog_uninstall(void) {
    if (!p_sigaction) return;
    for (size_t i = 0; i < sizeof(g_sigs) / sizeof(g_sigs[0]); ++i) {
        if (g_sigs[i].installed) {
            p_sigaction(g_sigs[i].sig, &g_sigs[i].prev, NULL);
            g_sigs[i].installed = 0;
        }
    }
}
