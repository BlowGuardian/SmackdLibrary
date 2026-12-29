// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_pad_input.c
// C11 / apex_pad_input.c / PS4 Orbis PRX / #GetSmackd Apex Legends

#include "apex_pad_input.h"
#include "apex_state.h"
#include "apex_notify.h"
#include "apex_offsets.h"
#include "apex_crashlog.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <Common.h>
#include <orbis/libkernel.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>

extern int32_t sceKernelMprotect(const void* addr, size_t len, int32_t prot);

static const uint32_t kBindPresets[] = {
    APX_PAD_L1 | APX_PAD_R1,
    APX_PAD_L3 | APX_PAD_R3,
    APX_PAD_TOUCH_PAD,
    APX_PAD_R3,
    APX_PAD_L3,
    APX_PAD_OPTIONS,
    APX_PAD_L1 | APX_PAD_UP,
    APX_PAD_L1 | APX_PAD_LEFT,
    APX_PAD_R1 | APX_PAD_RIGHT,
    APX_PAD_L1 | APX_PAD_L2,
    APX_PAD_L2 | APX_PAD_R2,
    APX_PAD_DOWN,
};

static int32_t  g_pad_handle          = -1;
static uint32_t g_prev_buttons        = 0;
static uint32_t g_held_buttons        = 0;
static int      g_combo_armed         = 0;
static uint64_t g_last_toggle_us      = 0;
static uint64_t g_capture_until       = 0;
static uint64_t g_capture_press_us    = 0;
static uint32_t g_capture_accum       = 0;
static int      g_capture_phase       = 0; // 0=idle, 1=wait_release, 2=wait_press, 3=holding_combo
static int      g_capture_target      = 0; // 0=menu_open_bind, 1=aim_keybind
static float    g_cursor_x            = 960.0f;
static float    g_cursor_y            = 540.0f;
static uint32_t g_cursor_move_seq     = 0;
static uint64_t g_last_cursor_us      = 0;
static int      g_pad_first_menu_open = 0;

// Post-close button drain so closing with Circle or L1+R1 never leaks into game
static volatile int      g_drain_after_close = 0;
static volatile uint64_t g_drain_deadline_us = 0;

// Dynamic UserService, Kernel & Pad imports
typedef int32_t (*fn_user_get_initial_t)(OrbisUserServiceUserId* userId);
typedef int32_t (*fn_pad_get_handle_t)(OrbisUserServiceUserId userId, int32_t type, int32_t index);
typedef int32_t (*fn_pad_open_t)(OrbisUserServiceUserId userId, int32_t type, int32_t index, const void* param);
typedef int32_t (*fn_pad_read_state_t)(int32_t handle, OrbisPadData* data);
typedef int32_t (*fn_pad_read_t)(int32_t handle, OrbisPadData* data, int32_t count);
typedef int32_t (*fn_k_mod_list_t)(OrbisKernelModule* list, size_t max_num, size_t* actual_num);
typedef int32_t (*fn_k_mod_info_t)(OrbisKernelModule handle, OrbisKernelModuleInfo* info);
typedef int32_t (*fn_k_vq_t)(const void* addr, int32_t cmd, ApexVirtualQueryInfo* info, size_t len);

static fn_user_get_initial_t p_sceUserServiceGetInitialUser = NULL;
static fn_pad_get_handle_t   p_scePadGetHandle              = NULL;
static fn_pad_open_t         p_scePadOpen                   = NULL;
static fn_pad_read_state_t   p_scePadReadState              = NULL;
static fn_pad_read_t         p_scePadRead                   = NULL;
static void*                 p_scePadReadState_addr         = NULL;
static void*                 p_scePadRead_addr              = NULL;
static void*                 p_scePadReadState_target       = NULL;
static void*                 p_scePadRead_target            = NULL;
static fn_k_mod_list_t       p_k_mod_list                   = NULL;
static fn_k_mod_info_t       p_k_mod_info                   = NULL;
static fn_k_vq_t             p_k_vq                         = NULL;

