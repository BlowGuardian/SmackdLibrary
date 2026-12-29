// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_render_bridge.cpp
// C++17 / apex_render_bridge.cpp / PS4 Orbis PRX / #GetSmackd Apex Legends

#include "apex_render_bridge.h"
#include "apex_offsets.h"
#include "apex_pad_input.h"
#include "apex_state.h"
#include "imgui/imgui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if __has_include("g_font_satoshi.h")
#include "g_font_satoshi.h"
#define APEX_HAS_SATOSHI 1
#endif
#if __has_include("g_font_tajawal.h")
#include "g_font_tajawal.h"
#define APEX_HAS_TAJAWAL 1
#endif
#if __has_include("g_font_rajdhani.h")
#include "g_font_rajdhani.h"
#define APEX_HAS_RAJDHANI 1
#endif
#if __has_include("g_ps_btn_icons.h")
#include "g_ps_btn_icons.h"
#define APEX_HAS_PS_ICONS 1
#endif

static int               g_ready          = 0;
static ImGuiContext*     g_ctx            = nullptr;
static ApexRenderBackend g_backend        = APEX_BACKEND_NONE;
static ImFont*           g_fonts[APEX_FONT_COUNT]{};
static int               g_active_font    = APEX_FONT_SATOSHI;
static unsigned char*    g_atlas_rgba     = nullptr;
static int               g_atlas_w        = 0;
static int               g_atlas_h        = 0;
static char              g_status[64]     = "Init";

struct GlyphUvEntry {
    float    u0, v0, u1, v1;
    uint16_t ax0, ay0;
    uint8_t  gw, gh;
    int8_t   font_slot;
    char     ch;
};

struct VguiShapeCmd {
    uint8_t  kind; // 0 = filled rounded, 1 = outline rounded, 2 = native hw line, 3 = ps icon, 4 = radar tex
    float    x0, y0, x1, y1;
    uint32_t col;
    float    rounding;
    float    thickness;
};

static constexpr uint32_t  VGUI_SHAPE_CAP    = 4096u;
static constexpr uint32_t  VGUI_TEXT_CAP     = 1536u;
static constexpr uint32_t  VGUI_BG_SHAPE_MAX = 2048u;
static constexpr uint32_t  VGUI_BG_TEXT_MAX  = 640u;
static constexpr uintptr_t VGUI_TEXT_CB_BASE = 0x10000u;
static constexpr uintptr_t VGUI_FLUSH_CB_VAL = 0x20000u;

struct VguiTextCmd {
    float    x, y;
    uint32_t col;
    char     text[96];
};

static GlyphUvEntry      g_glyph_uvs[APEX_FONT_COUNT * 112];
static int               g_glyph_uv_count    = 0;
static VguiShapeCmd      g_ui_shapes[VGUI_SHAPE_CAP];
static uint32_t          g_ui_shape_count    = 0;
static VguiTextCmd       g_ui_texts[VGUI_TEXT_CAP];
static uint32_t          g_ui_text_count     = 0;
static int               g_has_colored_text  = 0;

static int               g_tex_init_tried    = 0;
static int               g_tex_ready         = 0;
static int               g_tex_uploaded_font = -1;
static int32_t           g_tex_corner_fill[4]{};
static int32_t           g_tex_corner_ring[4]{};
static int32_t           g_tex_radar_disc    = 0;
static int32_t           g_tex_radar_ring    = 0;
static int32_t           g_tex_glyphs[96]{};
#ifdef APEX_HAS_PS_ICONS
static int32_t           g_tex_ps_icons[APX_PS_ICON_COUNT]{};
static int               g_ps_icons_ready    = 0;
#endif

static uint32_t          g_vgui_last_rects   = 0;
static uint32_t          g_vgui_last_texts   = 0;
static uint32_t          g_vgui_last_apis    = 0;

static inline void blend_pixel_bgra(uint8_t* dst_px, uint32_t col_abgr, float cov) {
    uint8_t src_a = (uint8_t)((col_abgr >> 24) & 0xFFu);
    float a = ((float)src_a / 255.0f) * cov;
    if (a <= 0.002f) return;
    uint8_t sr = (uint8_t)(col_abgr & 0xFFu);
    uint8_t sg = (uint8_t)((col_abgr >> 8) & 0xFFu);
    uint8_t sb = (uint8_t)((col_abgr >> 16) & 0xFFu);
    if (a >= 0.996f) {
        dst_px[0] = sb;
        dst_px[1] = sg;
        dst_px[2] = sr;
        dst_px[3] = 255;
        return;
    }
    float inv = 1.0f - a;
    dst_px[0] = (uint8_t)((float)sb * a + (float)dst_px[0] * inv);
    dst_px[1] = (uint8_t)((float)sg * a + (float)dst_px[1] * inv);
    dst_px[2] = (uint8_t)((float)sr * a + (float)dst_px[2] * inv);
    dst_px[3] = 255;
}

static uint32_t mul_abgr(uint32_t c0, uint32_t c1) {
    uint32_t r = ((c0 & 0xFFu) * (c1 & 0xFFu)) / 255u;
    uint32_t g = (((c0 >> 8) & 0xFFu) * ((c1 >> 8) & 0xFFu)) / 255u;
    uint32_t b = (((c0 >> 16) & 0xFFu) * ((c1 >> 16) & 0xFFu)) / 255u;
    uint32_t a = (((c0 >> 24) & 0xFFu) * ((c1 >> 24) & 0xFFu)) / 255u;
    return (a << 24) | (b << 16) | (g << 8) | r;
}

static void raster_triangle(
    uint8_t* fb,
    uint32_t fb_w,
    uint32_t fb_h,
    uint32_t pitch_px,
    const ImVec4& clip,
    const ImDrawVert& v0,
    const ImDrawVert& v1,
    const ImDrawVert& v2) {
    float area = (v1.pos.x - v0.pos.x) * (v2.pos.y - v0.pos.y) -
                 (v2.pos.x - v0.pos.x) * (v1.pos.y - v0.pos.y);
    if (fabsf(area) < 0.001f) return;
    float inv_area = 1.0f / area;

    int x_min = (int)floorf(fminf(v0.pos.x, fminf(v1.pos.x, v2.pos.x)));
    int x_max = (int)ceilf (fmaxf(v0.pos.x, fmaxf(v1.pos.x, v2.pos.x)));
    int y_min = (int)floorf(fminf(v0.pos.y, fminf(v1.pos.y, v2.pos.y)));
    int y_max = (int)ceilf (fmaxf(v0.pos.y, fmaxf(v1.pos.y, v2.pos.y)));

    int cx0 = (int)clip.x; if (cx0 < 0) cx0 = 0;
    int cy0 = (int)clip.y; if (cy0 < 0) cy0 = 0;
    int cx1 = (int)clip.z; if (cx1 > (int)fb_w) cx1 = (int)fb_w;
    int cy1 = (int)clip.w; if (cy1 > (int)fb_h) cy1 = (int)fb_h;

    if (x_min < cx0) x_min = cx0;
    if (y_min < cy0) y_min = cy0;
    if (x_max > cx1 - 1) x_max = cx1 - 1;
    if (y_max > cy1 - 1) y_max = cy1 - 1;
    if (x_min > x_max || y_min > y_max) return;

    bool textured = (g_atlas_rgba != nullptr && g_atlas_w > 0 && g_atlas_h > 0);
    for (int y = y_min; y <= y_max; ++y) {
        float py = (float)y + 0.5f;
        uint8_t* row = fb + (size_t)y * pitch_px * 4u;
        for (int x = x_min; x <= x_max; ++x) {
            float px = (float)x + 0.5f;
            float w0 = ((v1.pos.x - px) * (v2.pos.y - py) - (v2.pos.x - px) * (v1.pos.y - py)) * inv_area;
            float w1 = ((v2.pos.x - px) * (v0.pos.y - py) - (v0.pos.x - px) * (v2.pos.y - py)) * inv_area;
            float w2 = 1.0f - w0 - w1;
            if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;

            uint32_t col = v0.col;
            if (textured) {
                float u = w0 * v0.uv.x + w1 * v1.uv.x + w2 * v2.uv.x;
                float v = w0 * v0.uv.y + w1 * v1.uv.y + w2 * v2.uv.y;
                int tx = (int)(u * (float)g_atlas_w);
                int ty = (int)(v * (float)g_atlas_h);
                if (tx >= 0 && tx < g_atlas_w && ty >= 0 && ty < g_atlas_h) {
                    const uint8_t* tp = g_atlas_rgba + ((size_t)ty * (size_t)g_atlas_w + (size_t)tx) * 4u;
                    uint32_t tcol = ((uint32_t)tp[3] << 24) | ((uint32_t)tp[2] << 16) | ((uint32_t)tp[1] << 8) | tp[0];
                    col = mul_abgr(col, tcol);
                }
            }
            blend_pixel_bgra(row + (size_t)x * 4u, col, 1.0f);
        }
    }
}

