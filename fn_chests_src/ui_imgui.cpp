// fn-chests-ps4-main/ui_imgui.cpp
// Dear ImGui v1.91.9 + Unreal Engine UCanvas::K2_DrawTriangle backend + #GetSmackd PC-style Menu
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "imgui/imgui.h"
#include "imgui/imgui_internal.h"
#include "fn_bridge.h"

// ---- Freestanding C++ runtime stubs (links -lSceLibcInternal, zero libc++) ----
void* operator new(size_t n) { return malloc(n ? n : 1); }
void* operator new[](size_t n) { return malloc(n ? n : 1); }
void  operator delete(void* p) noexcept { free(p); }
void  operator delete[](void* p) noexcept { free(p); }
void  operator delete(void* p, size_t) noexcept { free(p); }
void  operator delete[](void* p, size_t) noexcept { free(p); }
extern "C" {
    int  __cxa_guard_acquire(long long* g) { return *((char*)g) == 0; }
    void __cxa_guard_release(long long* g) { *((char*)g) = 1; }
    void __cxa_guard_abort(long long*) {}
    void __cxa_pure_virtual() { for (;;) {} }
    void* __dso_handle = nullptr;
    int  __cxa_atexit(void (*)(void*), void*, void*) { return 0; }
}

// ---- CUSA07022 v05.31 Verified UFunction Addresses ----
static const uint64_t A_FN_K2_DRAWTRI     = 0x11b29840ULL; // UCanvas::K2_DrawTriangle(UTexture*, TArray<FCanvasUVTri>)
static const uint64_t A_CLS_KRL           = 0x11a39d18ULL; // UKismetRenderingLibrary Class
static const uint64_t A_FN_IMPORT_TEX2D   = 0x119dff30ULL; // UKismetRenderingLibrary::ImportBufferAsTexture2D

struct alignas(8) FCanvasUVTri {
    double v0_x, v0_y, v0_u, v0_v;
    float  v0_r, v0_g, v0_b, v0_a;
    double v1_x, v1_y, v1_u, v1_v;
    float  v1_r, v1_g, v1_b, v1_a;
    double v2_x, v2_y, v2_u, v2_v;
    float  v2_r, v2_g, v2_b, v2_a;
};

struct ClipVert {
    float x, y, u, v, r, g, b, a;
};

static inline ClipVert LerpV(const ClipVert& a, const ClipVert& b, float t) {
    return ClipVert{
        a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
        a.u + (b.u - a.u) * t, a.v + (b.v - a.v) * t,
        a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t
    };
}

// 4-edge Sutherland-Hodgman polygon clipper against ImDrawCmd::ClipRect
static int ClipEdge(const ClipVert* in, int n_in, ClipVert* out, int edge, float val) {
    if (n_in <= 0) return 0;
    auto inside = [&](const ClipVert& v) -> bool {
        switch (edge) {
        case 0: return v.x >= val; // left
        case 1: return v.x <= val; // right
        case 2: return v.y >= val; // top
        default:return v.y <= val; // bottom
        }
    };
    auto intersect = [&](const ClipVert& a, const ClipVert& b) -> ClipVert {
        float da = (edge < 2) ? (a.x - val) : (a.y - val);
        float db = (edge < 2) ? (b.x - val) : (b.y - val);
        float denom = da - db;
        float t = (denom != 0.0f) ? (da / denom) : 0.0f;
        if (t < 0.0f) t = 0.0f; else if (t > 1.0f) t = 1.0f;
        return LerpV(a, b, t);
    };
    int n_out = 0;
    ClipVert s = in[n_in - 1];
    bool s_in = inside(s);
    for (int i = 0; i < n_in && n_out < 12; i++) {
        ClipVert p = in[i];
        bool p_in = inside(p);
        if (p_in) {
            if (!s_in && n_out < 12) out[n_out++] = intersect(s, p);
            if (n_out < 12) out[n_out++] = p;
        } else if (s_in && n_out < 12) {
            out[n_out++] = intersect(s, p);
        }
        s = p;
        s_in = p_in;
    }
    return n_out;
}