static volatile int g_pad_poll_busy    = 0;
static int          g_pad_first_logged = 0;

typedef struct PadGotPatch {
    uintptr_t* slot;
    uintptr_t  orig;
    uintptr_t  hook;
} PadGotPatch;

#define MAX_PAD_GOT_PATCHES 16
static PadGotPatch g_got_patches[MAX_PAD_GOT_PATCHES];
static int         g_got_patch_count   = 0;
static int         g_got_retry_budget  = 4;
static uint64_t    g_next_got_retry_us = 0;

static void ensure_pad_apis(void) {
    if (!p_k_vq || !p_k_mod_list || !p_k_mod_info) {
        int32_t km = sceKernelLoadStartModule("libkernel.sprx", 0, NULL, 0, NULL, NULL);
        if (km < 0) km = 0x2001;
        if (!p_k_mod_list) sceKernelDlsym(km, "sceKernelGetModuleList", (void**)&p_k_mod_list);
        if (!p_k_mod_info) sceKernelDlsym(km, "sceKernelGetModuleInfo", (void**)&p_k_mod_info);
        if (!p_k_vq)       sceKernelDlsym(km, "sceKernelVirtualQuery", (void**)&p_k_vq);
    }
    if (!p_sceUserServiceGetInitialUser) {
        int32_t us = sceKernelLoadStartModule("libSceUserService.sprx", 0, NULL, 0, NULL, NULL);
        if (us >= 0) sceKernelDlsym(us, "sceUserServiceGetInitialUser", (void**)&p_sceUserServiceGetInitialUser);
    }
    if (!p_scePadReadState || !p_scePadRead) {
        int32_t pm = sceKernelLoadStartModule("libScePad.sprx", 0, NULL, 0, NULL, NULL);
        if (pm >= 0) {
            sceKernelDlsym(pm, "scePadGetHandle", (void**)&p_scePadGetHandle);
            sceKernelDlsym(pm, "scePadOpen", (void**)&p_scePadOpen);
            sceKernelDlsym(pm, "scePadReadState", &p_scePadReadState_addr);
            sceKernelDlsym(pm, "scePadRead", &p_scePadRead_addr);
            p_scePadReadState = (fn_pad_read_state_t)p_scePadReadState_addr;
            p_scePadRead      = (fn_pad_read_t)p_scePadRead_addr;
        }
    }
}

static int pad_vq_readable(uintptr_t addr, size_t len, ApexVirtualQueryInfo* out_info) {
    if (!p_k_vq || addr < 0x10000ULL || addr >= 0x7FFFFFFF0000ULL) return 0;
    ApexVirtualQueryInfo vq;
    memset(&vq, 0, sizeof(vq));
    if (p_k_vq((const void*)addr, 0, &vq, sizeof(vq)) != 0) return 0;
    if ((vq.protection & 1) == 0) return 0;
    if (addr < vq.start || addr + len > vq.end) return 0;
    if (out_info) *out_info = vq;
    return 1;
}

static void resolve_stub_target(void* stub_addr, void** out_target) {
    *out_target = NULL;
    if (!stub_addr) return;
    uintptr_t a = (uintptr_t)stub_addr;
    if (!pad_vq_readable(a, 8, NULL)) return;
    const uint8_t* code = (const uint8_t*)stub_addr;
    if (code[0] == 0xFF && code[1] == 0x25) {
        int32_t disp = 0;
        memcpy(&disp, code + 2, sizeof(disp));
        uintptr_t slot = (uintptr_t)((int64_t)(a + 6) + (int64_t)disp);
        if (pad_vq_readable(slot, 8, NULL)) {
            uintptr_t dst = *(const uintptr_t*)slot;
            if (dst >= 0x10000ULL && dst < 0x7FFFFFFF0000ULL) {
                *out_target = (void*)dst;
            }
        }
    } else if (code[0] == 0xE9) {
        int32_t rel = 0;
        memcpy(&rel, code + 1, sizeof(rel));
        uintptr_t dst = (uintptr_t)((int64_t)(a + 5) + (int64_t)rel);
        if (dst >= 0x10000ULL && dst < 0x7FFFFFFF0000ULL) {
            *out_target = (void*)dst;
        }
    }
}

