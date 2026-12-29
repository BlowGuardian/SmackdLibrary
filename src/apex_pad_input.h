// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_pad_input.h
// C11 / apex_pad_input.h / PS4 Orbis PRX / #GetSmackd Apex Legends

#ifndef APEX_PAD_INPUT_H
#define APEX_PAD_INPUT_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define APX_PAD_L3        (1u << 1)
#define APX_PAD_R3        (1u << 2)
#define APX_PAD_OPTIONS   (1u << 3)
#define APX_PAD_UP        (1u << 4)
#define APX_PAD_RIGHT     (1u << 5)
#define APX_PAD_DOWN      (1u << 6)
#define APX_PAD_LEFT      (1u << 7)
#define APX_PAD_L2        (1u << 8)
#define APX_PAD_R2        (1u << 9)
#define APX_PAD_L1        (1u << 10)
#define APX_PAD_R1        (1u << 11)
#define APX_PAD_TRIANGLE  (1u << 12)
#define APX_PAD_CIRCLE    (1u << 13)
#define APX_PAD_CROSS     (1u << 14)
#define APX_PAD_SQUARE    (1u << 15)
#define APX_PAD_TOUCH_PAD (1u << 20)

#define APX_PAD_ALLOWED_MASK \
    (APX_PAD_L3 | APX_PAD_R3 | APX_PAD_OPTIONS | APX_PAD_UP | APX_PAD_RIGHT | APX_PAD_DOWN | APX_PAD_LEFT | \
     APX_PAD_L2 | APX_PAD_R2 | APX_PAD_L1 | APX_PAD_R1 | APX_PAD_TRIANGLE | APX_PAD_CIRCLE | \
     APX_PAD_CROSS | APX_PAD_SQUARE | APX_PAD_TOUCH_PAD)

void apex_pad_init(void);
void apex_pad_shutdown(void);

// Polls controller or updates state inside hooked scePadRead/scePadReadState
uint32_t apex_pad_get_held_mask(void);
void apex_pad_feed_sample(uint32_t raw_buttons, uint8_t lx, uint8_t ly, uint8_t l2_analog, uint8_t r2_analog, uint64_t now_us);
void apex_pad_poll_and_dispatch(uint64_t now_us);

void apex_pad_begin_bind_capture(uint64_t now_us);
void apex_pad_begin_target_capture(uint64_t now_us, int target_kind);
int  apex_pad_is_capturing_bind(uint64_t now_us);
int  apex_pad_capture_state(uint64_t now_us);
int  apex_pad_capture_target_state(uint64_t now_us, int target_kind);
void apex_pad_cycle_bind_preset(void);
void apex_pad_step_bind_preset(int dir);

int  apex_pad_split_combo(uint32_t mask, uint32_t* out_a, uint32_t* out_b);
const char* apex_pad_button_short_label(uint32_t single_bit);
void apex_pad_format_combo(uint32_t mask, char* out, size_t out_sz);

// Cursor coordinates driven by left analog stick while menu is open
float    apex_pad_cursor_x(void);
float    apex_pad_cursor_y(void);
uint32_t apex_pad_cursor_move_seq(void);
void     apex_pad_notify_menu_closed(uint64_t now_us);
int      apex_pad_is_blocking_game_input(void);

// Safe eboot GOT/import pad hook management (blocks game input while menu is open)
int  apex_pad_install_hooks(void);
void apex_pad_remove_hooks(void);

#ifdef __cplusplus
}
#endif

#endif // APEX_PAD_INPUT_H