// ---- Minimal Stored-DEFLATE RGBA PNG Encoder (for ImportBufferAsTexture2D) ----
static uint32_t png_crc32(const uint8_t* data, size_t len) {
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < len; i++) {
        c ^= data[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ ((c & 1u) ? 0xedb88320u : 0u);
    }
    return ~c;
}
static void put_be32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static uint8_t* encode_uncompressed_png(const uint8_t* rgba, int w, int h, size_t* out_sz) {
    size_t row_bytes = (size_t)w * 4u + 1u;
    size_t raw_len = row_bytes * (size_t)h;
    size_t nblocks = (raw_len + 65534u) / 65535u;
    size_t zlib_len = 2u + raw_len + nblocks * 5u + 4u;
    size_t total = 8u + (12u + 13u) + (12u + zlib_len) + 12u;
    uint8_t* buf = (uint8_t*)malloc(total);
    if (!buf) return nullptr;

    static const uint8_t SIG[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    memcpy(buf, SIG, 8);
    size_t pos = 8;

    // IHDR
    put_be32(buf + pos, 13); pos += 4;
    memcpy(buf + pos, "IHDR", 4);
    put_be32(buf + pos + 4, (uint32_t)w);
    put_be32(buf + pos + 8, (uint32_t)h);
    buf[pos + 12] = 8; buf[pos + 13] = 6; buf[pos + 14] = 0; buf[pos + 15] = 0; buf[pos + 16] = 0;
    uint32_t ihdr_crc = png_crc32(buf + pos, 17);
    pos += 17; put_be32(buf + pos, ihdr_crc); pos += 4;

    // IDAT
    put_be32(buf + pos, (uint32_t)zlib_len); pos += 4;
    size_t idat_type_pos = pos;
    memcpy(buf + pos, "IDAT", 4); pos += 4;
    buf[pos++] = 0x78; buf[pos++] = 0x01; // zlib header (no compression)

    // Write raw scanlines through stored DEFLATE blocks while accumulating Adler32
    uint32_t s1 = 1, s2 = 0;
    size_t block_hdr_pos = pos;
    pos += 5;
    size_t in_block = 0;
    auto flush_hdr = [&](bool final_blk, size_t blk_sz) {
        buf[block_hdr_pos + 0] = final_blk ? 0x01 : 0x00;
        buf[block_hdr_pos + 1] = (uint8_t)(blk_sz & 0xff);
        buf[block_hdr_pos + 2] = (uint8_t)((blk_sz >> 8) & 0xff);
        uint16_t nlen = (uint16_t)(~blk_sz);
        buf[block_hdr_pos + 3] = (uint8_t)(nlen & 0xff);
        buf[block_hdr_pos + 4] = (uint8_t)((nlen >> 8) & 0xff);
    };
    auto push_byte = [&](uint8_t b) {
        if (in_block == 65535u) {
            flush_hdr(false, in_block);
            block_hdr_pos = pos;
            pos += 5;
            in_block = 0;
        }
        buf[pos++] = b;
        in_block++;
        s1 = (s1 + b) % 65521u;
        s2 = (s2 + s1) % 65521u;
    };
    for (int y = 0; y < h; y++) {
        push_byte(0); // filter None
        const uint8_t* row = rgba + (size_t)y * (size_t)w * 4u;
        for (int x = 0; x < w * 4; x++) push_byte(row[x]);
    }
    flush_hdr(true, in_block);
    put_be32(buf + pos, (s2 << 16) | s1); pos += 4;
    uint32_t idat_crc = png_crc32(buf + idat_type_pos, 4 + zlib_len);
    put_be32(buf + pos, idat_crc); pos += 4;

    // IEND
    put_be32(buf + pos, 0); pos += 4;
    memcpy(buf + pos, "IEND", 4);
    uint32_t iend_crc = png_crc32(buf + pos, 4);
    pos += 4; put_be32(buf + pos, iend_crc); pos += 4;
    *out_sz = pos;
    return buf;
}

// ---- Global ImGui + Backend State ----
static bool     g_im_init = false;
static uint64_t g_font_tex = 0;
static int      g_tex_tries = 0;
static uint64_t g_tex_next_ms = 0;
static FnUiState g_ui;

static void try_create_font_texture(uint64_t world_ctx) {
    static int cool = 0;
    if (g_font_tex || g_tex_tries >= 30) return;
    if (cool > 0) { cool--; return; }
    if (!world_ctx || !fn_readable(A_FN_IMPORT_TEX2D, 8) || !fn_readable(A_CLS_KRL, 8)) { cool = 30; return; }
    uint64_t krl_cdo = 0;
    uint64_t p_cdo = A_CLS_KRL + 0x110;
    if (fn_readable(p_cdo, 8)) krl_cdo = *(volatile uint64_t*)p_cdo;
    if (!krl_cdo || !fn_obj_matches(A_FN_IMPORT_TEX2D, krl_cdo))
        krl_cdo = fn_find_object("Default__KismetRenderingLibrary", nullptr);
    if (!krl_cdo || !fn_obj_matches(A_FN_IMPORT_TEX2D, krl_cdo)) { cool = 60; g_tex_tries++; return; }

    g_tex_tries++;
    cool = 45;
    ImGuiIO& io = ImGui::GetIO();
    unsigned char* pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    if (!pixels || w <= 0 || h <= 0) return;

    size_t png_sz = 0;
    uint8_t* png = encode_uncompressed_png(pixels, w, h, &png_sz);
    if (!png) return;

    struct {
        uint64_t world_ctx;
        uint8_t* data;
        int32_t  num;
        int32_t  max;
        uint64_t ret;
    } params;
    memset(&params, 0, sizeof params);
    params.world_ctx = world_ctx;
    params.data = png;
    params.num  = (int32_t)png_sz;
    params.max  = (int32_t)png_sz;
    fn_call_pe2(krl_cdo, A_FN_IMPORT_TEX2D, &params);
    free(png);

    if (params.ret && fn_readable(params.ret + 0x10, 8)) {
        g_font_tex = params.ret;
        *(volatile uint32_t*)(g_font_tex + 0x08) |= 0x80u; // RF_RootSet: persist across map travel
        io.Fonts->SetTexID((ImTextureID)(uintptr_t)g_font_tex);
        fn_log("imgui: font UTexture2D created via ImportBufferAsTexture2D");
    }
}

// Color unpack helper
static inline void col_u32_to_rgba(ImU32 col, float& r, float& g, float& b, float& a) {
    r = ((col >> IM_COL32_R_SHIFT) & 0xff) / 255.0f;
    g = ((col >> IM_COL32_G_SHIFT) & 0xff) / 255.0f;
    b = ((col >> IM_COL32_B_SHIFT) & 0xff) / 255.0f;
    a = ((col >> IM_COL32_A_SHIFT) & 0xff) / 255.0f;
}

static FCanvasUVTri* g_tri_buf = nullptr;
static int g_tri_cap = 0;

static void render_draw_data(uint64_t canvas, ImDrawData* dd) {
    if (!dd || dd->CmdListsCount <= 0 || !fn_obj_matches(A_FN_K2_DRAWTRI, canvas)) return;
    int max_needed = dd->TotalIdxCount + 512;
    if (max_needed > g_tri_cap) {
        int new_cap = max_needed < 2048 ? 2048 : max_needed;
        FCanvasUVTri* nb = (FCanvasUVTri*)realloc(g_tri_buf, (size_t)new_cap * sizeof(FCanvasUVTri));
        if (!nb) return;
        g_tri_buf = nb; g_tri_cap = new_cap;
    }

    ImVec2 white_uv = ImGui::GetIO().Fonts->TexUvWhitePixel;
    float dw = dd->DisplaySize.x, dh = dd->DisplaySize.y;

    for (int n = 0; n < dd->CmdListsCount; n++) {
        const ImDrawList* cl = dd->CmdLists[n];
        const ImDrawVert* vtx = cl->VtxBuffer.Data;
        const ImDrawIdx*  idx = cl->IdxBuffer.Data;

        for (int ci = 0; ci < cl->CmdBuffer.Size; ci++) {
            const ImDrawCmd& cmd = cl->CmdBuffer[ci];
            if (cmd.UserCallback) continue;
            float cx0 = cmd.ClipRect.x, cy0 = cmd.ClipRect.y;
            float cx1 = cmd.ClipRect.z, cy1 = cmd.ClipRect.w;
            if (cx1 <= cx0 || cy1 <= cy0 || cx1 <= 0.0f || cy1 <= 0.0f || cx0 >= dw || cy0 >= dh) continue;

            uint64_t tex = (uint64_t)(uintptr_t)cmd.GetTexID();
            bool use_tex = (tex != 0 && g_font_tex != 0);
            int tri_cnt = 0;

            for (unsigned t = 0; t + 2 < cmd.ElemCount; t += 3) {
                const ImDrawVert& a = vtx[idx[cmd.IdxOffset + t + 0]];
                const ImDrawVert& b = vtx[idx[cmd.IdxOffset + t + 1]];
                const ImDrawVert& c = vtx[idx[cmd.IdxOffset + t + 2]];

                float minx = fminf(a.pos.x, fminf(b.pos.x, c.pos.x));
                float maxx = fmaxf(a.pos.x, fmaxf(b.pos.x, c.pos.x));
                float miny = fminf(a.pos.y, fminf(b.pos.y, c.pos.y));
                float maxy = fmaxf(a.pos.y, fmaxf(b.pos.y, c.pos.y));
                if (maxx <= cx0 || minx >= cx1 || maxy <= cy0 || miny >= cy1) continue;

                auto to_cv = [&](const ImDrawVert& v) {
                    float r, g, bl, al; col_u32_to_rgba(v.col, r, g, bl, al);
                    float uu = use_tex ? v.uv.x : white_uv.x;
                    float vv = use_tex ? v.uv.y : white_uv.y;
                    return ClipVert{ v.pos.x, v.pos.y, uu, vv, r, g, bl, al };
                };

                // Fast path: entirely inside clip rect
                if (minx >= cx0 && maxx <= cx1 && miny >= cy0 && maxy <= cy1) {
                    if (tri_cnt >= g_tri_cap) break;
                    ClipVert va = to_cv(a), vb = to_cv(b), vc = to_cv(c);
                    g_tri_buf[tri_cnt++] = FCanvasUVTri{
                        va.x, va.y, va.u, va.v, va.r, va.g, va.b, va.a,
                        vb.x, vb.y, vb.u, vb.v, vb.r, vb.g, vb.b, vb.a,
                        vc.x, vc.y, vc.u, vc.v, vc.r, vc.g, vc.b, vc.a
                    };
                } else {
                    ClipVert p0[12], p1[12];
                    p0[0] = to_cv(a); p0[1] = to_cv(b); p0[2] = to_cv(c);
                    int k = ClipEdge(p0, 3, p1, 0, cx0);
                    k = ClipEdge(p1, k, p0, 1, cx1);
                    k = ClipEdge(p0, k, p1, 2, cy0);
                    k = ClipEdge(p1, k, p0, 3, cy1);
                    for (int q = 1; q + 1 < k && tri_cnt < g_tri_cap; q++) {
                        g_tri_buf[tri_cnt++] = FCanvasUVTri{
                            p0[0].x, p0[0].y, p0[0].u, p0[0].v, p0[0].r, p0[0].g, p0[0].b, p0[0].a,
                            p0[q].x, p0[q].y, p0[q].u, p0[q].v, p0[q].r, p0[q].g, p0[q].b, p0[q].a,
                            p0[q+1].x, p0[q+1].y, p0[q+1].u, p0[q+1].v, p0[q+1].r, p0[q+1].g, p0[q+1].b, p0[q+1].a
                        };
                    }
                }
            }

            if (tri_cnt > 0) {
                struct {
                    uint64_t tex;
                    FCanvasUVTri* data;
                    int32_t num;
                    int32_t max;
                } kp = { use_tex ? tex : 0ULL, g_tri_buf, tri_cnt, tri_cnt };
                fn_call_pe2(canvas, A_FN_K2_DRAWTRI, &kp);
            }
        }
    }
}

// ---- Theme Colors (#GetSmackd Pink / Blueish Default) ----
struct ThemeCols {
    ImVec4 p1, p2, bg, card, border, sel;
    ImU32 u_p1, u_p2, u_bg, u_card, u_border;
};
static ThemeCols get_theme(int t, float bg_op) {
    static const ImVec4 P1[5] = {
        { 1.00f, 0.24f, 0.65f, 1.00f }, // 0: #GetSmackd Pink
        { 0.22f, 0.72f, 1.00f, 1.00f }, // 1: Cyber Blue
        { 0.98f, 0.26f, 0.38f, 1.00f }, // 2: Neon Rose
        { 0.66f, 0.34f, 1.00f, 1.00f }, // 3: Royal Violet
        { 0.20f, 0.92f, 0.62f, 1.00f }, // 4: Emerald Mint
    };
    static const ImVec4 P2[5] = {
        { 0.22f, 0.66f, 1.00f, 1.00f }, // 0: Electric Blue
        { 0.96f, 0.30f, 0.68f, 1.00f }, // 1: Pink
        { 0.36f, 0.78f, 1.00f, 1.00f }, // 2: Sky
        { 0.22f, 0.76f, 1.00f, 1.00f }, // 3: Cyan
        { 0.22f, 0.70f, 1.00f, 1.00f }, // 4: Azure
    };
    if (t < 0 || t > 4) t = 0;
    ThemeCols tc;
    tc.p1 = P1[t]; tc.p2 = P2[t];
    tc.bg     = ImVec4(0.038f, 0.046f, 0.082f, bg_op);
    tc.card   = ImVec4(0.055f, 0.068f, 0.118f, 0.94f);
    tc.border = ImVec4(0.18f,  0.24f,  0.40f,  0.90f);
    tc.sel    = ImVec4(tc.p1.x * 0.32f + 0.08f, tc.p1.y * 0.26f + 0.10f, tc.p2.z * 0.32f + 0.14f, 0.96f);
    tc.u_p1   = ImGui::ColorConvertFloat4ToU32(tc.p1);
    tc.u_p2   = ImGui::ColorConvertFloat4ToU32(tc.p2);
    tc.u_bg   = ImGui::ColorConvertFloat4ToU32(tc.bg);
    tc.u_card = ImGui::ColorConvertFloat4ToU32(tc.card);
    tc.u_border = ImGui::ColorConvertFloat4ToU32(tc.border);
    return tc;
}

static ImU32 palette_u32(int idx, const ThemeCols& tc, ImU32 rb) {
    switch (idx) {
    default:
    case 0: return tc.u_p1;
    case 1: return IM_COL32(250, 252, 255, 255);
    case 2: return IM_COL32(52, 245, 108, 255);
    case 3: return IM_COL32(42, 224, 255, 255);
    case 4: return IM_COL32(255, 218, 46, 255);
    case 5: return IM_COL32(255, 72, 174, 255);
    case 6: return IM_COL32(255, 142, 36, 255);
    case 7: return IM_COL32(255, 56, 66, 255);
    }
    (void)rb;
}
static ImU32 reticle_u32(int idx, const ThemeCols& tc, ImU32 rb) {
    switch (idx) {
    default:
    case 0: return tc.u_p1;
    case 1: return IM_COL32(250, 252, 255, 255);
    case 2: return IM_COL32(42, 224, 255, 255);
    case 3: return IM_COL32(255, 56, 66, 255);
    case 4: return IM_COL32(52, 245, 108, 255);
    case 5: return IM_COL32(255, 218, 46, 255);
    case 6: return rb;
    }
}

static ImU32 rainbow_u32() {
    float t = (float)(ImGui::GetTime() * 0.25);
    t -= floorf(t);
    float r = 0, g = 0, b = 0;
    float h = t * 6.0f;
    int s = (int)h; float f = h - s;
    switch (s % 6) {
    case 0: r = 1; g = f; b = 0; break;
    case 1: r = 1 - f; g = 1; b = 0; break;
    case 2: r = 0; g = 1; b = f; break;
    case 3: r = 0; g = 1 - f; b = 1; break;
    case 4: r = f; g = 0; b = 1; break;
    case 5: r = 1; g = 0; b = 1 - f; break;
    }
    return IM_COL32((int)(r * 255), (int)(g * 255), (int)(b * 255), 255);
}

// ---- Custom PC-Style Widgets (Clean Toggle Switch, Sliders, Combos) ----
static bool UiToggle(const char* label, int* v, const ThemeCols& tc) {
    bool b = (*v != 0);
    float h = 20.0f, w = 38.0f;
    ImVec2 p = ImGui::GetCursorScreenPos();
    float avail = ImGui::GetContentRegionAvail().x;
    ImGui::PushID(label);
    bool pressed = ImGui::InvisibleButton("##tgl", ImVec2(avail, 24.0f));
    if (pressed) b = !b;
    *v = b ? 1 : 0;

    bool hov = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (hov) {
        dl->AddRectFilled(p, ImVec2(p.x + avail, p.y + 24.0f), IM_COL32(255, 62, 166, 28), 5.0f);
        dl->AddRect(p, ImVec2(p.x + avail, p.y + 24.0f), tc.u_p2, 5.0f, 0, 1.2f);
    }
    dl->AddText(ImVec2(p.x + 6.0f, p.y + 4.0f), b ? IM_COL32(255, 255, 255, 255) : IM_COL32(205, 215, 232, 235), label);

    float sx = p.x + avail - w - 6.0f, sy = p.y + 2.0f;
    if (b)
        dl->AddRectFilledMultiColor(ImVec2(sx, sy), ImVec2(sx + w, sy + h), tc.u_p1, tc.u_p2, tc.u_p2, tc.u_p1);
    else
        dl->AddRectFilled(ImVec2(sx, sy), ImVec2(sx + w, sy + h), IM_COL32(34, 42, 62, 240), h * 0.5f);
    dl->AddRect(ImVec2(sx, sy), ImVec2(sx + w, sy + h), hov ? IM_COL32(255, 255, 255, 220) : tc.u_border, h * 0.5f, 0, 1.1f);
    float kx = b ? (sx + w - 10.0f) : (sx + 10.0f);
    dl->AddCircleFilled(ImVec2(kx, sy + h * 0.5f), 7.0f, IM_COL32(255, 255, 255, 255), 16);
    ImGui::PopID();
    return pressed;
}

static bool UiCombo(const char* label, int* v, const char* const* items, int n_items, const ThemeCols& tc) {
    int cur = (*v % n_items + n_items) % n_items;
    ImVec2 p = ImGui::GetCursorScreenPos();
    float avail = ImGui::GetContentRegionAvail().x;
    ImGui::PushID(label);
    bool clicked = ImGui::InvisibleButton("##cmb", ImVec2(avail, 25.0f));
    bool foc = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    int step = 0;
    if (clicked) step = 1;
    if (foc) {
        ImGuiID id = ImGui::GetItemID();
        ImGui::SetKeyOwner(ImGuiKey_GamepadDpadLeft, id);
        ImGui::SetKeyOwner(ImGuiKey_GamepadDpadRight, id);
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, true)) step = 1;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, true))  step = -1;
    }
    if (step != 0) { cur = (cur + n_items + step) % n_items; *v = cur; }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (foc) {
        dl->AddRectFilled(p, ImVec2(p.x + avail, p.y + 25.0f), IM_COL32(56, 168, 255, 28), 5.0f);
        dl->AddRect(p, ImVec2(p.x + avail, p.y + 25.0f), tc.u_p1, 5.0f, 0, 1.2f);
    }
    dl->AddText(ImVec2(p.x + 6.0f, p.y + 5.0f), IM_COL32(225, 232, 245, 255), label);

    float bw = 128.0f, bx = p.x + avail - bw - 6.0f, by = p.y + 2.0f, bh = 21.0f;
    dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh), IM_COL32(24, 34, 58, 245), 5.0f);
    dl->AddRect(ImVec2(bx, by), ImVec2(bx + bw, by + bh), foc ? tc.u_p2 : tc.u_border, 5.0f, 0, 1.0f);
    char txt[40]; snprintf(txt, sizeof txt, "< %s >", items[cur]);
    ImVec2 ts = ImGui::CalcTextSize(txt);
    dl->AddText(ImVec2(bx + (bw - ts.x) * 0.5f, by + (bh - ts.y) * 0.5f), tc.u_p2, txt);
    ImGui::PopID();
    return step != 0;
}

