// WE DO IT BETTER/menu_ui.cpp
// #GetSmackd 2.0 (WeDoItBetterFN Reconstructed Source -> Remade Tabs + Rounded Corners + Top Pill Watermark)
// Dear ImGui v1.91.9b + Unreal Engine UCanvas::K2_DrawTriangle & ImportBufferAsTexture2D Backend
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "imgui/imgui.h"
#include "imgui/imgui_internal.h"
#include "bridge.h"

// ---- Freestanding C++ Runtime Stubs ----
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

// ---- Verified CUSA07022 v05.31 Triangle / Texture UFunctions ----
static const uint64_t A_FN_K2_DRAWTRI   = 0x11b29840ULL; // UCanvas::K2_DrawTriangle
static const uint64_t A_CLS_KRL         = 0x11a39d18ULL; // UKismetRenderingLibrary Class
static const uint64_t A_FN_IMPORT_TEX2D = 0x119dff30ULL; // UKismetRenderingLibrary::ImportBufferAsTexture2D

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

static int ClipEdge(const ClipVert* in, int n_in, ClipVert* out, int edge, float val) {
    if (n_in <= 0) return 0;
    auto inside = [&](const ClipVert& v) -> bool {
        switch (edge) {
        case 0: return v.x >= val;
        case 1: return v.x <= val;
        case 2: return v.y >= val;
        default:return v.y <= val;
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

// ---- Stored-DEFLATE RGBA PNG Encoder for ImportBufferAsTexture2D ----
static uint32_t png_crc32(const uint8_t* data, size_t len) {
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < len; i++) {
        c ^= data[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ ((c & 1u) ? 0xedb88320u : 0u);
    }
    return ~c;
}
static inline void put_be32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static uint8_t* encode_png_rgba(const uint8_t* rgba, int w, int h, size_t* out_sz) {
    size_t row_bytes = (size_t)w * 4u + 1u;
    size_t raw_len = row_bytes * (size_t)h;
    size_t nblocks = (raw_len + 65534u) / 65535u;
    size_t zlib_len = 2u + raw_len + nblocks * 5u + 4u;
    size_t total = 8u + 25u + (12u + zlib_len) + 12u;
    uint8_t* buf = (uint8_t*)malloc(total);
    if (!buf) return nullptr;

    static const uint8_t SIG[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    memcpy(buf, SIG, 8);
    size_t pos = 8;

    put_be32(buf + pos, 13); pos += 4;
    memcpy(buf + pos, "IHDR", 4);
    put_be32(buf + pos + 4, (uint32_t)w);
    put_be32(buf + pos + 8, (uint32_t)h);
    buf[pos + 12] = 8; buf[pos + 13] = 6; buf[pos + 14] = 0; buf[pos + 15] = 0; buf[pos + 16] = 0;
    uint32_t ihdr_crc = png_crc32(buf + pos, 17);
    pos += 17; put_be32(buf + pos, ihdr_crc); pos += 4;

    put_be32(buf + pos, (uint32_t)zlib_len); pos += 4;
    size_t idat_type_pos = pos;
    memcpy(buf + pos, "IDAT", 4); pos += 4;
    buf[pos++] = 0x78; buf[pos++] = 0x01;

    uint32_t s1 = 1, s2 = 0;
    size_t hdr_pos = pos; pos += 5;
    size_t in_blk = 0;
    auto flush_blk = [&](bool fin, size_t bsz) {
        buf[hdr_pos + 0] = fin ? 0x01 : 0x00;
        buf[hdr_pos + 1] = (uint8_t)(bsz & 0xff);
        buf[hdr_pos + 2] = (uint8_t)((bsz >> 8) & 0xff);
        uint16_t nlen = (uint16_t)(~bsz);
        buf[hdr_pos + 3] = (uint8_t)(nlen & 0xff);
        buf[hdr_pos + 4] = (uint8_t)((nlen >> 8) & 0xff);
    };
    auto push_b = [&](uint8_t b) {
        if (in_blk == 65535u) {
            flush_blk(false, in_blk);
            hdr_pos = pos; pos += 5; in_blk = 0;
        }
        buf[pos++] = b; in_blk++;
        s1 = (s1 + b) % 65521u; s2 = (s2 + s1) % 65521u;
    };
    for (int y = 0; y < h; y++) {
        push_b(0);
        const uint8_t* row = rgba + (size_t)y * (size_t)w * 4u;
        for (int x = 0; x < w * 4; x++) push_b(row[x]);
    }
    flush_blk(true, in_blk);
    put_be32(buf + pos, (s2 << 16) | s1); pos += 4;
    uint32_t idat_crc = png_crc32(buf + idat_type_pos, 4 + zlib_len);
    put_be32(buf + pos, idat_crc); pos += 4;

    put_be32(buf + pos, 0); pos += 4;
    memcpy(buf + pos, "IEND", 4);
    uint32_t iend_crc = png_crc32(buf + pos, 4);
    pos += 4; put_be32(buf + pos, iend_crc); pos += 4;
    *out_sz = pos;
    return buf;
}

static bool     g_im_init = false;
static uint64_t g_font_tex = 0;
static ImFont*  g_font_main = nullptr;
static ImFont*  g_font_pill = nullptr;
static int      g_tex_tries = 0;
static int      g_tex_cool = 0;
static WdbState g_ui;

static void try_create_font_texture(uint64_t world_ctx) {
    if (g_font_tex || g_tex_tries >= 40) return;
    if (g_tex_cool > 0) { g_tex_cool--; return; }
    if (!world_ctx || !wdb_readable(A_FN_IMPORT_TEX2D, 8) || !wdb_readable(A_CLS_KRL, 8)) {
        g_tex_cool = 30;
        return;
    }
    uint64_t krl_cdo = 0;
    if (wdb_readable(A_CLS_KRL + 0x110, 8)) krl_cdo = *(volatile uint64_t*)(A_CLS_KRL + 0x110);
    if (!krl_cdo || !wdb_fn_matches(A_FN_IMPORT_TEX2D, krl_cdo))
        krl_cdo = wdb_find_object("Default__KismetRenderingLibrary", nullptr);
    if (!krl_cdo || !wdb_fn_matches(A_FN_IMPORT_TEX2D, krl_cdo)) {
        g_tex_cool = 45; g_tex_tries++;
        return;
    }

    g_tex_tries++; g_tex_cool = 45;
    ImGuiIO& io = ImGui::GetIO();
    unsigned char* pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    if (!pixels || w <= 0 || h <= 0) return;

    size_t png_sz = 0;
    uint8_t* png = encode_png_rgba(pixels, w, h, &png_sz);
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
    wdb_call_pe2(krl_cdo, A_FN_IMPORT_TEX2D, &params);
    free(png);

    if (params.ret && wdb_readable(params.ret + 0x10, 8)) {
        g_font_tex = params.ret;
        *(volatile uint32_t*)(g_font_tex + 0x08) |= 0x80u;
        io.Fonts->SetTexID((ImTextureID)(uintptr_t)g_font_tex);
        char lmsg[96];
        snprintf(lmsg, sizeof lmsg, "GetSmackd2: ImGui font atlas ready (%dx%d)", w, h);
        wdb_log(lmsg);
    }
}

static inline void col_u32_to_rgba(ImU32 col, float& r, float& g, float& b, float& a) {
    r = ((col >> IM_COL32_R_SHIFT) & 0xff) / 255.0f;
    g = ((col >> IM_COL32_G_SHIFT) & 0xff) / 255.0f;
    b = ((col >> IM_COL32_B_SHIFT) & 0xff) / 255.0f;
    a = ((col >> IM_COL32_A_SHIFT) & 0xff) / 255.0f;
}

static FCanvasUVTri* g_tri_buf = nullptr;
static int g_tri_cap = 0;

static void render_draw_data(uint64_t canvas, ImDrawData* dd) {
    if (!dd || dd->CmdListsCount <= 0 || !wdb_fn_matches(A_FN_K2_DRAWTRI, canvas)) return;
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
                    return ClipVert{ v.pos.x, v.pos.y, use_tex ? v.uv.x : white_uv.x, use_tex ? v.uv.y : white_uv.y, r, g, bl, al };
                };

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
                for (int off = 0; off < tri_cnt; ) {
                    int batch = tri_cnt - off;
                    if (batch > 512) batch = 512;
                    struct {
                        uint64_t tex;
                        FCanvasUVTri* data;
                        int32_t num;
                        int32_t max;
                    } kp = { use_tex ? tex : 0ULL, g_tri_buf + off, batch, batch };
                    wdb_call_pe2(canvas, A_FN_K2_DRAWTRI, &kp);
                    off += batch;
                }
            }
        }
    }
}

