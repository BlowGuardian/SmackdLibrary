// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_notify.c
// C11 / apex_notify.c / PS4 Orbis PRX / #GetSmackd Apex Legends

#include "apex_notify.h"
#include "apex_state.h"
#include <Common.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static uint64_t      g_boot_t0_us = 0;
static uint8_t       g_stage_sent = 0;
static char          g_icon_uri_cache[280] = APEX_TEX_ICON_SYSTEM;
static ApexToastItem g_toasts[APEX_NOTIFY_TOAST_CAP];

// Minimal valid 1x1 purple-neon RGBA PNG staged when icon0.png / custom logo is absent
static const unsigned char kFallbackApexBadgePng[] = {
    0x89,0x50,0x4E,0x47,0x0D,0x0A,0x1A,0x0A,0x00,0x00,0x00,0x0D,0x49,0x48,0x44,0x52,
    0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x01,0x08,0x06,0x00,0x00,0x00,0x1F,0x15,0xC4,
    0x89,0x00,0x00,0x00,0x0D,0x49,0x44,0x41,0x54,0x78,0x9C,0x63,0x90,0x28,0xFF,0xFF,
    0x01,0x00,0x06,0x25,0x02,0x89,0x8A,0x22,0x5E,0x75,0x00,0x00,0x00,0x00,0x49,0x45,
    0x4E,0x44,0xAE,0x42,0x60,0x82
};

void apex_notify_static(const char* icon_uri, const char* text) {
    if (!g_apex.ps4_notifications_enabled || !text || !text[0]) {
        return;
    }
    OrbisNotificationRequest req;
    memset(&req, 0, sizeof(req));
    req.type        = NotificationRequest;
    req.reqId       = NotificationRequest;
    req.priority    = 0;
    req.msgId       = 0;
    req.targetId    = -1;
    req.userId      = -1;
    req.unk1        = 0;
    req.unk2        = 0;
    req.appId       = 0;
    req.errorNum    = 0;
    req.unk3        = 0;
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

const char* apex_notify_stage_png_icon(const char* title_id) {
    sceKernelMkdir(GOLDHEN_PATH, 0777);
    sceKernelMkdir(APEX_DATA_DIR, 0777);

    // 1. Prefer user-placed custom badge at /data/GoldHEN/GetSmackdApex/apex_logo.png
    FILE* custom = fopen(APEX_ICON_STAGE_PATH, "rb");
    if (custom) {
        fclose(custom);
        snprintf(g_icon_uri_cache, sizeof(g_icon_uri_cache), "%s", APEX_ICON_STAGE_PATH);
        return g_icon_uri_cache;
    }

    // 2. Try copying Apex Legends PS4 icon0.png from /user/appmeta/<TITLE_ID>/icon0.png
    if (title_id && title_id[0]) {
        char appmeta[260];
        snprintf(appmeta, sizeof(appmeta), "/user/appmeta/%s/icon0.png", title_id);
        FILE* src = fopen(appmeta, "rb");
        if (src) {
            FILE* dst = fopen(APEX_ICON_STAGE_PATH, "wb");
            if (dst) {
                unsigned char chunk[4096];
                size_t n;
                int ok = 1;
                while ((n = fread(chunk, 1, sizeof(chunk), src)) > 0) {
                    if (fwrite(chunk, 1, n, dst) != n) {
                        ok = 0;
                        break;
                    }
                }
                fclose(dst);
                fclose(src);
                if (ok) {
                    snprintf(g_icon_uri_cache, sizeof(g_icon_uri_cache), "%s", APEX_ICON_STAGE_PATH);
                    return g_icon_uri_cache;
                }
                remove(APEX_ICON_STAGE_PATH);
            } else {
                fclose(src);
            }
        }
    }

    // 3. Stage fallback minimal valid PNG or system icon URI
    FILE* fp = fopen(APEX_ICON_STAGE_PATH, "wb");
    if (!fp) {
        snprintf(g_icon_uri_cache, sizeof(g_icon_uri_cache), "%s", APEX_TEX_ICON_SYSTEM);
        return g_icon_uri_cache;
    }
    size_t wrote = fwrite(kFallbackApexBadgePng, 1, sizeof(kFallbackApexBadgePng), fp);
    fclose(fp);
    if (wrote != sizeof(kFallbackApexBadgePng)) {
        remove(APEX_ICON_STAGE_PATH);
        snprintf(g_icon_uri_cache, sizeof(g_icon_uri_cache), "%s", APEX_TEX_ICON_SYSTEM);
        return g_icon_uri_cache;
    }
    snprintf(g_icon_uri_cache, sizeof(g_icon_uri_cache), "%s", APEX_ICON_STAGE_PATH);
    return g_icon_uri_cache;
}

void apex_notify_boot_sequence_start(uint64_t now_us, const char* title_id) {
    g_boot_t0_us = now_us;
    g_stage_sent = 0;
    apex_notify_stage_png_icon(title_id);
}

void apex_notify_boot_sequence_tick(uint64_t now_us, const char* bind_label, const char* title_id, uint8_t offsets_ok) {
    if (g_boot_t0_us == 0 || now_us < g_boot_t0_us) return;
    uint64_t elapsed = now_us - g_boot_t0_us;

    if ((g_stage_sent & 1u) == 0 && elapsed >= 1000000ULL) {
        g_stage_sent |= 1u;
        const char* tid = (title_id && title_id[0]) ? title_id : "R5ps4";
        apex_notify(g_icon_uri_cache, "%s %s\nAttached to %s (%s)",
                    APEX_FULL_TITLE, APEX_VERSION_STR, tid,
                    offsets_ok ? "Offsets Ready" : "Check Offsets / Dump eboot");
    }
    if ((g_stage_sent & 2u) == 0 && elapsed >= 4500000ULL) {
        g_stage_sent |= 2u;
        apex_notify(APEX_TEX_ICON_SYSTEM, "Open Menu With %s\nCombat | Visuals | Loot | Bridge Ready",
                    (bind_label && bind_label[0]) ? bind_label : "L1 + R1");
    }
    if ((g_stage_sent & 4u) == 0 && elapsed >= 8500000ULL) {
        g_stage_sent |= 4u;
        apex_notify(g_icon_uri_cache, "Profile %d Active | Auto-Legit %s\nPortal: %s",
                    g_apex.active_profile + 1,
                    g_apex.aim_auto_legit_spec ? "ON" : "OFF",
                    APEX_PORTAL_HOST);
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