static bool UiIntSlider(const char* label, int* v, int vmin, int vmax, int step_val, const char* fmt, const ThemeCols& tc) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float avail = ImGui::GetContentRegionAvail().x;
    ImGui::PushID(label);
    bool clicked = ImGui::InvisibleButton("##sld", ImVec2(avail, 28.0f));
    bool foc = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    int old = *v;
    if (clicked) { *v += step_val; if (*v > vmax) *v = vmin; }
    if (foc) {
        ImGuiID id = ImGui::GetItemID();
        ImGui::SetKeyOwner(ImGuiKey_GamepadDpadLeft, id);
        ImGui::SetKeyOwner(ImGuiKey_GamepadDpadRight, id);
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, true)) *v += step_val;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, true))  *v -= step_val;
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0)) {
        float t = (ImGui::GetIO().MousePos.x - (p.x + 8.0f)) / (avail - 16.0f);
        if (t < 0.f) t = 0.f; if (t > 1.f) t = 1.f;
        *v = vmin + (int)((vmax - vmin) * t + 0.5f);
    }
    if (*v < vmin) *v = vmin; if (*v > vmax) *v = vmax;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (foc) dl->AddRectFilled(p, ImVec2(p.x + avail, p.y + 28.0f), IM_COL32(255, 62, 166, 22), 5.0f);
    dl->AddText(ImVec2(p.x + 6.0f, p.y + 2.0f), IM_COL32(225, 232, 245, 255), label);

    char vbuf[32]; snprintf(vbuf, sizeof vbuf, fmt, *v);
    ImVec2 vs = ImGui::CalcTextSize(vbuf);
    dl->AddText(ImVec2(p.x + avail - vs.x - 8.0f, p.y + 2.0f), tc.u_p1, vbuf);

    float tx0 = p.x + 8.0f, tx1 = p.x + avail - 8.0f, ty = p.y + 21.0f;
    float frac = (vmax > vmin) ? (float)(*v - vmin) / (float)(vmax - vmin) : 0.0f;
    dl->AddRectFilled(ImVec2(tx0, ty - 2.5f), ImVec2(tx1, ty + 2.5f), IM_COL32(28, 36, 56, 255), 3.0f);
    float fx = tx0 + (tx1 - tx0) * frac;
    if (fx > tx0 + 2.0f)
        dl->AddRectFilledMultiColor(ImVec2(tx0, ty - 2.5f), ImVec2(fx, ty + 2.5f), tc.u_p1, tc.u_p2, tc.u_p2, tc.u_p1);
    dl->AddCircleFilled(ImVec2(fx, ty), foc ? 5.8f : 4.6f, IM_COL32(255, 255, 255, 255), 16);
    ImGui::PopID();
    return *v != old;
}

static bool UiButton(const char* label, const ThemeCols& tc) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.10f, 0.14f, 0.24f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, tc.sel);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, tc.p1);
    bool r = ImGui::Button(label, ImVec2(ImGui::GetContentRegionAvail().x, 26.0f));
    ImGui::PopStyleColor(3);
    return r;
}

static void BeginCard(const char* title, float w, float h, const ThemeCols& tc) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, tc.card);
    ImGui::PushStyleColor(ImGuiCol_Border, tc.border);
    ImGui::BeginChild(title, ImVec2(w, h), ImGuiChildFlags_Borders);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetWindowPos();
    dl->AddRectFilledMultiColor(ImVec2(p.x + 8.0f, p.y), ImVec2(p.x + w - 8.0f, p.y + 2.5f), tc.u_p1, tc.u_p2, tc.u_p2, tc.u_p1);
    ImGui::TextColored(tc.p2, "%s", title);
    ImGui::Separator();
}
static void EndCard() {
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
}