// ---- #GetSmackd 2.0 Theme Palette ----
struct ThemeCols {
    ImVec4 p1, p2, bg, card, border, sel;
    ImU32 u_p1, u_p2, u_bg, u_card, u_border;
};
static ThemeCols get_theme(int t, float bg_op) {
    static const ImVec4 P1[5] = {
        { 1.00f, 0.24f, 0.65f, 1.00f }, // 0: #GetSmackd 2.0 Pink
        { 0.20f, 0.72f, 1.00f, 1.00f }, // 1: Cyber Blue
        { 0.98f, 0.22f, 0.30f, 1.00f }, // 2: Crimson Red
        { 0.20f, 0.92f, 0.54f, 1.00f }, // 3: Emerald Mint
        { 0.68f, 0.34f, 1.00f, 1.00f }, // 4: Royal Violet
    };
    static const ImVec4 P2[5] = {
        { 0.22f, 0.66f, 1.00f, 1.00f }, // 0: #GetSmackd 2.0 Blue
        { 0.56f, 0.36f, 1.00f, 1.00f },
        { 1.00f, 0.56f, 0.18f, 1.00f },
        { 0.16f, 0.74f, 0.92f, 1.00f },
        { 1.00f, 0.28f, 0.72f, 1.00f },
    };
    int k = (t >= 0 && t < 5) ? t : 0;
    ThemeCols c;
    c.p1 = P1[k]; c.p2 = P2[k];
    c.bg = ImVec4(0.036f, 0.044f, 0.076f, bg_op);
    c.card = ImVec4(0.060f, 0.076f, 0.128f, 0.94f);
    c.border = ImVec4(c.p2.x * 0.65f, c.p2.y * 0.65f, c.p2.z * 0.85f, 0.75f);
    c.sel = ImVec4(c.p1.x * 0.40f + 0.08f, c.p1.y * 0.30f + 0.08f, c.p2.z * 0.45f + 0.12f, 0.96f);
    c.u_p1 = ImGui::ColorConvertFloat4ToU32(c.p1);
    c.u_p2 = ImGui::ColorConvertFloat4ToU32(c.p2);
    c.u_bg = ImGui::ColorConvertFloat4ToU32(c.bg);
    c.u_card = ImGui::ColorConvertFloat4ToU32(c.card);
    c.u_border = ImGui::ColorConvertFloat4ToU32(c.border);
    return c;
}

static ImU32 rainbow_u32(void) {
    static float hue = 0.0f;
    hue += 0.005f;
    if (hue >= 1.0f) hue -= 1.0f;
    float r, g, b;
    ImGui::ColorConvertHSVtoRGB(hue, 0.88f, 1.0f, r, g, b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, 1.0f));
}

// ---- Rounded PC-Style Widgets (Gamepad Nav Safe via SetKeyOwner) ----
static bool UiToggle(const char* label, int* v, const ThemeCols& tc) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float avail = ImGui::GetContentRegionAvail().x;
    ImGui::PushID(label);
    bool pressed = ImGui::InvisibleButton("##tog", ImVec2(avail, 28.0f));
    bool hov = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    if (pressed) *v = !(*v);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (hov) {
        dl->AddRectFilled(p, ImVec2(p.x + avail, p.y + 28.0f), IM_COL32(255, 62, 166, 26), 7.0f);
        dl->AddRect(p, ImVec2(p.x + avail, p.y + 28.0f), tc.u_p1, 7.0f, 0, 1.1f);
    }
    dl->AddText(ImVec2(p.x + 8.0f, p.y + 5.0f), *v ? IM_COL32(255, 255, 255, 255) : IM_COL32(185, 198, 222, 255), label);

    bool b = (*v != 0);
    float w = 42.0f, h = 21.0f;
    float sx = p.x + avail - w - 6.0f, sy = p.y + 3.5f;
    dl->AddRectFilled(ImVec2(sx, sy), ImVec2(sx + w, sy + h), b ? tc.u_p1 : IM_COL32(34, 42, 64, 240), h * 0.5f);
    dl->AddRect(ImVec2(sx, sy), ImVec2(sx + w, sy + h), hov ? IM_COL32(255, 255, 255, 220) : tc.u_border, h * 0.5f, 0, 1.1f);
    float kx = b ? (sx + w - 10.5f) : (sx + 10.5f);
    dl->AddCircleFilled(ImVec2(kx, sy + h * 0.5f), 7.0f, IM_COL32(255, 255, 255, 255), 16);
    ImGui::PopID();
    return pressed;
}

