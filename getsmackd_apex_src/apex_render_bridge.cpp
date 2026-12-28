// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_render_bridge.cpp
// C++17 / apex_render_bridge.cpp / PS4 Orbis PRX / #GetSmackd Apex Legends

#include "apex_render_bridge.h"
#include "apex_offsets.h"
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

    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = false;

#ifdef APEX_HAS_SATOSHI
    g_fonts[APEX_FONT_SATOSHI] = io.Fonts->AddFontFromMemoryTTF((void*)g_font_satoshi, (int)g_font_satoshi_len, 18.0f, &cfg);
#endif
#ifdef APEX_HAS_TAJAWAL
    g_fonts[APEX_FONT_TAJAWAL] = io.Fonts->AddFontFromMemoryTTF((void*)g_font_tajawal, (int)g_font_tajawal_len, 18.0f, &cfg);
#endif
#ifdef APEX_HAS_RAJDHANI
    g_fonts[APEX_FONT_RAJDHANI] = io.Fonts->AddFontFromMemoryTTF((void*)g_font_rajdhani, (int)g_font_rajdhani_len, 18.0f, &cfg);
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

    ImGui::StyleColorsDark();
    g_backend = APEX_BACKEND_GNM_HOOK;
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

void apex_overlay_line(float x1, float y1, float x2, float y2, uint32_t abgr, float thickness) {
    if (!g_ready) return;
    ImGui::GetBackgroundDrawList()->AddLine(ImVec2(x1, y1), ImVec2(x2, y2), abgr, thickness);
}

void apex_overlay_rect(float x, float y, float w, float h, uint32_t abgr, float thickness, int filled) {
    if (!g_ready) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (filled) dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), abgr, 0.0f);
    else        dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), abgr, 0.0f, 0, thickness);
}

void apex_overlay_circle(float cx, float cy, float radius, uint32_t abgr, int segments, float thickness) {
    if (!g_ready) return;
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