// ---- Top-Middle Pill Watermark (#GetSmackd | Version | FPS) + Feature List + Enemy HUD ----
static void DrawOverlaysHUD(int sw, int sh, const ThemeCols& tc, ImU32 rb) {
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    float S = (float)sw / 1920.0f; if (S < 0.6f) S = 0.6f; if (S > 1.8f) S = 1.8f;

    // Always-On Top-Center Watermark Pill
    if (g_ui.wm_on && !g_ui.streamer) {
        char buf[80];
        if (g_ui.fps_show) snprintf(buf, sizeof buf, "#GetSmackd  |  %s  |  %d FPS", g_ui.build_ver ? g_ui.build_ver : "v161", g_ui.live_fps);
        else               snprintf(buf, sizeof buf, "#GetSmackd  |  %s", g_ui.build_ver ? g_ui.build_ver : "v161");
        ImVec2 ts = ImGui::CalcTextSize(buf);
        float pw = ts.x + 34.0f * S, ph = 28.0f * S;
        float px = ((float)sw - pw) * 0.5f, py = 10.0f * S;
        fg->AddRectFilled(ImVec2(px, py), ImVec2(px + pw, py + ph), IM_COL32(10, 14, 24, 232), 14.0f * S);
        fg->AddRectFilledMultiColor(ImVec2(px + 12.0f * S, py), ImVec2(px + pw - 12.0f * S, py + 2.8f * S), tc.u_p1, tc.u_p2, tc.u_p2, tc.u_p1);
        fg->AddRect(ImVec2(px, py), ImVec2(px + pw, py + ph), tc.u_border, 14.0f * S, 0, 1.2f);
        fg->AddText(ImVec2(px + 17.0f * S, py + (ph - ts.y) * 0.5f), IM_COL32(255, 255, 255, 255), buf);
    }

    // Active Module Pills (top-right compact cascade)
    if (g_ui.feat_list && !g_ui.streamer) {
        static const char* KEY_NAMES[7] = { "L2", "R2", "L1", "R1", "L3", "R3", "ALWAYS" };
        char fbuf[20][36]; int nf = 0;
        auto ADD = [&](const char* f) { if (nf < 20) snprintf(fbuf[nf++], 36, "%s", f); };
        char tmp[36];
        if (g_ui.aim) { snprintf(tmp, sizeof tmp, "%sAimbot (%s)", g_ui.aim_mode ? "Silent " : "", KEY_NAMES[g_ui.aim_key % 7]); ADD(tmp); }
        if (g_ui.bullet_tp && g_ui.aim && g_ui.aim_mode) ADD("Bullet TP");
        if (g_ui.esp_plr)   ADD("Player ESP");
        if (g_ui.esp_skel)  ADD("Follow-Rig Skeletons");
        if (g_ui.esp_chams) ADD("Chams");
        if (g_ui.player_fly)ADD("Player Fly");
        if (g_ui.veh_fly)   ADD("Vehicle Fly");
        if (g_ui.pk_mod)    ADD("Pickaxe Speed");
        if (g_ui.autopk)    ADD("Auto Pickaxe");
        if (g_ui.autopick)  ADD("Auto Pickup");
        if (g_ui.autodoor)  ADD("Auto Doors");
        if (g_ui.inst_revive) ADD("Instant Revive");
        if (g_ui.aura)      ADD("Chest Aura");
        if (g_ui.fps_unlock)ADD(g_ui.fps_unlock == 1 ? "120 FPS" : "Unlimited FPS");

        float ay = g_ui.ingame ? (sh * 0.42f) : (sh * 0.14f);
        for (int i = 0; i < nf && i < 8; i++) {
            ImVec2 ts = ImGui::CalcTextSize(fbuf[i]);
            float pw = ts.x + 20.0f * S, ph = 22.0f * S;
            float rx = (float)sw - pw - 12.0f * S;
            float ry = ay + i * (ph + 3.0f * S);
            fg->AddRectFilled(ImVec2(rx, ry), ImVec2(rx + pw, ry + ph), IM_COL32(10, 14, 24, 215), 5.0f * S);
            fg->AddRectFilled(ImVec2(rx + pw - 3.5f * S, ry + 2.0f * S), ImVec2(rx + pw, ry + ph - 2.0f * S), (i & 1) ? tc.u_p2 : tc.u_p1, 2.0f);
            fg->AddText(ImVec2(rx + 8.0f * S, ry + (ph - ts.y) * 0.5f), IM_COL32(245, 248, 255, 255), fbuf[i]);
        }
    }

    // Enemy Counter Banner when in match
    if (g_ui.ingame && g_ui.enemy_hud && !g_ui.menu_open && g_ui.cam_ok) {
        int near_c = 0, vis_c = 0, close_m = 0;
        fn_enemy_hud_stats(&near_c, &vis_c, &close_m);
        if (near_c > 0) {
            char eb[64];
            snprintf(eb, sizeof eb, "%d NEARBY   |   %d VISIBLE   |   CLOSEST %dm", near_c, vis_c, close_m);
            ImVec2 ts = ImGui::CalcTextSize(eb);
            float pw = ts.x + 30.0f * S, ph = 26.0f * S;
            float px = ((float)sw - pw) * 0.5f, py = 46.0f * S;
            fg->AddRectFilled(ImVec2(px, py), ImVec2(px + pw, py + ph), IM_COL32(12, 16, 28, 215), 8.0f * S);
            fg->AddRect(ImVec2(px, py), ImVec2(px + pw, py + ph), vis_c ? tc.u_p1 : tc.u_border, 8.0f * S, 0, 1.2f);
            fg->AddText(ImVec2(px + 15.0f * S, py + (ph - ts.y) * 0.5f), IM_COL32(255, 255, 255, 255), eb);
        }
    }

    // Reticles (FOV circle, crosshair, hitmarker + damage)
    if (g_ui.ingame && !g_ui.menu_open) {
        float cx = sw * 0.5f, cy = sh * 0.5f;
        bool l2 = (g_ui.pad_buttons & 0x0100) != 0;
        if (g_ui.aim && ((g_ui.fov_circle == 1) || (g_ui.fov_circle == 2 && l2))) {
            int fdeg = g_ui.aim_mode ? g_ui.silent_fov : g_ui.aim_fov;
            double k = g_ui.cb_k > 100.0 ? g_ui.cb_k : (sw * 0.5) / tan((g_ui.cam_fov > 15.0 ? g_ui.cam_fov : 80.0) * 0.5 * 0.0174532925);
            float r = (fdeg >= 179) ? (sh * 0.44f) : (float)(tan(fdeg * 0.0174532925) * k);
            if (r < 6.0f) r = 6.0f; if (r > sh * 0.85f) r = sh * 0.85f;
            fg->AddCircle(ImVec2(cx, cy), r, reticle_u32(g_ui.fov_col, tc, rb), 48, (float)g_ui.fov_thick * S);
        }
        if (g_ui.crosshair) {
            ImU32 cc = reticle_u32(g_ui.ch_col, tc, rb);
            float sz = (float)g_ui.ch_sz * S, gp = (float)g_ui.ch_gap * S, tk = (float)g_ui.ch_thk * S;
            if (g_ui.crosshair != 2) {
                fg->AddLine(ImVec2(cx - gp - sz, cy), ImVec2(cx - gp, cy), cc, tk);
                fg->AddLine(ImVec2(cx + gp, cy), ImVec2(cx + gp + sz, cy), cc, tk);
                fg->AddLine(ImVec2(cx, cy - gp - sz), ImVec2(cx, cy - gp), cc, tk);
                fg->AddLine(ImVec2(cx, cy + gp), ImVec2(cx, cy + gp + sz), cc, tk);
            }
            if (g_ui.crosshair >= 2) fg->AddCircleFilled(ImVec2(cx, cy), tk + 1.5f * S, cc, 12);
        }
        if (g_ui.hitmarker_active && g_ui.hit_age_ms < 1000) {
            ImU32 hc = g_ui.hit_crit ? IM_COL32(255, 215, 40, 255) : (g_ui.hit_shield ? IM_COL32(75, 192, 255, 255) : IM_COL32(255, 255, 255, 255));
            if (g_ui.hitmarker && g_ui.hit_age_ms < 380) {
                float g = 5.0f * S, d = 13.0f * S;
                fg->AddLine(ImVec2(cx - d, cy - d), ImVec2(cx - g, cy - g), hc, 2.0f * S);
                fg->AddLine(ImVec2(cx + g, cy + g), ImVec2(cx + d, cy + d), hc, 2.0f * S);
                fg->AddLine(ImVec2(cx - d, cy + d), ImVec2(cx - g, cy + g), hc, 2.0f * S);
                fg->AddLine(ImVec2(cx + g, cy - g), ImVec2(cx + d, cy - d), hc, 2.0f * S);
            }
            if (g_ui.dmg_nums && g_ui.hit_dmg > 0.5f) {
                char db[24]; snprintf(db, sizeof db, "-%d%s", (int)(g_ui.hit_dmg + 0.5f), g_ui.hit_crit ? " CRIT" : "");
                ImVec2 ts = ImGui::CalcTextSize(db);
                fg->AddText(ImVec2(cx - ts.x * 0.5f, cy + 20.0f * S), hc, db);
            }
        }
    }
}

