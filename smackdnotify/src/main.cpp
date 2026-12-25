// smackdnotify/src/main.cpp
// GoldHEN helper plugin: shows a PS4 notification when GTA V starts:
//   "<MenuName>" Loaded By Smackd Mod Loader
// It reads the menu name from /data/SmackdModLoader/notify.txt. The Mod Loader app
// writes that file and puts this plugin in plugins.ini next to the enabled menu.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <GoldHEN/Common.h>
#include <orbis/libkernel.h>

#define attr_public __attribute__((visibility("default")))

attr_public const char *g_pluginName    = "Smackd Notify";
attr_public const char *g_pluginDesc    = "Shows which GTA V menu is loaded (Smackd Mod Loader)";
attr_public const char *g_pluginAuth    = "Smackd";
// GoldHEN's plugin template uses a uint32 version (0x00000100 = 1.00).
attr_public uint32_t g_pluginVersion = 0x00000100;

#define NOTIFY_NAME_PATH "/data/SmackdModLoader/notify.txt"
#define NOTIFY_LOG_PATH  "/data/SmackdModLoader/notify.log"

#define ORBIS_O_RDONLY 0x0000
#define ORBIS_O_WRONLY 0x0001
#define ORBIS_O_APPEND 0x0008
#define ORBIS_O_CREAT  0x0200

static void log_line(const char *msg)
{
    int fd = sceKernelOpen(NOTIFY_LOG_PATH, ORBIS_O_WRONLY | ORBIS_O_APPEND | ORBIS_O_CREAT, 0666);
    if (fd < 0)
        return;
    sceKernelWrite(fd, msg, strlen(msg));
    sceKernelWrite(fd, "\n", 1);
    sceKernelClose(fd);
}

// First line of notify.txt, trimmed. Falls back to "Smackd Mod Loader".
static void read_menu_name(char *out, size_t cap)
{
    const char *fallback = "Smackd Mod Loader";
    if (cap == 0)
        return;
    out[0] = '\0';

    int fd = sceKernelOpen(NOTIFY_NAME_PATH, ORBIS_O_RDONLY, 0);
    if (fd >= 0) {
        char buf[512];
        const int64_t n = (int64_t)sceKernelRead(fd, buf, sizeof(buf) - 1);
        sceKernelClose(fd);
        if (n > 0) {
            buf[(size_t)n] = '\0';
            size_t start = 0;
            while (buf[start] == ' ' || buf[start] == '\t')
                ++start;
            size_t len = 0;
            while (buf[start + len] != '\0' && buf[start + len] != '\r' &&
                   buf[start + len] != '\n' && len + 1 < cap) {
                out[len] = buf[start + len];
                ++len;
            }
            out[len] = '\0';
            while (len > 0 && (out[len - 1] == ' ' || out[len - 1] == '\t'))
                out[--len] = '\0';
        }
    }

    if (out[0] == '\0') {
        strncpy(out, fallback, cap - 1);
        out[cap - 1] = '\0';
    }
}

static int send_notification(const char *msg)
{
    OrbisNotificationRequest req;
    memset(&req, 0, sizeof(req));
    req.type            = NotificationRequest;
    req.targetId        = -1;
    req.useIconImageUri = 1;
    strncpy(req.iconUri, "cxml://psnotification/tex_icon_system", sizeof(req.iconUri) - 1);
    strncpy(req.message, msg, sizeof(req.message) - 1);
    return sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

static void *worker(void *arg)
{
    (void)arg;

    // GTA V needs time to boot before a toast is useful.
    sceKernelSleep(14);

    char name[160];
    read_menu_name(name, sizeof(name));

    char msg[320];
    snprintf(msg, sizeof(msg), "\"%s\" Loaded By Smackd Mod Loader", name);

    log_line(msg);
    const int rc = send_notification(msg);
    char logbuf[96];
    snprintf(logbuf, sizeof(logbuf), "toast rc=0x%08X", (unsigned)rc);
    log_line(logbuf);
    return NULL;
}

extern "C" {

int module_start(size_t argc, const void *argp)
{
    (void)argc;
    (void)argp;

    log_line("module_start");

    OrbisPthread thr;
    if (scePthreadCreate(&thr, NULL, worker, NULL, "smackdnotify") == 0)
        scePthreadDetach(thr);

    return 0;
}

int module_stop(size_t argc, const void *argp)
{
    (void)argc;
    (void)argp;
    return 0;
}

// GoldHEN's plugin loader lists plugins that export plugin_load/plugin_unload.
// Signatures match the official GoldHEN plugin template.
attr_public int32_t plugin_load(int32_t argc, const char *argv[])
{
    (void)argc;
    (void)argv;
    log_line("plugin_load");
    return 0;
}

attr_public int32_t plugin_unload(int32_t argc, const char *argv[])
{
    (void)argc;
    (void)argv;
    return 0;
}

}
