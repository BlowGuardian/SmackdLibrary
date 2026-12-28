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
    uint8_t  kind; // 0 = filled rounded, 1 = outline rounded, 2 = native hardware line
    float    x0, y0, x1, y1;
    uint32_t col;
    float    rounding;
    float    thickness;
};

static constexpr uint32_t VGUI_SHAPE_CAP     = 2048u;
static constexpr uint32_t VGUI_STR_CACHE_CAP = 96u;

struct VguiStringTex {
    uint64_t hash;
    uint32_t last_frame;
    int32_t  tex_id;
    int16_t  w;
    int16_t  h;
    uint8_t  len;
    int8_t   font_slot;
    char     text[48];
};

static GlyphUvEntry      g_glyph_uvs[APEX_FONT_COUNT * 112];
static int               g_glyph_uv_count    = 0;
static VguiShapeCmd      g_ui_shapes[VGUI_SHAPE_CAP];
static uint32_t          g_ui_shape_count    = 0;
static VguiStringTex     g_str_cache[VGUI_STR_CACHE_CAP]{};
static uint32_t          g_str_frame_seq     = 0;
static fn_vgui_create_tex_t   g_fn_create_tex   = nullptr;
static fn_vgui_set_tex_rgba_t g_fn_set_tex_rgba = nullptr;

static int               g_tex_init_tried    = 0;
static int               g_tex_ready         = 0;
static int               g_tex_uploaded_font = -1;
static int32_t           g_tex_corner_fill[4]{};
static int32_t           g_tex_corner_ring[4]{};
static int32_t           g_tex_glyphs[96]{};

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

typedef void    (*fn_vgui_set_color_t)(void* surf, int r, int g, int b, int a);
typedef void    (*fn_vgui_rect_t)(void* surf, int x0, int y0, int x1, int y1);
typedef void    (*fn_vgui_line_t)(void* surf, int x0, int y0, int x1, int y1);
typedef void    (*fn_vgui_colored_text_t)(void* surf, uint32_t font, int font_height, int x, int y, int r, int g, int b, int a, const char* fmt, ...);
typedef int32_t (*fn_vgui_create_tex_t)(void* surf, int procedural);
typedef void    (*fn_vgui_set_tex_rgba_t)(void* surf, int tex_id, const unsigned char* rgba, int w, int h);
typedef void    (*fn_vgui_set_tex_t)(void* surf, int tex_id);
typedef void    (*fn_vgui_tex_rect_t)(void* surf, int x0, int y0, int x1, int y1);

static constexpr uint32_t VGUI_MAX_RECTS_PER_FRAME = 1024u;
static constexpr uint32_t VGUI_MAX_TEXTS_PER_FRAME = 1024u;

struct VguiSurfaceApi {
    void*                  surf;
    fn_vgui_set_color_t    set_color;
    fn_vgui_rect_t         filled_rect;
    fn_vgui_colored_text_t colored_text;
    fn_vgui_set_tex_t      set_tex;
    fn_vgui_tex_rect_t     tex_rect;
    fn_vgui_line_t         draw_line;
    uint32_t               default_font;
    uint32_t               cached_col;
    int                    has_col;
    uint32_t               rects_drawn;
    uint32_t               texts_drawn;
    int                    fb_w;
    int                    fb_h;
};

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
    if (!api->has_col || api->cached_col != col_abgr) {
        api->cached_col = col_abgr;
        api->has_col = 1;
        api->set_color(api->surf,
            (int)(col_abgr & 0xFFu),
            (int)((col_abgr >> 8) & 0xFFu),
            (int)((col_abgr >> 16) & 0xFFu),
            (int)((col_abgr >> 24) & 0xFFu));
    }
}

static inline void vgui_fill_rect(VguiSurfaceApi* api, int x0, int y0, int x1, int y1, uint32_t col_abgr) {
    uint8_t a = (uint8_t)((col_abgr >> 24) & 0xFFu);
    if (a < 8 || x1 <= x0 || y1 <= y0) return;
    if (api->rects_drawn >= VGUI_MAX_RECTS_PER_FRAME) return;
    api->rects_drawn++;
    vgui_set_color(api, col_abgr);
    api->filled_rect(api->surf, x0, y0, x1, y1);
}