static int should_mask_game_input(uint64_t now_us) {
    if (g_apex.menu_open) return 1;
    if (g_drain_after_close) {
        if (g_held_buttons == 0 || now_us >= g_drain_deadline_us) {
            g_drain_after_close = 0;
            return 0;
        }
        return 1;
    }
    return 0;
}

static void mask_orbis_pad_sample(OrbisPadData* d) {
    if (!d) return;
    d->buttons          = 0;
    d->leftStick.x      = 128;
    d->leftStick.y      = 128;
    d->rightStick.x     = 128;
    d->rightStick.y     = 128;
    d->analogButtons.l2 = 0;
    d->analogButtons.r2 = 0;
}

static int32_t hook_scePadReadState(int32_t handle, OrbisPadData* data) {
    fn_pad_read_state_t orig = p_scePadReadState_target
        ? (fn_pad_read_state_t)p_scePadReadState_target
        : p_scePadReadState;
    if (!orig) return -1;

    int32_t rc = orig(handle, data);
    if (rc == 0 && data) {
        uint64_t now = sceKernelGetProcessTime();
        if (g_pad_handle < 0 || handle == g_pad_handle) {
            if (g_pad_handle < 0) g_pad_handle = handle;
            apex_pad_feed_sample(data->buttons, data->leftStick.x, data->leftStick.y,
                                 data->analogButtons.l2, data->analogButtons.r2, now);
        }
        if (should_mask_game_input(now)) {
            mask_orbis_pad_sample(data);
        }
    }
    return rc;
}

static int32_t hook_scePadRead(int32_t handle, OrbisPadData* data, int32_t count) {
    fn_pad_read_t orig = p_scePadRead_target
        ? (fn_pad_read_t)p_scePadRead_target
        : p_scePadRead;
    if (!orig) return -1;

    int32_t rc = orig(handle, data, count);
    if (rc > 0 && data) {
        uint64_t now = sceKernelGetProcessTime();
        if (g_pad_handle < 0 || handle == g_pad_handle) {
            if (g_pad_handle < 0) g_pad_handle = handle;
            const OrbisPadData* latest = &data[rc - 1];
            apex_pad_feed_sample(latest->buttons, latest->leftStick.x, latest->leftStick.y,
                                 latest->analogButtons.l2, latest->analogButtons.r2, now);
        }
        if (should_mask_game_input(now)) {
            for (int32_t i = 0; i < rc; ++i) {
                mask_orbis_pad_sample(&data[i]);
            }
        }
    }
    return rc;
}

static int record_and_swap_got_slot(uintptr_t* slot, uintptr_t expected, uintptr_t replacement) {
    if (!slot || g_got_patch_count >= MAX_PAD_GOT_PATCHES) return 0;
    for (int i = 0; i < g_got_patch_count; ++i) {
        if (g_got_patches[i].slot == slot) return 0;
    }
    uintptr_t page = ((uintptr_t)slot) & ~0x3FFFULL;
    if (sceKernelMprotect((const void*)page, 0x4000, APX_PROT_RW) != 0) return 0;
    uintptr_t prev = __sync_val_compare_and_swap(slot, expected, replacement);
    if (prev == expected) {
        g_got_patches[g_got_patch_count].slot = slot;
        g_got_patches[g_got_patch_count].orig = expected;
        g_got_patches[g_got_patch_count].hook = replacement;
        g_got_patch_count++;
        return 1;
    }
    return 0;
}