extern "C" {

float apex_bridge_dpi_scale(void) {
    float s = g_apex_screen_h / 1080.0f;
    if (s < 0.85f) s = 0.85f;
    if (s > 1.75f) s = 1.75f;
    return s;
}

int apex_bridge_setup(void) {
    if (g_ready) return 0;

    IMGUI_CHECKVERSION();
    g_ctx = ImGui::CreateContext();
    if (!g_ctx) {
        snprintf(g_status, sizeof(g_status), "Ctx Failed");
        return -1;
    }

    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    io.Fonts->Flags |= ImFontAtlasFlags_NoBakedLines;

    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = false;
    cfg.OversampleH          = 1;
    cfg.OversampleV          = 1;
    cfg.PixelSnapH           = true;
    cfg.RasterizerMultiply   = 1.15f;

#ifdef APEX_HAS_SATOSHI
    g_fonts[APEX_FONT_SATOSHI] = io.Fonts->AddFontFromMemoryTTF((void*)g_font_satoshi, (int)g_font_satoshi_len, 18.0f, &cfg);
#endif
#ifdef APEX_HAS_TAJAWAL
    g_fonts[APEX_FONT_TAJAWAL] = io.Fonts->AddFontFromMemoryTTF((void*)g_font_tajawal, (int)g_font_tajawal_len, 18.0f, &cfg);
#endif
#ifdef APEX_HAS_RAJDHANI
    g_fonts[APEX_FONT_RAJDHANI] = io.Fonts->AddFontFromMemoryTTF((void*)g_font_rajdhani, (int)g_font_rajdhani_len, 17.5f, &cfg);
#endif
    ImFont* def_font = io.Fonts->AddFontDefault();
    for (int i = 0; i < APEX_FONT_COUNT; ++i) {
        if (!g_fonts[i]) g_fonts[i] = def_font;
    }

    unsigned char* pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    if (pixels && w > 0 && h > 0) {
        size_t bytes = (size_t)w * (size_t)h * 4u;
        g_atlas_rgba = (unsigned char*)malloc(bytes);
        if (g_atlas_rgba) {
            memcpy(g_atlas_rgba, pixels, bytes);
            g_atlas_w = w;
            g_atlas_h = h;
        }
        io.Fonts->SetTexID((ImTextureID)(uintptr_t)1);
    }

    g_glyph_uv_count = 0;
    ImFont* seen_fonts[APEX_FONT_COUNT]{};
    int seen_count = 0;
    for (int fi = 0; fi < APEX_FONT_COUNT; ++fi) {
        ImFont* f = g_fonts[fi];
        if (!f) continue;
        bool dup = false;
        for (int sj = 0; sj < seen_count; ++sj) {
            if (seen_fonts[sj] == f) { dup = true; break; }
        }
        if (dup) continue;
        seen_fonts[seen_count++] = f;
        for (int gi = 0; gi < f->Glyphs.Size && g_glyph_uv_count < (int)(sizeof(g_glyph_uvs) / sizeof(g_glyph_uvs[0])); ++gi) {
            const ImFontGlyph& g = f->Glyphs[gi];
            if (g.Codepoint >= 0x20 && g.Codepoint <= 0x7E && (g.U1 > g.U0 || g.V1 > g.V0)) {
                uint16_t ax0 = 0, ay0 = 0;
                uint8_t  gw = 0, gh = 0;
                if (g_atlas_rgba && g_atlas_w > 0 && g_atlas_h > 0) {
                    int x0 = (int)floorf(g.U0 * (float)g_atlas_w + 0.1f);
                    int y0 = (int)floorf(g.V0 * (float)g_atlas_h + 0.1f);
                    int x1 = (int)ceilf (g.U1 * (float)g_atlas_w - 0.1f);
                    int y1 = (int)ceilf (g.V1 * (float)g_atlas_h - 0.1f);
                    if (x0 < 0) x0 = 0;
                    if (y0 < 0) y0 = 0;
                    if (x1 > g_atlas_w) x1 = g_atlas_w;
                    if (y1 > g_atlas_h) y1 = g_atlas_h;
                    int lw = x1 - x0;
                    int lh = y1 - y0;
                    if (lw > 0 && lh > 0 && lw < 64 && lh < 64) {
                        ax0 = (uint16_t)x0;
                        ay0 = (uint16_t)y0;
                        gw  = (uint8_t)lw;
                        gh  = (uint8_t)lh;
                    }
                }
                g_glyph_uvs[g_glyph_uv_count++] = GlyphUvEntry{
                    g.U0, g.V0, g.U1, g.V1, ax0, ay0, gw, gh, (int8_t)fi, (char)g.Codepoint
                };
            }
        }
    }

    ImGui::StyleColorsDark();
    ImGuiStyle& st = ImGui::GetStyle();
    st.AntiAliasedFill        = false;
    st.AntiAliasedLines       = false;
    st.AntiAliasedLinesUseTex = false;
    g_backend = APEX_BACKEND_VGUI_SURFACE;
    g_ready   = 1;
    snprintf(g_status, sizeof(g_status), "ImGui Ready");
    return 0;
}

void apex_bridge_shutdown(void) {
    if (g_atlas_rgba) {
        free(g_atlas_rgba);
        g_atlas_rgba = nullptr;
    }
    g_atlas_w = 0;
    g_atlas_h = 0;
    if (g_ctx) {
        ImGui::DestroyContext(g_ctx);
        g_ctx = nullptr;
    }
    memset(g_fonts, 0, sizeof(g_fonts));
    g_backend = APEX_BACKEND_NONE;
    g_ready   = 0;
    snprintf(g_status, sizeof(g_status), "Shutdown");
}

int apex_bridge_is_ready(void) { return g_ready; }
const char* apex_bridge_status(void) { return g_status; }
ApexRenderBackend apex_bridge_backend(void) { return g_backend; }

void apex_bridge_set_font(int font_idx) {
    if (font_idx >= 0 && font_idx < APEX_FONT_COUNT && g_fonts[font_idx]) {
        g_active_font = font_idx;
        if (g_ctx) ImGui::GetIO().FontDefault = g_fonts[font_idx];
    }
}

void apex_bridge_begin_frame(uint32_t width, uint32_t height, float delta_sec) {
    if (!g_ready && apex_bridge_setup() != 0) return;
    g_apex_screen_w = (float)(width > 0 ? width : 1920u);
    g_apex_screen_h = (float)(height > 0 ? height : 1080u);
    g_ui_shape_count = 0;
    g_ui_text_count  = 0;

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(g_apex_screen_w, g_apex_screen_h);
    io.DeltaTime   = (delta_sec > 0.0005f && delta_sec < 0.25f) ? delta_sec : (1.0f / 60.0f);
    if (g_apex.menu_open) {
        uint32_t held = apex_pad_get_held_mask();
        io.AddMousePosEvent(apex_pad_cursor_x(), apex_pad_cursor_y());
        io.AddMouseButtonEvent(0, (held & (APX_PAD_CROSS | APX_PAD_R2)) != 0);
    } else {
        io.AddMouseButtonEvent(0, false);
    }
    apex_bridge_set_font(g_apex.font_id);
    ImGui::NewFrame();
}

void apex_bridge_end_frame(void* video_surface_addr, uint32_t pitch_px) {
    if (!g_ready) return;
    ImGui::Render();
    ImDrawData* dd = ImGui::GetDrawData();
    if (!dd || !video_surface_addr || pitch_px < 640u || pitch_px > 4096u) return;

    uint32_t w = (uint32_t)g_apex_screen_w;
    uint32_t h = (uint32_t)g_apex_screen_h;
    if (w < 640u || w > 3840u || h < 480u || h > 2160u) return;

    // Probe start & end of surface via sceKernelVirtualQuery before touching pixels
    uint32_t probe = 0;
    uint8_t* fb = reinterpret_cast<uint8_t*>(video_surface_addr);
    size_t surface_bytes = (size_t)h * (size_t)pitch_px * 4u;
    if (!apex_safe_read(fb, &probe, sizeof(probe)) ||
        !apex_safe_read(fb + surface_bytes - 4u, &probe, sizeof(probe))) {
        return;
    }

    for (int n = 0; n < dd->CmdListsCount; ++n) {
        const ImDrawList* cl = dd->CmdLists[n];
        for (int cmd_i = 0; cmd_i < cl->CmdBuffer.Size; ++cmd_i) {
            const ImDrawCmd& cmd = cl->CmdBuffer[cmd_i];
            if (cmd.UserCallback) {
                cmd.UserCallback(cl, &cmd);
                continue;
            }
            for (unsigned int idx = 0; idx + 2 < cmd.ElemCount; idx += 3) {
                const ImDrawVert& v0 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 0]];
                const ImDrawVert& v1 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 1]];
                const ImDrawVert& v2 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 2]];
                raster_triangle(fb, w, h, pitch_px, cmd.ClipRect, v0, v1, v2);
            }
        }
    }
}

struct alignas(16) VguiTextParams {
    float    rgba[4];     // +0x00: [0..1] RGBA color
    float    pad10[3];    // +0x10
    float    m00;         // +0x1C: 1.0f
    float    pad20[3];    // +0x20
    float    m11;         // +0x2C: 1.0f
    float    pad30[3];    // +0x30
    float    m22;         // +0x3C: 1.0f
    float    clip_x;      // +0x40
    float    clip_y;      // +0x44
    float    clip_w;      // +0x48
    float    clip_h;      // +0x4C
    float    x;           // +0x50
    float    y;           // +0x54
    float    size;        // +0x58
    float    max_w;       // +0x5C: FLT_MAX
    uint32_t flags;       // +0x60: 0
    float    alpha_scale; // +0x64: 255.0f
};

typedef void    (*fn_vgui_set_color_t)(void* surf, int r, int g, int b, int a);
typedef void    (*fn_vgui_rect_t)(void* surf, int x0, int y0, int x1, int y1);
typedef void    (*fn_vgui_line_t)(void* surf, int x0, int y0, int x1, int y1);
typedef void    (*fn_vgui_text_styled_t)(void* surf, const char* style_name, const char* text, const VguiTextParams* params);
typedef void    (*fn_vgui_flush_text_t)(void* surf);
typedef void    (*fn_vgui_colored_text_t)(void* surf, uint32_t font, int font_height, int x, int y, int r, int g, int b, int a, const char* fmt, ...);
typedef int32_t (*fn_vgui_create_tex_t)(void* surf, int procedural);
typedef void    (*fn_vgui_set_tex_rgba_t)(void* surf, int tex_id, const unsigned char* rgba, int w, int h);
typedef void    (*fn_vgui_set_tex_t)(void* surf, int tex_id);
typedef void    (*fn_vgui_tex_rect_t)(void* surf, int x0, int y0, int x1, int y1);

static constexpr uint32_t VGUI_MAX_RECTS_PER_FRAME = 8192u;
static constexpr uint32_t VGUI_MAX_TEXTS_PER_FRAME = 8192u;

struct VguiSurfaceApi {
    void*                  surf;
    fn_vgui_set_color_t    set_color;
    fn_vgui_rect_t         filled_rect;
    fn_vgui_text_styled_t  text_styled;
    fn_vgui_flush_text_t   flush_text;
    fn_vgui_colored_text_t colored_text;
    fn_vgui_set_tex_t      set_tex;
    fn_vgui_tex_rect_t     tex_rect;
    fn_vgui_line_t         draw_line;
    uint32_t               default_font;
    uint32_t               cached_col;
    int32_t                cached_tex;
    int                    has_col;
    uint32_t               rects_drawn;
    uint32_t               texts_drawn;
    uint32_t               texts_unflushed;
    uint32_t               tex_glyphs_drawn;
    int                    fb_w;
    int                    fb_h;
};