static int vgui_find_glyph_entry(float u0, float v0, float u1, float v1) {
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
                if (err < 0.0005f) return best_idx;
            }
        }
        if (best_idx >= 0 && best_err < 0.0015f) break;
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
    g_fn_create_tex   = fn_create;
    g_fn_set_tex_rgba = fn_set_rgba;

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
        for (int k = 0; k < 95 && ok; ++k) {
            g_tex_glyphs[k] = fn_create(api->surf, 1);
            if (g_tex_glyphs[k] <= 0) { ok = false; break; }
        }
        g_tex_ready = ok ? 1 : 0;
        g_tex_uploaded_font = -1;
    }

    int target_font = (g_active_font >= 0 && g_active_font < APEX_FONT_COUNT) ? g_active_font : 0;
    if (g_tex_ready && target_font != APEX_FONT_SYSTEM && g_tex_uploaded_font != target_font && g_atlas_rgba) {
        int slot = target_font;
        if (slot == APEX_FONT_PROGGY || !g_fonts[slot]) {
            // Find matching slot in glyph table for default font
            for (int i = 0; i < g_glyph_uv_count; ++i) {
                if (g_fonts[g_glyph_uvs[i].font_slot] == g_fonts[slot]) {
                    slot = g_glyph_uvs[i].font_slot;
                    break;
                }
            }
        }
        uint8_t gbuf[64 * 64 * 4];
        for (int i = 0; i < g_glyph_uv_count; ++i) {
            const GlyphUvEntry& ge = g_glyph_uvs[i];
            if (ge.font_slot != slot) continue;
            int idx = (int)(unsigned char)ge.ch - 0x20;
            if (idx <= 0 || idx >= 95 || ge.gw == 0 || ge.gh == 0) continue;
            for (int dy = 0; dy < (int)ge.gh; ++dy) {
                const uint8_t* src_row = g_atlas_rgba + ((size_t)(ge.ay0 + dy) * (size_t)g_atlas_w + (size_t)ge.ax0) * 4u;
                uint8_t*       dst_row = gbuf + (size_t)dy * (size_t)ge.gw * 4u;
                for (int dx = 0; dx < (int)ge.gw; ++dx) {
                    dst_row[dx * 4 + 0] = 255;
                    dst_row[dx * 4 + 1] = 255;
                    dst_row[dx * 4 + 2] = 255;
                    dst_row[dx * 4 + 3] = src_row[dx * 4 + 3];
                }
            }
            fn_set_rgba(api->surf, g_tex_glyphs[idx], gbuf, (int)ge.gw, (int)ge.gh);
        }
        g_tex_uploaded_font = target_font;
    }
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
        api->set_tex(api->surf, g_tex_corner_fill[0]); api->tex_rect(api->surf, ix0,     iy0,     ix0 + r, iy0 + r);
        api->set_tex(api->surf, g_tex_corner_fill[1]); api->tex_rect(api->surf, ix1 - r, iy0,     ix1,     iy0 + r);
        api->set_tex(api->surf, g_tex_corner_fill[2]); api->tex_rect(api->surf, ix0,     iy1 - r, ix0 + r, iy1);
        api->set_tex(api->surf, g_tex_corner_fill[3]); api->tex_rect(api->surf, ix1 - r, iy1 - r, ix1,     iy1);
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
        api->set_tex(api->surf, g_tex_corner_ring[0]); api->tex_rect(api->surf, ix0,     iy0,     ix0 + r, iy0 + r);
        api->set_tex(api->surf, g_tex_corner_ring[1]); api->tex_rect(api->surf, ix1 - r, iy0,     ix1,     iy0 + r);
        api->set_tex(api->surf, g_tex_corner_ring[2]); api->tex_rect(api->surf, ix0,     iy1 - r, ix0 + r, iy1);
        api->set_tex(api->surf, g_tex_corner_ring[3]); api->tex_rect(api->surf, ix1 - r, iy1 - r, ix1,     iy1);
    }
}