// ---- Follow-Rig 16-Bone Skeletons & World ESP Rendered via ImGui ForegroundDrawList ----
static void DrawESPLayer(uint64_t cv, int sw, int sh, const ThemeCols& tc, ImU32 rb) {
    if (!g_ui.ingame || !g_ui.cam_ok) return;
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    float S = (float)sw / 1920.0f; if (S < 0.6f) S = 0.6f; if (S > 1.8f) S = 1.8f;

    // World Objects
    static FnEspWorld wbuf[FN_MAX_ESP_WORLD];
    int nw = fn_collect_esp_world(cv, sw, sh, wbuf, FN_MAX_ESP_WORLD);
    for (int i = 0; i < nw; i++) {
        const FnEspWorld& e = wbuf[i];
        ImU32 col = IM_COL32(255, 215, 50, 255);
        if (e.kind == 0) col = e.opened ? IM_COL32(140, 140, 140, 210) : IM_COL32(255, 215, 50, 255);
        else if (e.kind == 1) col = IM_COL32(76, 250, 132, 255);
        else if (e.kind == 2) col = IM_COL32(242, 72, 255, 255);
        else if (e.kind == 4) col = IM_COL32(88, 192, 255, 255);
        else if (e.kind == 5) col = IM_COL32(255, 165, 35, 255);
        else if (e.kind == 3) {
            static const ImU32 RC[7] = {
                IM_COL32(185,190,200,255), IM_COL32(64,235,92,255), IM_COL32(56,158,255,255),
                IM_COL32(188,82,255,255), IM_COL32(255,188,42,255), IM_COL32(255,235,102,255), IM_COL32(76,255,235,255)
            };
            col = RC[e.rar < 7 ? e.rar : 0];
        }
        if (e.has_top) bg->AddLine(ImVec2((float)e.x, (float)e.y), ImVec2((float)e.top_x, (float)e.top_y), col, 1.8f * S);
        bg->AddCircleFilled(ImVec2((float)e.x, (float)e.y), 4.0f * S, col, 10);
        char lbl[44]; snprintf(lbl, sizeof lbl, "%s %dm", e.nm, e.dist_m);
        ImVec2 ts = ImGui::CalcTextSize(lbl);
        bg->AddText(ImVec2((float)e.x - ts.x * 0.5f, (float)e.y - 16.0f * S), col, lbl);
    }

    // Player ESP
    if (!g_ui.esp_plr) return;
    static FnEspPlr pbuf[FN_MAX_ESP_PLR];
    int np = fn_collect_esp_players(cv, sw, sh, pbuf, FN_MAX_ESP_PLR);
    float thk = (float)(g_ui.esp_thick >= 1 && g_ui.esp_thick <= 5 ? g_ui.esp_thick : 2) * S;

    static const int PAIRS[15][2] = {
        {0,1},{1,2},{2,3}, {1,4},{4,5},{5,6}, {1,7},{7,8},{8,9}, {3,10},{10,11},{11,12}, {3,13},{13,14},{14,15}
    };

    for (int i = 0; i < np; i++) {
        const FnEspPlr& pl = pbuf[i];
        bool vis = (!pl.vis_ok || pl.vis);
        ImU32 col = g_ui.rainbow ? rb : (pl.dbno ? IM_COL32(255, 215, 50, 255) : palette_u32(vis ? g_ui.vis_col : g_ui.nvis_col, tc, rb));

        if (!pl.on_screen) {
            if (g_ui.arrow_esp && !g_ui.menu_open) {
                float ring = 126.0f * S;
                float cx = sw * 0.5f + (float)pl.off_ux * ring, cy = sh * 0.5f + (float)pl.off_uy * ring;
                float nx = -(float)pl.off_uy, ny = (float)pl.off_ux;
                ImVec2 tip(cx + (float)pl.off_ux * 14.0f * S, cy + (float)pl.off_uy * 14.0f * S);
                ImVec2 lw(cx - (float)pl.off_ux * 7.0f * S + nx * 8.0f * S, cy - (float)pl.off_uy * 7.0f * S + ny * 8.0f * S);
                ImVec2 rw(cx - (float)pl.off_ux * 7.0f * S - nx * 8.0f * S, cy - (float)pl.off_uy * 7.0f * S - ny * 8.0f * S);
                bg->AddTriangleFilled(tip, lw, rw, col);
                bg->AddTriangle(tip, lw, rw, IM_COL32(0, 0, 0, 220), 1.4f * S);
            }
            continue;
        }

        float x = (float)pl.x, y = (float)pl.y, w = (float)pl.w, h = (float)pl.h, sx = (float)pl.sx;

        // Live 16-Bone Rig Skeleton (crisp black outline + vibrant color)
        if (!pl.simp && g_ui.esp_skel && pl.bn_mask) {
            for (int q = 0; q < 15; q++) {
                int a = PAIRS[q][0], b = PAIRS[q][1];
                if ((pl.bn_mask & (1u << a)) && (pl.bn_mask & (1u << b))) {
                    ImVec2 p1((float)pl.b2d[a][0], (float)pl.b2d[a][1]);
                    ImVec2 p2((float)pl.b2d[b][0], (float)pl.b2d[b][1]);
                    bg->AddLine(p1, p2, IM_COL32(0, 0, 0, 180), thk + 1.4f * S);
                    bg->AddLine(p1, p2, col, thk);
                }
            }
            if (g_ui.esp_head && (pl.bn_mask & 1u)) {
                float hr = h * 0.085f; if (hr < 3.5f * S) hr = 3.5f * S; if (hr > 18.0f * S) hr = 18.0f * S;
                ImVec2 hp((float)pl.b2d[0][0], (float)pl.b2d[0][1]);
                bg->AddCircle(hp, hr, IM_COL32(0, 0, 0, 200), 16, thk + 1.0f * S);
                bg->AddCircle(hp, hr, col, 16, thk);
            }
        }

        if (g_ui.esp_snap) {
            float oy = (g_ui.esp_snap == 1) ? (float)sh : ((g_ui.esp_snap == 2) ? sh * 0.5f : 0.0f);
            bg->AddLine(ImVec2(sw * 0.5f, oy), ImVec2(sx, g_ui.esp_snap == 3 ? y : (y + h)), col, (float)g_ui.snap_thk * S);
        }

        if (g_ui.esp_box && g_ui.esp_fill && !pl.simp) {
            ImU32 fc = (col & 0x00FFFFFF) | (0x36u << 24);
            bg->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), fc, 2.0f);
        }
        if (g_ui.esp_box == 2) {
            bg->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(0, 0, 0, 220), 2.0f, 0, thk + 1.4f * S);
            bg->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), col, 2.0f, 0, thk);
        } else if (g_ui.esp_box == 1) {
            float cw = w * 0.28f, ch = h * 0.24f;
            auto corner = [&](ImVec2 a, ImVec2 b) { bg->AddLine(a, b, IM_COL32(0,0,0,220), thk+1.2f*S); bg->AddLine(a, b, col, thk); };
            corner(ImVec2(x, y), ImVec2(x + cw, y)); corner(ImVec2(x, y), ImVec2(x, y + ch));
            corner(ImVec2(x + w - cw, y), ImVec2(x + w, y)); corner(ImVec2(x + w, y), ImVec2(x + w, y + ch));
            corner(ImVec2(x, y + h), ImVec2(x + cw, y + h)); corner(ImVec2(x, y + h - ch), ImVec2(x, y + h));
            corner(ImVec2(x + w - cw, y + h), ImVec2(x + w, y + h)); corner(ImVec2(x + w, y + h - ch), ImVec2(x + w, y + h));
        }

        // Fixed Green HP + Blue Shield Bars
        if (!pl.simp && g_ui.esp_hp && pl.hpk) {
            float hp_f = pl.hpmax > 0.5f ? pl.hp / pl.hpmax : 0.f; if (hp_f < 0) hp_f = 0; if (hp_f > 1) hp_f = 1;
            float sh_f = pl.shmax > 0.5f ? pl.sh / pl.shmax : 0.f; if (sh_f < 0) sh_f = 0; if (sh_f > 1) sh_f = 1;
            float bh = h < 18.0f * S ? 18.0f * S : h;
            float bx1 = x - 8.0f * S, bx2 = bx1 - 6.5f * S;
            bg->AddRectFilled(ImVec2(bx1, y - 1), ImVec2(bx1 + 4.5f * S, y + bh + 1), IM_COL32(10, 12, 18, 220));
            if (hp_f > 0) bg->AddRectFilled(ImVec2(bx1 + 1.0f * S, y + bh * (1.f - hp_f)), ImVec2(bx1 + 3.5f * S, y + bh), IM_COL32(36, 240, 82, 255));
            bg->AddRectFilled(ImVec2(bx2, y - 1), ImVec2(bx2 + 4.5f * S, y + bh + 1), IM_COL32(10, 12, 18, 220));
            if (sh_f > 0) bg->AddRectFilled(ImVec2(bx2 + 1.0f * S, y + bh * (1.f - sh_f)), ImVec2(bx2 + 3.5f * S, y + bh), IM_COL32(42, 148, 255, 255));
        }

        if (g_ui.esp_name && !pl.simp) {
            char nb[52];
            const char* tag = pl.dbno ? " [DOWN]" : (!pl.bot_known ? " [?]" : (pl.bot ? " [BOT]" : ""));
            if (g_ui.esp_kills && !g_ui.streamer && pl.kills_ok)
                snprintf(nb, sizeof nb, "%s%s %dK", pl.name, tag, pl.kills);
            else
                snprintf(nb, sizeof nb, "%s%s", pl.name, tag);
            ImVec2 ts = ImGui::CalcTextSize(nb);
            bg->AddText(ImVec2(sx - ts.x * 0.5f + 1.f, y - 17.0f * S + 1.f), IM_COL32(0, 0, 0, 220), nb);
            bg->AddText(ImVec2(sx - ts.x * 0.5f, y - 17.0f * S), col, nb);
        }
        float boff = 4.0f * S;
        if (g_ui.esp_wpn && !pl.simp && pl.wpn_nm[0]) {
            ImVec2 ts = ImGui::CalcTextSize(pl.wpn_nm);
            bg->AddText(ImVec2(sx - ts.x * 0.5f, y + h + boff), tc.u_p2, pl.wpn_nm);
            if (g_ui.clean_lbl) boff += 14.0f * S;
        }
        if (g_ui.esp_dist_lbl) {
            char db[16]; snprintf(db, sizeof db, "%dm", (int)(pl.dist_m + 0.5f));
            ImVec2 ts = ImGui::CalcTextSize(db);
            float dx_p = g_ui.clean_lbl ? (sx - ts.x * 0.5f) : (x + w + 5.0f * S);
            float dy_p = g_ui.clean_lbl ? (y + h + boff) : (y + h - 14.0f * S);
            bg->AddText(ImVec2(dx_p, dy_p), IM_COL32(255, 255, 255, 255), db);
        }
    }
}