static inline void vgui_set_tex(VguiSurfaceApi* api, int32_t tid) {
    if (api->set_tex && tid > 0) {
        api->cached_tex = tid;
        api->set_tex(api->surf, tid);
    }
}

static inline void vgui_emit_text(
    VguiSurfaceApi* api, float x, float y, uint32_t col_abgr, float font_size,
    const char* text, int cx0, int cy0, int cx1, int cy1) {
    if (!text || !text[0]) return;
    if (api->texts_drawn >= VGUI_MAX_TEXTS_PER_FRAME) return;
    uint8_t r = (uint8_t)(col_abgr & 0xFFu);
    uint8_t g = (uint8_t)((col_abgr >> 8) & 0xFFu);
    uint8_t b = (uint8_t)((col_abgr >> 16) & 0xFFu);
    uint8_t a = (uint8_t)((col_abgr >> 24) & 0xFFu);
    if (a < 8u) return;

    int tx = (int)floorf(x + 0.5f);
    int ty = (int)floorf(y) - 1;
    if (tx < -64 || tx >= api->fb_w || ty < -32 || ty >= api->fb_h) return;

    if (api->text_styled) {
        if (cx0 < 0) cx0 = 0;
        if (cy0 < 0) cy0 = 0;
        if (cx1 > api->fb_w) cx1 = api->fb_w;
        if (cy1 > api->fb_h) cy1 = api->fb_h;
        if (cx1 <= cx0 || cy1 <= cy0) return;

        VguiTextParams tp{};
        tp.rgba[0]     = (float)r * (1.0f / 255.0f);
        tp.rgba[1]     = (float)g * (1.0f / 255.0f);
        tp.rgba[2]     = (float)b * (1.0f / 255.0f);
        tp.rgba[3]     = (float)a * (1.0f / 255.0f);
        tp.m00         = 1.0f;
        tp.m11         = 1.0f;
        tp.m22         = 1.0f;
        tp.clip_x      = (float)cx0;
        tp.clip_y      = (float)cy0;
        tp.clip_w      = (float)(cx1 - cx0);
        tp.clip_h      = (float)(cy1 - cy0);
        tp.x           = floorf(x + 0.5f);
        tp.y           = floorf(y) - 1.0f;
        tp.size        = font_size;
        tp.max_w       = 3.402823466e+38f;
        tp.flags       = 0u;
        tp.alpha_scale = 255.0f;
        api->text_styled(api->surf, "drawtext_vgui_simple", text, &tp);
    } else if (api->colored_text && api->default_font != 0) {
        if (tx < 0) tx = 0;
        if (ty < 0) ty = 0;
        int fh = (int)floorf(font_size + 0.5f);
        if (fh < 12) fh = 12;
        if (fh > 26) fh = 26;
        api->colored_text(api->surf, api->default_font, fh, tx, ty, (int)r, (int)g, (int)b, (int)a, "%s", text);
    } else {
        return;
    }

    api->texts_drawn++;
    api->texts_unflushed++;
    api->has_col    = 0;
    api->cached_tex = -1;
    if (api->flush_text && api->texts_unflushed >= 24u) {
        api->flush_text(api->surf);
        api->texts_unflushed = 0u;
    }
}

struct VguiTextRun {
    char     text[256];
    int      len;
    float    start_x;
    float    min_y;
    float    base_y;
    float    last_x1;
    uint32_t col_abgr;
    int      cx0, cy0, cx1, cy1;
};

static inline void vgui_set_color(VguiSurfaceApi* api, uint32_t col_abgr) {
    if (!api->set_color) return;
    api->cached_col = col_abgr;
    api->has_col = 1;
    api->set_color(api->surf,
        (int)(col_abgr & 0xFFu),
        (int)((col_abgr >> 8) & 0xFFu),
        (int)((col_abgr >> 16) & 0xFFu),
        (int)((col_abgr >> 24) & 0xFFu));
}

static inline void vgui_fill_rect(VguiSurfaceApi* api, int x0, int y0, int x1, int y1, uint32_t col_abgr) {
    uint8_t a = (uint8_t)((col_abgr >> 24) & 0xFFu);
    if (a < 8) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > api->fb_w) x1 = api->fb_w;
    if (y1 > api->fb_h) y1 = api->fb_h;
    if (x1 <= x0 || y1 <= y0) return;
    if (api->rects_drawn >= VGUI_MAX_RECTS_PER_FRAME) return;
    api->rects_drawn++;
    vgui_set_color(api, col_abgr);
    api->filled_rect(api->surf, x0, y0, x1, y1);
    api->cached_tex = -1;
}

static int vgui_find_glyph_entry(float u0, float v0, float u1, float v1) {
    struct GlyphCacheSlot {
        int      font_slot;
        uint32_t ku0, kv0, ku1, kv1;
        int16_t  idx;
    };
    static GlyphCacheSlot s_cache[256]{};
    uint32_t bu0 = (uint32_t)(u0 * 4096.0f + 0.5f);
    uint32_t bv0 = (uint32_t)(v0 * 4096.0f + 0.5f);
    uint32_t bu1 = (uint32_t)(u1 * 4096.0f + 0.5f);
    uint32_t bv1 = (uint32_t)(v1 * 4096.0f + 0.5f);
    uint32_t h = ((uint32_t)(g_active_font + 1) * 2654435761u) ^ (bu0 * 73856093u) ^ (bv0 * 19349663u) ^ (bu1 * 83492791u);
    GlyphCacheSlot& cs = s_cache[h & 255u];
    if (cs.idx > 0 && cs.font_slot == g_active_font &&
        cs.ku0 == bu0 && cs.kv0 == bv0 && cs.ku1 == bu1 && cs.kv1 == bv1) {
        return (int)(cs.idx - 1);
    }

    float best_err = 0.006f;
    int   best_idx = -1;
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < g_glyph_uv_count; ++i) {
            const GlyphUvEntry& e = g_glyph_uvs[i];
            if (pass == 0 && e.font_slot != g_active_font) continue;
            if (pass == 1 && e.font_slot == g_active_font) continue;
            float err = fabsf(u0 - e.u0) + fabsf(v0 - e.v0) + fabsf(u1 - e.u1) + fabsf(v1 - e.v1);
            if (err < best_err) {
                best_err = err;
                best_idx = i;
                if (err < 0.0005f) break;
            }
        }
        if (best_idx >= 0 && best_err < 0.0015f) break;
    }
    if (best_idx >= 0) {
        cs.font_slot = g_active_font;
        cs.ku0 = bu0; cs.kv0 = bv0; cs.ku1 = bu1; cs.kv1 = bv1;
        cs.idx = (int16_t)(best_idx + 1);
    }
    return best_idx;
}

static char vgui_find_glyph_char(float u0, float v0, float u1, float v1) {
    int idx = vgui_find_glyph_entry(u0, v0, u1, v1);
    return (idx >= 0) ? g_glyph_uvs[idx].ch : 0;
}

static void vgui_build_corner_rgba(uint8_t* out_rgba, int sz, int corner_idx, int is_ring) {
    for (int y = 0; y < sz; ++y) {
        for (int x = 0; x < sz; ++x) {
            float fx = (corner_idx & 1) ? ((float)x + 0.5f) : ((float)sz - ((float)x + 0.5f));
            float fy = (corner_idx & 2) ? ((float)y + 0.5f) : ((float)sz - ((float)y + 0.5f));
            float d  = sqrtf(fx * fx + fy * fy);
            float cov = 0.0f;
            float r = (float)sz - 0.5f;
            if (!is_ring) {
                cov = (r + 0.6f) - d;
            } else {
                float outer = (r + 0.6f) - d;
                float inner = d - (r - 1.8f);
                if (outer < 0.0f) outer = 0.0f;
                if (inner < 0.0f) inner = 0.0f;
                cov = (outer < inner) ? outer : inner;
            }
            if (cov < 0.0f) cov = 0.0f;
            if (cov > 1.0f) cov = 1.0f;
            size_t o = ((size_t)y * (size_t)sz + (size_t)x) * 4u;
            out_rgba[o + 0] = 255;
            out_rgba[o + 1] = 255;
            out_rgba[o + 2] = 255;
            out_rgba[o + 3] = (uint8_t)(cov * 255.0f + 0.5f);
        }
    }
}

static void vgui_build_radar_rgba(uint8_t* out_rgba, int sz, int is_ring) {
    float c = (float)sz * 0.5f;
    float r = c - 1.5f;
    for (int y = 0; y < sz; ++y) {
        for (int x = 0; x < sz; ++x) {
            float dx = ((float)x + 0.5f) - c;
            float dy = ((float)y + 0.5f) - c;
            float d  = sqrtf(dx * dx + dy * dy);
            float cov = 0.0f;
            if (!is_ring) {
                cov = (r + 0.7f) - d;
            } else {
                float outer = (r + 0.7f) - d;
                float inner = d - (r - 2.2f);
                if (outer < 0.0f) outer = 0.0f;
                if (inner < 0.0f) inner = 0.0f;
                cov = (outer < inner) ? outer : inner;
            }
            if (cov < 0.0f) cov = 0.0f;
            if (cov > 1.0f) cov = 1.0f;
            size_t o = ((size_t)y * (size_t)sz + (size_t)x) * 4u;
            out_rgba[o + 0] = 255;
            out_rgba[o + 1] = 255;
            out_rgba[o + 2] = 255;
            out_rgba[o + 3] = (uint8_t)(cov * 255.0f + 0.5f);
        }
    }
}