static bool vgui_draw_textured_glyph_tex(
    VguiSurfaceApi* api,
    int cx0, int cy0, int cx1, int cy1,
    float qx0, float qy0, float qx1, float qy1,
    float qu0, float qv0, float qu1, float qv1,
    uint32_t col_abgr) {
    uint8_t base_a = (uint8_t)((col_abgr >> 24) & 0xFFu);
    if (base_a < 8u) return true;
    if (!g_tex_ready || !api->set_tex || !api->tex_rect) return false;

    int gi = vgui_find_glyph_entry(qu0, qv0, qu1, qv1);
    if (gi < 0) return false;
    const GlyphUvEntry& ge = g_glyph_uvs[gi];
    int tidx = (int)(unsigned char)ge.ch - 0x20;
    if (tidx <= 0 || tidx >= 95 || g_tex_glyphs[tidx] <= 0) return true;

    int ix0 = (int)floorf(qx0 + 0.5f), iy0 = (int)floorf(qy0 + 0.5f);
    int ix1 = (int)ceilf (qx1 + 0.5f), iy1 = (int)ceilf (qy1 + 0.5f);
    if (ix1 <= cx0 || ix0 >= cx1 || iy1 <= cy0 || iy0 >= cy1) return true;

    vgui_set_color(api, col_abgr);
    api->set_tex(api->surf, g_tex_glyphs[tidx]);
    api->tex_rect(api->surf, ix0, iy0, ix1, iy1);
    api->texts_drawn++;
    return true;
}