static void scan_eboot_got_slots(void) {
    if (!p_k_mod_list || !p_k_mod_info || !p_k_vq) return;
    if (!p_scePadReadState_addr && !p_scePadRead_addr) return;

    uintptr_t rs_a = (uintptr_t)p_scePadReadState_addr;
    uintptr_t rs_b = (uintptr_t)p_scePadReadState_target;
    uintptr_t rd_a = (uintptr_t)p_scePadRead_addr;
    uintptr_t rd_b = (uintptr_t)p_scePadRead_target;

    OrbisKernelModule mods[64];
    size_t count = 0;
    if (p_k_mod_list(mods, 64, &count) != 0 || count == 0) return;

    uintptr_t target_base = g_apex_telem.eboot_base;
    for (size_t i = 0; i < count && g_got_patch_count < MAX_PAD_GOT_PATCHES; ++i) {
        OrbisKernelModuleInfo mi;
        memset(&mi, 0, sizeof(mi));
        mi.size = sizeof(mi);
        if (p_k_mod_info(mods[i], &mi) != 0) continue;

        int is_eboot = (i == 0);
        if (target_base != 0) {
            is_eboot = 0;
            for (uint32_t s = 0; s < mi.segmentCount && s < 4; ++s) {
                if ((uintptr_t)mi.segmentInfo[s].address == target_base) {
                    is_eboot = 1;
                    break;
                }
            }
        }
        if (!is_eboot) continue;

        for (uint32_t s = 0; s < mi.segmentCount && s < 4 && g_got_patch_count < MAX_PAD_GOT_PATCHES; ++s) {
            uintptr_t seg_start = (uintptr_t)mi.segmentInfo[s].address;
            uintptr_t seg_size  = (uintptr_t)mi.segmentInfo[s].size;
            if (seg_start < 0x10000ULL || seg_size == 0 || seg_size > 0x04000000ULL) continue;

            uintptr_t cur = seg_start & ~0x7ULL;
            uintptr_t end = seg_start + seg_size;
            while (cur < end && g_got_patch_count < MAX_PAD_GOT_PATCHES) {
                ApexVirtualQueryInfo vq;
                memset(&vq, 0, sizeof(vq));
                if (p_k_vq((const void*)cur, 0, &vq, sizeof(vq)) != 0 || vq.end <= cur) {
                    cur = (cur + 0x4000ULL) & ~0x3FFFULL;
                    continue;
                }
                uintptr_t region_end = (vq.end < end) ? vq.end : end;
                // Only scan readable, NON-executable pages (data / got.plt / relro)
                if ((vq.protection & 1) != 0 && (vq.protection & 4) == 0) {
                    for (uintptr_t p = cur; p + 8 <= region_end && g_got_patch_count < MAX_PAD_GOT_PATCHES; p += 8) {
                        uintptr_t val = *(const uintptr_t*)p;
                        if (val != 0) {
                            if (val == rs_a || (rs_b && val == rs_b)) {
                                record_and_swap_got_slot((uintptr_t*)p, val, (uintptr_t)hook_scePadReadState);
                            } else if (val == rd_a || (rd_b && val == rd_b)) {
                                record_and_swap_got_slot((uintptr_t*)p, val, (uintptr_t)hook_scePadRead);
                            }
                        }
                    }
                }
                cur = (region_end + 7ULL) & ~7ULL;
            }
        }
        break;
    }
}