static bool UiCombo(const char* label, int* v, const char* const* items, int n_items, const ThemeCols& tc) {
    int cur = (*v % n_items + n_items) % n_items;
    ImVec2 p = ImGui::GetCursorScreenPos();
    float avail = ImGui::GetContentRegionAvail().x;
    ImGui::PushID(label);
    bool clicked = ImGui::InvisibleButton("##cmb", ImVec2(avail, 28.0f));
    bool foc = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    int step = clicked ? 1 : 0;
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
        dl->AddRectFilled(p, ImVec2(p.x + avail, p.y + 28.0f), IM_COL32(56, 168, 255, 26), 7.0f);
        dl->AddRect(p, ImVec2(p.x + avail, p.y + 28.0f), tc.u_p1, 7.0f, 0, 1.1f);
    }
    dl->AddText(ImVec2(p.x + 8.0f, p.y + 5.0f), IM_COL32(225, 232, 245, 255), label);

    float bw = 152.0f, bx = p.x + avail - bw - 6.0f, by = p.y + 2.0f, bh = 24.0f;
    dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh), IM_COL32(24, 34, 58, 245), 7.0f);
    dl->AddRect(ImVec2(bx, by), ImVec2(bx + bw, by + bh), foc ? tc.u_p2 : tc.u_border, 7.0f, 0, 1.0f);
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
    bool clicked = ImGui::InvisibleButton("##sld", ImVec2(avail, 31.0f));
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
    if (foc) dl->AddRectFilled(p, ImVec2(p.x + avail, p.y + 31.0f), IM_COL32(255, 62, 166, 22), 7.0f);
    dl->AddText(ImVec2(p.x + 8.0f, p.y + 2.0f), IM_COL32(225, 232, 245, 255), label);

    char vbuf[32]; snprintf(vbuf, sizeof vbuf, fmt, *v);
    ImVec2 vs = ImGui::CalcTextSize(vbuf);
    dl->AddText(ImVec2(p.x + avail - vs.x - 8.0f, p.y + 2.0f), tc.u_p1, vbuf);

    float tx0 = p.x + 8.0f, tx1 = p.x + avail - 8.0f, ty = p.y + 23.0f;
    float frac = (vmax > vmin) ? (float)(*v - vmin) / (float)(vmax - vmin) : 0.0f;
    dl->AddRectFilled(ImVec2(tx0, ty - 2.5f), ImVec2(tx1, ty + 2.5f), IM_COL32(28, 36, 56, 255), 3.0f);
    float fx = tx0 + (tx1 - tx0) * frac;
    if (fx > tx0 + 2.0f)
        dl->AddRectFilledMultiColor(ImVec2(tx0, ty - 2.5f), ImVec2(fx, ty + 2.5f), tc.u_p1, tc.u_p2, tc.u_p2, tc.u_p1);
    dl->AddCircleFilled(ImVec2(fx, ty), foc ? 6.0f : 4.8f, IM_COL32(255, 255, 255, 255), 16);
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
    dl->AddRectFilledMultiColor(ImVec2(p.x + 12.0f, p.y), ImVec2(p.x + w - 12.0f, p.y + 2.6f), tc.u_p1, tc.u_p2, tc.u_p2, tc.u_p1);
    ImGui::TextColored(tc.p2, "%s", title);
    ImGui::Separator();
}
static void EndCard() {
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
}