// ---- Live ESP Preview Card ----
static void DrawEspPreview(const ThemeCols& tc, ImU32 rb) {
    float pw = ImGui::GetContentRegionAvail().x;
    float ph = ImGui::GetContentRegionAvail().y;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + pw, p0.y + ph), IM_COL32(10, 14, 24, 245), 8.0f);
    for (int k = 1; k < 5; k++) {
        dl->AddLine(ImVec2(p0.x, p0.y + ph * k / 5.f), ImVec2(p0.x + pw, p0.y + ph * k / 5.f), IM_COL32(40, 52, 82, 90), 1.0f);
        dl->AddLine(ImVec2(p0.x + pw * k / 5.f, p0.y), ImVec2(p0.x + pw * k / 5.f, p0.y + ph), IM_COL32(40, 52, 82, 90), 1.0f);
    }

    float bh = ph * 0.56f, bw = bh * 0.48f;
    float cx = p0.x + pw * 0.5f, by = p0.y + (ph - bh) * 0.5f + 6.0f;
    float bx = cx - bw * 0.5f;
    ImU32 ec = g_ui.rainbow ? rb : palette_u32(g_ui.vis_col, tc, rb);
    float thk = (float)(g_ui.esp_thick >= 1 && g_ui.esp_thick <= 5 ? g_ui.esp_thick : 2);

    if (g_ui.esp_box && g_ui.esp_fill) dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh), (ec & 0x00FFFFFF) | 0x40000000);
    if (g_ui.esp_box == 2) dl->AddRect(ImVec2(bx, by), ImVec2(bx + bw, by + bh), ec, 2.0f, 0, thk);
    else if (g_ui.esp_box == 1) {
        float cw = bw * 0.28f, ch = bh * 0.24f;
        dl->AddLine(ImVec2(bx, by), ImVec2(bx+cw, by), ec, thk); dl->AddLine(ImVec2(bx, by), ImVec2(bx, by+ch), ec, thk);
        dl->AddLine(ImVec2(bx+bw-cw, by), ImVec2(bx+bw, by), ec, thk); dl->AddLine(ImVec2(bx+bw, by), ImVec2(bx+bw, by+ch), ec, thk);
        dl->AddLine(ImVec2(bx, by+bh), ImVec2(bx+cw, by+bh), ec, thk); dl->AddLine(ImVec2(bx, by+bh-ch), ImVec2(bx, by+bh), ec, thk);
        dl->AddLine(ImVec2(bx+bw-cw, by+bh), ImVec2(bx+bw, by+bh), ec, thk); dl->AddLine(ImVec2(bx+bw, by+bh-ch), ImVec2(bx+bw, by+bh), ec, thk);
    }

    if (g_ui.esp_skel) {
        ImVec2 hd(cx, by + bh * 0.12f), nk(cx, by + bh * 0.22f), sp(cx, by + bh * 0.36f), pv(cx, by + bh * 0.54f);
        ImVec2 sl(cx - bw*0.30f, by + bh*0.25f), sr(cx + bw*0.30f, by + bh*0.25f);
        ImVec2 el(cx - bw*0.38f, by + bh*0.40f), er(cx + bw*0.38f, by + bh*0.40f);
        ImVec2 hl(cx - bw*0.34f, by + bh*0.52f), hr(cx + bw*0.34f, by + bh*0.52f);
        ImVec2 kl(cx - bw*0.22f, by + bh*0.74f), kr(cx + bw*0.22f, by + bh*0.74f);
        ImVec2 fl(cx - bw*0.26f, by + bh*0.96f), fr(cx + bw*0.26f, by + bh*0.96f);
        dl->AddLine(hd, nk, ec, thk); dl->AddLine(nk, sp, ec, thk); dl->AddLine(sp, pv, ec, thk);
        dl->AddLine(nk, sl, ec, thk); dl->AddLine(sl, el, ec, thk); dl->AddLine(el, hl, ec, thk);
        dl->AddLine(nk, sr, ec, thk); dl->AddLine(sr, er, ec, thk); dl->AddLine(er, hr, ec, thk);
        dl->AddLine(pv, kl, ec, thk); dl->AddLine(kl, fl, ec, thk);
        dl->AddLine(pv, kr, ec, thk); dl->AddLine(kr, fr, ec, thk);
        if (g_ui.esp_head) dl->AddCircle(hd, bh * 0.08f, ec, 16, thk);
    }
    if (g_ui.esp_hp) {
        float x1 = bx - 8.f, x2 = x1 - 6.f;
        dl->AddRectFilled(ImVec2(x1, by), ImVec2(x1 + 4.f, by + bh), IM_COL32(14,16,22,230));
        dl->AddRectFilled(ImVec2(x1 + 1.f, by + bh*0.18f), ImVec2(x1 + 3.f, by + bh), IM_COL32(36, 240, 82, 255));
        dl->AddRectFilled(ImVec2(x2, by), ImVec2(x2 + 4.f, by + bh), IM_COL32(14,16,22,230));
        dl->AddRectFilled(ImVec2(x2 + 1.f, by + bh*0.35f), ImVec2(x2 + 3.f, by + bh), IM_COL32(42, 148, 255, 255));
    }
    if (g_ui.esp_name) {
        const char* nm = g_ui.esp_kills ? "#GetSmackd  4K" : "#GetSmackd";
        ImVec2 ts = ImGui::CalcTextSize(nm);
        dl->AddText(ImVec2(cx - ts.x * 0.5f, by - 18.0f), ec, nm);
    }
    float yo = 5.0f;
    if (g_ui.esp_wpn) {
        ImVec2 ts = ImGui::CalcTextSize("Gold Pump");
        dl->AddText(ImVec2(cx - ts.x * 0.5f, by + bh + yo), tc.u_p2, "Gold Pump");
        yo += 14.0f;
    }
    if (g_ui.esp_dist_lbl) {
        ImVec2 ts = ImGui::CalcTextSize("38m");
        dl->AddText(ImVec2(cx - ts.x * 0.5f, by + bh + yo), IM_COL32(255, 255, 255, 255), "38m");
    }
    ImGui::Dummy(ImVec2(pw, ph));
}