// Note: scePadReadState / scePadRead in libScePad.sprx can be 7-byte stubs, so we NEVER
// inline-patch libScePad instructions. Instead we atomically swap eboot's 8-byte GOT/import
// pointers and follow any FF 25 [rip+disp] stub targets, while polling real unhooked APIs.
int apex_pad_install_hooks(void) {
    ensure_pad_apis();
    if (g_pad_handle < 0) {
        apex_pad_init();
    }
    resolve_stub_target(p_scePadReadState_addr, &p_scePadReadState_target);
    resolve_stub_target(p_scePadRead_addr,      &p_scePadRead_target);

    if (g_got_patch_count == 0) {
        scan_eboot_got_slots();
    }

    uint8_t s0[8] = {0};
    if (pad_vq_readable((uintptr_t)p_scePadReadState_addr, 8, NULL)) {
        memcpy(s0, p_scePadReadState_addr, 8);
    }

    char pmsg[128];
    snprintf(pmsg, sizeof(pmsg),
             "got=%d handle=%d rs=%p dst=%p b=%02X%02X%02X%02X%02X%02X",
             g_got_patch_count, (int)g_pad_handle,
             p_scePadReadState_addr, p_scePadReadState_target,
             s0[0], s0[1], s0[2], s0[3], s0[4], s0[5]);
    apex_crashlog_step("PAD_HOOKS", pmsg);
    return p_scePadReadState ? 0 : -1;
}

void apex_pad_remove_hooks(void) {
    for (int i = 0; i < g_got_patch_count; ++i) {
        if (g_got_patches[i].slot) {
            uintptr_t page = ((uintptr_t)g_got_patches[i].slot) & ~0x3FFFULL;
            sceKernelMprotect((const void*)page, 0x4000, APX_PROT_RW);
            __sync_val_compare_and_swap(g_got_patches[i].slot,
                                        g_got_patches[i].hook,
                                        g_got_patches[i].orig);
        }
    }
    g_got_patch_count = 0;
}

void apex_pad_init(void) {
    if (g_pad_handle >= 0) return;
    ensure_pad_apis();
    if (!p_sceUserServiceGetInitialUser) return;
    OrbisUserServiceUserId user_id = -1;
    if (p_sceUserServiceGetInitialUser(&user_id) == 0 && user_id >= 0) {
        int32_t h = p_scePadGetHandle ? p_scePadGetHandle(user_id, 0, 0) : -1;
        if (h < 0 && p_scePadOpen) h = p_scePadOpen(user_id, 0, 0, NULL);
        if (h >= 0) {
            g_pad_handle = h;
        }
    }
}

void apex_pad_shutdown(void) {
    apex_pad_remove_hooks();
    g_pad_handle        = -1;
    g_prev_buttons      = 0;
    g_held_buttons      = 0;
    g_combo_armed       = 0;
    g_capture_until     = 0;
    g_drain_after_close = 0;
}

uint32_t apex_pad_get_held_mask(void) {
    return g_held_buttons;
}

float apex_pad_cursor_x(void) { return g_cursor_x; }
float apex_pad_cursor_y(void) { return g_cursor_y; }
uint32_t apex_pad_cursor_move_seq(void) { return g_cursor_move_seq; }

int apex_pad_is_blocking_game_input(void) {
    return (g_got_patch_count > 0 && (g_apex.menu_open || g_drain_after_close)) ? 1 : 0;
}

void apex_pad_notify_menu_closed(uint64_t now_us) {
    g_drain_after_close = 1;
    g_drain_deadline_us = now_us + 350000ULL;
}

