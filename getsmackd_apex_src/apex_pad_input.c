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
#include <Detour.h>
#include <orbis/libkernel.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>

static const uint32_t kBindPresets[] = {
    APX_PAD_L1 | APX_PAD_R1,
    APX_PAD_L3 | APX_PAD_R3,
    APX_PAD_TOUCH_PAD,
    APX_PAD_L1 | APX_PAD_UP,
    APX_PAD_R1 | APX_PAD_LEFT,
    APX_PAD_L1 | APX_PAD_L2,
};

static int32_t  g_pad_handle     = -1;
static uint32_t g_prev_buttons   = 0;
static uint32_t g_held_buttons   = 0;
static int      g_combo_armed    = 0;
static uint64_t g_last_toggle_us = 0;
static uint64_t g_capture_until  = 0;
static uint64_t g_capture_prev   = 0;
static float    g_cursor_x       = 960.0f;
static float    g_cursor_y       = 540.0f;
static uint64_t g_last_cursor_us = 0;

// Dynamic UserService & Pad imports (avoid static DT_NEEDED for unloaded game modules)
typedef int32_t (*fn_user_get_initial_t)(OrbisUserServiceUserId* userId);
typedef int32_t (*fn_pad_get_handle_t)(OrbisUserServiceUserId userId, int32_t type, int32_t index);
typedef int32_t (*fn_pad_open_t)(OrbisUserServiceUserId userId, int32_t type, int32_t index, const void* param);
typedef int32_t (*fn_pad_read_state_t)(int32_t handle, OrbisPadData* data);
typedef int32_t (*fn_pad_read_t)(int32_t handle, OrbisPadData* data, int32_t count);

static fn_user_get_initial_t p_sceUserServiceGetInitialUser = NULL;
static fn_pad_get_handle_t   p_scePadGetHandle              = NULL;
static fn_pad_open_t         p_scePadOpen                   = NULL;
static fn_pad_read_state_t   p_scePadReadState              = NULL;
static fn_pad_read_t         p_scePadRead                   = NULL;
static void*                 p_scePadReadState_addr         = NULL;
static void*                 p_scePadRead_addr              = NULL;

static Detour   g_pad_detour;
static Detour   g_pad_read_detour;
static int      g_pad_state_hooked = 0;
static int      g_pad_read_hooked  = 0;
static uint64_t g_last_hook_feed_us = 0;

