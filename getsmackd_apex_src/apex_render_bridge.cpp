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

struct GlyphSpan {
    uint8_t dx0;
    uint8_t dx1;
    uint8_t dy;
    uint8_t tier; // 1 = soft AA fringe, 2 = solid core
};

struct GlyphUvEntry {
    float    u0, v0, u1, v1;
    uint32_t span_start;
    uint16_t span_count;
    uint8_t  gw, gh;
    int8_t   font_slot;
    char     ch;
};

struct VguiFringeRect {
    int16_t  x0, y0, x1, y1;
    uint32_t col;
};

static constexpr uint32_t GLYPH_SPAN_POOL_CAP = 32768u;
static constexpr uint32_t VGUI_FRINGE_BUF_CAP = 2048u;

static GlyphSpan         g_span_pool[GLYPH_SPAN_POOL_CAP];
static uint32_t          g_span_pool_used = 0;
static GlyphUvEntry      g_glyph_uvs[APEX_FONT_COUNT * 112];
static int               g_glyph_uv_count = 0;
static VguiFringeRect    g_fringe_buf[VGUI_FRINGE_BUF_CAP];
static uint32_t          g_fringe_count   = 0;
static uint32_t          g_vgui_last_rects = 0;
static uint32_t          g_vgui_last_texts = 0;
static uint32_t          g_vgui_last_apis  = 0;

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
    g_span_pool_used = 0;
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
                uint32_t s_start = g_span_pool_used;
                uint16_t s_count = 0;
                uint8_t  gw = 0, gh = 0;
                if (g_atlas_rgba && g_atlas_w > 0 && g_atlas_h > 0) {
                    int ax0 = (int)floorf(g.U0 * (float)g_atlas_w + 0.1f);
                    int ay0 = (int)floorf(g.V0 * (float)g_atlas_h + 0.1f);
                    int ax1 = (int)ceilf (g.U1 * (float)g_atlas_w - 0.1f);
                    int ay1 = (int)ceilf (g.V1 * (float)g_atlas_h - 0.1f);
                    if (ax0 < 0) ax0 = 0;
                    if (ay0 < 0) ay0 = 0;
                    if (ax1 > g_atlas_w) ax1 = g_atlas_w;
                    if (ay1 > g_atlas_h) ay1 = g_atlas_h;
                    int lw = ax1 - ax0;
                    int lh = ay1 - ay0;
                    if (lw > 0 && lh > 0 && lw < 64 && lh < 64) {
                        gw = (uint8_t)lw;
                        gh = (uint8_t)lh;
                        for (int dy = 0; dy < lh; ++dy) {
                            const uint8_t* row_tp = g_atlas_rgba + ((size_t)(ay0 + dy) * (size_t)g_atlas_w + (size_t)ax0) * 4u;
                            int run_x0 = -1;
                            uint8_t run_tier = 0;
                            for (int dx = 0; dx < lw; ++dx) {
                                uint8_t ta = row_tp[(size_t)dx * 4u + 3u];
                                uint8_t tier = (ta >= 160u) ? 2u : ((ta >= 64u) ? 1u : 0u);
                                if (tier != run_tier) {
                                    if (run_tier != 0 && run_x0 >= 0 && g_span_pool_used < GLYPH_SPAN_POOL_CAP) {
                                        g_span_pool[g_span_pool_used++] = GlyphSpan{
                                            (uint8_t)run_x0, (uint8_t)dx, (uint8_t)dy, run_tier
                                        };
                                        s_count++;
                                    }
                                    run_x0   = (tier != 0) ? dx : -1;
                                    run_tier = tier;
                                }
                            }
                            if (run_tier != 0 && run_x0 >= 0 && g_span_pool_used < GLYPH_SPAN_POOL_CAP) {
                                g_span_pool[g_span_pool_used++] = GlyphSpan{
                                    (uint8_t)run_x0, (uint8_t)lw, (uint8_t)dy, run_tier
                                };
                                s_count++;
                            }
                        }
                    }
                }
                g_glyph_uvs[g_glyph_uv_count++] = GlyphUvEntry{
                    g.U0, g.V0, g.U1, g.V1, s_start, s_count, gw, gh, (int8_t)fi, (char)g.Codepoint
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

typedef void (*fn_vgui_set_color_t)(void* surf, int r, int g, int b, int a);
typedef void (*fn_vgui_rect_t)(void* surf, int x0, int y0, int x1, int y1);
typedef void (*fn_vgui_line_t)(void* surf, int x0, int y0, int x1, int y1);
typedef void (*fn_vgui_colored_text_t)(void* surf, uint32_t font, int font_height, int x, int y, int r, int g, int b, int a, const char* fmt, ...);

static constexpr uint32_t VGUI_MAX_RECTS_PER_FRAME  = 24000u;
static constexpr uint32_t VGUI_FRINGE_RECT_CUTOFF   = 16000u;
static constexpr uint32_t VGUI_MAX_TEXTS_PER_FRAME  = 500u;

struct VguiSurfaceApi {
    void*                  surf;
    fn_vgui_set_color_t    set_color;
    fn_vgui_rect_t         filled_rect;
    fn_vgui_colored_text_t colored_text;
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

static void vgui_flush_fringe_rects(VguiSurfaceApi* api) {
    for (uint32_t i = 0; i < g_fringe_count && api->rects_drawn < VGUI_MAX_RECTS_PER_FRAME; ++i) {
        const VguiFringeRect& r = g_fringe_buf[i];
        vgui_fill_rect(api, (int)r.x0, (int)r.y0, (int)r.x1, (int)r.y1, r.col);
    }
    g_fringe_count = 0;
}

static bool vgui_draw_cached_glyph(
    VguiSurfaceApi* api,
    int cx0, int cy0, int cx1, int cy1,
    float qx0, float qy0, float qx1, float qy1,
    float qu0, float qv0, float qu1, float qv1,
    uint32_t col_abgr) {
    uint8_t base_a = (uint8_t)((col_abgr >> 24) & 0xFFu);
    if (base_a < 8u) return true;

    int gi = vgui_find_glyph_entry(qu0, qv0, qu1, qv1);
    if (gi < 0) return false;
    const GlyphUvEntry& ge = g_glyph_uvs[gi];
    if (ge.gw == 0 || ge.gh == 0) return true;

    int bx0 = (int)floorf(qx0 + 0.5f);
    int by0 = (int)floorf(qy0 + 0.5f);
    float qw = qx1 - qx0;
    float qh = qy1 - qy0;
    bool unit_scale = (fabsf(qw - (float)ge.gw) < 0.75f && fabsf(qh - (float)ge.gh) < 0.75f);
    float sx = unit_scale ? 1.0f : (qw / (float)ge.gw);
    float sy = unit_scale ? 1.0f : (qh / (float)ge.gh);

    uint8_t fringe_a = (uint8_t)(((uint32_t)base_a * 134u) / 255u);
    uint32_t fringe_col = ((uint32_t)fringe_a << 24) | (col_abgr & 0x00FFFFFFu);
    bool allow_fringe = (fringe_a >= 24u) && ((api->rects_drawn + g_fringe_count) < VGUI_FRINGE_RECT_CUTOFF);

    for (uint16_t k = 0; k < ge.span_count; ++k) {
        const GlyphSpan& sp = g_span_pool[ge.span_start + k];
        int rx0, rx1, ry0, ry1;
        if (unit_scale) {
            rx0 = bx0 + (int)sp.dx0;
            rx1 = bx0 + (int)sp.dx1;
            ry0 = by0 + (int)sp.dy;
            ry1 = ry0 + 1;
        } else {
            rx0 = (int)floorf(qx0 + (float)sp.dx0 * sx + 0.5f);
            rx1 = (int)floorf(qx0 + (float)sp.dx1 * sx + 0.5f);
            ry0 = (int)floorf(qy0 + (float)sp.dy * sy + 0.5f);
            ry1 = (int)floorf(qy0 + (float)(sp.dy + 1) * sy + 0.5f);
            if (rx1 <= rx0) rx1 = rx0 + 1;
            if (ry1 <= ry0) ry1 = ry0 + 1;
        }
        if (rx0 < cx0) rx0 = cx0;
        if (ry0 < cy0) ry0 = cy0;
        if (rx1 > cx1) rx1 = cx1;
        if (ry1 > cy1) ry1 = cy1;
        if (rx1 <= rx0 || ry1 <= ry0) continue;

        if (sp.tier == 2u) {
            vgui_fill_rect(api, rx0, ry0, rx1, ry1, col_abgr);
        } else if (allow_fringe) {
            if (g_fringe_count >= VGUI_FRINGE_BUF_CAP) {
                vgui_flush_fringe_rects(api);
            }
            if ((api->rects_drawn + g_fringe_count) < VGUI_FRINGE_RECT_CUTOFF) {
                g_fringe_buf[g_fringe_count++] = VguiFringeRect{
                    (int16_t)rx0, (int16_t)ry0, (int16_t)rx1, (int16_t)ry1, fringe_col
                };
            }
        }
    }
    api->texts_drawn++;
    return true;
}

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
    fn_vgui_colored_text_t fn_text = nullptr;
    if (!apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_SET_COLOR), &fn_col, sizeof(fn_col)) ||
        !apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_FILLED_RECT), &fn_rect, sizeof(fn_rect))) {
        return;
    }
    apex_safe_read((const void*)(eboot_base + APX_RVA_SURF_DRAW_COLORED_TXT), &fn_text, sizeof(fn_text));
    if (!apex_is_valid_ptr((const void*)fn_col) || !apex_is_valid_ptr((const void*)fn_rect)) return;
    if (!apex_is_valid_ptr((const void*)fn_text)) fn_text = nullptr;

    int fb_w = (int)g_apex_screen_w;
    int fb_h = (int)g_apex_screen_h;
    uint32_t font_h = (uint32_t)default_font;
    if (font_h == 0) font_h = 19u;

    VguiSurfaceApi api{ surf, fn_col, fn_rect, fn_text, font_h, 0u, 0, 0u, 0u, fb_w, fb_h };
    VguiTextRun run{};
    g_fringe_count = 0;
    g_backend = APEX_BACKEND_VGUI_SURFACE;
    snprintf(g_status, sizeof(g_status), "VGUI Active");

    ImVec2 wp = ImGui::GetIO().Fonts->TexUvWhitePixel;

    for (int n = 0; n < dd->CmdListsCount; ++n) {
        const ImDrawList* cl = dd->CmdLists[n];
        for (int cmd_i = 0; cmd_i < cl->CmdBuffer.Size; ++cmd_i) {
            const ImDrawCmd& cmd = cl->CmdBuffer[cmd_i];
            if (cmd.UserCallback) {
                vgui_flush_text_run(&api, &run);
                vgui_flush_fringe_rects(&api);
                cmd.UserCallback(cl, &cmd);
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
                            vgui_flush_fringe_rects(&api);
                            int rx0 = (int)floorf(qx0 + 0.25f); if (rx0 < cx0) rx0 = cx0;
                            int ry0 = (int)floorf(qy0 + 0.25f); if (ry0 < cy0) ry0 = cy0;
                            int rx1 = (int)ceilf (qx1 - 0.25f); if (rx1 > cx1) rx1 = cx1;
                            int ry1 = (int)ceilf (qy1 - 0.25f); if (ry1 > cy1) ry1 = cy1;
                            vgui_fill_rect(&api, rx0, ry0, rx1, ry1, v0.col);
                        } else if (g_active_font == APEX_FONT_SYSTEM && fn_text) {
                            vgui_push_glyph_quad(&api, &run, cx0, cy0, cx1, cy1, qx0, qy0, qx1, qy1, qu0, qv0, qu1, qv1, v0.col);
                        } else if (!vgui_draw_cached_glyph(&api, cx0, cy0, cx1, cy1, qx0, qy0, qx1, qy1, qu0, qv0, qu1, qv1, v0.col)) {
                            if (fn_text) {
                                vgui_push_glyph_quad(&api, &run, cx0, cy0, cx1, cy1, qx0, qy0, qx1, qy1, qu0, qv0, qu1, qv1, v0.col);
                            } else {
                                vgui_draw_textured_quad(&api, cx0, cy0, cx1, cy1, qx0, qy0, qx1, qy1, qu0, qv0, qu1, qv1, v0.col);
                            }
                        }
                        idx += 6;
                        continue;
                    }
                }

                vgui_flush_text_run(&api, &run);
                vgui_flush_fringe_rects(&api);
                bool white_tri = (fabsf(v0.uv.x - wp.x) < 0.004f && fabsf(v1.uv.x - wp.x) < 0.004f && fabsf(v2.uv.x - wp.x) < 0.004f &&
                                  fabsf(v0.uv.y - wp.y) < 0.004f && fabsf(v1.uv.y - wp.y) < 0.004f && fabsf(v2.uv.y - wp.y) < 0.004f);
                if (white_tri && api.rects_drawn < VGUI_MAX_RECTS_PER_FRAME) {
                    vgui_draw_solid_triangle(&api, cx0, cy0, cx1, cy1, v0, v1, v2);
                }
                idx += 3;
            }
            vgui_flush_text_run(&api, &run);
            vgui_flush_fringe_rects(&api);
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
    g_vgui_last_apis  = (fn_col ? 1u : 0u) | (fn_rect ? 2u : 0u) | (fn_text ? 4u : 0u);
}