static void update_analog_cursor(uint8_t lx, uint8_t ly, uint64_t now_us) {
    if (!g_apex.menu_open) {
        g_last_cursor_us = now_us;
        return;
    }
    if (!g_pad_first_menu_open) {
        g_pad_first_menu_open = 1;
        g_cursor_x = (g_apex_screen_w > 100.0f) ? (g_apex_screen_w * 0.5f) : 960.0f;
        g_cursor_y = (g_apex_screen_h > 100.0f) ? (g_apex_screen_h * 0.5f) : 540.0f;
    }
    float dt = (g_last_cursor_us > 0 && now_us > g_last_cursor_us)
             ? fminf((float)(now_us - g_last_cursor_us) * 1e-6f, 0.05f) : 0.016f;
    g_last_cursor_us = now_us;

    float sx = ((float)lx - 127.5f) / 127.5f;
    float sy = ((float)ly - 127.5f) / 127.5f;
    float mag = sqrtf(sx * sx + sy * sy);
    if (mag <= 0.18f) return;

    float nx = sx / mag;
    float ny = sy / mag;
    float t  = fminf((mag - 0.18f) / 0.82f, 1.0f);
    float speed = 190.0f + 780.0f * t * t;
    float prev_x = g_cursor_x;
    float prev_y = g_cursor_y;
    g_cursor_x = apex_clamp_f32(g_cursor_x + nx * speed * dt, 8.0f, g_apex_screen_w - 8.0f);
    g_cursor_y = apex_clamp_f32(g_cursor_y + ny * speed * dt, 8.0f, g_apex_screen_h - 8.0f);
    if (fabsf(g_cursor_x - prev_x) > 0.05f || fabsf(g_cursor_y - prev_y) > 0.05f) {
        g_cursor_move_seq++;
    }
}

void apex_pad_feed_sample(uint32_t raw_buttons, uint8_t lx, uint8_t ly, uint8_t l2_analog, uint8_t r2_analog, uint64_t now_us) {
    if (l2_analog > 35) raw_buttons |= APX_PAD_L2;
    if (r2_analog > 35) raw_buttons |= APX_PAD_R2;
    g_held_buttons = raw_buttons & APX_PAD_ALLOWED_MASK;

    if (g_capture_phase != 0) {
        if (now_us >= g_capture_until) {
            g_capture_phase = 0;
            g_capture_until = 0;
            g_capture_accum = 0;
        } else {
            uint32_t filtered = g_held_buttons;
            if (g_capture_phase == 1) {
                // Wait for user to release the button used to click "Capture Bind"
                if (filtered == 0u) {
                    g_capture_phase = 2;
                    g_capture_until = now_us + 6000000ULL;
                    g_capture_accum = 0;
                }
            } else if (g_capture_phase == 2) {
                if (filtered != 0u) {
                    g_capture_accum    = filtered;
                    g_capture_press_us = now_us;
                    g_capture_phase    = 3;
                }
            } else if (g_capture_phase == 3) {
                g_capture_accum |= filtered;
                uint32_t a = 0, b = 0;
                int cnt = apex_pad_split_combo(g_capture_accum, &a, &b);
                int done = 0;
                if (cnt >= 2) {
                    done = 1;
                } else if (cnt == 1 && (filtered == 0u || (now_us - g_capture_press_us) >= 950000ULL)) {
                    done = 1;
                }
                if (done && cnt >= 1) {
                    uint32_t final_mask = a | b;
                    if (g_capture_target == 1) {
                        g_apex.aim_bind_mask = final_mask;
                        g_apex.aim_bind_mode = 0;
                    } else {
                        int pcount = (int)(sizeof(kBindPresets) / sizeof(kBindPresets[0]));
                        g_apex.menu_bind_mask   = final_mask;
                        g_apex.menu_bind_preset = -1;
                        for (int pi = 0; pi < pcount; ++pi) {
                            if (kBindPresets[pi] == final_mask) {
                                g_apex.menu_bind_preset = pi;
                                break;
                            }
                        }
                        g_combo_armed    = 1;
                        g_last_toggle_us = now_us;
                    }
                    g_capture_phase  = 0;
                    g_capture_until  = 0;
                    g_capture_accum  = 0;
                    char lbl[48];
                    apex_pad_format_combo(final_mask, lbl, sizeof(lbl));
                    apex_toast_push(g_apex_colors.accent,
                                    (g_capture_target == 1) ? "Aim bind set: %s" : "Menu bind set: %s", lbl);
                }
            }
            g_prev_buttons = filtered;
            return;
        }
    }

    uint32_t bind = g_apex.menu_bind_mask & APX_PAD_ALLOWED_MASK;
    if (bind == 0u) bind = APX_PAD_L1 | APX_PAD_R1;

    if ((g_held_buttons & bind) == bind) {
        if (!g_combo_armed && (now_us - g_last_toggle_us) > 280000ULL) {
            g_combo_armed    = 1;
            g_last_toggle_us = now_us;
            int was_open = g_apex.menu_open;
            g_apex.menu_open = !was_open;
            if (was_open && !g_apex.menu_open) {
                apex_pad_notify_menu_closed(now_us);
            }
            char mmsg[48];
            snprintf(mmsg, sizeof(mmsg), "open=%d bind=0x%X got=%d",
                     (int)g_apex.menu_open, (unsigned)bind, g_got_patch_count);
            apex_crashlog_step("PAD_MENU_TOGGLE", mmsg);
        }
    } else {
        g_combo_armed = 0;
    }

    if (g_apex.menu_open && g_apex.controller_nav) {
        update_analog_cursor(lx, ly, now_us);
    }
    g_prev_buttons = g_held_buttons;
}