static void ensure_pad_apis(void) {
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

static int32_t hook_scePadReadState(int32_t handle, OrbisPadData* data) {
    int32_t rc = Detour_Stub(&g_pad_detour, fn_pad_read_state_t, handle, data);
    if (rc == 0 && data) {
        uint64_t now = sceKernelGetProcessTime();
        if (g_pad_handle < 0 && handle >= 0) g_pad_handle = handle;
        g_last_hook_feed_us = now;
        apex_pad_feed_sample(data->buttons, data->leftStick.x, data->leftStick.y,
                             data->analogButtons.l2, data->analogButtons.r2, now);
    }
    return rc;
}

static int32_t hook_scePadRead(int32_t handle, OrbisPadData* data, int32_t count) {
    int32_t rc = Detour_Stub(&g_pad_read_detour, fn_pad_read_t, handle, data, count);
    if (rc > 0 && data) {
        uint64_t now = sceKernelGetProcessTime();
        if (g_pad_handle < 0 && handle >= 0) g_pad_handle = handle;
        g_last_hook_feed_us = now;
        apex_pad_feed_sample(data[0].buttons, data[0].leftStick.x, data[0].leftStick.y,
                             data[0].analogButtons.l2, data[0].analogButtons.r2, now);
    }
    return rc;
}

int apex_pad_install_hooks(void) {
    ensure_pad_apis();
    if (!g_pad_state_hooked && p_scePadReadState_addr) {
        Detour_Construct(&g_pad_detour, DetourMode_x64);
        Detour_DetourFunction(&g_pad_detour, (uint64_t)(uintptr_t)p_scePadReadState_addr, (void*)hook_scePadReadState);
        g_pad_state_hooked = 1;
    }
    if (!g_pad_read_hooked && p_scePadRead_addr) {
        Detour_Construct(&g_pad_read_detour, DetourMode_x64);
        Detour_DetourFunction(&g_pad_read_detour, (uint64_t)(uintptr_t)p_scePadRead_addr, (void*)hook_scePadRead);
        g_pad_read_hooked = 1;
    }
    if (g_pad_state_hooked || g_pad_read_hooked) {
        char pmsg[64];
        snprintf(pmsg, sizeof(pmsg), "readState=%d read=%d handle=%d",
                 g_pad_state_hooked, g_pad_read_hooked, (int)g_pad_handle);
        apex_crashlog_step("PAD_HOOKS", pmsg);
        return 0;
    }
    return -1;
}

void apex_pad_remove_hooks(void) {
    if (g_pad_state_hooked) {
        Detour_RestoreFunction(&g_pad_detour);
        Detour_Destroy(&g_pad_detour);
        g_pad_state_hooked = 0;
    }
    if (g_pad_read_hooked) {
        Detour_RestoreFunction(&g_pad_read_detour);
        Detour_Destroy(&g_pad_read_detour);
        g_pad_read_hooked = 0;
    }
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
    g_pad_handle     = -1;
    g_prev_buttons   = 0;
    g_held_buttons   = 0;
    g_combo_armed    = 0;
    g_capture_until  = 0;
}

uint32_t apex_pad_get_held_mask(void) {
    return g_held_buttons;
}

float apex_pad_cursor_x(void) { return g_cursor_x; }
float apex_pad_cursor_y(void) { return g_cursor_y; }

static void update_analog_cursor(uint8_t lx, uint8_t ly, uint64_t now_us) {
    if (!g_apex.menu_open) {
        g_last_cursor_us = now_us;
        return;
    }
    float dt = (g_last_cursor_us > 0 && now_us > g_last_cursor_us)
             ? fminf((float)(now_us - g_last_cursor_us) * 1e-6f, 0.05f) : 0.016f;
    g_last_cursor_us = now_us;

    float sx = ((float)lx - 128.0f) / 127.0f;
    float sy = ((float)ly - 128.0f) / 127.0f;
    float mag = sqrtf(sx * sx + sy * sy);
    if (mag <= 0.22f) return;

    float nx = sx / mag;
    float ny = sy / mag;
    float t  = fminf((mag - 0.22f) / 0.78f, 1.0f);
    float speed = 180.0f + 720.0f * t * t;
    g_cursor_x = apex_clamp_f32(g_cursor_x + nx * speed * dt, 12.0f, g_apex_screen_w - 12.0f);
    g_cursor_y = apex_clamp_f32(g_cursor_y + ny * speed * dt, 12.0f, g_apex_screen_h - 12.0f);
}

void apex_pad_feed_sample(uint32_t raw_buttons, uint8_t lx, uint8_t ly, uint8_t l2_analog, uint8_t r2_analog, uint64_t now_us) {
    if (l2_analog > 110) raw_buttons |= APX_PAD_L2;
    if (r2_analog > 110) raw_buttons |= APX_PAD_R2;
    g_held_buttons = raw_buttons & APX_PAD_ALLOWED_MASK;

    if (g_capture_until > now_us) {
        uint32_t filtered = g_held_buttons;
        uint32_t newly_pressed = filtered & ~g_capture_prev;
        g_capture_prev = filtered;
        if (filtered != 0u && newly_pressed != 0u) {
            uint32_t a = 0, b = 0;
            if (apex_pad_split_combo(filtered, &a, &b) >= 1) {
                g_apex.menu_bind_mask = a | b;
                g_capture_until = 0;
                char lbl[48];
                apex_pad_format_combo(g_apex.menu_bind_mask, lbl, sizeof(lbl));
                apex_toast_push(g_apex_colors.accent, "Menu bind updated: %s", lbl);
            }
        }
        g_prev_buttons = filtered;
        return;
    }

    uint32_t bind = g_apex.menu_bind_mask & APX_PAD_ALLOWED_MASK;
    if (bind == 0u) bind = APX_PAD_L1 | APX_PAD_R1;

    if ((g_held_buttons & bind) == bind) {
        if (!g_combo_armed && (now_us - g_last_toggle_us) > 280000ULL) {
            g_combo_armed    = 1;
            g_last_toggle_us = now_us;
            g_apex.menu_open = !g_apex.menu_open;
            char mmsg[48];
            snprintf(mmsg, sizeof(mmsg), "open=%d bind=0x%X", (int)g_apex.menu_open, (unsigned)bind);
            apex_crashlog_step("PAD_MENU_TOGGLE", mmsg);
        }
    } else {
        g_combo_armed = 0;
    }

    if (g_apex.menu_open && g_apex.controller_nav) {
        uint32_t rising = g_held_buttons & ~g_prev_buttons;
        if (rising & APX_PAD_L1) {
            g_apex.active_tab = (g_apex.active_tab + 3) % 4;
        }
        if (rising & APX_PAD_R1) {
            g_apex.active_tab = (g_apex.active_tab + 1) % 4;
        }
        if (rising & APX_PAD_CIRCLE) {
            g_apex.menu_open = 0;
        }
        update_analog_cursor(lx, ly, now_us);
    }
    g_prev_buttons = g_held_buttons;
}

void apex_pad_poll_and_dispatch(uint64_t now_us) {
    if ((g_pad_state_hooked || g_pad_read_hooked) &&
        g_last_hook_feed_us > 0 && (now_us - g_last_hook_feed_us) < 150000ULL) {
        return;
    }
    if (g_pad_handle < 0) {
        apex_pad_init();
        if (g_pad_handle < 0) return;
    }
    if (!p_scePadReadState) return;
    OrbisPadData pad;
    memset(&pad, 0, sizeof(pad));
    if (p_scePadReadState(g_pad_handle, &pad) != 0) return;
    apex_pad_feed_sample(pad.buttons, pad.leftStick.x, pad.leftStick.y,
                         pad.analogButtons.l2, pad.analogButtons.r2, now_us);
}

void apex_pad_begin_bind_capture(uint64_t now_us) {
    g_capture_until = now_us + 5000000ULL;
    g_capture_prev  = g_held_buttons;
}

int apex_pad_is_capturing_bind(uint64_t now_us) {
    return (g_capture_until > now_us) ? 1 : 0;
}

void apex_pad_cycle_bind_preset(void) {
    int count = (int)(sizeof(kBindPresets) / sizeof(kBindPresets[0]));
    g_apex.menu_bind_preset = (g_apex.menu_bind_preset + 1) % count;
    g_apex.menu_bind_mask   = kBindPresets[g_apex.menu_bind_preset];
    char lbl[48];
    apex_pad_format_combo(g_apex.menu_bind_mask, lbl, sizeof(lbl));
    apex_toast_push(g_apex_colors.accent2, "Menu bind: %s", lbl);
}

int apex_pad_split_combo(uint32_t mask, uint32_t* out_a, uint32_t* out_b) {
    static const uint32_t kOrder[] = {
        APX_PAD_L1, APX_PAD_R1, APX_PAD_L2, APX_PAD_R2,
        APX_PAD_L3, APX_PAD_R3, APX_PAD_TOUCH_PAD,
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