static void vgui_ensure_textures(uintptr_t eboot_base, VguiSurfaceApi* api) {
    fn_vgui_create_tex_t   fn_create   = nullptr;
    fn_vgui_set_tex_rgba_t fn_set_rgba = nullptr;
    fn_vgui_set_tex_t      fn_set_tex  = nullptr;
    fn_vgui_tex_rect_t     fn_tex_rect = nullptr;
    apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_CREATE_TEXTURE_ID), &fn_create,   sizeof(fn_create));
    apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_SET_TEX_RGBA), &fn_set_rgba, sizeof(fn_set_rgba));
    apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_SET_TEX),      &fn_set_tex,  sizeof(fn_set_tex));
    apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_TEX_RECT),     &fn_tex_rect, sizeof(fn_tex_rect));

    if (!apex_is_valid_ptr((const void*)fn_create) || !apex_is_valid_ptr((const void*)fn_set_rgba) ||
        !apex_is_valid_ptr((const void*)fn_set_tex) || !apex_is_valid_ptr((const void*)fn_tex_rect)) {
        return;
    }

    api->set_tex  = fn_set_tex;
    api->tex_rect = fn_tex_rect;

    static uint64_t s_last_ui_mode = ~0ULL;
    uint64_t cur_ui_mode = 0ULL;
    if (apex_safe_read((const void*)(eboot_base + APX_RVA_UI_INGAME_FLAG), &cur_ui_mode, sizeof(cur_ui_mode))) {
        uint64_t in_match = (cur_ui_mode != 0ULL) ? 1ULL : 0ULL;
        if (s_last_ui_mode != ~0ULL && s_last_ui_mode != in_match) {
            g_tex_init_tried = 0;
            g_tex_ready      = 0;
#ifdef APEX_HAS_PS_ICONS
            g_ps_icons_ready = 0;
#endif
        }
        s_last_ui_mode = in_match;
    }

    if (!g_tex_init_tried) {
        g_tex_init_tried = 1;
        uint8_t cbuf[16 * 16 * 4];
        bool ok = true;
        for (int c = 0; c < 4 && ok; ++c) {
            g_tex_corner_fill[c] = fn_create(api->surf, 1);
            if (g_tex_corner_fill[c] <= 0) { ok = false; break; }
            vgui_build_corner_rgba(cbuf, 16, c, 0);
            fn_set_rgba(api->surf, g_tex_corner_fill[c], cbuf, 16, 16);

            g_tex_corner_ring[c] = fn_create(api->surf, 1);
            if (g_tex_corner_ring[c] <= 0) { ok = false; break; }
            vgui_build_corner_rgba(cbuf, 16, c, 1);
            fn_set_rgba(api->surf, g_tex_corner_ring[c], cbuf, 16, 16);
        }
        if (ok) {
            uint8_t* rbuf = (uint8_t*)malloc(96u * 96u * 4u);
            if (rbuf) {
                g_tex_radar_disc = fn_create(api->surf, 1);
                g_tex_radar_ring = fn_create(api->surf, 1);
                if (g_tex_radar_disc > 0 && g_tex_radar_ring > 0) {
                    vgui_build_radar_rgba(rbuf, 96, 0);
                    fn_set_rgba(api->surf, g_tex_radar_disc, rbuf, 96, 96);
                    vgui_build_radar_rgba(rbuf, 96, 1);
                    fn_set_rgba(api->surf, g_tex_radar_ring, rbuf, 96, 96);
                }
                free(rbuf);
            }
        }
#ifdef APEX_HAS_PS_ICONS
        if (ok) {
            int ps_ok = 1;
            for (int p = 0; p < APX_PS_ICON_COUNT; ++p) {
                g_tex_ps_icons[p] = fn_create(api->surf, 1);
                if (g_tex_ps_icons[p] <= 0) { ps_ok = 0; break; }
                fn_set_rgba(api->surf, g_tex_ps_icons[p],
                            kApexPsIconSprites[p].rgba,
                            (int)kApexPsIconSprites[p].w,
                            (int)kApexPsIconSprites[p].h);
            }
            g_ps_icons_ready = ps_ok;
        }
#endif
        g_tex_ready = ok ? 1 : 0;
        g_tex_uploaded_font = 0;
    }
    (void)g_tex_uploaded_font;
}

static bool vgui_clip_line_screen(float& x0, float& y0, float& x1, float& y1, int fb_w, int fb_h) {
    float xmin = 0.0f, ymin = 0.0f;
    float xmax = (float)(fb_w > 1 ? fb_w - 1 : 1919);
    float ymax = (float)(fb_h > 1 ? fb_h - 1 : 1079);
    float dx = x1 - x0, dy = y1 - y0;
    float t0 = 0.0f, t1 = 1.0f;
    const float p[4] = { -dx, dx, -dy, dy };
    const float q[4] = { x0 - xmin, xmax - x0, y0 - ymin, ymax - y0 };
    for (int i = 0; i < 4; ++i) {
        if (fabsf(p[i]) < 1e-6f) {
            if (q[i] < 0.0f) return false;
        } else {
            float r = q[i] / p[i];
            if (p[i] < 0.0f) {
                if (r > t1) return false;
                if (r > t0) t0 = r;
            } else {
                if (r < t0) return false;
                if (r < t1) t1 = r;
            }
        }
    }
    float nx0 = x0 + t0 * dx, ny0 = y0 + t0 * dy;
    float nx1 = x0 + t1 * dx, ny1 = y0 + t1 * dy;
    x0 = nx0; y0 = ny0; x1 = nx1; y1 = ny1;
    return true;
}

static void vgui_draw_hw_line(VguiSurfaceApi* api, float fx0, float fy0, float fx1, float fy1, uint32_t col, float thickness) {
    uint8_t a = (uint8_t)((col >> 24) & 0xFFu);
    if (a < 8u) return;
    if (!vgui_clip_line_screen(fx0, fy0, fx1, fy1, api->fb_w, api->fb_h)) return;

    int ix0 = (int)floorf(fx0 + 0.5f), iy0 = (int)floorf(fy0 + 0.5f);
    int ix1 = (int)floorf(fx1 + 0.5f), iy1 = (int)floorf(fy1 + 0.5f);

    if (api->draw_line) {
        vgui_set_color(api, col);
        api->draw_line(api->surf, ix0, iy0, ix1, iy1);
        if (thickness >= 1.75f) {
            int dx = ix1 - ix0, dy = iy1 - iy0;
            int sx = (abs(dy) >= abs(dx)) ? 1 : 0;
            int sy = (sx == 0) ? 1 : 0;
            api->draw_line(api->surf, ix0 + sx, iy0 + sy, ix1 + sx, iy1 + sy);
        }
        api->has_col = 0;
        api->cached_tex = -1;
        return;
    }

    // Emergency fallback only if DrawLine pointer unavailable
    if (ix0 == ix1 || iy0 == iy1) {
        int t = (int)floorf((thickness >= 1.0f ? thickness : 1.0f) + 0.5f);
        int x_min = (ix0 < ix1 ? ix0 : ix1), x_max = (ix0 > ix1 ? ix0 : ix1);
        int y_min = (iy0 < iy1 ? iy0 : iy1), y_max = (iy0 > iy1 ? iy0 : iy1);
        vgui_fill_rect(api, x_min, y_min, x_max + t, y_max + t, col);
    }
}

static void vgui_draw_rounded_shape(VguiSurfaceApi* api, const VguiShapeCmd& s) {
    if (s.kind == 2u) {
        vgui_draw_hw_line(api, s.x0, s.y0, s.x1, s.y1, s.col, s.thickness);
        return;
    }
    if (s.kind == 3u) {
#ifdef APEX_HAS_PS_ICONS
        int slot = (int)floorf(s.thickness + 0.5f);
        if (g_ps_icons_ready && slot >= 0 && slot < APX_PS_ICON_COUNT && g_tex_ps_icons[slot] > 0 && api->set_tex && api->tex_rect) {
            int ix0 = (int)floorf(s.x0 + 0.5f), iy0 = (int)floorf(s.y0 + 0.5f);
            int ix1 = (int)floorf(s.x1 + 0.5f), iy1 = (int)floorf(s.y1 + 0.5f);
            if (ix1 > ix0 && iy1 > iy0) {
                vgui_set_color(api, s.col);
                vgui_set_tex(api, g_tex_ps_icons[slot]);
                api->tex_rect(api->surf, ix0, iy0, ix1, iy1);
                api->texts_drawn++;
                api->has_col    = 0;
                api->cached_tex = -1;
            }
        }
#endif
        return;
    }
    if (s.kind == 4u) {
        int is_ring = (s.thickness > 0.5f) ? 1 : 0;
        int32_t tid = is_ring ? g_tex_radar_ring : g_tex_radar_disc;
        if (g_tex_ready && tid > 0 && api->set_tex && api->tex_rect) {
            int ix0 = (int)floorf(s.x0 + 0.5f), iy0 = (int)floorf(s.y0 + 0.5f);
            int ix1 = (int)floorf(s.x1 + 0.5f), iy1 = (int)floorf(s.y1 + 0.5f);
            if (ix1 > ix0 && iy1 > iy0) {
                vgui_set_color(api, s.col);
                vgui_set_tex(api, tid);
                api->tex_rect(api->surf, ix0, iy0, ix1, iy1);
                api->rects_drawn++;
                api->has_col    = 0;
                api->cached_tex = -1;
            }
        }
        return;
    }
    uint8_t a = (uint8_t)((s.col >> 24) & 0xFFu);
    if (a < 8u) return;
    int ix0 = (int)floorf(s.x0 + 0.5f), iy0 = (int)floorf(s.y0 + 0.5f);
    int ix1 = (int)floorf(s.x1 + 0.5f), iy1 = (int)floorf(s.y1 + 0.5f);
    int w = ix1 - ix0, h = iy1 - iy0;
    if (w <= 0 || h <= 0) return;

    int r = (int)floorf(s.rounding + 0.5f);
    int max_r = (w < h ? w : h) / 2;
    if (r > max_r) r = max_r;
    if (r < 2 || w < 26 || h < 20 || !g_tex_ready || !api->set_tex || !api->tex_rect) {
        if (s.kind == 0) {
            vgui_fill_rect(api, ix0, iy0, ix1, iy1, s.col);
        } else {
            int t = (int)floorf((s.thickness >= 1.0f ? s.thickness : 1.0f) + 0.5f);
            vgui_fill_rect(api, ix0, iy0, ix1, iy0 + t, s.col);
            vgui_fill_rect(api, ix0, iy1 - t, ix1, iy1, s.col);
            vgui_fill_rect(api, ix0, iy0 + t, ix0 + t, iy1 - t, s.col);
            vgui_fill_rect(api, ix1 - t, iy0 + t, ix1, iy1 - t, s.col);
        }
        return;
    }

    if (s.kind == 0) {
        // 3 center/top/bottom filled quads + 4 hardware-filtered AA quarter-circle corners
        if (iy1 - r > iy0 + r) vgui_fill_rect(api, ix0, iy0 + r, ix1, iy1 - r, s.col);
        if (ix1 - r > ix0 + r) {
            vgui_fill_rect(api, ix0 + r, iy0, ix1 - r, iy0 + r, s.col);
            vgui_fill_rect(api, ix0 + r, iy1 - r, ix1 - r, iy1, s.col);
        }
        vgui_set_color(api, s.col);
        vgui_set_tex(api, g_tex_corner_fill[0]); api->tex_rect(api->surf, ix0,     iy0,     ix0 + r, iy0 + r);
        vgui_set_tex(api, g_tex_corner_fill[1]); api->tex_rect(api->surf, ix1 - r, iy0,     ix1,     iy0 + r);
        vgui_set_tex(api, g_tex_corner_fill[2]); api->tex_rect(api->surf, ix0,     iy1 - r, ix0 + r, iy1);
        vgui_set_tex(api, g_tex_corner_fill[3]); api->tex_rect(api->surf, ix1 - r, iy1 - r, ix1,     iy1);
        api->has_col    = 0;
        api->cached_tex = -1;
    } else {
        int t = (int)floorf((s.thickness >= 1.0f ? s.thickness : 1.0f) + 0.5f);
        if (t < 1) t = 1;
        if (ix1 - r > ix0 + r) {
            vgui_fill_rect(api, ix0 + r, iy0,     ix1 - r, iy0 + t, s.col);
            vgui_fill_rect(api, ix0 + r, iy1 - t, ix1 - r, iy1,     s.col);
        }
        if (iy1 - r > iy0 + r) {
            vgui_fill_rect(api, ix0,     iy0 + r, ix0 + t, iy1 - r, s.col);
            vgui_fill_rect(api, ix1 - t, iy0 + r, ix1,     iy1 - r, s.col);
        }
        vgui_set_color(api, s.col);
        vgui_set_tex(api, g_tex_corner_ring[0]); api->tex_rect(api->surf, ix0,     iy0,     ix0 + r, iy0 + r);
        vgui_set_tex(api, g_tex_corner_ring[1]); api->tex_rect(api->surf, ix1 - r, iy0,     ix1,     iy0 + r);
        vgui_set_tex(api, g_tex_corner_ring[2]); api->tex_rect(api->surf, ix0,     iy1 - r, ix0 + r, iy1);
        vgui_set_tex(api, g_tex_corner_ring[3]); api->tex_rect(api->surf, ix1 - r, iy1 - r, ix1,     iy1);
        api->has_col    = 0;
        api->cached_tex = -1;
    }
}