// ---- Top-Middle Rounded Watermark Pill (#GetSmackd | 2.1 | FPS) + Crosshair + Open Radar ----
static void DrawHudOverlays(int sw, int sh, const ThemeCols& tc, ImU32 rb,
                            const WdbPlr* plrs, int nplr,
                            const WdbWorldItem* witems, int nw) {
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    float S = (float)sw / 1920.0f; if (S < 0.6f) S = 0.6f; if (S > 1.8f) S = 1.8f;

    // 1. Always-On Top-Center Rounded Watermark Pill: #GetSmackd | Version | FPS
    if (g_ui.wm_on) {
        char buf[80];
        const char* ver = g_ui.version_str ? g_ui.version_str : "2.1";
        if (g_ui.fps_show) snprintf(buf, sizeof buf, "#GetSmackd  |  %s  |  %d FPS", ver, g_ui.live_fps);
        else               snprintf(buf, sizeof buf, "#GetSmackd  |  %s", ver);
        ImFont* pf = g_font_pill ? g_font_pill : ImGui::GetFont();
        float pfsz = pf ? pf->FontSize : 26.0f;
        ImVec2 ts = pf ? pf->CalcTextSizeA(pfsz, FLT_MAX, 0.0f, buf) : ImGui::CalcTextSize(buf);
        float pad_x = 24.0f * S;
        float pw = ts.x + pad_x * 2.0f;
        float ph = (pfsz + 12.0f) * S; if (ph < 38.0f * S) ph = 38.0f * S;
        float px = ((float)sw - pw) * 0.5f, py = 10.0f * S;
        float rr = ph * 0.5f;
        fg->AddRectFilled(ImVec2(px, py), ImVec2(px + pw, py + ph), IM_COL32(8, 12, 22, 242), rr);
        fg->AddRectFilledMultiColor(ImVec2(px + rr, py), ImVec2(px + pw - rr, py + 3.0f * S), tc.u_p1, tc.u_p2, tc.u_p2, tc.u_p1);
        fg->AddRect(ImVec2(px, py), ImVec2(px + pw, py + ph), tc.u_border, rr, 0, 1.5f);
        ImVec2 tpos(px + pad_x, py + (ph - ts.y) * 0.5f);
        fg->AddText(pf, pfsz, ImVec2(tpos.x + 1.5f, tpos.y + 1.5f), IM_COL32(0, 0, 0, 245), buf);
        fg->AddText(pf, pfsz, tpos, IM_COL32(255, 255, 255, 255), buf);
    }

    // 2. Open Radar (Live Rounded Minimap Widget)
    if (g_ui.ingame && g_ui.open_radar && g_ui.cam_ok) {
        float rsz = (float)g_ui.radar_size * S; if (rsz < 120.f) rsz = 120.f; if (rsz > 320.f) rsz = 320.f;
        float rx = 18.0f * S, ry = (float)sh - rsz - 22.0f * S;
        float cx = rx + rsz * 0.5f, cy = ry + rsz * 0.5f;
        float rad = rsz * 0.46f;
        fg->AddRectFilled(ImVec2(rx, ry), ImVec2(rx + rsz, ry + rsz), IM_COL32(10, 14, 24, 215), 14.0f * S);
        fg->AddRect(ImVec2(rx, ry), ImVec2(rx + rsz, ry + rsz), tc.u_border, 14.0f * S, 0, 1.3f);
        fg->AddCircle(ImVec2(cx, cy), rad * 0.5f, IM_COL32(70, 90, 130, 90), 32, 1.0f);
        fg->AddCircle(ImVec2(cx, cy), rad, IM_COL32(70, 90, 130, 120), 36, 1.0f);
        fg->AddLine(ImVec2(cx - rad, cy), ImVec2(cx + rad, cy), IM_COL32(60, 80, 120, 80), 1.0f);
        fg->AddLine(ImVec2(cx, cy - rad), ImVec2(cx, cy + rad), IM_COL32(60, 80, 120, 80), 1.0f);
        fg->AddCircleFilled(ImVec2(cx, cy), 4.0f * S, tc.u_p2, 12);

        double yr = (g_ui.cam_yaw - 90.0) * 0.0174532925199433;
        double cs = cos(yr), sn = sin(yr);
        double max_uu = (double)(g_ui.scan_range_m > 30 ? g_ui.scan_range_m : 200) * 100.0;
        for (int i = 0; i < nw; i++) {
            double dx = witems[i].wx - g_ui.cam_x, dy = witems[i].wy - g_ui.cam_y;
            double rx_w =  dx * cs + dy * sn;
            double ry_w = -dx * sn + dy * cs;
            double nx = (rx_w / max_uu) * rad, ny = (ry_w / max_uu) * rad;
            double dist = sqrt(nx * nx + ny * ny);
            if (dist > rad - 4.0) continue;
            ImU32 wc = (witems[i].kind == 0) ? IM_COL32(255, 210, 45, 220) : IM_COL32(80, 190, 255, 220);
            fg->AddCircleFilled(ImVec2(cx + (float)nx, cy + (float)ny), 2.5f * S, wc, 8);
        }
        for (int i = 0; i < nplr; i++) {
            if (!plrs[i].valid || plrs[i].local) continue;
            double dx = plrs[i].wx - g_ui.cam_x, dy = plrs[i].wy - g_ui.cam_y;
            double rx_w =  dx * cs + dy * sn;
            double ry_w = -dx * sn + dy * cs;
            double nx = (rx_w / max_uu) * rad, ny = (ry_w / max_uu) * rad;
            double dist = sqrt(nx * nx + ny * ny);
            if (dist > rad - 4.0) { double k = (rad - 4.0) / dist; nx *= k; ny *= k; }
            ImU32 ec = plrs[i].vis ? tc.u_p1 : IM_COL32(255, 70, 70, 255);
            fg->AddCircleFilled(ImVec2(cx + (float)nx, cy + (float)ny), 3.6f * S, ec, 12);
        }
    }

    // 3. Round FOV Circle & Crosshair
    if (g_ui.ingame && !g_ui.menu_open) {
        float cx = sw * 0.5f, cy = sh * 0.5f;
        double k = g_ui.cb_k > 100.0 ? g_ui.cb_k : (sw * 0.5) / tan((g_ui.cam_fov > 15.0 ? g_ui.cam_fov : 80.0) * 0.5 * 0.0174532925);
        float r = (g_ui.aim_fov >= 179) ? (sh * 0.44f) : (float)(tan(g_ui.aim_fov * 0.0174532925) * k);
        if (r < 8.0f) r = 8.0f; if (r > sh * 0.85f) r = sh * 0.85f;
        ImU32 fc = g_ui.rgb_esp ? rb : tc.u_p1;
        if (g_ui.show_fov_circle) {
            fg->AddCircle(ImVec2(cx, cy), r, IM_COL32(0, 0, 0, 180), 64, 3.6f * S);
            fg->AddCircle(ImVec2(cx, cy), r, fc, 64, 2.0f * S);
        }

        if (g_ui.crosshair) {
            ImU32 cc = IM_COL32(g_ui.esp_r, g_ui.esp_g, g_ui.esp_b, 255);
            if (g_ui.rgb_esp) cc = rb;
            float sz = 10.0f * S, gp = 3.0f * S, tk = 2.0f * S;
            if (g_ui.crosshair == 1) { // Cross
                if (g_ui.crosshair_outline) {
                    fg->AddLine(ImVec2(cx - gp - sz, cy), ImVec2(cx + gp + sz, cy), IM_COL32(0,0,0,220), tk + 2.0f);
                    fg->AddLine(ImVec2(cx, cy - gp - sz), ImVec2(cx, cy + gp + sz), IM_COL32(0,0,0,220), tk + 2.0f);
                }
                fg->AddLine(ImVec2(cx - gp - sz, cy), ImVec2(cx - gp, cy), cc, tk);
                fg->AddLine(ImVec2(cx + gp, cy), ImVec2(cx + gp + sz, cy), cc, tk);
                fg->AddLine(ImVec2(cx, cy - gp - sz), ImVec2(cx, cy - gp), cc, tk);
                fg->AddLine(ImVec2(cx, cy + gp), ImVec2(cx, cy + gp + sz), cc, tk);
            } else if (g_ui.crosshair == 2) { // Circle
                if (g_ui.crosshair_outline) fg->AddCircle(ImVec2(cx, cy), 6.0f * S, IM_COL32(0,0,0,220), 32, tk + 2.0f);
                fg->AddCircle(ImVec2(cx, cy), 6.0f * S, cc, 32, tk);
            } else if (g_ui.crosshair == 3) { // Rotating Spin Crosshair
                static float ang = 0.0f; ang += 0.03f; if (ang > 6.28318f) ang -= 6.28318f;
                float arm = 9.0f * S;
                for (int k4 = 0; k4 < 4; k4++) {
                    float a0 = ang + k4 * 1.5707963f;
                    float a1 = a0 + 1.5707963f;
                    ImVec2 p1(cx + cosf(a0) * arm, cy + sinf(a0) * arm);
                    ImVec2 p2(p1.x + cosf(a1) * arm, p1.y + sinf(a1) * arm);
                    if (g_ui.crosshair_outline) {
                        fg->AddLine(ImVec2(cx, cy), p1, IM_COL32(0,0,0,220), tk + 2.0f);
                        fg->AddLine(p1, p2, IM_COL32(0,0,0,220), tk + 2.0f);
                    }
                    fg->AddLine(ImVec2(cx, cy), p1, cc, tk);
                    fg->AddLine(p1, p2, cc, tk);
                }
            }
        }
    }
}