static uint32_t vgui_try_draw_cached_string_run(
    VguiSurfaceApi* api,
    const ImDrawList* cl,
    const ImDrawCmd& cmd,
    unsigned int start_idx,
    int cx0, int cy0, int cx1, int cy1,
    const ImVec2& wp,
    int* in_out_uploads) {
    if (!g_tex_ready || !g_atlas_rgba || !api->set_tex || !api->tex_rect || !g_fn_create_tex || !g_fn_set_tex_rgba) return 0u;

    struct RunGlyph {
        float x0, y0, x1, y1;
        int   uv_idx;
        char  ch;
    } glyphs[44];
    int n = 0;

    uint32_t base_col = 0;
    float base_y = 0.0f;
    float prev_x1 = 0.0f;
    unsigned int idx = start_idx;
    while (idx + 5 < cmd.ElemCount && n < 44) {
        const ImDrawVert& v0 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 0]];
        const ImDrawVert& v1 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 1]];
        const ImDrawVert& v2 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 2]];
        const ImDrawVert& w0 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 3]];
        const ImDrawVert& w1 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 4]];
        const ImDrawVert& w2 = cl->VtxBuffer[cmd.VtxOffset + cl->IdxBuffer[cmd.IdxOffset + idx + 5]];
        float qx0, qy0, qx1, qy1, qu0, qv0, qu1, qv1;
        bool uniform = false;
        if (!is_axis_aligned_quad(v0, v1, v2, w0, w1, w2, qx0, qy0, qx1, qy1, qu0, qv0, qu1, qv1, uniform) || !uniform) break;
        bool white = (fabsf(qu0 - wp.x) < 0.004f && fabsf(qu1 - wp.x) < 0.004f &&
                      fabsf(qv0 - wp.y) < 0.004f && fabsf(qv1 - wp.y) < 0.004f);
        if (white) break;

        int gi = vgui_find_glyph_entry(qu0, qv0, qu1, qv1);
        if (gi < 0) break;
        const GlyphUvEntry& ge = g_glyph_uvs[gi];
        int tidx = (int)(unsigned char)ge.ch - 0x20;
        if (tidx <= 0 || tidx >= 95 || ge.gw == 0 || ge.gh == 0) break;

        // Dynamic numeric / arrow / indicator readouts fall through to single glyphs (no cache churn)
        if ((ge.ch >= '0' && ge.ch <= '9') || ge.ch == '<' || ge.ch == '>') break;

        if (n == 0) {
            uint8_t base_a = (uint8_t)((v0.col >> 24) & 0xFFu);
            if (base_a < 8u) return 0u;
            base_col = v0.col;
            base_y   = qy0;
        } else {
            if (v0.col != base_col) break;
            if (fabsf(qy0 - base_y) > 12.0f) break;
            if (qx0 < prev_x1 - 4.0f || qx0 > prev_x1 + 22.0f) break;
        }

        glyphs[n++] = RunGlyph{ qx0, qy0, qx1, qy1, gi, ge.ch };
        prev_x1 = qx1;
        idx += 6u;
    }

    if (n < 3) return 0u;

    int bx0 = (int)floorf(glyphs[0].x0 + 0.5f);
    int by0 = (int)floorf(glyphs[0].y0 + 0.5f);
    int bx1 = (int)ceilf (glyphs[0].x1 + 0.5f);
    int by1 = (int)ceilf (glyphs[0].y1 + 0.5f);
    for (int i = 1; i < n; ++i) {
        int gx0 = (int)floorf(glyphs[i].x0 + 0.5f);
        int gy0 = (int)floorf(glyphs[i].y0 + 0.5f);
        int gx1 = (int)ceilf (glyphs[i].x1 + 0.5f);
        int gy1 = (int)ceilf (glyphs[i].y1 + 0.5f);
        if (gx0 < bx0) bx0 = gx0;
        if (gy0 < by0) by0 = gy0;
        if (gx1 > bx1) bx1 = gx1;
        if (gy1 > by1) by1 = gy1;
    }

    int w = bx1 - bx0;
    int h = by1 - by0;
    if (w < 8 || w > 384 || h < 8 || h > 40) return 0u;
    if (bx0 < cx0 || bx1 > cx1 || by0 < cy0 || by1 > cy1) return 0u;

    uint64_t hash = 14695981039346656037ULL;
    char key_chars[48]{};
    for (int i = 0; i < n; ++i) {
        key_chars[i] = glyphs[i].ch;
        hash ^= (uint64_t)(unsigned char)glyphs[i].ch;
        hash *= 1099511628211ULL;
    }
    hash ^= ((uint64_t)(uint8_t)g_active_font << 16) ^ ((uint64_t)(uint16_t)h << 24) ^ ((uint64_t)(uint8_t)n << 40);

    int hit = -1;
    int free_slot = -1;
    int lru_slot = 0;
    uint32_t oldest = g_str_cache[0].last_frame;
    for (int s = 0; s < (int)VGUI_STR_CACHE_CAP; ++s) {
        VguiStringTex& st = g_str_cache[s];
        if (st.tex_id > 0 && st.hash == hash && st.len == (uint8_t)n &&
            st.font_slot == (int8_t)g_active_font && st.h == (int16_t)h &&
            memcmp(st.text, key_chars, (size_t)n) == 0) {
            hit = s;
            break;
        }
        if (st.tex_id <= 0 && free_slot < 0) free_slot = s;
        if (st.last_frame < oldest) {
            oldest = st.last_frame;
            lru_slot = s;
        }
    }

    if (hit < 0) {
        if (*in_out_uploads >= 12) return 0u;
        int slot_idx = (free_slot >= 0) ? free_slot : lru_slot;
        VguiStringTex& st = g_str_cache[slot_idx];
        if (st.tex_id <= 0) {
            st.tex_id = g_fn_create_tex(api->surf, 1);
            if (st.tex_id <= 0) return 0u;
        }
        static uint8_t s_rgba[384 * 40 * 4];
        memset(s_rgba, 0, (size_t)w * (size_t)h * 4u);
        for (int i = 0; i < n; ++i) {
            const GlyphUvEntry& ge = g_glyph_uvs[glyphs[i].uv_idx];
            int dx0 = (int)floorf(glyphs[i].x0 + 0.5f) - bx0;
            int dy0 = (int)floorf(glyphs[i].y0 + 0.5f) - by0;
            for (int py = 0; py < (int)ge.gh; ++py) {
                int oy = dy0 + py;
                if (oy < 0 || oy >= h) continue;
                const uint8_t* src_row = g_atlas_rgba + ((size_t)(ge.ay0 + py) * (size_t)g_atlas_w + (size_t)ge.ax0) * 4u;
                uint8_t* dst_row = s_rgba + (size_t)oy * (size_t)w * 4u;
                for (int px = 0; px < (int)ge.gw; ++px) {
                    int ox = dx0 + px;
                    if (ox < 0 || ox >= w) continue;
                    uint8_t sa = src_row[px * 4 + 3];
                    uint8_t* dp = dst_row + (size_t)ox * 4u;
                    dp[0] = 255;
                    dp[1] = 255;
                    dp[2] = 255;
                    if (sa > dp[3]) dp[3] = sa;
                }
            }
        }
        g_fn_set_tex_rgba(api->surf, st.tex_id, s_rgba, w, h);
        (*in_out_uploads)++;
        st.hash      = hash;
        st.w         = (int16_t)w;
        st.h         = (int16_t)h;
        st.len       = (uint8_t)n;
        st.font_slot = (int8_t)g_active_font;
        memcpy(st.text, key_chars, (size_t)n);
        hit = slot_idx;
    }

    VguiStringTex& chosen = g_str_cache[hit];
    chosen.last_frame = g_str_frame_seq;
    vgui_set_color(api, base_col);
    api->set_tex(api->surf, chosen.tex_id);
    api->tex_rect(api->surf, bx0, by0, bx0 + chosen.w, by0 + chosen.h);
    api->texts_drawn++;
    return (uint32_t)n * 6u;
}