struct VguiPendingGlyph {
    int16_t  x0, y0, x1, y1;
    uint32_t col_abgr;
    uint8_t  tidx;
};

static constexpr int VGUI_GLYPH_BATCH_CAP = 1024;

static bool vgui_enqueue_textured_glyph(
    VguiSurfaceApi* api,
    int cx0, int cy0, int cx1, int cy1,
    float qx0, float qy0, float qx1, float qy1,
    float qu0, float qv0, float qu1, float qv1,
    uint32_t col_abgr,
    VguiPendingGlyph* batch, int* batch_count) {
    uint8_t base_a = (uint8_t)((col_abgr >> 24) & 0xFFu);
    if (base_a < 8u) return true;
    if (!g_tex_ready || !api->set_tex || !api->tex_rect) return false;

    int gi = vgui_find_glyph_entry(qu0, qv0, qu1, qv1);
    if (gi < 0) return false;
    const GlyphUvEntry& ge = g_glyph_uvs[gi];
    int tidx = (int)(unsigned char)ge.ch - 0x20;
    if (tidx <= 0 || tidx >= 95 || g_tex_glyphs[tidx] <= 0) return true;

    int ix0 = (int)floorf(qx0 + 0.5f), iy0 = (int)floorf(qy0 + 0.5f);
    int qw  = (int)floorf((qx1 - qx0) + 0.5f); if (qw < 1) qw = (int)ge.gw;
    int qh  = (int)floorf((qy1 - qy0) + 0.5f); if (qh < 1) qh = (int)ge.gh;
    int ix1 = ix0 + qw, iy1 = iy0 + qh;
    if (ix1 <= cx0 || ix0 >= cx1 || iy1 <= cy0 || iy0 >= cy1) return true;
    if (api->texts_drawn + (uint32_t)*batch_count >= VGUI_MAX_TEXTS_PER_FRAME) return true;
    if (api->tex_glyphs_drawn + (uint32_t)*batch_count >= 2048u && api->colored_text) return false;

    if (batch && batch_count && *batch_count < VGUI_GLYPH_BATCH_CAP) {
        batch[(*batch_count)++] = VguiPendingGlyph{
            (int16_t)ix0, (int16_t)iy0, (int16_t)ix1, (int16_t)iy1,
            col_abgr, (uint8_t)tidx
        };
        return true;
    }

    vgui_set_color(api, col_abgr);
    vgui_set_tex(api, g_tex_glyphs[tidx]);
    api->tex_rect(api->surf, ix0, iy0, ix1, iy1);
    api->texts_drawn++;
    api->tex_glyphs_drawn++;
    return true;
}

static void vgui_flush_glyph_buckets(VguiSurfaceApi* api, const VguiPendingGlyph* glyphs, int count) {
    if (count <= 0 || !api->set_tex || !api->tex_rect) return;
    int16_t head[96];
    int16_t next[VGUI_GLYPH_BATCH_CAP];
    for (int i = 0; i < 96; ++i) head[i] = -1;
    for (int i = count - 1; i >= 0; --i) {
        uint8_t t = glyphs[i].tidx;
        next[i] = head[t];
        head[t] = (int16_t)i;
    }
    for (int t = 1; t < 95; ++t) {
        int idx = head[t];
        if (idx < 0 || g_tex_glyphs[t] <= 0) continue;
        vgui_set_tex(api, g_tex_glyphs[t]);
        while (idx >= 0) {
            const VguiPendingGlyph& g = glyphs[idx];
            vgui_set_color(api, g.col_abgr);
            api->tex_rect(api->surf, (int)g.x0, (int)g.y0, (int)g.x1, (int)g.y1);
            api->texts_drawn++;
            api->tex_glyphs_drawn++;
            idx = next[idx];
        }
    }
    api->cached_tex = -1;
}

static void vgui_shape_noop_cb(const ImDrawList*, const ImDrawCmd*) {}

static void vgui_flush_text_run(VguiSurfaceApi* api, VguiTextRun* run) {
    if (run->len <= 0) return;
    run->text[run->len] = '\0';
    float fh_base = (g_active_font == APEX_FONT_PROGGY) ? 14.0f : 15.5f;
    float fh = fh_base * ((float)api->fb_h / 1080.0f);
    if (fh < 12.0f) fh = 12.0f;
    if (fh > 26.0f) fh = 26.0f;
    vgui_emit_text(api, run->start_x, run->min_y - 1.0f, run->col_abgr, fh, run->text,
                   run->cx0, run->cy0, run->cx1, run->cy1);
    run->len = 0;
}

static void vgui_push_glyph_quad(
    VguiSurfaceApi* api, VguiTextRun* run,
    int cx0, int cy0, int cx1, int cy1,
    float x0, float y0, float x1, float y1,
    float u0, float v0, float u1, float v1,
    uint32_t col_abgr) {
    uint8_t a = (uint8_t)((col_abgr >> 24) & 0xFFu);
    if (a < 8) return;

    char ch = vgui_find_glyph_char(u0, v0, u1, v1);
    if (!ch) return;

    bool same_run = (run->len > 0) &&
                    (run->col_abgr == col_abgr) &&
                    (run->cx0 == cx0 && run->cy0 == cy0 && run->cx1 == cx1 && run->cy1 == cy1) &&
                    (fabsf(y0 - run->base_y) <= 10.0f) &&
                    (x0 >= run->last_x1 - 4.0f) &&
                    (x0 <= run->last_x1 + 14.0f) &&
                    (run->len + 2 < (int)sizeof(run->text));
    if (same_run) {
        if (x0 - run->last_x1 >= 3.2f) {
            run->text[run->len++] = ' ';
        }
        run->text[run->len++] = ch;
        if (y0 < run->min_y) run->min_y = y0;
        run->last_x1 = x1;
    } else {
        vgui_flush_text_run(api, run);
        run->text[0]  = ch;
        run->len      = 1;
        run->start_x  = x0;
        run->min_y    = y0;
        run->base_y   = y0;
        run->last_x1  = x1;
        run->col_abgr = col_abgr;
        run->cx0      = cx0;
        run->cy0      = cy0;
        run->cx1      = cx1;
        run->cy1      = cy1;
    }
}

static bool is_axis_aligned_quad(
    const ImDrawVert& a0, const ImDrawVert& a1, const ImDrawVert& a2,
    const ImDrawVert& b0, const ImDrawVert& b1, const ImDrawVert& b2,
    float& x0, float& y0, float& x1, float& y1,
    float& u0, float& v0, float& u1, float& v1,
    bool& uniform_col) {
    const ImDrawVert* vs[6] = { &a0, &a1, &a2, &b0, &b1, &b2 };
    uint32_t c0 = a0.col;
    uniform_col = true;
    x0 = x1 = a0.pos.x;
    y0 = y1 = a0.pos.y;
    u0 = u1 = a0.uv.x;
    v0 = v1 = a0.uv.y;
    for (int i = 1; i < 6; ++i) {
        if (vs[i]->col != c0) uniform_col = false;
        if (vs[i]->pos.x < x0) x0 = vs[i]->pos.x;
        if (vs[i]->pos.x > x1) x1 = vs[i]->pos.x;
        if (vs[i]->pos.y < y0) y0 = vs[i]->pos.y;
        if (vs[i]->pos.y > y1) y1 = vs[i]->pos.y;
        if (vs[i]->uv.x  < u0) u0 = vs[i]->uv.x;
        if (vs[i]->uv.x  > u1) u1 = vs[i]->uv.x;
        if (vs[i]->uv.y  < v0) v0 = vs[i]->uv.y;
        if (vs[i]->uv.y  > v1) v1 = vs[i]->uv.y;
    }
    for (int i = 0; i < 6; ++i) {
        bool x_edge = (fabsf(vs[i]->pos.x - x0) < 0.05f) || (fabsf(vs[i]->pos.x - x1) < 0.05f);
        bool y_edge = (fabsf(vs[i]->pos.y - y0) < 0.05f) || (fabsf(vs[i]->pos.y - y1) < 0.05f);
        if (!x_edge || !y_edge) return false;
    }
    return (x1 - x0) >= 0.5f && (y1 - y0) >= 0.5f;
}