// ---- ESP Layer: 2D / 3D / Corners / Full Box + 16-Bone Skeleton + World ----
static void DrawEspLayer(int sw, int sh, const ThemeCols& tc, ImU32 rb,
                         const WdbPlr* plrs, int nplr,
                         const WdbWorldItem* witems, int nw) {
    if (!g_ui.ingame || !g_ui.cam_ok) return;
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    float S = (float)sw / 1920.0f; if (S < 0.6f) S = 0.6f; if (S > 1.8f) S = 1.8f;

    ImU32 veh_c = IM_COL32(g_ui.veh_r, g_ui.veh_g, g_ui.veh_b, 255);
    for (int i = 0; i < nw; i++) {
        const WdbWorldItem& w = witems[i];
        char txt[48];
        if (w.kind == 0) {
            ImU32 cc = w.opened ? IM_COL32(120, 128, 145, 175) : IM_COL32(255, 212, 48, 255);
            bg->AddRect(ImVec2((float)w.sx - 8*S, (float)w.sy - 8*S), ImVec2((float)w.sx + 8*S, (float)w.sy + 8*S), cc, 3.0f, 0, 1.5f * S);
            snprintf(txt, sizeof txt, "%s %dm", w.nm[0] ? w.nm : "Chest", w.dist_m);
            bg->AddText(ImVec2((float)w.sx - 18*S, (float)w.sy - 22*S), cc, txt);
        } else {
            bg->AddRect(ImVec2((float)w.sx - 12*S, (float)w.sy - 12*S), ImVec2((float)w.sx + 12*S, (float)w.sy + 12*S), veh_c, 4.0f, 0, 1.7f * S);
            if (w.has_top) bg->AddLine(ImVec2((float)w.sx, (float)w.sy - 12*S), ImVec2((float)w.top_x, (float)w.top_y), veh_c, 1.4f * S);
            snprintf(txt, sizeof txt, "%s %dm", w.nm[0] ? w.nm : "Vehicle", w.dist_m);
            bg->AddText(ImVec2((float)w.sx - 20*S, (float)w.sy - 26*S), veh_c, txt);
        }
    }

    if (!g_ui.esp_enabled) return;
    ImU32 esp_col = g_ui.rgb_esp ? rb : IM_COL32(g_ui.esp_r, g_ui.esp_g, g_ui.esp_b, 255);
    static const int PAIRS[15][2] = {
        {0,1},{1,2},{2,3},{1,4},{4,5},{5,6},{1,7},{7,8},{8,9},{3,10},{10,11},{11,12},{3,13},{13,14},{14,15}
    };
    static const int BOX3D_EDGES[12][2] = {
        {0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7}
    };

    for (int i = 0; i < nplr; i++) {
        const WdbPlr& pl = plrs[i];
        if (!pl.valid || !pl.on_screen || pl.local) continue;

        float x = (float)pl.x, y = (float)pl.y, w = (float)pl.w, h = (float)pl.h, sx = (float)pl.sx;
        ImU32 col = pl.dbno ? IM_COL32(255, 215, 45, 255) : (pl.vis ? esp_col : IM_COL32(255, 72, 72, 255));
        float th = 1.8f * S;

        if (g_ui.box_style == 4) { // Full box filled + outline
            bg->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), (col & 0x00ffffff) | 0x38000000, 3.0f);
        }
        if (g_ui.box_style == 1 || g_ui.box_style == 4) { // 2D / Full
            if (g_ui.outlines) bg->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(0,0,0,220), 3.0f, 0, th + 1.6f);
            bg->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), col, 3.0f, 0, th);
        } else if (g_ui.box_style == 2 && pl.box3d_ok) { // 3D Wireframe Box
            for (int e = 0; e < 12; e++) {
                int a = BOX3D_EDGES[e][0], b = BOX3D_EDGES[e][1];
                ImVec2 p0((float)pl.box3d[a][0], (float)pl.box3d[a][1]);
                ImVec2 p1((float)pl.box3d[b][0], (float)pl.box3d[b][1]);
                if (g_ui.outlines) bg->AddLine(p0, p1, IM_COL32(0,0,0,210), th + 1.4f);
                bg->AddLine(p0, p1, col, th);
            }
        } else if (g_ui.box_style == 3) { // Corners
            float cw = w * 0.28f, ch = h * 0.24f;
            auto ln = [&](float x0, float y0, float x1, float y1) {
                if (g_ui.outlines) bg->AddLine(ImVec2(x0,y0), ImVec2(x1,y1), IM_COL32(0,0,0,210), th + 1.4f);
                bg->AddLine(ImVec2(x0,y0), ImVec2(x1,y1), col, th);
            };
            ln(x, y, x + cw, y); ln(x, y, x, y + ch);
            ln(x + w - cw, y, x + w, y); ln(x + w, y, x + w, y + ch);
            ln(x, y + h, x + cw, y + h); ln(x, y + h - ch, x, y + h);
            ln(x + w - cw, y + h, x + w, y + h); ln(x + w, y + h - ch, x + w, y + h);
        }

        if (g_ui.snaplines) {
            bg->AddLine(ImVec2(sw * 0.5f, (float)sh), ImVec2(sx, y + h), col, 1.3f * S);
        }

        if (g_ui.skeleton && pl.bn_mask) {
            for (int q = 0; q < 15; q++) {
                int a = PAIRS[q][0], b = PAIRS[q][1];
                if ((pl.bn_mask & (1u << a)) && (pl.bn_mask & (1u << b))) {
                    ImVec2 pa((float)pl.b2d[a][0], (float)pl.b2d[a][1]);
                    ImVec2 pb((float)pl.b2d[b][0], (float)pl.b2d[b][1]);
                    if (g_ui.outlines) bg->AddLine(pa, pb, IM_COL32(0,0,0,200), th + 1.0f);
                    bg->AddLine(pa, pb, col, th * 0.85f);
                }
            }
        }

        if (g_ui.health_bars && pl.hpk) {
            float hp = pl.hpmax > 0.5f ? fminf(1.f, fmaxf(0.f, pl.hp / pl.hpmax)) : 0.f;
            float sp = pl.shmax > 0.5f ? fminf(1.f, fmaxf(0.f, pl.sh / pl.shmax)) : 0.f;
            float bx = x - 7.0f * S, sx_b = bx - 6.0f * S;
            bg->AddRectFilled(ImVec2(bx, y), ImVec2(bx + 4*S, y + h), IM_COL32(10, 14, 22, 230), 2.0f);
            if (hp > 0.0f) bg->AddRectFilled(ImVec2(bx + 1, y + h * (1.f - hp)), ImVec2(bx + 4*S - 1, y + h), IM_COL32(36, 240, 82, 255), 2.0f);
            bg->AddRectFilled(ImVec2(sx_b, y), ImVec2(sx_b + 4*S, y + h), IM_COL32(10, 14, 22, 230), 2.0f);
            if (sp > 0.0f) bg->AddRectFilled(ImVec2(sx_b + 1, y + h * (1.f - sp)), ImVec2(sx_b + 4*S - 1, y + h), IM_COL32(42, 148, 255, 255), 2.0f);
        }

        if (g_ui.names) {
            char nb[48];
            const char* tag = pl.dbno ? " [DOWN]" : (pl.bot_known && pl.bot ? " [BOT]" : "");
            snprintf(nb, sizeof nb, "%s%s", pl.name, tag);
            ImVec2 ts = ImGui::CalcTextSize(nb);
            if (g_ui.outlines) bg->AddText(ImVec2(sx - ts.x * 0.5f + 1.f, y - 16.0f * S + 1.f), IM_COL32(0,0,0,220), nb);
            bg->AddText(ImVec2(sx - ts.x * 0.5f, y - 16.0f * S), col, nb);
        }
        if (g_ui.distance) {
            char db[20]; snprintf(db, sizeof db, "%dm", (int)(pl.dist_m + 0.5f));
            ImVec2 ts = ImGui::CalcTextSize(db);
            bg->AddText(ImVec2(sx - ts.x * 0.5f, y + h + 4.0f * S), IM_COL32(255, 255, 255, 255), db);
        }
    }
}