void apex_bridge_get_vgui_stats(uint32_t* out_rects, uint32_t* out_texts, uint32_t* out_api_mask) {
    if (out_rects)    *out_rects    = g_vgui_last_rects;
    if (out_texts)    *out_texts    = g_vgui_last_texts;
    if (out_api_mask) *out_api_mask = g_vgui_last_apis;
}

void apex_overlay_line(float x1, float y1, float x2, float y2, uint32_t abgr, float thickness) {
    if (!g_ready) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (!dl) return;
    float t = (thickness >= 1.0f) ? thickness : 1.0f;
    float ht = t * 0.5f;
    if (fabsf(x2 - x1) < 1.0f) {
        float ya = fminf(y1, y2), yb = fmaxf(y1, y2);
        dl->AddRectFilled(ImVec2(x1 - ht, ya), ImVec2(x1 + ht, yb), abgr);
        return;
    }
    if (fabsf(y2 - y1) < 1.0f) {
        float xa = fminf(x1, x2), xb = fmaxf(x1, x2);
        dl->AddRectFilled(ImVec2(xa, y1 - ht), ImVec2(xb, y1 + ht), abgr);
        return;
    }
    if (g_backend != APEX_BACKEND_VGUI_SURFACE) {
        dl->AddLine(ImVec2(x1, y1), ImVec2(x2, y2), abgr, t);
        return;
    }
    float dx = x2 - x1, dy = y2 - y1;
    float dist = sqrtf(dx * dx + dy * dy);
    int steps = (int)ceilf(dist / 6.0f);
    if (steps < 2) steps = 2;
    if (steps > 40) steps = 40;
    for (int i = 0; i < steps; ++i) {
        float t0 = (float)i / (float)steps;
        float t1 = (float)(i + 1) / (float)steps;
        float ax = x1 + dx * t0, ay = y1 + dy * t0;
        float bx = x1 + dx * t1, by = y1 + dy * t1;
        dl->AddRectFilled(ImVec2(fminf(ax, bx) - ht, fminf(ay, by) - ht),
                          ImVec2(fmaxf(ax, bx) + ht, fmaxf(ay, by) + ht), abgr);
    }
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
        int segs = (segments >= 8 && segments <= 48) ? segments : 32;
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

void apex_overlay_circle_filled(float cx, float cy, float radius, uint32_t abgr, int segments) {
    if (!g_ready) return;
    ImGui::GetBackgroundDrawList()->AddCircleFilled(ImVec2(cx, cy), radius, abgr, segments);
}

void apex_overlay_text(float x, float y, const char* text, uint32_t abgr) {
    if (!g_ready || !text) return;
    ImGui::GetBackgroundDrawList()->AddText(ImVec2(x, y), abgr, text);
}

} // extern "C"