static void vgui_draw_textured_quad(
    VguiSurfaceApi* api,
    int cx0, int cy0, int cx1, int cy1,
    float x0, float y0, float x1, float y1,
    float u0, float v0, float u1, float v1,
    uint32_t col_abgr) {
    if (!g_atlas_rgba || g_atlas_w <= 0 || g_atlas_h <= 0) return;
    int ix0 = (int)floorf(x0); if (ix0 < cx0) ix0 = cx0;
    int iy0 = (int)floorf(y0); if (iy0 < cy0) iy0 = cy0;
    int ix1 = (int)ceilf (x1); if (ix1 > cx1) ix1 = cx1;
    int iy1 = (int)ceilf (y1); if (iy1 > cy1) iy1 = cy1;
    if (ix1 <= ix0 || iy1 <= iy0) return;

    float inv_w = 1.0f / (x1 - x0);
    float inv_h = 1.0f / (y1 - y0);
    uint8_t base_a = (uint8_t)((col_abgr >> 24) & 0xFFu);
    uint32_t rgb = col_abgr & 0x00FFFFFFu;

    for (int y = iy0; y < iy1; ++y) {
        float fy = ((float)y + 0.5f - y0) * inv_h;
        float v  = v0 + (v1 - v0) * fy;
        int ty = (int)(v * (float)g_atlas_h);
        if (ty < 0 || ty >= g_atlas_h) continue;
        const uint8_t* row_tp = g_atlas_rgba + (size_t)ty * (size_t)g_atlas_w * 4u;

        int run_start = -1;
        uint32_t run_col = 0;
        for (int x = ix0; x < ix1; ++x) {
            float fx = ((float)x + 0.5f - x0) * inv_w;
            float u  = u0 + (u1 - u0) * fx;
            int tx = (int)(u * (float)g_atlas_w);
            uint8_t ta = (tx >= 0 && tx < g_atlas_w) ? row_tp[(size_t)tx * 4u + 3u] : 0;
            uint8_t eff_a = (uint8_t)(((uint32_t)base_a * (uint32_t)ta) / 255u);
            if (eff_a >= 36u) {
                uint8_t q_a = (eff_a > 210u) ? base_a : (uint8_t)((eff_a + 16u) & 0xE0u);
                if (q_a < 40u) q_a = 40u;
                uint32_t pcol = ((uint32_t)q_a << 24) | rgb;
                if (run_start < 0) {
                    run_start = x;
                    run_col   = pcol;
                } else if (pcol != run_col) {
                    vgui_fill_rect(api, run_start, y, x, y + 1, run_col);
                    run_start = x;
                    run_col   = pcol;
                }
            } else if (run_start >= 0) {
                vgui_fill_rect(api, run_start, y, x, y + 1, run_col);
                run_start = -1;
            }
        }
        if (run_start >= 0) {
            vgui_fill_rect(api, run_start, y, ix1, y + 1, run_col);
        }
    }
}

static void vgui_draw_solid_triangle(
    VguiSurfaceApi* api,
    int cx0, int cy0, int cx1, int cy1,
    const ImDrawVert& v0, const ImDrawVert& v1, const ImDrawVert& v2) {
    if (((v0.col >> 24) & 0xFFu) < 16u) return;
    float area = (v1.pos.x - v0.pos.x) * (v2.pos.y - v0.pos.y) -
                 (v2.pos.x - v0.pos.x) * (v1.pos.y - v0.pos.y);
    if (fabsf(area) < 0.05f) return;

    int y_min = (int)floorf(fminf(v0.pos.y, fminf(v1.pos.y, v2.pos.y)));
    int y_max = (int)ceilf (fmaxf(v0.pos.y, fmaxf(v1.pos.y, v2.pos.y)));
    if (y_min < cy0) y_min = cy0;
    if (y_max > cy1) y_max = cy1;
    if (y_min >= y_max) return;

    const ImVec2 p[3] = { v0.pos, v1.pos, v2.pos };
    for (int y = y_min; y < y_max && api->rects_drawn < VGUI_MAX_RECTS_PER_FRAME; ++y) {
        float sy = (float)y + 0.5f;
        float min_x = 1e9f, max_x = -1e9f;
        int hits = 0;
        for (int e = 0; e < 3; ++e) {
            ImVec2 a = p[e];
            ImVec2 b = p[(e + 1) % 3];
            if ((a.y <= sy && b.y > sy) || (b.y <= sy && a.y > sy)) {
                float ix = a.x + ((sy - a.y) / (b.y - a.y)) * (b.x - a.x);
                if (ix < min_x) min_x = ix;
                if (ix > max_x) max_x = ix;
                hits++;
            }
        }
        if (hits >= 2) {
            int ix0 = (int)floorf(min_x + 0.25f); if (ix0 < cx0) ix0 = cx0;
            int ix1 = (int)ceilf (max_x - 0.25f); if (ix1 > cx1) ix1 = cx1;
            if (ix1 > ix0) vgui_fill_rect(api, ix0, y, ix1, y + 1, v0.col);
        }
    }
}