static void vgui_shape_noop_cb(const ImDrawList*, const ImDrawCmd*) {}

static void vgui_flush_text_run(VguiSurfaceApi* api, VguiTextRun* run) {
    if (run->len <= 0) return;
    run->text[run->len] = '\0';
    if (api->colored_text && api->default_font != 0 && api->texts_drawn < VGUI_MAX_TEXTS_PER_FRAME) {
        int tx = (int)floorf(run->start_x);
        int ty = (int)floorf(run->min_y) - 2;
        if (tx < run->cx0) tx = run->cx0;
        if (ty < run->cy0) ty = run->cy0;
        if (tx >= 0 && tx < api->fb_w && ty >= 0 && ty < api->fb_h && tx < run->cx1 && ty < run->cy1) {
            uint8_t r = (uint8_t)(run->col_abgr & 0xFFu);
            uint8_t g = (uint8_t)((run->col_abgr >> 8) & 0xFFu);
            uint8_t b = (uint8_t)((run->col_abgr >> 16) & 0xFFu);
            uint8_t a = (uint8_t)((run->col_abgr >> 24) & 0xFFu);
            if (a >= 8) {
                int fh = (int)(15.0f * (float)api->fb_h / 1080.0f + 0.5f);
                if (fh < 12) fh = 12;
                if (fh > 24) fh = 24;
                api->colored_text(api->surf, api->default_font, fh, tx, ty, (int)r, (int)g, (int)b, (int)a, "%s", run->text);
                api->texts_drawn++;
                api->has_col = 0;
            }
        }
    }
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

    fn_vgui_set_color_t    fn_col  = nullptr;
    fn_vgui_rect_t         fn_rect = nullptr;
    fn_vgui_line_t         fn_line = nullptr;
    fn_vgui_colored_text_t fn_text = nullptr;
    if (!apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_SET_COLOR), &fn_col, sizeof(fn_col)) ||
        !apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_FILLED_RECT), &fn_rect, sizeof(fn_rect))) {
        return;
    }
    apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_LINE), &fn_line, sizeof(fn_line));
    apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_COLORED_TXT), &fn_text, sizeof(fn_text));
    if (!apex_is_valid_ptr((const void*)fn_col) || !apex_is_valid_ptr((const void*)fn_rect)) return;
    if (!apex_is_valid_ptr((const void*)fn_line)) fn_line = nullptr;
    if (!apex_is_valid_ptr((const void*)fn_text)) fn_text = nullptr;

    int fb_w = (int)g_apex_screen_w;
    int fb_h = (int)g_apex_screen_h;
    uint32_t font_h = (uint32_t)default_font;
    if (font_h == 0) font_h = 19u;

    VguiSurfaceApi api{ surf, fn_col, fn_rect, fn_text, nullptr, nullptr, fn_line, font_h, 0u, 0, 0u, 0u, fb_w, fb_h };
    vgui_ensure_textures(eboot_base, &api);
    VguiTextRun run{};
    g_str_frame_seq++;
    int frame_uploads = 0;
    g_backend = APEX_BACKEND_VGUI_SURFACE;
    snprintf(g_status, sizeof(g_status), g_tex_ready ? "VGUI Tex+Font" : "VGUI Active");

    ImVec2 wp = ImGui::GetIO().Fonts->TexUvWhitePixel;

    for (int n = 0; n < dd->CmdListsCount; ++n) {
        const ImDrawList* cl = dd->CmdLists[n];
        for (int cmd_i = 0; cmd_i < cl->CmdBuffer.Size; ++cmd_i) {
            const ImDrawCmd& cmd = cl->CmdBuffer[cmd_i];
            if (cmd.UserCallback) {
                vgui_flush_text_run(&api, &run);
                if (cmd.UserCallback == vgui_shape_noop_cb) {
                    uintptr_t raw = (uintptr_t)cmd.UserCallbackData;
                    if (raw > 0 && raw <= (uintptr_t)g_ui_shape_count) {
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
                            int rx0 = (int)floorf(qx0 + 0.25f); if (rx0 < cx0) rx0 = cx0;
                            int ry0 = (int)floorf(qy0 + 0.25f); if (ry0 < cy0) ry0 = cy0;
                            int rx1 = (int)ceilf (qx1 - 0.25f); if (rx1 > cx1) rx1 = cx1;
                            int ry1 = (int)ceilf (qy1 - 0.25f); if (ry1 > cy1) ry1 = cy1;
                            vgui_fill_rect(&api, rx0, ry0, rx1, ry1, v0.col);
                        } else if (g_active_font == APEX_FONT_SYSTEM && fn_text) {
                            vgui_push_glyph_quad(&api, &run, cx0, cy0, cx1, cy1, qx0, qy0, qx1, qy1, qu0, qv0, qu1, qv1, v0.col);
                        } else {
                            uint32_t consumed = vgui_try_draw_cached_string_run(&api, cl, cmd, idx, cx0, cy0, cx1, cy1, wp, &frame_uploads);
                            if (consumed > 0u) {
                                idx += consumed;
                                continue;
                            }
                            if (vgui_draw_textured_glyph_tex(&api, cx0, cy0, cx1, cy1, qx0, qy0, qx1, qy1, qu0, qv0, qu1, qv1, v0.col)) {
                                // Drawn with 1 GPU textured glyph
                            } else if (fn_text) {
                                vgui_push_glyph_quad(&api, &run, cx0, cy0, cx1, cy1, qx0, qy0, qx1, qy1, qu0, qv0, qu1, qv1, v0.col);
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
            vgui_flush_text_run(&api, &run);
        }
    }

    typedef void (*fn_vgui_flush_text_t)(void* surf);
    fn_vgui_flush_text_t fn_flush = nullptr;
    apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_FLUSH_TEXT), &fn_flush, sizeof(fn_flush));
    if (apex_is_valid_ptr((const void*)fn_flush)) {
        fn_flush(surf);
    }

    g_vgui_last_rects = api.rects_drawn;
    g_vgui_last_texts = api.texts_drawn;
    g_vgui_last_apis  = (fn_col ? 1u : 0u) | (fn_rect ? 2u : 0u) | (fn_text ? 4u : 0u) | (g_tex_ready ? 8u : 0u) | (fn_line ? 16u : 0u);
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
    if (g_ui_shape_count < VGUI_SHAPE_CAP) {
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

void apex_overlay_circle_filled(float cx, float cy, float radius, uint32_t abgr, int segments) {
    if (!g_ready) return;
    ImGui::GetBackgroundDrawList()->AddCircleFilled(ImVec2(cx, cy), radius, abgr, segments);
}

void apex_overlay_text(float x, float y, const char* text, uint32_t abgr) {
    if (!g_ready || !text) return;
    ImGui::GetBackgroundDrawList()->AddText(ImVec2(x, y), abgr, text);
}

} // extern "C"
