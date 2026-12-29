// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_notify.c
// C11 / apex_notify.c / PS4 Orbis PRX / #GetSmackd Apex Legends

#include "apex_notify.h"
#include "apex_state.h"
#include "apex_crashlog.h"
#include <Common.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#if __has_include("g_apex_logos.h")
#include "g_apex_logos.h"
#endif

#define ORBIS_O_WRONLY 0x0001
#define ORBIS_O_CREAT  0x0200
#define ORBIS_O_TRUNC  0x0400

typedef struct ApexLogoAsset {
    const char*          filename;
    const unsigned char* bytes;
    unsigned int         len;
} ApexLogoAsset;

// 1x1 purple-neon PNG fallback when built without generated asset headers
static const unsigned char kFallbackApexBadgePng[] = {
    0x89,0x50,0x4E,0x47,0x0D,0x0A,0x1A,0x0A,0x00,0x00,0x00,0x0D,0x49,0x48,0x44,0x52,
    0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x01,0x08,0x06,0x00,0x00,0x00,0x1F,0x15,0xC4,
    0x89,0x00,0x00,0x00,0x0D,0x49,0x44,0x41,0x54,0x78,0x9C,0x63,0x90,0x28,0xFF,0xFF,
    0x01,0x00,0x06,0x25,0x02,0x89,0x8A,0x22,0x5E,0x75,0x00,0x00,0x00,0x00,0x49,0x45,
    0x4E,0x44,0xAE,0x42,0x60,0x82
};

static const ApexLogoAsset kLogoAssets[APEX_LOGO_COUNT] = {
#ifdef APEX_HAS_LOGO_WEBSITE
    { "website.png",  g_logo_website,  g_logo_website_len  },
#else
    { "website.png",  kFallbackApexBadgePng, (unsigned int)sizeof(kFallbackApexBadgePng) },
#endif
#ifdef APEX_HAS_LOGO_LOADING
    { "loading.png",  g_logo_loading,  g_logo_loading_len  },
#else
    { "loading.png",  kFallbackApexBadgePng, (unsigned int)sizeof(kFallbackApexBadgePng) },
#endif
#ifdef APEX_HAS_LOGO_LOADED
    { "loaded.png",   g_logo_loaded,   g_logo_loaded_len   },
#else
    { "loaded.png",   kFallbackApexBadgePng, (unsigned int)sizeof(kFallbackApexBadgePng) },
#endif
#ifdef APEX_HAS_LOGO_MENUBIND
    { "menubind.png", g_logo_menubind, g_logo_menubind_len },
#else
    { "menubind.png", kFallbackApexBadgePng, (unsigned int)sizeof(kFallbackApexBadgePng) },
#endif
#ifdef APEX_HAS_LOGO_DISCORD
    { "discord.png",  g_logo_discord,  g_logo_discord_len  },
#else
    { "discord.png",  kFallbackApexBadgePng, (unsigned int)sizeof(kFallbackApexBadgePng) },
#endif
#ifdef APEX_HAS_LOGO_YOUTUBE
    { "youtube.png",  g_logo_youtube,  g_logo_youtube_len  },
#else
    { "youtube.png",  kFallbackApexBadgePng, (unsigned int)sizeof(kFallbackApexBadgePng) },
#endif
};

static uint64_t      g_boot_t0_us = 0;
static volatile uint32_t g_stage_sent = 0;
static char          g_logo_uris[APEX_LOGO_COUNT][280];
static int           g_logos_staged = 0;
static ApexToastItem g_toasts[APEX_NOTIFY_TOAST_CAP];

static int write_file_raw(const char* path, const unsigned char* data, unsigned int len) {
    if (!path || !data || len == 0) return -1;
    int fd = sceKernelOpen(path, ORBIS_O_WRONLY | ORBIS_O_CREAT | ORBIS_O_TRUNC, 0666);
    if (fd < 0) return -1;

    unsigned int off = 0;
    int ok = 1;
    while (off < len) {
        int64_t w = sceKernelWrite(fd, data + off, (size_t)(len - off));
        if (w <= 0) {
            ok = 0;
            break;
        }
        off += (unsigned int)w;
    }
    sceKernelClose(fd);
    return ok ? 0 : -1;
}