void apex_bridge_end_frame_vgui(uintptr_t eboot_base, void* surf, uint16_t default_font) {
    if (!g_ready || !apex_is_valid_ptr(surf) || !apex_is_valid_ptr((const void*)eboot_base)) return;

    ImGui::Render();
    ImDrawData* dd = ImGui::GetDrawData();
    if (!dd) return;

    fn_vgui_set_color_t    fn_col         = nullptr;
    fn_vgui_rect_t         fn_rect        = nullptr;
    fn_vgui_line_t         fn_line        = nullptr;
    fn_vgui_text_styled_t  fn_text_styled = nullptr;
    fn_vgui_flush_text_t   fn_flush       = nullptr;
    fn_vgui_colored_text_t fn_text        = nullptr;
    if (!apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_SET_COLOR), &fn_col, sizeof(fn_col)) ||
        !apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_FILLED_RECT), &fn_rect, sizeof(fn_rect))) {
        return;
    }
    apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_LINE),        &fn_line,        sizeof(fn_line));
    apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_TEXT_STYLED), &fn_text_styled, sizeof(fn_text_styled));
    apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_FLUSH_TEXT),  &fn_flush,       sizeof(fn_flush));
    apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_COLORED_TXT), &fn_text,        sizeof(fn_text));
    if (!apex_is_valid_ptr((const void*)fn_col) || !apex_is_valid_ptr((const void*)fn_rect)) return;
    if (!apex_is_valid_ptr((const void*)fn_line))        fn_line        = nullptr;
    if (!apex_is_valid_ptr((const void*)fn_text_styled)) fn_text_styled = nullptr;
    if (!apex_is_valid_ptr((const void*)fn_flush))       fn_flush       = nullptr;
    if (!apex_is_valid_ptr((const void*)fn_text))        fn_text        = nullptr;
    g_has_colored_text = (fn_text_styled || fn_text) ? 1 : 0;

    int fb_w = (int)g_apex_screen_w;
    int fb_h = (int)g_apex_screen_h;
    uint32_t font_h = (uint32_t)default_font;
    if (font_h == 0) font_h = 19u;

    VguiSurfaceApi api{ surf, fn_col, fn_rect, fn_text_styled, fn_flush, fn_text, nullptr, nullptr, fn_line, font_h, 0u, -1, 0, 0u, 0u, 0u, 0u, fb_w, fb_h };
    vgui_ensure_textures(eboot_base, &api);
    VguiTextRun run{};
    g_backend = APEX_BACKEND_VGUI_SURFACE;
    snprintf(g_status, sizeof(g_status), fn_text_styled ? "VGUI Styled" : (g_tex_ready ? "VGUI Tex+Font" : "VGUI Active"));

    ImVec2 wp = ImGui::GetIO().Fonts->TexUvWhitePixel;

    for (int n = 0; n < dd->CmdListsCount; ++n) {
        const ImDrawList* cl = dd->CmdLists[n];
        bool is_bg = (dd->CmdListsCount >= 2 && n < dd->CmdListsCount - 1);
        uint32_t list_rect_start = api.rects_drawn;
        uint32_t list_text_start = api.texts_drawn;
        // Isolate BackgroundDrawList (ESP/Loot/Radar) from ForegroundDrawList (Menu) so ESP never starves menu pages
        uint32_t bg_rect_budget  = g_apex.menu_open ? 240u : 900u;
        uint32_t bg_text_budget  = g_apex.menu_open ? 120u : 360u;
        uint32_t list_rect_cap   = is_bg ? (list_rect_start + bg_rect_budget) : VGUI_MAX_RECTS_PER_FRAME;
        uint32_t list_text_cap   = is_bg ? (list_text_start + bg_text_budget) : VGUI_MAX_TEXTS_PER_FRAME;
        if (list_rect_cap > VGUI_MAX_RECTS_PER_FRAME) list_rect_cap = VGUI_MAX_RECTS_PER_FRAME;
        if (list_text_cap > VGUI_MAX_TEXTS_PER_FRAME) list_text_cap = VGUI_MAX_TEXTS_PER_FRAME;
        VguiPendingGlyph glyph_batch[VGUI_GLYPH_BATCH_CAP];
        int              glyph_batch_count = 0;

        for (int cmd_i = 0; cmd_i < cl->CmdBuffer.Size; ++cmd_i) {
            const ImDrawCmd& cmd = cl->CmdBuffer[cmd_i];
            if (cmd.UserCallback) {
                if (glyph_batch_count > 0) {
                    vgui_flush_glyph_buckets(&api, glyph_batch, glyph_batch_count);
                    glyph_batch_count = 0;
                }
                vgui_flush_text_run(&api, &run);
                if (cmd.UserCallback == vgui_shape_noop_cb) {
                    uintptr_t raw = (uintptr_t)cmd.UserCallbackData;
                    if (raw == VGUI_FLUSH_CB_VAL) {
                        if (api.flush_text && api.texts_unflushed > 0u) {
                            api.flush_text(surf);
                            api.texts_unflushed = 0u;
                        }
                        if (api.set_color) api.set_color(surf, 255, 255, 255, 255);
                        api.has_col = 0;
                        api.cached_tex = -1;
                    } else if (raw >= VGUI_TEXT_CB_BASE &&
                               raw < VGUI_TEXT_CB_BASE + (uintptr_t)g_ui_text_count) {
                        const VguiTextCmd& tc = g_ui_texts[raw - VGUI_TEXT_CB_BASE];
                        if ((api.text_styled || (api.colored_text && api.default_font != 0)) && tc.text[0] &&
                            api.texts_drawn < list_text_cap) {
                            float fh_base = (g_active_font == APEX_FONT_PROGGY) ? 14.0f : 15.5f;
                            float fh = fh_base * ((float)fb_h / 1080.0f);
                            if (fh < 12.0f) fh = 12.0f;
                            if (fh > 26.0f) fh = 26.0f;
                            vgui_emit_text(&api, tc.x, tc.y, tc.col, fh, tc.text, 0, 0, fb_w, fb_h);
                        }
                    } else if (raw > 0 && raw <= (uintptr_t)g_ui_shape_count &&
                               (!is_bg || api.rects_drawn < list_rect_cap)) {
                        vgui_draw_rounded_shape(&api, g_ui_shapes[raw - 1]);
                    }
                } else {
                    cmd.UserCallback(cl, &cmd);
                }
                continue;
            }
            int cx0 = (int)cmd.ClipRect.x; if (cx0 < 0) cx0 = 0;
            int cy0 = (int)cmd.ClipRect.y; if (cy0 < 0) cy0 = 0;
            int cx1 = (int)cmd.ClipRect.z; if (cx1 > fb_w) cx1 = fb_w;
            int cy1 = (int)cmd.ClipRect.w; if (cy1 > fb_h) cy1 = fb_h;
            if (cx1 <= cx0 || cy1 <= cy0) continue;

            for (unsigned int idx = 0; idx + 2 < cmd.ElemCount; ) {
                const ImDrawVert& v0 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 0]];
                const ImDrawVert& v1 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 1]];
                const ImDrawVert& v2 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 2]];

                if (idx + 5 < cmd.ElemCount) {
                    const ImDrawVert& w0 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 3]];
                    const ImDrawVert& w1 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 4]];
                    const ImDrawVert& w2 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 5]];
                    float qx0, qy0, qx1, qy1, qu0, qv0, qu1, qv1;
                    bool uniform = false;
                    if (is_axis_aligned_quad(v0, v1, v2, w0, w1, w2, qx0, qy0, qx1, qy1, qu0, qv0, qu1, qv1, uniform) && uniform) {
                        bool white = (fabsf(qu0 - wp.x) < 0.004f && fabsf(qu1 - wp.x) < 0.004f &&
                                      fabsf(qv0 - wp.y) < 0.004f && fabsf(qv1 - wp.y) < 0.004f);
                        if (white) {
                            vgui_flush_text_run(&api, &run);
                            if (api.rects_drawn < list_rect_cap) {
                                int rx0 = (int)floorf(qx0 + 0.25f); if (rx0 < cx0) rx0 = cx0;
                                int ry0 = (int)floorf(qy0 + 0.25f); if (ry0 < cy0) ry0 = cy0;
                                int rx1 = (int)ceilf (qx1 - 0.25f); if (rx1 > cx1) rx1 = cx1;
                                int ry1 = (int)ceilf (qy1 - 0.25f); if (ry1 > cy1) ry1 = cy1;
                                vgui_fill_rect(&api, rx0, ry0, rx1, ry1, v0.col);
                            }
                        } else if (api.texts_drawn + (uint32_t)glyph_batch_count < list_text_cap) {
                            // Always draw queued ImGui glyph text via native DrawTextStyled/DrawColoredText (zero SetTexture overflow!)
                            if (fn_text_styled || fn_text) {
                                vgui_push_glyph_quad(&api, &run, cx0, cy0, cx1, cy1, qx0, qy0, qx1, qy1, qu0, qv0, qu1, qv1, v0.col);
                            } else {
                                if (glyph_batch_count >= VGUI_GLYPH_BATCH_CAP) {
                                    vgui_flush_glyph_buckets(&api, glyph_batch, glyph_batch_count);
                                    glyph_batch_count = 0;
                                }
                                vgui_enqueue_textured_glyph(&api, cx0, cy0, cx1, cy1, qx0, qy0, qx1, qy1, qu0, qv0, qu1, qv1,
                                                            v0.col, glyph_batch, &glyph_batch_count);
                            }
                        }
                        idx += 6;
                        continue;
                    }
                }

                vgui_flush_text_run(&api, &run);
                bool white_tri = (fabsf(v0.uv.x - wp.x) < 0.004f && fabsf(v1.uv.x - wp.x) < 0.004f && fabsf(v2.uv.x - wp.x) < 0.004f &&
                                  fabsf(v0.uv.y - wp.y) < 0.004f && fabsf(v1.uv.y - wp.y) < 0.004f && fabsf(v2.uv.y - wp.y) < 0.004f);
                if (white_tri && api.rects_drawn < VGUI_MAX_RECTS_PER_FRAME) {
                    vgui_draw_solid_triangle(&api, cx0, cy0, cx1, cy1, v0, v1, v2);
                }
                idx += 3;
            }
            if (glyph_batch_count > 0) {
                vgui_flush_glyph_buckets(&api, glyph_batch, glyph_batch_count);
                glyph_batch_count = 0;
            }
            vgui_flush_text_run(&api, &run);
        }
        // Flush deferred VGUI text right after BackgroundDrawList so world Loot/ESP text always sits UNDER the menu!
        if (is_bg) {
            if (fn_flush) {
                fn_flush(surf);
                api.texts_unflushed = 0u;
            }
            if (api.set_color) api.set_color(surf, 255, 255, 255, 255);
            api.has_col = 0;
            api.cached_tex = -1;
        }
    }

    if (fn_flush) {
        fn_flush(surf);
        api.texts_unflushed = 0u;
    }

    g_vgui_last_rects = api.rects_drawn;
    g_vgui_last_texts = api.texts_drawn;
    g_vgui_last_apis  = (fn_col ? 1u : 0u) | (fn_rect ? 2u : 0u) | (fn_text ? 4u : 0u) | (g_tex_ready ? 8u : 0u) | (fn_line ? 16u : 0u) | (fn_text_styled ? 32u : 0u);
}

void apex_bridge_get_vgui_stats(uint32_t* out_rects, uint32_t* out_texts, uint32_t* out_api_mask) {
    if (out_rects)    *out_rects    = g_vgui_last_rects;
    if (out_texts)    *out_texts    = g_vgui_last_texts;
    if (out_api_mask) *out_api_mask = g_vgui_last_apis;
}

void apex_ui_add_line(void* im_draw_list, float x0, float y0, float x1, float y1, uint32_t abgr, float thickness) {
    ImDrawList* dl = reinterpret_cast<ImDrawList*>(im_draw_list);
    if (!dl || ((abgr >> 24) & 0xFFu) < 8u) return;
    if (g_backend != APEX_BACKEND_VGUI_SURFACE) {
        dl->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), abgr, thickness);
        return;
    }
    if (fabsf(x1 - x0) < 0.75f || fabsf(y1 - y0) < 0.75f) {
        float t = (thickness >= 1.0f) ? thickness : 1.0f;
        float ht = t * 0.5f;
        if (fabsf(x1 - x0) < 0.75f) {
            dl->AddRectFilled(ImVec2(x0 - ht, fminf(y0, y1)), ImVec2(x0 + ht, fmaxf(y0, y1)), abgr);
        } else {
            dl->AddRectFilled(ImVec2(fminf(x0, x1), y0 - ht), ImVec2(fmaxf(x0, x1), y0 + ht), abgr);
        }
        return;
    }
    uint32_t shape_cap = (dl == ImGui::GetForegroundDrawList()) ? VGUI_SHAPE_CAP : VGUI_BG_SHAPE_MAX;
    if (g_ui_shape_count < shape_cap) {
        uint32_t idx = g_ui_shape_count++;
        g_ui_shapes[idx] = VguiShapeCmd{ 2u, x0, y0, x1, y1, abgr, 0.0f, thickness };
        dl->AddCallback(vgui_shape_noop_cb, (void*)(uintptr_t)(idx + 1u));
        return;
    }
    dl->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), abgr, thickness);
}

void apex_overlay_line(float x1, float y1, float x2, float y2, uint32_t abgr, float thickness) {
    if (!g_ready) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (!dl) return;
    apex_ui_add_line(dl, x1, y1, x2, y2, abgr, thickness);
}

void apex_overlay_rect(float x, float y, float w, float h, uint32_t abgr, float thickness, int filled) {
    if (!g_ready) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (!dl) return;
    if (filled) {
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), abgr, 0.0f);
    } else if (g_backend == APEX_BACKEND_VGUI_SURFACE) {
        float t = (thickness >= 1.0f) ? thickness : 1.0f;
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + t), abgr);
        dl->AddRectFilled(ImVec2(x, y + h - t), ImVec2(x + w, y + h), abgr);
        dl->AddRectFilled(ImVec2(x, y + t), ImVec2(x + t, y + h - t), abgr);
        dl->AddRectFilled(ImVec2(x + w - t, y + t), ImVec2(x + w, y + h - t), abgr);
    } else {
        dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), abgr, 0.0f, 0, thickness);
    }
}

void apex_overlay_circle(float cx, float cy, float radius, uint32_t abgr, int segments, float thickness) {
    if (!g_ready) return;
    if (g_backend == APEX_BACKEND_VGUI_SURFACE) {
        int segs = (segments >= 8 && segments <= 24) ? segments : 24;
        float step = 6.2831853f / (float)segs;
        float px = cx + radius, py = cy;
        for (int i = 1; i <= segs; ++i) {
            float ang = (float)i * step;
            float nx = cx + cosf(ang) * radius;
            float ny = cy + sinf(ang) * radius;
            apex_overlay_line(px, py, nx, ny, abgr, thickness);
            px = nx; py = ny;
        }
        return;
    }
    ImGui::GetBackgroundDrawList()->AddCircle(ImVec2(cx, cy), radius, abgr, segments, thickness);
}