void apex_pad_poll_and_dispatch(uint64_t now_us) {
    if (__sync_lock_test_and_set(&g_pad_poll_busy, 1) != 0) return;

    if (g_pad_handle < 0) {
        apex_pad_init();
        if (g_pad_handle < 0 || !p_scePadReadState) {
            __sync_lock_release(&g_pad_poll_busy);
            return;
        }
    }

    if (g_got_patch_count == 0 && g_got_retry_budget > 0 && now_us >= g_next_got_retry_us) {
        g_got_retry_budget--;
        g_next_got_retry_us = now_us + 2000000ULL;
        resolve_stub_target(p_scePadReadState_addr, &p_scePadReadState_target);
        resolve_stub_target(p_scePadRead_addr,      &p_scePadRead_target);
        scan_eboot_got_slots();
        if (g_got_patch_count > 0) {
            char rmsg[48];
            snprintf(rmsg, sizeof(rmsg), "got=%d", g_got_patch_count);
            apex_crashlog_step("PAD_GOT_RETRY_OK", rmsg);
        }
    }

    fn_pad_read_state_t orig = p_scePadReadState_target
        ? (fn_pad_read_state_t)p_scePadReadState_target
        : p_scePadReadState;
    if (!orig) {
        __sync_lock_release(&g_pad_poll_busy);
        return;
    }

    OrbisPadData pad;
    memset(&pad, 0, sizeof(pad));
    int32_t rc = orig(g_pad_handle, &pad);
    if (rc == 0) {
        if (!g_pad_first_logged) {
            g_pad_first_logged = 1;
            char bmsg[64];
            snprintf(bmsg, sizeof(bmsg), "rc=0 btns=0x%X lx=%u got=%d",
                     (unsigned)pad.buttons, (unsigned)pad.leftStick.x, g_got_patch_count);
            apex_crashlog_step("PAD_FIRST_READ", bmsg);
        }
        apex_pad_feed_sample(pad.buttons, pad.leftStick.x, pad.leftStick.y,
                             pad.analogButtons.l2, pad.analogButtons.r2, now_us);
    }
    __sync_lock_release(&g_pad_poll_busy);
}

void apex_pad_begin_target_capture(uint64_t now_us, int target_kind) {
    g_capture_target   = (target_kind == 1) ? 1 : 0;
    g_capture_accum    = 0;
    g_capture_press_us = 0;
    g_capture_phase    = (g_held_buttons != 0u) ? 1 : 2;
    g_capture_until    = now_us + 6000000ULL;
}

void apex_pad_begin_bind_capture(uint64_t now_us) {
    apex_pad_begin_target_capture(now_us, 0);
}

int apex_pad_is_capturing_bind(uint64_t now_us) {
    return (g_capture_phase != 0 && g_capture_until > now_us) ? 1 : 0;
}