static void stage_all_logos(void) {
    if (g_logos_staged) return;
    g_logos_staged = 1;

    sceKernelMkdir(GOLDHEN_PATH, 0777);
    sceKernelMkdir(APEX_DATA_DIR, 0777);
    sceKernelMkdir(APEX_FALLBACK_DATA_DIR, 0777);

    int staged_ok = 0;
    for (int i = 0; i < APEX_LOGO_COUNT; ++i) {
        const ApexLogoAsset* a = &kLogoAssets[i];
        char path_primary[256];
        char path_fallback[256];
        snprintf(path_primary, sizeof(path_primary), "%s/%s", APEX_DATA_DIR, a->filename);
        snprintf(path_fallback, sizeof(path_fallback), "%s/%s", APEX_FALLBACK_DATA_DIR, a->filename);

        if (write_file_raw(path_primary, a->bytes, a->len) == 0) {
            snprintf(g_logo_uris[i], sizeof(g_logo_uris[i]), "file://user%s", path_primary);
            staged_ok++;
        } else if (write_file_raw(path_fallback, a->bytes, a->len) == 0) {
            snprintf(g_logo_uris[i], sizeof(g_logo_uris[i]), "file://user%s", path_fallback);
            staged_ok++;
        } else {
            snprintf(g_logo_uris[i], sizeof(g_logo_uris[i]), "%s", APEX_TEX_ICON_SYSTEM);
        }
    }

    char msg[64];
    snprintf(msg, sizeof(msg), "logos_staged=%d/%d", staged_ok, (int)APEX_LOGO_COUNT);
    apex_crashlog_step("NOTIFY_LOGOS", msg);
}

