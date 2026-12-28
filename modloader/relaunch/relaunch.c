/* modloader/relaunch/relaunch.c
 * #GetSmackd Mods relaunch helper -- small PS4 ELF payload for GoldHEN's PayLoader (port 9090).
 *
 * Why: when the loader starts Fortnite while the loader is still open, the PS4 shows
 * "The following applications will close: #GetSmackd Mods". To open Fortnite with no prompt,
 * the app sends this ELF to GoldHEN PayLoader and then closes itself. GoldHEN runs the
 * ELF inside a system process, which stays alive. This helper waits until the loader process
 * is gone and the shell no longer lists the loader title, then starts Fortnite.
 *
 * Files in /data/GetSmackd/:
 *   relaunch.txt  request from the app: pid=<app pid>, user=<PS4 user id>, title=<title id>
 *   relaunch.ack  answer to the app: ok=1 (helper runs and found the launch function)
 *                                   ok=0 (helper cannot launch; app uses its fallback)
 *   relaunch.log  helper log for diagnosis
 */
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define HOME_DIR      "/data/GetSmackd"
#define REQUEST_PATH  HOME_DIR "/relaunch.txt"
#define ACK_PATH      HOME_DIR "/relaunch.ack"
#define LOG_PATH      HOME_DIR "/relaunch.log"
#define LOADER_TITLE  "SMKD00003"
#define DEFAULT_TITLE "CUSA07022"

/* Same layout as LncAppParam in the loader (OpenOrbis, 32 bytes). */
typedef struct {
    uint32_t size;
    uint32_t user_id;
    uint32_t app_opt;
    uint64_t crash_report;
    uint32_t check_flag;
} LncAppParam;

typedef int32_t (*LaunchFn)(const char *title_id, const char **argv, LncAppParam *param);
typedef int32_t (*InitializeFn)(void);
typedef int32_t (*GetAppIdFn)(const char *title_id);

typedef struct {
    char pad[45];
    char message[3075];
} NotifyRequest;

int sceKernelSendNotificationRequest(int device, NotifyRequest *req, size_t size, int blocking);

static FILE *g_log;

static void LogLine(const char *fmt, ...) {
    if (!g_log) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

static void Notify(const char *text) {
    NotifyRequest req;
    memset(&req, 0, sizeof(req));
    snprintf(req.message, sizeof(req.message), "%s", text);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

static int WriteAck(int ok, const char *detail) {
    char buf[256];
    int n = snprintf(buf, sizeof(buf), "ok=%d\nfn=%s\n", ok, detail ? detail : "");
    if (n <= 0 || n >= (int)sizeof(buf)) n = 0;
    const char *tmp = ACK_PATH ".tmp";
    FILE *f = fopen(tmp, "w");
    if (!f) return 0;
    if (n > 0) fwrite(buf, 1, (size_t)n, f);
    fflush(f);
    fclose(f);
    return rename(tmp, ACK_PATH) == 0;
}

static int ValidTitle(const char *t) {
    if (!t || strlen(t) != 9) return 0;
    for (int i = 0; i < 9; i++) {
        const char c = t[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return 0;
    }
    return 1;
}

/* Fallback: find the PS4 user id from /user/home/<userid>. */
static uint32_t UserFromHome(void) {
    DIR *d = opendir("/user/home");
    if (!d) return 0;
    uint32_t found = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        const char *n = e->d_name;
        if (strlen(n) != 8) continue;
        int hex = 1;
        for (int i = 0; i < 8; i++) {
            const char c = n[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
                hex = 0;
                break;
            }
        }
        if (!hex) continue;
        const unsigned long v = strtoul(n, NULL, 16);
        if (v == 0 || v == 0xFFFFFFFFul) continue;
        if (v >= 0x10000000ul && v <= 0x100000FFul) continue;
        found = (uint32_t)v;
        break;
    }
    closedir(d);
    return found;
}

static void ReadRequest(int *out_pid, uint32_t *out_user, char *out_title, size_t title_cap) {
    *out_pid = 0;
    *out_user = 0;
    snprintf(out_title, title_cap, "%s", DEFAULT_TITLE);
    FILE *f = fopen(REQUEST_PATH, "r");
    if (!f) return;
    char line[160];
    int pid = 0;
    unsigned long user = 0;
    char title[32] = "";
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "pid=", 4)) {
            pid = atoi(line + 4);
        } else if (!strncmp(line, "user=", 5)) {
            user = strtoul(line + 5, NULL, 10);
        } else if (!strncmp(line, "title=", 6)) {
            size_t i = 0;
            const char *s = line + 6;
            while (s[i] && s[i] != '\n' && s[i] != '\r' && i < sizeof(title) - 1) {
                title[i] = s[i];
                i++;
            }
            title[i] = 0;
        }
    }
    fclose(f);
    if (pid > 0) *out_pid = pid;
    if (user > 0 && user <= 0xFFFFFFFFul) *out_user = (uint32_t)user;
    if (ValidTitle(title)) snprintf(out_title, title_cap, "%s", title);
}