int apex_pad_capture_state(uint64_t now_us) {
    if (g_capture_until <= now_us) return 0;
    return g_capture_phase;
}

int apex_pad_capture_target_state(uint64_t now_us, int target_kind) {
    if (g_capture_until <= now_us || g_capture_target != target_kind) return 0;
    return g_capture_phase;
}

void apex_pad_step_bind_preset(int dir) {
    int count = (int)(sizeof(kBindPresets) / sizeof(kBindPresets[0]));
    int cur = g_apex.menu_bind_preset;
    if (cur < 0 || cur >= count) {
        cur = 0;
        for (int i = 0; i < count; ++i) {
            if (kBindPresets[i] == g_apex.menu_bind_mask) { cur = i; break; }
        }
    }
    int next = (cur + dir + count) % count;
    g_apex.menu_bind_preset = next;
    g_apex.menu_bind_mask   = kBindPresets[next];
    g_combo_armed           = 1;
    g_last_toggle_us        = sceKernelGetProcessTime();
    char lbl[48];
    apex_pad_format_combo(g_apex.menu_bind_mask, lbl, sizeof(lbl));
    apex_toast_push(g_apex_colors.accent2, "Menu bind: %s", lbl);
}

void apex_pad_cycle_bind_preset(void) {
    apex_pad_step_bind_preset(1);
}

int apex_pad_split_combo(uint32_t mask, uint32_t* out_a, uint32_t* out_b) {
    static const uint32_t kOrder[] = {
        APX_PAD_L1, APX_PAD_R1, APX_PAD_L2, APX_PAD_R2,
        APX_PAD_L3, APX_PAD_R3, APX_PAD_TOUCH_PAD, APX_PAD_OPTIONS,
        APX_PAD_UP, APX_PAD_DOWN, APX_PAD_LEFT, APX_PAD_RIGHT,
        APX_PAD_TRIANGLE, APX_PAD_CIRCLE, APX_PAD_CROSS, APX_PAD_SQUARE
    };
    uint32_t a = 0, b = 0;
    int count = 0;
    for (int i = 0; i < (int)(sizeof(kOrder) / sizeof(kOrder[0])); ++i) {
        if (mask & kOrder[i]) {
            if (count == 0) a = kOrder[i];
            else if (count == 1) b = kOrder[i];
            count++;
            if (count >= 2) break;
        }
    }
    if (out_a) *out_a = a;
    if (out_b) *out_b = b;
    return count;
}

const char* apex_pad_button_short_label(uint32_t single_bit) {
    switch (single_bit) {
    case APX_PAD_L1:        return "L1";
    case APX_PAD_R1:        return "R1";
    case APX_PAD_L2:        return "L2";
    case APX_PAD_R2:        return "R2";
    case APX_PAD_L3:        return "L3";
    case APX_PAD_R3:        return "R3";
    case APX_PAD_TOUCH_PAD: return "PAD";
    case APX_PAD_OPTIONS:   return "OPT";
    case APX_PAD_UP:        return "UP";
    case APX_PAD_DOWN:      return "DN";
    case APX_PAD_LEFT:      return "LT";
    case APX_PAD_RIGHT:     return "RT";
    case APX_PAD_TRIANGLE:  return "TRI";
    case APX_PAD_CIRCLE:    return "CIR";
    case APX_PAD_CROSS:     return "CRS";
    case APX_PAD_SQUARE:    return "SQR";
    default:                return "BTN";
    }
}

void apex_pad_format_combo(uint32_t mask, char* out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    uint32_t a = 0, b = 0;
    int n = apex_pad_split_combo(mask, &a, &b);
    if (n <= 0) snprintf(out, out_sz, "Unbound");
    else if (n == 1) snprintf(out, out_sz, "%s", apex_pad_button_short_label(a));
    else snprintf(out, out_sz, "%s + %s", apex_pad_button_short_label(a), apex_pad_button_short_label(b));
}