void apex_notify_static(const char* icon_uri, const char* text) {
    if (!g_apex.ps4_notifications_enabled || !text || !text[0]) {
        return;
    }
    OrbisNotificationRequest req;
    memset(&req, 0, sizeof(req));
    req.type            = NotificationRequest;
    req.reqId           = NotificationRequest;
    req.priority        = 0;
    req.msgId           = 0;
    req.targetId        = -1;
    req.userId          = -1;
    req.unk1            = 0;
    req.unk2            = 0;
    req.appId           = 0;
    req.errorNum        = 0;
    req.unk3            = 0;
    req.useIconImageUri = 1;
    snprintf(req.iconUri, sizeof(req.iconUri), "%s",
             (icon_uri && icon_uri[0]) ? icon_uri : APEX_TEX_ICON_SYSTEM);
    snprintf(req.message, sizeof(req.message), "%s", text);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

void apex_notify(const char* icon_uri, const char* fmt, ...) {
    if (!fmt) return;
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    apex_notify_static(icon_uri, buf);
}

const char* apex_notify_logo_uri(ApexLogoKind kind) {
    stage_all_logos();
    int idx = (int)kind;
    if (idx < 0 || idx >= APEX_LOGO_COUNT) {
        return APEX_TEX_ICON_SYSTEM;
    }
    return g_logo_uris[idx][0] ? g_logo_uris[idx] : APEX_TEX_ICON_SYSTEM;
}

const char* apex_notify_stage_png_icon(const char* title_id) {
    (void)title_id;
    return apex_notify_logo_uri(APEX_LOGO_LOADED);
}

void apex_notify_boot_sequence_start(uint64_t now_us, const char* title_id) {
    (void)title_id;
    g_boot_t0_us = now_us;
    g_stage_sent = 0;
    stage_all_logos();
}

void apex_notify_boot_sequence_tick(uint64_t now_us, const char* bind_label, const char* title_id, uint8_t offsets_ok) {
    (void)title_id;
    (void)offsets_ok;
    if (g_boot_t0_us == 0 || now_us < g_boot_t0_us) return;
    uint64_t elapsed = now_us - g_boot_t0_us;

    if ((g_stage_sent & 1u) == 0 && elapsed >= 100000ULL) {
        if ((__sync_fetch_and_or(&g_stage_sent, 1u) & 1u) == 0) {
            apex_notify(apex_notify_logo_uri(APEX_LOGO_WEBSITE),
                        "GetSmackd\nPurchase From ps4.smackd.xyz");
            apex_crashlog_step("NOTIFY_1", "website");
        }
    }
    if ((g_stage_sent & 2u) == 0 && elapsed >= 1600000ULL) {
        if ((__sync_fetch_and_or(&g_stage_sent, 2u) & 2u) == 0) {
            apex_notify(apex_notify_logo_uri(APEX_LOGO_LOADING),
                        "GetSmackd Apex\nLoading...");
            apex_crashlog_step("NOTIFY_2", "loading");
        }
    }
    if ((g_stage_sent & 4u) == 0 && elapsed >= 3400000ULL) {
        if ((__sync_fetch_and_or(&g_stage_sent, 4u) & 4u) == 0) {
            apex_notify(apex_notify_logo_uri(APEX_LOGO_LOADED),
                        "%s %s Successfully Loaded!", APEX_FULL_TITLE, APEX_VERSION_STR);
            apex_crashlog_step("NOTIFY_3", "loaded");
        }
    }
    if ((g_stage_sent & 8u) == 0 && elapsed >= 5800000ULL) {
        if ((__sync_fetch_and_or(&g_stage_sent, 8u) & 8u) == 0) {
            apex_notify(apex_notify_logo_uri(APEX_LOGO_MENUBIND),
                        "Open Menu\nOpen Menu With %s",
                        (bind_label && bind_label[0]) ? bind_label : "L1 + R1");
            apex_crashlog_step("NOTIFY_4", "menubind");
        }
    }
    if ((g_stage_sent & 16u) == 0 && elapsed >= 8200000ULL) {
        if ((__sync_fetch_and_or(&g_stage_sent, 16u) & 16u) == 0) {
            apex_notify(apex_notify_logo_uri(APEX_LOGO_DISCORD),
                        "Discord\n@smackdlinux");
            apex_crashlog_step("NOTIFY_5", "discord");
        }
    }
    if ((g_stage_sent & 32u) == 0 && elapsed >= 10600000ULL) {
        if ((__sync_fetch_and_or(&g_stage_sent, 32u) & 32u) == 0) {
            apex_notify(apex_notify_logo_uri(APEX_LOGO_YOUTUBE),
                        "YouTube\n@smackdmods");
            apex_crashlog_step("NOTIFY_6", "youtube");
        }
    }
}

uint64_t apex_notify_get_boot_t0_us(void) {
    return g_boot_t0_us;
}

void apex_toast_push(uint32_t accent_abgr, const char* fmt, ...) {
    if (!g_apex.show_toast_popups || !fmt) return;
    char msg[128];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    uint64_t now = sceKernelGetProcessTime();
    int slot = 0;
    uint64_t oldest = UINT64_MAX;
    for (int i = 0; i < APEX_NOTIFY_TOAST_CAP; ++i) {
        if (g_toasts[i].expire_us <= now) {
            slot = i;
            break;
        }
        if (g_toasts[i].expire_us < oldest) {
            oldest = g_toasts[i].expire_us;
            slot = i;
        }
    }
    g_toasts[slot].expire_us   = now + APEX_NOTIFY_TOAST_US;
    g_toasts[slot].accent_abgr = accent_abgr;
    snprintf(g_toasts[slot].text, sizeof(g_toasts[slot].text), "%s", msg);
}

int apex_toast_collect_active(uint64_t now_us, ApexToastItem* out_items, int max_items) {
    if (!out_items || max_items <= 0) return 0;
    int count = 0;
    for (int i = 0; i < APEX_NOTIFY_TOAST_CAP && count < max_items; ++i) {
        if (g_toasts[i].expire_us > now_us && g_toasts[i].text[0] != '\0') {
            out_items[count++] = g_toasts[i];
        }
    }
    return count;
}