static void ResolveFrom(const char *path, LaunchFn *lnc, LaunchFn *sys, InitializeFn *init,
                        GetAppIdFn *getid) {
    void *h = dlopen(path, RTLD_LAZY);
    if (!h) {
        LogLine("dlopen %s failed: %s", path, dlerror());
        return;
    }
    LogLine("dlopen %s ok", path);
    if (!*lnc) *lnc = (LaunchFn)dlsym(h, "sceLncUtilLaunchApp");
    if (!*sys) *sys = (LaunchFn)dlsym(h, "sceSystemServiceLaunchApp");
    if (!*init) *init = (InitializeFn)dlsym(h, "sceLncUtilInitialize");
    if (!*getid) *getid = (GetAppIdFn)dlsym(h, "sceLncUtilGetAppId");
    LogLine("  lnc=%d sys=%d init=%d getid=%d", *lnc != NULL, *sys != NULL, *init != NULL,
            *getid != NULL);
}

static const char *kServicePaths[] = {
    "/system/common/lib/libSceSystemService.sprx",
    "/system/priv/lib/libSceSystemService.sprx",
    "/system_ex/common_ex/lib/libSceSystemService.sprx",
    "/system/common/lib/libSceLncUtil.sprx",
    "/system/priv/lib/libSceLncUtil.sprx",
};

int main(int argc, char **argv, char **envp) {
    (void)argc;
    (void)argv;
    (void)envp;

    mkdir(HOME_DIR, 0777);
    g_log = fopen(LOG_PATH, "a");
    LogLine("--- relaunch helper start ---");

    int pid = 0;
    uint32_t user = 0;
    char title[16];
    ReadRequest(&pid, &user, title, sizeof(title));
    if (user == 0) user = UserFromHome();
    LogLine("request pid=%d user=0x%08x title=%s", pid, (unsigned)user, title);
    if (user == 0) {
        LogLine("ERROR no PS4 user id");
        WriteAck(0, "no user id");
        Notify("#GetSmackd FN: no PS4 user found");
        fclose(g_log);
        return 0;
    }

    LaunchFn lnc = NULL;
    LaunchFn sys = NULL;
    InitializeFn init = NULL;
    GetAppIdFn getid = NULL;
    for (size_t i = 0; i < sizeof(kServicePaths) / sizeof(kServicePaths[0]); i++) {
        if (lnc && sys && init && getid) break;
        ResolveFrom(kServicePaths[i], &lnc, &sys, &init, &getid);
    }
    if (!lnc && !sys) {
        LogLine("ERROR launcher functions not found");
        WriteAck(0, "launcher api not found");
        Notify("#GetSmackd FN: launcher API not found");
        fclose(g_log);
        return 0;
    }
    if (init) {
        const int32_t r = init();
        LogLine("sceLncUtilInitialize rc=0x%08x", (uint32_t)r);
    }

    /* Tell the loader that the helper runs; the loader closes itself now. */
    WriteAck(1, lnc ? "lnc" : "sys");

    /* Wait until the loader process is gone. */
    if (pid > 0) {
        for (int i = 0; i < 200; i++) {
            if (kill(pid, 0) != 0 && errno != EPERM) break;
            usleep(100000);
        }
        LogLine("loader pid %d gone", pid);
    }

    /* Wait until the shell no longer lists the loader title. */
    if (getid) {
        for (int i = 0; i < 50; i++) {
            const int32_t id = getid(LOADER_TITLE);
            if (((uint32_t)id & 0xFF000000u) != 0x60000000u) {
                LogLine("shell app id for %s: 0x%08x", LOADER_TITLE, (uint32_t)id);
                break;
            }
            usleep(100000);
        }
    }

    /* Small pause so the shell can finish closing the loader. */
    usleep(1500000);

    LncAppParam param;
    memset(&param, 0, sizeof(param));
    param.size = (uint32_t)sizeof(param);
    param.user_id = user;
    param.check_flag = 2; /* LaunchApp_SkipSystemUpdate */

    int ok = 0;
    int32_t last = 0;
    for (int attempt = 0; attempt < 12 && !ok; attempt++) {
        if (lnc) {
            last = lnc(title, NULL, &param);
            LogLine("sceLncUtilLaunchApp(%s) try=%d rc=0x%08x", title, attempt, (uint32_t)last);
            if (last >= 0 || (uint32_t)last == 0x8094000Cu) {
                ok = 1;
                break;
            }
        }
        if (sys) {
            const int32_t alt = sys(title, NULL, &param);
            LogLine("sceSystemServiceLaunchApp(%s) try=%d rc=0x%08x", title, attempt,
                    (uint32_t)alt);
            if (alt >= 0 || (uint32_t)alt == 0x8094000Cu) {
                ok = 1;
                last = alt;
                break;
            }
            if (!lnc) last = alt;
        }
        usleep(800000);
    }

    LogLine("done ok=%d last=0x%08x", ok, (uint32_t)last);
    if (!ok) Notify("#GetSmackd FN: could not open Fortnite");
    fclose(g_log);
    return 0;
}