// ---- Clean PC-Style 7-Tab Menu ----
static void DrawMainMenu(int sw, int sh, const ThemeCols& tc, ImU32 rb) {
    static const char* const TABS[7] = { "COMBAT", "VISUALS", "WORLD", "PLAYER", "EXPLOITS", "GFX & SKINS", "SETTINGS" };
    static const char* const AIM_KEYS[7] = { "L2", "R2", "L1", "R1", "L3", "R3", "ALWAYS" };
    static const char* const BONES[4]    = { "HEAD", "CHEST", "PELVIS", "NEAREST" };
    static const char* const COLORS[8]   = { "THEME", "WHITE", "GREEN", "CYAN", "YELLOW", "PINK", "ORANGE", "RED" };
    static const char* const RCOLS[7]    = { "THEME", "WHITE", "CYAN", "RED", "GREEN", "YELLOW", "RGB" };
    static const char* const RARITY[5]   = { "ALL", "UNCOMMON+", "RARE+", "EPIC+", "LEGEND+" };
    static const char* const BINDS[4]    = { "SHARE+OPTS", "TOUCHPAD", "R1+SQUARE", "L1+OPTS" };
    static const char* const THEMES[5]   = { "SMACKD", "CYBER", "ROSE", "VIOLET", "MINT" };

    float sc = (float)g_ui.menu_scale / 100.0f; if (sc < 0.7f) sc = 0.7f; if (sc > 1.3f) sc = 1.3f;
    bool show_prev = g_ui.esp_preview && (g_ui.active_tab == 1);
    float mw = (show_prev ? 1020.0f : 790.0f) * sc, mh = 510.0f * sc;
    ImGui::SetNextWindowSize(ImVec2(mw, mh), ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2((sw - mw) * 0.5f, (sh - mh) * 0.5f), ImGuiCond_Once);

    ImGui::PushStyleColor(ImGuiCol_WindowBg, tc.bg);
    ImGui::PushStyleColor(ImGuiCol_Border, tc.border);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));
    ImGui::Begin("##GetSmackdMain", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize);

    // Top Pink -> Blue accent bar + Branded Header
    ImVec2 wp = ImGui::GetWindowPos();
    ImDrawList* wdl = ImGui::GetWindowDrawList();
    wdl->AddRectFilledMultiColor(ImVec2(wp.x + 12.f, wp.y), ImVec2(wp.x + mw - 12.f, wp.y + 3.5f), tc.u_p1, tc.u_p2, tc.u_p2, tc.u_p1);

    ImGui::TextColored(tc.p1, "#GetSmackd");
    ImGui::SameLine(); ImGui::TextDisabled("|");
    ImGui::SameLine(); ImGui::TextColored(tc.p2, "FORTNITE v05.31 // PS4 14.05");
    ImGui::SameLine(mw - 260.0f);
    ImGui::TextColored(g_ui.ingame ? ImVec4(0.3f, 0.96f, 0.55f, 1.f) : tc.p2,
                       "%s | %d FPS | %s", g_ui.ingame ? "IN-GAME" : "LOBBY", g_ui.live_fps, g_ui.build_ver ? g_ui.build_ver : "v161");
    ImGui::Separator();

    // Left Sidebar Navigation (Tabs)
    float side_w = 152.0f, content_h = ImGui::GetContentRegionAvail().y - 26.0f;
    ImGui::BeginChild("##Tabs", ImVec2(side_w, content_h), ImGuiChildFlags_Borders);
    for (int t = 0; t < 7; t++) {
        bool act = (g_ui.active_tab == t);
        ImVec2 bp = ImGui::GetCursorScreenPos();
        if (act) {
            ImGui::GetWindowDrawList()->AddRectFilledMultiColor(bp, ImVec2(bp.x + side_w - 16.f, bp.y + 30.f),
                ImGui::ColorConvertFloat4ToU32(ImVec4(tc.p1.x, tc.p1.y, tc.p1.z, 0.30f)),
                ImGui::ColorConvertFloat4ToU32(ImVec4(tc.p2.x, tc.p2.y, tc.p2.z, 0.25f)),
                ImGui::ColorConvertFloat4ToU32(ImVec4(tc.p2.x, tc.p2.y, tc.p2.z, 0.25f)),
                ImGui::ColorConvertFloat4ToU32(ImVec4(tc.p1.x, tc.p1.y, tc.p1.z, 0.30f)));
            ImGui::GetWindowDrawList()->AddRectFilled(bp, ImVec2(bp.x + 3.5f, bp.y + 30.f), tc.u_p1, 2.0f);
        }
        if (ImGui::Selectable(TABS[t], act, 0, ImVec2(0, 30.0f))) g_ui.active_tab = t;
    }
    ImGui::EndChild();
    ImGui::SameLine();

    // Content Columns (2 organized PC cards + optional ESP Preview)
    float body_w = ImGui::GetContentRegionAvail().x;
    float prev_w = show_prev ? 236.0f : 0.0f;
    float cards_w = body_w - (show_prev ? (prev_w + 8.0f) : 0.0f);
    float col_w = (cards_w - 8.0f) * 0.5f;

    ImGui::BeginGroup();
    if (g_ui.active_tab == 0) { // COMBAT
        BeginCard("AIMBOT", col_w, content_h, tc);
        UiToggle("Enable Aimbot", &g_ui.aim, tc);
        static const char* const MODES[2] = { "NORMAL", "SILENT" };
        UiCombo("Aim Mode", &g_ui.aim_mode, MODES, 2, tc);
        UiCombo("Activation Key", &g_ui.aim_key, AIM_KEYS, 7, tc);
        UiCombo("Target Bone", &g_ui.aim_part, BONES, 4, tc);
        UiIntSlider("Bone Offset", &g_ui.aim_bone_off, -20, 20, 2, "%+d cm", tc);
        static const char* const PRIO[2] = { "CROSSHAIR", "DISTANCE" };
        UiCombo("Priority", &g_ui.aim_prio, PRIO, 2, tc);
        UiIntSlider("Aimbot FOV", &g_ui.aim_fov, 2, 90, 2, "%d deg", tc);
        UiIntSlider("Smoothness", &g_ui.aim_smooth, 0, 10, 1, "%d", tc);
        UiToggle("Visibility Check", &g_ui.aim_vis, tc);
        EndCard(); ImGui::SameLine();
        BeginCard("SILENT & WEAPON", col_w, content_h, tc);
        UiToggle("Bullet TP / Magic", &g_ui.bullet_tp, tc);
        UiIntSlider("Silent Cone FOV", &g_ui.silent_fov, 5, 180, 5, "%d deg", tc);
        UiToggle("Team Check", &g_ui.team_check, tc);
        UiToggle("Skip Bots / AI", &g_ui.skip_bot, tc);
        UiToggle("Skip Knocked", &g_ui.skip_dbno, tc);
        UiToggle("Triggerbot", &g_ui.triggerbot, tc);
        UiToggle("No Recoil", &g_ui.no_recoil, tc);
        UiToggle("No Bullet Spread", &g_ui.no_spread, tc);
        UiIntSlider("Rapid Fire Rate", &g_ui.wpn_rate, 100, 300, 25, "%d%%", tc);
        UiToggle("Auto-Fire / ADS Air", &g_ui.ads_air, tc);
        UiToggle("Spinbot", &g_ui.spinbot, tc);
        EndCard();
    } else if (g_ui.active_tab == 1) { // VISUALS
        BeginCard("PLAYER ESP", col_w, content_h, tc);
        UiToggle("Enable Player ESP", &g_ui.esp_plr, tc);
        static const char* const BOXS[3] = { "OFF", "CORNER", "FULL" };
        UiCombo("Box Style", &g_ui.esp_box, BOXS, 3, tc);
        UiToggle("Filled Box", &g_ui.esp_fill, tc);
        UiToggle("Follow-Rig Skeleton", &g_ui.esp_skel, tc);
        UiToggle("Head Circle", &g_ui.esp_head, tc);
        UiToggle("Player Names", &g_ui.esp_name, tc);
        UiToggle("HP & Shield Bars", &g_ui.esp_hp, tc);
        UiToggle("Held Weapon Tag", &g_ui.esp_wpn, tc);
        UiToggle("Distance & Kills", &g_ui.esp_kills, tc);
        UiToggle("Off-Screen Arrows", &g_ui.arrow_esp, tc);
        static const char* const SNAPS[4] = { "OFF", "BOTTOM", "CENTER", "TOP" };
        UiCombo("Snaplines", &g_ui.esp_snap, SNAPS, 4, tc);
        UiToggle("Clean Label Stack", &g_ui.clean_lbl, tc);
        EndCard(); ImGui::SameLine();
        BeginCard("STYLE & RETICLES", col_w, content_h, tc);
        UiToggle("Rainbow ESP", &g_ui.rainbow, tc);
        UiCombo("Visible Color", &g_ui.vis_col, COLORS, 8, tc);
        UiCombo("Hidden Color", &g_ui.nvis_col, COLORS, 8, tc);
        UiIntSlider("Stroke Width", &g_ui.esp_thick, 1, 5, 1, "%d px", tc);
        static const char* const CHAMS[4] = { "OFF", "OUTLINE", "GLOW", "WIRE" };
        UiCombo("Player Chams", &g_ui.esp_chams, CHAMS, 4, tc);
        UiToggle("RGB Stencil Cycle", &g_ui.rgb_chams, tc);
        UiIntSlider("Max Player Dist", &g_ui.esp_plr_dist, 50, 1000, 50, "%dm", tc);
        UiIntSlider("Skeleton Dist", &g_ui.skel_dist, 30, 500, 25, "%dm", tc);
        static const char* const FOVC[3] = { "OFF", "ALWAYS", "ADS ONLY" };
        UiCombo("FOV Circle", &g_ui.fov_circle, FOVC, 3, tc);
        static const char* const XH[4] = { "OFF", "CROSS", "DOT", "BOTH" };
        UiCombo("Crosshair", &g_ui.crosshair, XH, 4, tc);
        UiCombo("Reticle Color", &g_ui.ch_col, RCOLS, 7, tc);
        UiToggle("Hitmarkers & Damage", &g_ui.hitmarker, tc);
        EndCard();
    } else if (g_ui.active_tab == 2) { // WORLD & LOOT
        BeginCard("WORLD & LOOT ESP", col_w, content_h, tc);
        UiToggle("Chest ESP", &g_ui.esp_chest, tc);
        UiToggle("Show Opened Chests", &g_ui.show_opened, tc);
        UiToggle("Ammo Box ESP", &g_ui.esp_ammo, tc);
        UiToggle("Drop & Llama ESP", &g_ui.esp_drop, tc);
        UiToggle("Vehicle ESP", &g_ui.esp_veh, tc);
        UiToggle("Cannon ESP", &g_ui.esp_cannon, tc);
        UiToggle("Loot Pickup ESP", &g_ui.esp_loot, tc);
        UiCombo("Loot Min Rarity", &g_ui.loot_min_rar, RARITY, 5, tc);
        UiIntSlider("World Max Dist", &g_ui.esp_world_dist, 50, 800, 50, "%dm", tc);
        EndCard(); ImGui::SameLine();
        BeginCard("AUTO LOOT & CHESTS", col_w, content_h, tc);
        UiToggle("Auto Pickup Loot", &g_ui.autopick, tc);
        UiIntSlider("Pickup Range", &g_ui.autopick_r, 160, 500, 40, "%d cm", tc);
        UiToggle("Auto Open Doors", &g_ui.autodoor, tc);
        UiToggle("Chest Aura", &g_ui.aura, tc);
        UiIntSlider("Aura Radius", &g_ui.aura_r, 150, 1500, 100, "%d uu", tc);
        UiToggle("Tour All Chests", &g_ui.tour_running, tc);
        static const char* const TMOD[2] = { "FLY", "INSTANT" };
        UiCombo("Tour Travel Mode", &g_ui.instant_tour, TMOD, 2, tc);
        if (UiButton("TP Nearest Chest", tc)) fn_action("tpchest");
        if (UiButton("Clear Visited List", tc)) fn_action("reset");
        EndCard();
    } else if (g_ui.active_tab == 3) { // PLAYER & MOVE
        BeginCard("FLIGHT & PHYSICS", col_w, content_h, tc);
        UiToggle("Player Fly", &g_ui.player_fly, tc);
        UiIntSlider("Fly Speed", &g_ui.fly_spd, 1000, 6000, 500, "%d uu/s", tc);
        UiToggle("Vehicle Fly", &g_ui.veh_fly, tc);
        UiToggle("Fly Vehicle to Marker", &g_ui.marker_fly, tc);
        if (UiButton("Warp / TP to Marker", tc)) fn_action("tpmarker");
        UiIntSlider("Player Scale", &g_ui.size_pct, 35, 300, 15, "%d%%", tc);
        UiToggle("Fast Turbo Build", &g_ui.fast_build, tc);
        UiIntSlider("Turn Speed Boost", &g_ui.turn_pct, 100, 300, 25, "%d%%", tc);
        EndCard(); ImGui::SameLine();
        BeginCard("CAMERA & SURVIVAL", col_w, content_h, tc);
        UiIntSlider("Camera FOV", &g_ui.fov_chg, 0, 140, 10, "%d deg", tc);
        UiToggle("Hide Local Pawn", &g_ui.self_hidden, tc);
        UiToggle("Instant / Auto Revive", &g_ui.inst_revive, tc);
        UiToggle("No Turret Overheat", &g_ui.no_overheat, tc);
        UiToggle("Free Camera", &g_ui.freecam, tc);
        static const char* const MSTYLE[3] = { "WALK", "FLY", "GHOST" };
        UiCombo("Movement Mode", &g_ui.move_style, MSTYLE, 3, tc);
        UiToggle("Hold Movement Mode", &g_ui.hold_move, tc);
        EndCard();
    } else if (g_ui.active_tab == 4) { // EXPLOITS
        BeginCard("PICKAXE & CANNON", col_w, content_h, tc);
        UiToggle("Pickaxe Speed Mod", &g_ui.pk_mod, tc);
        UiIntSlider("Pickaxe Mult (x10)", &g_ui.pk_mult, 10, 50, 5, "%d (x0.1)", tc);
        UiToggle("Auto Pickaxe (Silent)", &g_ui.autopk, tc);
        UiToggle("Player Tower Loop", &g_ui.tower_running, tc);
        UiIntSlider("Tower Height", &g_ui.tower_h, 300, 3000, 150, "%d uu", tc);
        if (UiButton("Fly to Cannon", tc)) fn_action("gotocannon");
        UiToggle("Require Cannon", &g_ui.need_cannon, tc);
        UiToggle("Anti Cannon Kick", &g_ui.kickguard, tc);
        UiToggle("Water Guard / Seat Lock", &g_ui.seatlock, tc);
        EndCard(); ImGui::SameLine();
        BeginCard("SERVER & WORLD RPCS", col_w, content_h, tc);
        if (UiButton("Thank Bus Driver", tc)) fn_action("thankbus");
        if (UiButton("Force Revive DBNO", tc)) fn_action("revive");
        if (UiButton("Toggle God Mode", tc)) fn_action("god");
        if (UiButton("Infinite Ammo / Mats", tc)) { fn_action("ammo"); fn_action("buildmats"); }
        if (UiButton("Give Resources (999)", tc)) fn_action("givemats");
        if (UiButton("Give Full Athena Kit", tc)) fn_action("fullkit");
        if (UiButton("Give Good Weapons", tc)) fn_action("goodweapons");
        if (UiButton("TP Safe Zone", tc)) fn_action("tpzone");
        if (UiButton("Clear Map Fog", tc)) fn_action("clearfog");
        if (UiButton("Destroy Aimed Target", tc)) fn_action("destroytgt");
        EndCard();
    } else if (g_ui.active_tab == 5) { // GFX & SKINS
        BeginCard("SKIN CHANGER & PRIVACY", col_w, content_h, tc);
        ImGui::TextColored(tc.p2, "Skin (%d): %s", g_ui.skin_count, g_ui.skin_name[0] ? g_ui.skin_name : "None");
        if (UiButton("Scan & Apply Skin", tc)) fn_action("skinapply");
        if (UiButton("Reset Default Skin", tc)) fn_action("skinreset");
        if (UiButton("Toggle Big Head", tc)) fn_action("bighead");
        UiToggle("Streamer Mode", &g_ui.streamer, tc);
        EndCard(); ImGui::SameLine();
        BeginCard("FPS & GRAPHICS", col_w, content_h, tc);
        static const char* const FPSU[3] = { "OFF", "120 FPS", "UNLIMITED" };
        UiCombo("FPS Unlocker", &g_ui.fps_unlock, FPSU, 3, tc);
        static const char* const BOOST[3] = { "OFF", "BOOST", "ULTRA" };
        UiCombo("PS4 FPS Boost", &g_ui.fps_boost, BOOST, 3, tc);
        UiIntSlider("Resolution Scale", &g_ui.gfx_res, 50, 100, 5, "%d%%", tc);
        UiIntSlider("View Distance", &g_ui.gfx_view, 50, 150, 10, "%d%%", tc);
        if (UiButton("Apply Res & View", tc)) fn_action("gfxcustom");
        UiToggle("Disable Shadows", &g_ui.fps_shadows, tc);
        UiToggle("Disable Grass", &g_ui.fps_foliage, tc);
        EndCard();
    } else { // SETTINGS & CONFIG
        BeginCard("UI & CONTROLS", col_w, content_h, tc);
        UiCombo("Color Theme", &g_ui.theme, THEMES, 5, tc);
        UiCombo("Menu Open Key", &g_ui.open_bind, BINDS, 4, tc);
        UiIntSlider("Menu Scale", &g_ui.menu_scale, 75, 125, 5, "%d%%", tc);
        UiIntSlider("Bg Opacity", &g_ui.menu_bg_op, 55, 100, 5, "%d%%", tc);
        UiToggle("Top-Middle Pill", &g_ui.wm_on, tc);
        UiToggle("Show FPS in Pill", &g_ui.fps_show, tc);
        UiToggle("Active Feature Pills", &g_ui.feat_list, tc);
        UiToggle("Enemy Counter HUD", &g_ui.enemy_hud, tc);
        UiToggle("ESP Preview Panel", &g_ui.esp_preview, tc);
        if (UiButton("Stop All Mods", tc)) fn_action("stop");
        EndCard(); ImGui::SameLine();
        BeginCard("CONFIG SYSTEM", col_w, content_h, tc);
        static const char* const SLOTS[3] = { "DEFAULT", "LEGIT", "RAGE" };
        UiCombo("Config Profile", &g_ui.cfg_slot, SLOTS, 3, tc);
        ImGui::TextColored(tc.p2, "Status: %s", g_ui.cfg_status);
        if (UiButton("Save Config Now", tc)) fn_cfg_save_slot(g_ui.cfg_slot);
        if (UiButton("Load Config Now", tc)) fn_cfg_load_slot(g_ui.cfg_slot);
        UiToggle("Auto-Load on Start", &g_ui.cfg_autoload, tc);
        if (UiButton("Reset to Defaults", tc)) fn_cfg_reset();
        EndCard();
    }

    if (show_prev) {
        ImGui::SameLine();
        BeginCard("ESP PREVIEW", prev_w, content_h, tc);
        DrawEspPreview(tc, rb);
        EndCard();
    }
    ImGui::EndGroup();

    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.68f, 0.76f, 0.90f, 1.f),
        "Open: %s  |  D-Pad: Move / Adj  |  X: Toggle  |  L1/R1: Switch Tabs  |  O: Close", BINDS[g_ui.open_bind % 4]);

    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