void apex_ui_add_rounded_filled(void* im_draw_list, float x0, float y0, float x1, float y1, uint32_t abgr, float rounding) {
    ImDrawList* dl = reinterpret_cast<ImDrawList*>(im_draw_list);
    if (!dl || x1 <= x0 || y1 <= y0) return;
    if (g_backend != APEX_BACKEND_VGUI_SURFACE || rounding < 1.25f || (x1 - x0) < 26.0f || (y1 - y0) < 20.0f) {
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), abgr, (g_backend != APEX_BACKEND_VGUI_SURFACE) ? rounding : 0.0f);
        return;
    }
    if (g_tex_ready && g_ui_shape_count < VGUI_SHAPE_CAP) {
        uint32_t idx = g_ui_shape_count++;
        g_ui_shapes[idx] = VguiShapeCmd{ 0u, x0, y0, x1, y1, abgr, rounding, 1.0f };
        dl->AddCallback(vgui_shape_noop_cb, (void*)(uintptr_t)(idx + 1u));
        return;
    }
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), abgr, 0.0f);
}

void apex_ui_add_rounded_outline(void* im_draw_list, float x0, float y0, float x1, float y1, uint32_t abgr, float rounding, float thickness) {
    ImDrawList* dl = reinterpret_cast<ImDrawList*>(im_draw_list);
    if (!dl || x1 <= x0 || y1 <= y0) return;
    if (g_backend != APEX_BACKEND_VGUI_SURFACE) {
        dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), abgr, rounding, 0, thickness);
        return;
    }
    if (g_tex_ready && rounding >= 1.25f && (x1 - x0) >= 26.0f && (y1 - y0) >= 20.0f && g_ui_shape_count < VGUI_SHAPE_CAP) {
        uint32_t idx = g_ui_shape_count++;
        g_ui_shapes[idx] = VguiShapeCmd{ 1u, x0, y0, x1, y1, abgr, rounding, thickness };
        dl->AddCallback(vgui_shape_noop_cb, (void*)(uintptr_t)(idx + 1u));
        return;
    }
    float t = (thickness >= 1.0f) ? thickness : 1.0f;
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + t), abgr);
    dl->AddRectFilled(ImVec2(x0, y1 - t), ImVec2(x1, y1), abgr);
    if (y1 - t > y0 + t) {
        dl->AddRectFilled(ImVec2(x0, y0 + t), ImVec2(x0 + t, y1 - t), abgr);
        dl->AddRectFilled(ImVec2(x1 - t, y0 + t), ImVec2(x1, y1 - t), abgr);
    }
}

void apex_ui_add_text(void* im_draw_list, float x, float y, uint32_t abgr, const char* text) {
    ImDrawList* dl = reinterpret_cast<ImDrawList*>(im_draw_list);
    if (!dl || !text || !text[0] || ((abgr >> 24) & 0xFFu) < 8u) return;
    if (g_backend == APEX_BACKEND_VGUI_SURFACE && g_has_colored_text) {
        uint32_t cap = (dl == ImGui::GetForegroundDrawList()) ? VGUI_TEXT_CAP : VGUI_BG_TEXT_MAX;
        if (g_ui_text_count < cap) {
            uint32_t idx = g_ui_text_count++;
            g_ui_texts[idx].x   = x;
            g_ui_texts[idx].y   = y;
            g_ui_texts[idx].col = abgr;
            snprintf(g_ui_texts[idx].text, sizeof(g_ui_texts[idx].text), "%s", text);
            dl->AddCallback(vgui_shape_noop_cb, (void*)(uintptr_t)(VGUI_TEXT_CB_BASE + idx));
        }
        return;
    }
    dl->AddText(ImVec2(x, y), abgr, text);
}

void apex_ui_flush_text(void* im_draw_list) {
    ImDrawList* dl = reinterpret_cast<ImDrawList*>(im_draw_list);
    if (!dl || g_backend != APEX_BACKEND_VGUI_SURFACE) return;
    dl->AddCallback(vgui_shape_noop_cb, (void*)(uintptr_t)VGUI_FLUSH_CB_VAL);
}

void apex_overlay_circle_filled(float cx, float cy, float radius, uint32_t abgr, int segments) {
    if (!g_ready) return;
    ImGui::GetBackgroundDrawList()->AddCircleFilled(ImVec2(cx, cy), radius, abgr, segments);
}

void apex_overlay_text(float x, float y, const char* text, uint32_t abgr) {
    apex_overlay_text_ex(x, y, text, abgr, 0);
}

void apex_overlay_text_ex(float x, float y, const char* text, uint32_t abgr, int outline) {
    if (!g_ready || !text || !text[0]) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (!dl) return;
    if (outline) {
        apex_ui_add_text(dl, x + 1.0f, y + 1.0f, 0xE8000000u, text);
    }
    apex_ui_add_text(dl, x, y, abgr, text);
}

void apex_overlay_radar_disc(float cx, float cy, float radius, uint32_t fill_abgr, uint32_t border_abgr) {
    if (!g_ready || radius <= 4.0f) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (!dl) return;
    if (g_backend == APEX_BACKEND_VGUI_SURFACE && g_tex_ready && g_tex_radar_disc > 0 &&
        g_ui_shape_count + 2u <= VGUI_SHAPE_CAP) {
        float x0 = cx - radius, y0 = cy - radius, x1 = cx + radius, y1 = cy + radius;
        uint32_t i0 = g_ui_shape_count++;
        g_ui_shapes[i0] = VguiShapeCmd{ 4u, x0, y0, x1, y1, fill_abgr, 0.0f, 0.0f };
        dl->AddCallback(vgui_shape_noop_cb, (void*)(uintptr_t)(i0 + 1u));
        if (((border_abgr >> 24) & 0xFFu) >= 8u && g_tex_radar_ring > 0) {
            uint32_t i1 = g_ui_shape_count++;
            g_ui_shapes[i1] = VguiShapeCmd{ 4u, x0, y0, x1, y1, border_abgr, 0.0f, 1.0f };
            dl->AddCallback(vgui_shape_noop_cb, (void*)(uintptr_t)(i1 + 1u));
        }
        return;
    }
    // Software / fallback path using polygon-free outline when hardware disc unavailable
    dl->AddRectFilled(ImVec2(cx - radius, cy - radius), ImVec2(cx + radius, cy + radius), fill_abgr);
    dl->AddRect(ImVec2(cx - radius, cy - radius), ImVec2(cx + radius, cy + radius), border_abgr, 0.0f, 0, 1.5f);
}

void apex_overlay_loot_tag(float x, float y, const char* rarity_lbl, const char* text, uint32_t rarity_abgr, int outline) {
    if (!g_ready || !text || !text[0]) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (!dl) return;
    char full[80];
    if (rarity_lbl && rarity_lbl[0]) {
        snprintf(full, sizeof(full), "[%s] %s", rarity_lbl, text);
    } else {
        snprintf(full, sizeof(full), "%s", text);
    }
    ImVec2 ts = ImGui::CalcTextSize(full);
    if (g_backend == APEX_BACKEND_VGUI_SURFACE) {
        ts.x = (float)strlen(full) * 8.4f;
        ts.y = 15.0f;
    }
    float tx = floorf(x - ts.x * 0.5f);
    float ty = floorf(y - ts.y * 0.5f);
    if (outline) {
        apex_ui_add_text(dl, tx + 1.0f, ty + 1.0f, 0xDC000000u, full);
    }
    apex_ui_add_text(dl, tx, ty, (rarity_abgr | 0xFF000000u), full);
}

static int ps_bit_to_icon_slot(uint32_t btn_bit) {
#ifdef APEX_HAS_PS_ICONS
    switch (btn_bit) {
    case APX_PAD_L1:        return APX_PS_ICON_L1;
    case APX_PAD_R1:        return APX_PS_ICON_R1;
    case APX_PAD_L2:        return APX_PS_ICON_L2;
    case APX_PAD_R2:        return APX_PS_ICON_R2;
    case APX_PAD_L3:        return APX_PS_ICON_L3;
    case APX_PAD_R3:        return APX_PS_ICON_R3;
    case APX_PAD_TOUCH_PAD: return APX_PS_ICON_TOUCHPAD;
    case APX_PAD_OPTIONS:   return APX_PS_ICON_OPTIONS;
    case APX_PAD_UP:        return APX_PS_ICON_UP;
    case APX_PAD_DOWN:      return APX_PS_ICON_DOWN;
    case APX_PAD_LEFT:      return APX_PS_ICON_LEFT;
    case APX_PAD_RIGHT:     return APX_PS_ICON_RIGHT;
    case APX_PAD_TRIANGLE:  return APX_PS_ICON_TRIANGLE;
    case APX_PAD_CIRCLE:    return APX_PS_ICON_CIRCLE;
    case APX_PAD_CROSS:     return APX_PS_ICON_CROSS;
    case APX_PAD_SQUARE:    return APX_PS_ICON_SQUARE;
    default:                return -1;
    }
#else
    (void)btn_bit;
    return -1;
#endif
}

float apex_ui_ps_icon_width(float scale, uint32_t btn_bit) {
#ifdef APEX_HAS_PS_ICONS
    int slot = ps_bit_to_icon_slot(btn_bit);
    if (slot >= 0 && slot < APX_PS_ICON_COUNT) {
        return (float)kApexPsIconSprites[slot].w * scale;
    }
#else
    (void)btn_bit;
#endif
    return 20.0f * scale;
}

int apex_ui_draw_ps_icon(void* im_draw_list, float cx, float cy, float scale, uint32_t btn_bit, uint32_t tint_abgr) {
    ImDrawList* dl = reinterpret_cast<ImDrawList*>(im_draw_list);
    if (!dl || g_backend != APEX_BACKEND_VGUI_SURFACE) return 0;
#ifdef APEX_HAS_PS_ICONS
    int slot = ps_bit_to_icon_slot(btn_bit);
    if (slot >= 0 && g_ps_icons_ready && g_ui_shape_count < VGUI_SHAPE_CAP) {
        float w = (float)kApexPsIconSprites[slot].w * scale;
        float h = (float)kApexPsIconSprites[slot].h * scale;
        uint32_t idx = g_ui_shape_count++;
        g_ui_shapes[idx] = VguiShapeCmd{ 3u, cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f, tint_abgr, 0.0f, (float)slot };
        dl->AddCallback(vgui_shape_noop_cb, (void*)(uintptr_t)(idx + 1u));
        return 1;
    }
#else
    (void)cx; (void)cy; (void)scale; (void)btn_bit; (void)tint_abgr;
#endif
    return 0;
}

} // extern "C"