// ---- Clean Remade #GetSmackd 2.0 Rounded Menu (5 Organized Tabs) ----
static void DrawMainMenu(int sw, int sh, const ThemeCols& tc) {
    static const char* const TABS[5]     = { "AIMBOT", "VISUALS", "WORLD", "EXPLOITS", "SETTINGS" };
    static const char* const AIM_KEYS[7] = { "L2", "R2", "L1", "R1", "L3", "R3", "ALWAYS" };
    static const char* const BONES[10]   = { "HEAD", "NECK", "CHEST", "PELVIS", "R-ARM", "L-ARM", "R-LEG", "L-LEG", "RANDOM", "CLOSEST" };
    static const char* const BOXS[5]     = { "OFF", "2D BOX", "3D BOX", "CORNERS", "FULL BOX" };
    static const char* const FONTS[5]    = { "DEFAULT", "SMOOTH", "PIXEL", "RAJDHANI", "TAJAWAL" };
    static const char* const XHAIRS[4]   = { "OFF", "CROSS", "CIRCLE", "SPIN" };
    static const char* const BINDS[4]    = { "MULTI-COMBO", "TOUCHPAD", "R1+SQUARE", "L1+OPTS" };
    static const char* const THEMES[5]   = { "#GETSMACKD", "CYBER", "CRIMSON", "EMERALD", "VIOLET" };

    float sc = (float)g_ui.menu_scale / 100.0f; if (sc < 0.75f) sc = 0.75f; if (sc > 1.25f) sc = 1.25f;
    float mw = 960.0f * sc, mh = 620.0f * sc;
    ImGui::SetNextWindowSize(ImVec2(mw, mh), ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2((sw - mw) * 0.5f, (sh - mh) * 0.5f), ImGuiCond_FirstUseEver);

    ImGui::PushStyleColor(ImGuiCol_WindowBg, tc.bg);
    ImGui::PushStyleColor(ImGuiCol_Border, tc.border);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));
    ImGui::Begin("##GetSmackd2Main", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize);

    ImVec2 wp = ImGui::GetWindowPos();
    ImGui::GetWindowDrawList()->AddRectFilledMultiColor(ImVec2(wp.x + 16.f, wp.y), ImVec2(wp.x + mw - 16.f, wp.y + 3.5f), tc.u_p1, tc.u_p2, tc.u_p2, tc.u_p1);

    ImGui::TextColored(tc.p1, "#GetSmackd 2.1");
    ImGui::SameLine(); ImGui::TextDisabled("|");
    ImGui::SameLine(); ImGui::TextColored(tc.p2, "PS4 14.05");
    ImGui::SameLine(mw - 380.0f);
    ImGui::TextColored(g_ui.ingame ? ImVec4(0.30f, 0.96f, 0.55f, 1.f) : tc.p2,
                       "%s | %d FPS | Chests:%u Clover:%u",
                       g_ui.ingame ? "IN-GAME" : "LOBBY", g_ui.live_fps, g_ui.chests_opened, g_ui.clover_rewards);
    ImGui::Separator();

    float side_w = 166.0f, content_h = ImGui::GetContentRegionAvail().y - 30.0f;
    ImGui::BeginChild("##Tabs", ImVec2(side_w, content_h), ImGuiChildFlags_Borders);
    for (int t = 0; t < 5; t++) {
        bool act = (g_ui.active_tab == t);
        ImVec2 bp = ImGui::GetCursorScreenPos();
        if (act) {
            ImGui::GetWindowDrawList()->AddRectFilled(bp, ImVec2(bp.x + side_w - 16.f, bp.y + 36.f), (tc.u_p1 & 0x00ffffffu) | 0x38000000u, 8.0f);
            ImGui::GetWindowDrawList()->AddRectFilled(bp, ImVec2(bp.x + 4.0f, bp.y + 36.f), tc.u_p1, 4.0f);
        }
        if (ImGui::Selectable(TABS[t], act, 0, ImVec2(0, 36.0f))) g_ui.active_tab = t;
    }
    ImGui::EndChild();
    ImGui::SameLine();

    float col_w = (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f;
    ImGui::BeginGroup();
    if (g_ui.active_tab == 0) { // AIMBOT
        BeginCard("AIMING & SILENT", col_w, content_h, tc);
        UiToggle("Memory Aim", &g_ui.memory_aim, tc);
        UiToggle("Silent Aim", &g_ui.silent_aim, tc);
        UiToggle("Magic Bullet", &g_ui.magic_bullet, tc);
        UiToggle("Bullet TP", &g_ui.bullet_tp, tc);
        UiToggle("Visibility Check", &g_ui.visibility_check, tc);
        UiToggle("Allies Check", &g_ui.allies_check, tc);
        UiCombo("Aim Key", &g_ui.aim_key, AIM_KEYS, 7, tc);
        EndCard(); ImGui::SameLine();
        BeginCard("TARGETING & FOV", col_w, content_h, tc);
        UiCombo("Target Bone", &g_ui.aim_bone, BONES, 10, tc);
        UiIntSlider("Smoothing", &g_ui.smoothing, 0, 10, 1, "%d", tc);
        UiIntSlider("Aim FOV", &g_ui.aim_fov, 1, 180, 5, "%d deg", tc);
        UiToggle("Show FOV Circle", &g_ui.show_fov_circle, tc);
        EndCard();
    } else if (g_ui.active_tab == 1) { // VISUALS
        BeginCard("PLAYER ESP", col_w, content_h, tc);
        UiToggle("Player ESP", &g_ui.esp_enabled, tc);
        UiCombo("Box Style", &g_ui.box_style, BOXS, 5, tc);
        UiToggle("Skeleton (Follow-Rig)", &g_ui.skeleton, tc);
        UiToggle("Player Names", &g_ui.names, tc);
        UiToggle("Health & Shield Bars", &g_ui.health_bars, tc);
        UiToggle("Distance", &g_ui.distance, tc);
        UiToggle("Outlines", &g_ui.outlines, tc);
        UiToggle("Snaplines", &g_ui.snaplines, tc);
        EndCard(); ImGui::SameLine();
        BeginCard("COLORS & CROSSHAIR", col_w, content_h, tc);
        UiToggle("RGB / Rainbow ESP", &g_ui.rgb_esp, tc);
        UiIntSlider("ESP Red", &g_ui.esp_r, 0, 255, 15, "%d", tc);
        UiIntSlider("ESP Green", &g_ui.esp_g, 0, 255, 15, "%d", tc);
        UiIntSlider("ESP Blue", &g_ui.esp_b, 0, 255, 15, "%d", tc);
        UiCombo("ESP Font", &g_ui.esp_font, FONTS, 5, tc);
        UiCombo("Crosshair", &g_ui.crosshair, XHAIRS, 4, tc);
        UiToggle("Crosshair Outline", &g_ui.crosshair_outline, tc);
        EndCard();
    } else if (g_ui.active_tab == 2) { // WORLD
        BeginCard("WORLD ESP & RADAR", col_w, content_h, tc);
        UiToggle("Chest ESP", &g_ui.chest_esp, tc);
        UiToggle("Vehicle ESP", &g_ui.vehicle_esp, tc);
        UiIntSlider("Vehicle Red", &g_ui.veh_r, 0, 255, 15, "%d", tc);
        UiIntSlider("Vehicle Green", &g_ui.veh_g, 0, 255, 15, "%d", tc);
        UiIntSlider("Vehicle Blue", &g_ui.veh_b, 0, 255, 15, "%d", tc);
        UiIntSlider("Scan Range (m)", &g_ui.scan_range_m, 50, 600, 50, "%dm", tc);
        UiToggle("Open Radar", &g_ui.open_radar, tc);
        UiIntSlider("Radar Size", &g_ui.radar_size, 120, 280, 20, "%d px", tc);
        EndCard(); ImGui::SameLine();
        BeginCard("CHEST EXPLOIT & FARM", col_w, content_h, tc);
        UiToggle("Auto Nearby Chests", &g_ui.auto_nearby_chests, tc);
        UiIntSlider("Open Radius (m)", &g_ui.open_radius_m, 2, 15, 1, "%dm", tc);
        UiToggle("Chest Exploit (Farm v1)", &g_ui.chest_exploit, tc);
        UiIntSlider("Jump Distance (m)", &g_ui.farm_jump_m, 5, 100, 5, "%dm", tc);
        UiIntSlider("Farm Hit Speed (m/s)", &g_ui.farm_hit_speed, 15, 80, 5, "%d m/s", tc);
        UiIntSlider("Teleport Timing (ms)", &g_ui.tp_delay_ms, 100, 2500, 100, "%d ms", tc);
        UiToggle("Static Hold", &g_ui.static_hold, tc);
        UiToggle("Build Protection", &g_ui.build_protection, tc);
        if (UiButton("TP Nearest Chest", tc)) wdb_action("tpchest");
        if (UiButton("Reset Chest DB", tc)) wdb_action("reset_chests");
        EndCard();
    } else if (g_ui.active_tab == 3) { // EXPLOITS
        BeginCard("WEAPON & CAMERA", col_w, content_h, tc);
        UiToggle("No Recoil", &g_ui.no_recoil, tc);
        UiToggle("No Spread", &g_ui.no_spread, tc);
        UiToggle("No Camera Shake", &g_ui.no_camera_shake, tc);
        UiToggle("Rapid Fire", &g_ui.rapid_fire, tc);
        UiIntSlider("Rapid Fire Speed (%)", &g_ui.rapid_fire_pct, 100, 500, 25, "%d%%", tc);
        UiToggle("Instant Reload", &g_ui.instant_reload, tc);
        UiToggle("FOV Changer", &g_ui.fov_changer, tc);
        UiIntSlider("FOV Degrees", &g_ui.fov_degrees, 60, 140, 5, "%d deg", tc);
        EndCard(); ImGui::SameLine();
        BeginCard("MOVEMENT & FESTIVAL", col_w, content_h, tc);
        UiToggle("Speedhack", &g_ui.speedhack, tc);
        UiIntSlider("Movement Speed", &g_ui.movement_speed, 100, 400, 25, "%d%%", tc);
        UiToggle("Fast Pickaxe", &g_ui.fast_pickaxe, tc);
        UiIntSlider("Harvest Tool Speed", &g_ui.harvest_tool_speed, 10, 50, 5, "%d (x0.1)", tc);
        UiToggle("Pickaxe Reach / Cone", &g_ui.pickaxe_reach, tc);
        UiIntSlider("Melee Reach (cm)", &g_ui.melee_reach_cm, 150, 1200, 50, "%d cm", tc);
        UiToggle("Vehicle Fly", &g_ui.vehicle_fly, tc);
        UiIntSlider("Flight Speed (cm/s)", &g_ui.flight_speed_cms, 1000, 8000, 500, "%d cm/s", tc);
        UiToggle("Insta Revive", &g_ui.insta_revive, tc);
        UiToggle("Instant Auto-Use", &g_ui.instant_auto_use, tc);
        UiToggle("Pilgrim Autoplay (Gems)", &g_ui.pilgrim_autoplay, tc);
        UiToggle("Pilgrim Auto Overdrive", &g_ui.pilgrim_overdrive, tc);
        EndCard();
    } else { // SETTINGS
        BeginCard("UI & WATERMARK PILL", col_w, content_h, tc);
        UiCombo("Color Theme", &g_ui.theme, THEMES, 5, tc);
        UiCombo("Menu Open Key", &g_ui.open_bind, BINDS, 4, tc);
        UiIntSlider("Menu Scale", &g_ui.menu_scale, 75, 125, 5, "%d%%", tc);
        UiIntSlider("Bg Opacity", &g_ui.menu_bg_op, 55, 100, 5, "%d%%", tc);
        UiToggle("Top Watermark Pill", &g_ui.wm_on, tc);
        UiToggle("Show FPS in Pill", &g_ui.fps_show, tc);
        EndCard(); ImGui::SameLine();
        BeginCard("CONFIG (/GetSmackd2)", col_w, content_h, tc);
        ImGui::TextColored(tc.p2, "Config Status: %s", g_ui.cfg_status);
        if (UiButton("Save Config Now", tc)) wdb_cfg_save();
        if (UiButton("Load Config Now", tc)) wdb_cfg_load();
        UiToggle("Auto-Load on Boot", &g_ui.cfg_autoload, tc);
        if (UiButton("Reset to Defaults", tc)) wdb_cfg_reset();
        if (UiButton("Disable All Mods", tc)) wdb_action("stop");
        EndCard();
    }
    ImGui::EndGroup();

    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.70f, 0.78f, 0.92f, 1.f),
        "Open: %s  |  D-Pad: Move / Adj  |  X: Toggle  |  L1/R1: Switch Tabs  |  O: Close", BINDS[g_ui.open_bind % 4]);

    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

