// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_render_bridge.h
// C11 / apex_render_bridge.h / PS4 Orbis PRX / #GetSmackd Apex Legends

#ifndef APEX_RENDER_BRIDGE_H
#define APEX_RENDER_BRIDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum ApexRenderBackend {
    APEX_BACKEND_NONE = 0,
    APEX_BACKEND_SOFTWARE_FB = 1,
    APEX_BACKEND_GNM_HOOK = 2,
    APEX_BACKEND_VGUI_SURFACE = 3
} ApexRenderBackend;

int  apex_bridge_setup(void);
void apex_bridge_shutdown(void);
int  apex_bridge_is_ready(void);
void apex_bridge_set_font(int font_idx);
float apex_bridge_dpi_scale(void);

void apex_bridge_begin_frame(uint32_t width, uint32_t height, float delta_sec);
void apex_bridge_end_frame(void* video_surface_addr, uint32_t pitch_px);
void apex_bridge_end_frame_vgui(uintptr_t eboot_base, void* surf, uint16_t default_font);
void apex_bridge_get_vgui_stats(uint32_t* out_rects, uint32_t* out_texts, uint32_t* out_api_mask);

// Direct ImDrawList overlay helpers (ABGR uint32)
void apex_overlay_line(float x1, float y1, float x2, float y2, uint32_t abgr, float thickness);
void apex_overlay_rect(float x, float y, float w, float h, uint32_t abgr, float thickness, int filled);
void apex_overlay_circle(float cx, float cy, float radius, uint32_t abgr, int segments, float thickness);
void apex_overlay_circle_filled(float cx, float cy, float radius, uint32_t abgr, int segments);
void apex_overlay_text(float x, float y, const char* text, uint32_t abgr);
void apex_overlay_text_ex(float x, float y, const char* text, uint32_t abgr, int outline);
void apex_overlay_radar_disc(float cx, float cy, float radius, uint32_t fill_abgr, uint32_t border_abgr);
void apex_overlay_loot_tag(float x, float y, const char* rarity_lbl, const char* text, uint32_t rarity_abgr, int outline);

// VGUI hardware-textured rounded corners & outlines
void apex_ui_add_rounded_filled(void* im_draw_list, float x0, float y0, float x1, float y1, uint32_t abgr, float rounding);
void apex_ui_add_rounded_outline(void* im_draw_list, float x0, float y0, float x1, float y1, uint32_t abgr, float rounding, float thickness);
void apex_ui_add_line(void* im_draw_list, float x0, float y0, float x1, float y1, uint32_t abgr, float thickness);
void apex_ui_add_text(void* im_draw_list, float x, float y, uint32_t abgr, const char* text);
void apex_ui_flush_text(void* im_draw_list);
int  apex_ui_draw_ps_icon(void* im_draw_list, float cx, float cy, float scale, uint32_t btn_bit, uint32_t tint_abgr);
float apex_ui_ps_icon_width(float scale, uint32_t btn_bit);

const char* apex_bridge_status(void);
ApexRenderBackend apex_bridge_backend(void);

#ifdef __cplusplus
}
#endif

#endif // APEX_RENDER_BRIDGE_H