// ---- C Entrypoints Called From main.c ----
extern "C" {

static ImGuiKey pad_bit_to_imkey(uint32_t bit) {
    switch (bit) {
    case 0x0010: return ImGuiKey_GamepadDpadUp;
    case 0x0040: return ImGuiKey_GamepadDpadDown;
    case 0x0080: return ImGuiKey_GamepadDpadLeft;
    case 0x0020: return ImGuiKey_GamepadDpadRight;
    case 0x4000: return ImGuiKey_GamepadFaceDown;  // Cross
    case 0x2000: return ImGuiKey_GamepadFaceRight; // Circle
    case 0x8000: return ImGuiKey_GamepadFaceLeft;  // Square
    case 0x1000: return ImGuiKey_GamepadFaceUp;    // Triangle
    case 0x0400: return ImGuiKey_GamepadL1;
    case 0x0800: return ImGuiKey_GamepadR1;
    default: return ImGuiKey_None;
    }
}

void im_ue_menu_key(uint32_t pulse, uint32_t buttons) {
    if (!g_im_init) return;
    ImGuiIO& io = ImGui::GetIO();
    if (!(buttons & 0x8000)) { // L1/R1 tab cycling
        if (pulse & 0x0400) { fn_bridge_pull(&g_ui); g_ui.active_tab = (g_ui.active_tab + 6) % 7; fn_bridge_push(&g_ui); return; }
        if (pulse & 0x0800) { fn_bridge_pull(&g_ui); g_ui.active_tab = (g_ui.active_tab + 1) % 7; fn_bridge_push(&g_ui); return; }
    }
    if (pulse & 0x2000) { // Circle closes menu
        fn_bridge_pull(&g_ui); g_ui.menu_open = 0; fn_bridge_push(&g_ui);
        return;
    }
    static const uint32_t BITS[10] = { 0x0010, 0x0040, 0x0080, 0x0020, 0x4000, 0x2000, 0x8000, 0x1000, 0x0400, 0x0800 };
    for (int i = 0; i < 10; i++) {
        ImGuiKey k = pad_bit_to_imkey(BITS[i]);
        if (k != ImGuiKey_None) {
            io.AddKeyEvent(k, (buttons & BITS[i]) != 0);
            if (pulse & BITS[i]) { io.AddKeyEvent(k, true); }
        }
    }
}

int im_ue_render(uint64_t canvas) {
    int sw = 1920, sh = 1080;
    fn_get_cv_size(canvas, &sw, &sh);
    if (sw < 640 || sh < 360) return 0;

    if (!g_im_init) {
        g_im_init = true;
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
        io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
        ImGuiStyle& st = ImGui::GetStyle();
        st.WindowBorderSize = 1.4f;
        st.ChildBorderSize  = 1.0f;
        st.FrameRounding    = 5.0f;
        st.GrabRounding     = 5.0f;
        st.ItemSpacing      = ImVec2(8.0f, 6.0f);
        st.FramePadding     = ImVec2(8.0f, 5.0f);
        fn_log("imgui: Dear ImGui 1.91.9 context created");
    }

    try_create_font_texture(fn_get_pc());
    if (!g_font_tex) return 0; // wait cleanly until font GPU texture is valid (fallback in main.c handles pre-load pill)

    fn_bridge_pull(&g_ui);

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)sw, (float)sh);
    io.DeltaTime = 1.0f / 60.0f;
    static const uint32_t BITS[10] = { 0x0010, 0x0040, 0x0080, 0x0020, 0x4000, 0x2000, 0x8000, 0x1000, 0x0400, 0x0800 };
    for (int i = 0; i < 10; i++) io.AddKeyEvent(pad_bit_to_imkey(BITS[i]), (g_ui.pad_buttons & BITS[i]) != 0);

    ImGui::NewFrame();
    ThemeCols tc = get_theme(g_ui.theme, (float)g_ui.menu_bg_op / 100.0f);
    ImU32 rb = rainbow_u32();

    DrawESPLayer(canvas, sw, sh, tc, rb);
    DrawOverlaysHUD(sw, sh, tc, rb);
    if (g_ui.menu_open) {
        DrawMainMenu(sw, sh, tc, rb);
        fn_bridge_push(&g_ui);
        fn_sync_mods();
    }

    ImGui::Render();
    render_draw_data(canvas, ImGui::GetDrawData());
    return 1;
}

int im_ue_ready(void) {
    return (g_im_init && g_font_tex != 0) ? 1 : 0;
}

} // extern "C"