extern "C" {

static ImGuiKey pad_bit_to_imkey(uint32_t bit) {
    switch (bit) {
    case 0x0010: return ImGuiKey_GamepadDpadUp;
    case 0x0040: return ImGuiKey_GamepadDpadDown;
    case 0x0080: return ImGuiKey_GamepadDpadLeft;
    case 0x0020: return ImGuiKey_GamepadDpadRight;
    case 0x4000: return ImGuiKey_GamepadFaceDown;
    case 0x2000: return ImGuiKey_GamepadFaceRight;
    case 0x8000: return ImGuiKey_GamepadFaceLeft;
    case 0x1000: return ImGuiKey_GamepadFaceUp;
    case 0x0400: return ImGuiKey_GamepadL1;
    case 0x0800: return ImGuiKey_GamepadR1;
    default: return ImGuiKey_None;
    }
}

void wdb_ui_menu_key(uint32_t pulse, uint32_t buttons) {
    if (!g_im_init) return;
    if (!(buttons & 0x8000)) {
        if (pulse & 0x0400) { wdb_pull(&g_ui); g_ui.active_tab = (g_ui.active_tab + 4) % 5; wdb_push(&g_ui); return; }
        if (pulse & 0x0800) { wdb_pull(&g_ui); g_ui.active_tab = (g_ui.active_tab + 1) % 5; wdb_push(&g_ui); return; }
    }
    if (pulse & 0x2000) {
        wdb_pull(&g_ui); g_ui.menu_open = 0; wdb_push(&g_ui);
        return;
    }
    ImGuiIO& io = ImGui::GetIO();
    static const uint32_t BITS[10] = { 0x0010,0x0040,0x0080,0x0020,0x4000,0x2000,0x8000,0x1000,0x0400,0x0800 };
    for (int i = 0; i < 10; i++) {
        ImGuiKey k = pad_bit_to_imkey(BITS[i]);
        if (k != ImGuiKey_None) {
            io.AddKeyEvent(k, (buttons & BITS[i]) != 0);
            if (pulse & BITS[i]) io.AddKeyEvent(k, true);
        }
    }
}

static WdbPlr s_plrs[WDB_MAX_PLR];
static WdbWorldItem s_world[WDB_MAX_WORLD];

int wdb_ui_render(uint64_t canvas) {
    int sw = 1920, sh = 1080;
    wdb_get_cv_size(canvas, &sw, &sh);
    if (sw < 640 || sh < 360) return 0;

    if (!g_im_init) {
        g_im_init = true;
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
        io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
        ImFontConfig cfg_m;
        cfg_m.SizePixels = 18.0f; cfg_m.OversampleH = 1; cfg_m.OversampleV = 1; cfg_m.PixelSnapH = true;
        g_font_main = io.Fonts->AddFontDefault(&cfg_m);
        ImFontConfig cfg_p;
        cfg_p.SizePixels = 26.0f; cfg_p.OversampleH = 1; cfg_p.OversampleV = 1; cfg_p.PixelSnapH = true;
        g_font_pill = io.Fonts->AddFontDefault(&cfg_p);
        ImGuiStyle& st = ImGui::GetStyle();
        st.WindowRounding   = 12.0f;
        st.ChildRounding    = 10.0f;
        st.FrameRounding    = 7.0f;
        st.GrabRounding     = 7.0f;
        st.PopupRounding    = 8.0f;
        st.WindowBorderSize = 1.4f;
        st.ChildBorderSize  = 1.0f;
        st.ItemSpacing      = ImVec2(8.0f, 7.0f);
        st.FramePadding     = ImVec2(8.0f, 5.0f);
        wdb_log("GetSmackd2: Dear ImGui 1.91.9b context ready (18px/26px)");
    }

    try_create_font_texture(wdb_get_pc());
    if (!g_font_tex) return 0;

    wdb_pull(&g_ui);
    uint32_t pending_pulse = wdb_pop_menu_pulse();
    if (pending_pulse && g_ui.menu_open) wdb_ui_menu_key(pending_pulse, (uint32_t)g_ui.pad_buttons);

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)sw, (float)sh);
    io.DeltaTime = 1.0f / 60.0f;
    static const uint32_t BITS[10] = { 0x0010,0x0040,0x0080,0x0020,0x4000,0x2000,0x8000,0x1000,0x0400,0x0800 };
    for (int i = 0; i < 10; i++) io.AddKeyEvent(pad_bit_to_imkey(BITS[i]), (g_ui.pad_buttons & BITS[i]) != 0);

    int nplr = 0, nw = 0;
    if (g_ui.ingame && g_ui.cam_ok) {
        if (g_ui.esp_enabled || g_ui.open_radar)
            nplr = wdb_collect_players(canvas, sw, sh, s_plrs, WDB_MAX_PLR);
        if (g_ui.chest_esp || g_ui.vehicle_esp || g_ui.open_radar)
            nw = wdb_collect_world(canvas, sw, sh, s_world, WDB_MAX_WORLD);
    }

    ImGui::NewFrame();
    ThemeCols tc = get_theme(g_ui.theme, (float)g_ui.menu_bg_op / 100.0f);
    ImU32 rb = rainbow_u32();

    DrawEspLayer(sw, sh, tc, rb, s_plrs, nplr, s_world, nw);
    DrawHudOverlays(sw, sh, tc, rb, s_plrs, nplr, s_world, nw);
    static int s_logged_menu = 0;
    if (g_ui.menu_open) {
        if (!s_logged_menu) { wdb_log("GetSmackd2: drawing first MainMenu frame"); wdb_crash_snap("first_menu_begin"); }
        DrawMainMenu(sw, sh, tc);
        wdb_push(&g_ui);
    }

    ImGui::Render();
    render_draw_data(canvas, ImGui::GetDrawData());
    if (g_ui.menu_open && !s_logged_menu) {
        s_logged_menu = 1;
        wdb_log("GetSmackd2: first MainMenu frame completed!");
        wdb_crash_snap("first_menu_ok");
    }
    return 1;
}

int wdb_ui_ready(void) {
    return (g_im_init && g_font_tex != 0) ? 1 : 0;
}

} // extern "C"
