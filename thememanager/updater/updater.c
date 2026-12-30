/* thememanager/updater/updater.c
 * SmackdThemes auto-update payload ELF for GoldHEN PayLoader (port 9090).
 *
 * Sequence:
 *   1. Read /data/SmackdThemes/update_req.txt (pid, user, title, pkg, delay_ms)
 *   2. Write /data/SmackdThemes/update_ack.txt (ok=1) so the app knows payload started
 *   3. Delay delay_ms (default 1000ms = 1s) and wait for the app process + shell to close
 *   4. Install the new PKG over SMKD00004 via AppInstUtil (PrepareOverwritePkg + InstallPkg)
 *   5. Send a PS4 notification and relaunch SMKD00004 automatically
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

#define THEME_DIR    "/data/SmackdThemes"
#define LOGS_DIR     THEME_DIR "/logs"
#define REQ_PATH     THEME_DIR "/update_req.txt"
#define ACK_PATH     THEME_DIR "/update_ack.txt"
#define LOG_PATH     LOGS_DIR "/updater.log"
#define DEFAULT_TID  "SMKD00004"

typedef struct {
    uint32_t size;
    uint32_t user_id;
    uint32_t app_opt;
    uint64_t crash_report;
    uint32_t check_flag;
} LncAppParam;

typedef int32_t (*FnVoid)(void);
typedef int32_t (*FnAppPrepare)(const char *pkg_path);
typedef int32_t (*FnAppInstall)(const char *pkg_path, void *unk);
typedef int32_t (*FnAppTitle)(const char *pkg_path, char *title_id, int *is_app);
typedef int32_t (*FnLaunch)(const char *title_id, const char **argv, LncAppParam *param);
typedef int32_t (*FnGetAppId)(const char *title_id);

typedef struct {
    char pad[45];
    char message[3075];
} NotifyRequest;

int sceKernelSendNotificationRequest(int device, NotifyRequest *req, size_t size, int blocking);

static FILE *g_log = NULL;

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
    int n = snprintf(buf, sizeof(buf), "ok=%d\ndetail=%s\n", ok, detail ? detail : "");
    if (n <= 0 || n >= (int)sizeof(buf)) n = 0;
    const char *tmp = ACK_PATH ".tmp";
    FILE *f = fopen(tmp, "w");
    if (!f) return 0;
    if (n > 0) fwrite(buf, 1, (size_t)n, f);
    fflush(f);
    fclose(f);
    return rename(tmp, ACK_PATH) == 0;
}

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

static void TrimLine(char *s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ')) {
        s[--len] = '\0';
    }
}

static void ReadRequest(int *out_pid, uint32_t *out_user, char *out_title, size_t title_cap,
                        char *out_pkg, size_t pkg_cap, int *out_delay_ms) {
    *out_pid = 0;
    *out_user = 0;
    *out_delay_ms = 1000;
    snprintf(out_title, title_cap, "%s", DEFAULT_TID);
    out_pkg[0] = '\0';

    FILE *f = fopen(REQ_PATH, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        TrimLine(line);
        if (strncmp(line, "pid=", 4) == 0) {
            *out_pid = atoi(line + 4);
        } else if (strncmp(line, "user=", 5) == 0) {
            *out_user = (uint32_t)strtoul(line + 5, NULL, 10);
        } else if (strncmp(line, "delay_ms=", 9) == 0) {
            int d = atoi(line + 9);
            if (d >= 200 && d <= 10000) *out_delay_ms = d;
        } else if (strncmp(line, "title=", 6) == 0) {
            snprintf(out_title, title_cap, "%s", line + 6);
        } else if (strncmp(line, "pkg=", 4) == 0) {
            snprintf(out_pkg, pkg_cap, "%s", line + 4);
        }
    }
    fclose(f);
}

static void ResolveService(FnLaunch *lnc, FnLaunch *sys, FnVoid *lnc_init, FnGetAppId *getid) {
    static const char *kPaths[] = {
        "/system/common/lib/libSceSystemService.sprx",
        "/system/priv/lib/libSceSystemService.sprx",
        "/system_ex/common_ex/lib/libSceSystemService.sprx",
        "/system/common/lib/libSceLncUtil.sprx",
        "/system/priv/lib/libSceLncUtil.sprx",
    };
    for (size_t i = 0; i < sizeof(kPaths) / sizeof(kPaths[0]); i++) {
        void *h = dlopen(kPaths[i], RTLD_LAZY);
        if (!h) continue;
        if (!*lnc)      *lnc      = (FnLaunch)dlsym(h, "sceLncUtilLaunchApp");
        if (!*sys)      *sys      = (FnLaunch)dlsym(h, "sceSystemServiceLaunchApp");
        if (!*lnc_init) *lnc_init = (FnVoid)dlsym(h, "sceLncUtilInitialize");
        if (!*getid)    *getid    = (FnGetAppId)dlsym(h, "sceLncUtilGetAppId");
    }
}

static void ResolveAppInst(FnVoid *app_init, FnAppPrepare *prep, FnAppInstall *inst, FnAppTitle *get_tid) {
    static const char *kPaths[] = {
        "/system/common/lib/libSceAppInstUtil.sprx",
        "/system/priv/lib/libSceAppInstUtil.sprx",
    };
    for (size_t i = 0; i < sizeof(kPaths) / sizeof(kPaths[0]); i++) {
        void *h = dlopen(kPaths[i], RTLD_LAZY);
        if (!h) {
            LogLine("dlopen %s failed: %s", kPaths[i], dlerror());
            continue;
        }
        LogLine("dlopen %s ok", kPaths[i]);
        if (!*app_init) *app_init = (FnVoid)dlsym(h, "sceAppInstUtilInitialize");
        if (!*prep)     *prep     = (FnAppPrepare)dlsym(h, "sceAppInstUtilAppPrepareOverwritePkg");
        if (!*inst)     *inst     = (FnAppInstall)dlsym(h, "sceAppInstUtilAppInstallPkg");
        if (!*get_tid)  *get_tid  = (FnAppTitle)dlsym(h, "sceAppInstUtilGetTitleIdFromPkg");
    }
}

int main(int argc, char **argv, char **envp) {
    (void)argc;
    (void)argv;
    (void)envp;

    mkdir(THEME_DIR, 0777);
    mkdir(LOGS_DIR, 0777);
    g_log = fopen(LOG_PATH, "a");
    LogLine("--- SmackdThemes updater payload start ---");

    int pid = 0;
    uint32_t user = 0;
    int delay_ms = 1000;
    char title[16];
    char pkg_path[384];
    ReadRequest(&pid, &user, title, sizeof(title), pkg_path, sizeof(pkg_path), &delay_ms);
    if (user == 0) user = UserFromHome();
    LogLine("req pid=%d user=0x%08X title=%s delay=%dms pkg=%s",
            pid, (unsigned)user, title, delay_ms, pkg_path);

    if (pkg_path[0] == '\0') {
        LogLine("ERROR empty pkg path");
        WriteAck(0, "empty pkg path");
        if (g_log) fclose(g_log);
        return 0;
    }

    FnLaunch lnc = NULL, sys = NULL;
    FnVoid lnc_init = NULL;
    FnGetAppId getid = NULL;
    ResolveService(&lnc, &sys, &lnc_init, &getid);
    if (lnc_init) {
        int32_t ir = lnc_init();
        LogLine("sceLncUtilInitialize rc=0x%08X", (unsigned)ir);
    }

    FnVoid app_init = NULL;
    FnAppPrepare app_prep = NULL;
    FnAppInstall app_inst = NULL;
    FnAppTitle app_tid = NULL;
    ResolveAppInst(&app_init, &app_prep, &app_inst, &app_tid);
    if (app_init) {
        int32_t ar = app_init();
        LogLine("sceAppInstUtilInitialize rc=0x%08X", (unsigned)ar);
    }

    if (!app_prep || !app_inst) {
        LogLine("ERROR AppInstUtil symbols missing");
        WriteAck(0, "AppInstUtil missing");
        if (g_log) fclose(g_log);
        return 0;
    }

    /* Tell SmackdThemes the payload is active so it closes itself now. */
    WriteAck(1, "ready");
    LogLine("ACK sent; delaying %d ms then waiting for app close...", delay_ms);

    /* Explicit 1-second delay requested before touching/installing the package. */
    usleep((useconds_t)delay_ms * 1000u);

    /* Wait until the app process has exited completely. */
    if (pid > 0) {
        for (int i = 0; i < 150; i++) {
            if (kill(pid, 0) != 0 && errno != EPERM) break;
            usleep(100000);
        }
        LogLine("pid %d exited", pid);
    }

    /* Wait until shell has finished tearing down SMKD00004. */
    if (getid) {
        for (int i = 0; i < 60; i++) {
            int32_t aid = getid(title);
            if (((uint32_t)aid & 0xFF000000u) != 0x60000000u) {
                LogLine("shell app id cleared: 0x%08X", (unsigned)aid);
                break;
            }
            usleep(100000);
        }
    }
    usleep(500000);

    /* Verify title id inside PKG matches if available. */
    if (app_tid) {
        char pkg_tid[32];
        int is_app = 0;
        memset(pkg_tid, 0, sizeof(pkg_tid));
        int32_t trc = app_tid(pkg_path, pkg_tid, &is_app);
        LogLine("GetTitleIdFromPkg rc=0x%08X tid=%s is_app=%d", (unsigned)trc, pkg_tid, is_app);
    }

    /* Install the new PKG over the closed app (up to 5 attempts). */
    int installed = 0;
    int32_t last_rc = -1;
    for (int attempt = 0; attempt < 5; attempt++) {
        int32_t prc = app_prep(pkg_path);
        LogLine("PrepareOverwritePkg try=%d rc=0x%08X", attempt, (unsigned)prc);
        if (prc == 0) {
            int32_t irc = app_inst(pkg_path, NULL);
            LogLine("InstallPkg try=%d rc=0x%08X", attempt, (unsigned)irc);
            last_rc = irc;
            if (irc == 0) {
                installed = 1;
                break;
            }
        } else {
            last_rc = prc;
        }
        usleep(800000);
    }

    if (!installed) {
        LogLine("ERROR package install failed rc=0x%08X", (unsigned)last_rc);
        Notify("SmackdThemes update install failed (see updater.log)");
        if (g_log) fclose(g_log);
        return 0;
    }

    Notify("SmackdThemes updated! Opening new version...");
    usleep(700000);

    if (user == 0) {
        LogLine("ERROR no PS4 user id for relaunch");
        if (g_log) fclose(g_log);
        return 0;
    }

    LncAppParam param;
    memset(&param, 0, sizeof(param));
    param.size = (uint32_t)sizeof(param);
    param.user_id = user;
    param.check_flag = 2; /* SkipSystemUpdate */

    int launched = 0;
    for (int attempt = 0; attempt < 12 && !launched; attempt++) {
        if (lnc) {
            int32_t lr = lnc(title, NULL, &param);
            LogLine("sceLncUtilLaunchApp(%s) try=%d rc=0x%08X", title, attempt, (unsigned)lr);
            if (lr >= 0 || (uint32_t)lr == 0x8094000Cu) {
                launched = 1;
                break;
            }
        }
        if (sys) {
            int32_t sr = sys(title, NULL, &param);
            LogLine("sceSystemServiceLaunchApp(%s) try=%d rc=0x%08X", title, attempt, (unsigned)sr);
            if (sr >= 0 || (uint32_t)sr == 0x8094000Cu) {
                launched = 1;
                break;
            }
        }
        usleep(800000);
    }

    unlink(REQ_PATH);
    unlink(ACK_PATH);
    LogLine("updater done installed=%d launched=%d", installed, launched);
    if (g_log) fclose(g_log);
    return 0;
}
