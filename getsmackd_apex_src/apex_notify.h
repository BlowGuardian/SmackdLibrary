// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_notify.h
// C11 / apex_notify.h / PS4 Orbis PRX / #GetSmackd Apex Legends

#ifndef APEX_NOTIFY_H
#define APEX_NOTIFY_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define APEX_TEX_ICON_SYSTEM    "cxml://psnotification/tex_icon_system"
#define APEX_NOTIFY_TOAST_CAP   8
#define APEX_NOTIFY_TOAST_US    3600000ULL

typedef struct ApexToastItem {
    uint64_t expire_us;
    uint32_t accent_abgr;
    char     text[128];
} ApexToastItem;

void apex_notify_static(const char* icon_uri, const char* text);
void apex_notify(const char* icon_uri, const char* fmt, ...);
const char* apex_notify_stage_png_icon(const char* title_id);
void apex_notify_boot_sequence_start(uint64_t now_us, const char* title_id);
void apex_notify_boot_sequence_tick(uint64_t now_us, const char* bind_label, const char* title_id, uint8_t offsets_ok);
uint64_t apex_notify_get_boot_t0_us(void);

void apex_toast_push(uint32_t accent_abgr, const char* fmt, ...);
int  apex_toast_collect_active(uint64_t now_us, ApexToastItem* out_items, int max_items);

#ifdef __cplusplus
}
#endif

#endif // APEX_NOTIFY_H
