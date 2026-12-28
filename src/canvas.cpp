// src/canvas.cpp
// C++17 / 1920x1080 ARGB software canvas and FreeType renderer / PS4 + Host / SmackdLibrary target
#include "canvas.hpp"
#include "log.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef __ORBIS__
#include <orbis/Sysmodule.h>
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include "stb_image.h"

namespace smkd {
namespace {

inline uint32_t BlendArgb(uint32_t dst, uint32_t rgbColor, uint8_t alpha) {
    if (alpha == 255) {
        return 0xFF000000u | (rgbColor & 0x00FFFFFFu);
    }
    if (alpha == 0) {
        return dst;
    }
    const uint32_t inv = 255u - alpha;
    const uint32_t r = (((rgbColor >> 16) & 0xFFu) * alpha + ((dst >> 16) & 0xFFu) * inv) / 255u;
    const uint32_t g = (((rgbColor >> 8) & 0xFFu) * alpha + ((dst >> 8) & 0xFFu) * inv) / 255u;
    const uint32_t b = ((rgbColor & 0xFFu) * alpha + (dst & 0xFFu) * inv) / 255u;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

uint32_t NextUtf8(const std::string& s, size_t& i) {
    const uint32_t first = static_cast<uint8_t>(s[i++]);
    if (first < 0x80u) {
        return first < 0x20u ? ' ' : first;
    }
    unsigned count = 0;
    if (first >= 0xF0u && first <= 0xF4u) {
        count = 3;
    } else if (first >= 0xE0u && first <= 0xEFu) {
        count = 2;
    } else if (first >= 0xC2u && first <= 0xDFu) {
        count = 1;
    } else {
        return 0xFFFDu;
    }
    if (i + count > s.size()) {
        return 0xFFFDu;
    }
    uint32_t cp = first & ((1u << (6u - count)) - 1u);
    for (unsigned k = 0; k < count; ++k) {
        const uint8_t c = static_cast<uint8_t>(s[i + k]);
        if ((c & 0xC0u) != 0x80u) {
            return 0xFFFDu;
        }
        cp = (cp << 6) | (c & 0x3Fu);
    }
    i += count;
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        return 0xFFFDu;
    }
    return cp;
}

// Reused per-column color buffer for horizontal gradients (drawing is single-threaded).
std::vector<uint32_t> g_gradScratch;

} // namespace

Canvas::Canvas() : pixels_(static_cast<size_t>(Width) * Height, 0xFF0B0E17u) {}

Canvas::~Canvas() {
    glyphCache_.clear();
    if (ftFace_) {
        FT_Done_Face(ftFace_);
        ftFace_ = nullptr;
    }
    if (ftLib_) {
        FT_Done_FreeType(ftLib_);
        ftLib_ = nullptr;
    }
}

bool Canvas::InitFont(const std::string& fontBytes) {
    if (fontBytes.empty()) {
        LogMessage(LogLevel::Error, "InitFont called with empty font buffer");
        return false;
    }
#ifdef __ORBIS__
    int modRc = sceSysmoduleLoadModule(ORBIS_SYSMODULE_FREETYPE_OL);
    if (modRc < 0) {
        LogMessage(LogLevel::Warn, "sceSysmoduleLoadModule(FREETYPE_OL) returned 0x%08X", static_cast<unsigned>(modRc));
    }
#endif
    if (ftFace_) {
        FT_Done_Face(ftFace_);
        ftFace_ = nullptr;
    }
    if (!ftLib_ && FT_Init_FreeType(&ftLib_) != 0) {
        LogMessage(LogLevel::Error, "FT_Init_FreeType failed");
        return false;
    }
    glyphCache_.clear();
    fontStorage_ = fontBytes;
    if (FT_New_Memory_Face(ftLib_, reinterpret_cast<const FT_Byte*>(fontStorage_.data()),
                           static_cast<FT_Long>(fontStorage_.size()), 0, &ftFace_) != 0) {
        LogMessage(LogLevel::Error, "FT_New_Memory_Face failed");
        return false;
    }
    return true;
}

void Canvas::Clear(uint32_t color) {
    std::fill(pixels_.begin(), pixels_.end(), 0xFF000000u | (color & 0x00FFFFFFu));
}

void Canvas::FillRect(int x, int y, int w, int h, uint32_t color, uint8_t alpha) {
    if (w <= 0 || h <= 0) {
        return;
    }
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(Width, x + w);
    const int y1 = std::min(Height, y + h);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    const uint32_t solid = 0xFF000000u | (color & 0x00FFFFFFu);
    for (int row = y0; row < y1; ++row) {
        uint32_t* dst = pixels_.data() + static_cast<size_t>(row) * Width;
        if (alpha == 255) {
            std::fill(dst + x0, dst + x1, solid);
        } else {
            for (int col = x0; col < x1; ++col) {
                dst[col] = BlendArgb(dst[col], color, alpha);
            }
        }
    }
}

void Canvas::FillGradRect(int x, int y, int w, int h, int radius, uint32_t colorA, uint32_t colorB,
                          bool flow, float phase, uint8_t alpha) {
    if (w <= 0 || h <= 0 || alpha == 0) {
        return;
    }
    radius = std::clamp(radius, 0, std::min(w, h) / 2);
    if (!flow && colorA == colorB) {
        FillRoundedRect(x, y, w, h, radius, colorA, alpha);
        return;
    }
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(Width, x + w);
    const int y1 = std::min(Height, y + h);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    // The gradient is horizontal only: compute one color per column, then fill rows.
    const float ar = static_cast<float>((colorA >> 16) & 0xFFu);
    const float ag = static_cast<float>((colorA >> 8) & 0xFFu);
    const float ab = static_cast<float>(colorA & 0xFFu);
    const float dr = static_cast<float>((colorB >> 16) & 0xFFu) - ar;
    const float dg = static_cast<float>((colorB >> 8) & 0xFFu) - ag;
    const float db = static_cast<float>(colorB & 0xFFu) - ab;
    const float invW = w > 1 ? 1.f / static_cast<float>(w - 1) : 0.f;
    const int n = x1 - x0;
    g_gradScratch.resize(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        float f = std::clamp(static_cast<float>(x0 + i - x) * invW, 0.f, 1.f);
        if (flow) {
            f += phase;
            f -= std::floor(f);
            f = f < 0.5f ? f * 2.f : (1.f - f) * 2.f;
        }
        const uint32_t r = static_cast<uint32_t>(std::clamp(static_cast<int>(ar + dr * f + 0.5f), 0, 255));
        const uint32_t g = static_cast<uint32_t>(std::clamp(static_cast<int>(ag + dg * f + 0.5f), 0, 255));
        const uint32_t b = static_cast<uint32_t>(std::clamp(static_cast<int>(ab + db * f + 0.5f), 0, 255));
        g_gradScratch[static_cast<size_t>(i)] = (r << 16) | (g << 8) | b;
    }
    const uint32_t* cols = g_gradScratch.data();
    const int midL = std::max(x0, x + radius);
    const int midR = std::min(x1, x + w - radius);
    const float ro = static_cast<float>(radius);
    const float lcx = static_cast<float>(x + radius) - 0.5f;
    const float rcx = static_cast<float>(x + w - radius) - 0.5f;
    for (int py = y0; py < y1; ++py) {
        uint32_t* dst = pixels_.data() + static_cast<size_t>(py) * Width;
        const bool straightRow = (radius <= 0) || (py >= y + radius && py < y + h - radius);
        if (straightRow) {
            if (alpha == 255) {
                for (int px = x0; px < x1; ++px) dst[px] = 0xFF000000u | cols[px - x0];
            } else {
                for (int px = x0; px < x1; ++px) dst[px] = BlendArgb(dst[px], cols[px - x0], alpha);
            }
            continue;
        }
        if (midR > midL) {
            if (alpha == 255) {
                for (int px = midL; px < midR; ++px) dst[px] = 0xFF000000u | cols[px - x0];
            } else {
                for (int px = midL; px < midR; ++px) dst[px] = BlendArgb(dst[px], cols[px - x0], alpha);
            }
        }
        const bool top = py < y + radius;
        const float cyc = top ? static_cast<float>(y + radius) - 0.5f : static_cast<float>(y + h - radius) - 0.5f;
        const float dy = static_cast<float>(py) - cyc;
        for (int side = 0; side < 2; ++side) {
            const int sx0 = side == 0 ? x0 : std::max(x0, x + w - radius);
            const int sx1 = side == 0 ? std::min(x1, x + radius) : x1;
            const float ccx = side == 0 ? lcx : rcx;
            for (int px = sx0; px < sx1; ++px) {
                const float dx = static_cast<float>(px) - ccx;
                const float dist = static_cast<float>(std::sqrt(static_cast<float>(dx * dx + dy * dy)));
                const float cov = std::clamp(ro + 0.5f - dist, 0.f, 1.f);
                if (cov <= 0.f) {
                    continue;
                }
                const uint8_t a = cov >= 1.f ? alpha : static_cast<uint8_t>(static_cast<float>(alpha) * cov + 0.5f);
                if (a > 0) {
                    dst[px] = BlendArgb(dst[px], cols[px - x0], a);
                }
            }
        }
    }
}

void Canvas::FillRectGradH(int x, int y, int w, int h, uint32_t colorA, uint32_t colorB, uint8_t alpha) {
    FillGradRect(x, y, w, h, 0, colorA, colorB, false, 0.f, alpha);
}

void Canvas::FillRectFlowH(int x, int y, int w, int h, uint32_t colorA, uint32_t colorB, float phase, uint8_t alpha) {
    FillGradRect(x, y, w, h, 0, colorA, colorB, true, phase, alpha);
}

void Canvas::FillRoundedRectGradH(int x, int y, int w, int h, int radius, uint32_t colorA, uint32_t colorB, uint8_t alpha) {
    FillGradRect(x, y, w, h, radius, colorA, colorB, false, 0.f, alpha);
}

void Canvas::FillRoundedRectFlowH(int x, int y, int w, int h, int radius, uint32_t colorA, uint32_t colorB, float phase, uint8_t alpha) {
    FillGradRect(x, y, w, h, radius, colorA, colorB, true, phase, alpha);
}

void Canvas::FillRoundedRect(int x, int y, int w, int h, int radius, uint32_t color, uint8_t alpha) {
    if (w <= 0 || h <= 0 || alpha == 0) {
        return;
    }
    radius = std::clamp(radius, 0, std::min(w, h) / 2);
    if (radius <= 0) {
        FillRect(x, y, w, h, color, alpha);
        return;
    }
    // Fast interior fills (std::fill / tight blend loops), anti-aliasing only in the corner squares.
    FillRect(x + radius, y, w - 2 * radius, h, color, alpha);
    FillRect(x, y + radius, radius, h - 2 * radius, color, alpha);
    FillRect(x + w - radius, y + radius, radius, h - 2 * radius, color, alpha);
    const float ro = static_cast<float>(radius);
    const int xs[4] = {x, x + w - radius, x + w - radius, x};
    const int ys[4] = {y, y, y + h - radius, y + h - radius};
    const float cx[4] = {static_cast<float>(x + radius) - 0.5f, static_cast<float>(x + w - radius) - 0.5f,
                         static_cast<float>(x + w - radius) - 0.5f, static_cast<float>(x + radius) - 0.5f};
    const float cy[4] = {static_cast<float>(y + radius) - 0.5f, static_cast<float>(y + radius) - 0.5f,
                         static_cast<float>(y + h - radius) - 0.5f, static_cast<float>(y + h - radius) - 0.5f};
    for (int q = 0; q < 4; ++q) {
        const int px0 = std::max(0, xs[q]);
        const int px1 = std::min(Width, xs[q] + radius);
        const int py0 = std::max(0, ys[q]);
        const int py1 = std::min(Height, ys[q] + radius);
        for (int py = py0; py < py1; ++py) {
            uint32_t* dst = pixels_.data() + static_cast<size_t>(py) * Width;
            const float dy = static_cast<float>(py) - cy[q];
            for (int px = px0; px < px1; ++px) {
                const float dx = static_cast<float>(px) - cx[q];
                const float dist = static_cast<float>(std::sqrt(static_cast<float>(dx * dx + dy * dy)));
                const float cov = std::clamp(ro + 0.5f - dist, 0.f, 1.f);
                if (cov <= 0.f) {
                    continue;
                }
                const uint8_t a = cov >= 1.f ? alpha : static_cast<uint8_t>(static_cast<float>(alpha) * cov + 0.5f);
                if (a > 0) {
                    dst[px] = BlendArgb(dst[px], color, a);
                }
            }
        }
    }
}

void Canvas::StrokeRoundedRect(int x, int y, int w, int h, int radius, int thickness, uint32_t color, uint8_t alpha) {
    if (thickness <= 0 || w <= 0 || h <= 0 || alpha == 0) {
        return;
    }
    radius = std::clamp(radius, 0, std::min(w, h) / 2);
    const int t = thickness;
    // Straight edges between the corners.
    const int sx0 = x + radius;
    const int sx1 = x + w - radius;
    if (sx1 > sx0) {
        FillRect(sx0, y, sx1 - sx0, t, color, alpha);
        FillRect(sx0, y + h - t, sx1 - sx0, t, color, alpha);
    }
    const int sy0 = y + radius;
    const int sy1 = y + h - radius;
    if (sy1 > sy0) {
        FillRect(x, sy0, t, sy1 - sy0, color, alpha);
        FillRect(x + w - t, sy0, t, sy1 - sy0, color, alpha);
    }
    if (radius <= 0) {
        return;
    }
    // Anti-aliased curved corners: outer circle coverage minus inner circle coverage.
    const float ro = static_cast<float>(radius);
    const float ri = std::max(0.f, ro - static_cast<float>(t));
    const float cx[4] = {static_cast<float>(x + radius) - 0.5f, static_cast<float>(x + w - radius) - 0.5f,
                         static_cast<float>(x + w - radius) - 0.5f, static_cast<float>(x + radius) - 0.5f};
    const float cy[4] = {static_cast<float>(y + radius) - 0.5f, static_cast<float>(y + radius) - 0.5f,
                         static_cast<float>(y + h - radius) - 0.5f, static_cast<float>(y + h - radius) - 0.5f};
    for (int q = 0; q < 4; ++q) {
        const int bx = (q == 0 || q == 3) ? x : x + w - radius;
        const int by = (q < 2) ? y : y + h - radius;
        for (int py = std::max(0, by); py < std::min(Height, by + radius); ++py) {
            uint32_t* dst = pixels_.data() + static_cast<size_t>(py) * Width;
            for (int px = std::max(0, bx); px < std::min(Width, bx + radius); ++px) {
                const float dx = static_cast<float>(px) - cx[q];
                const float dy = static_cast<float>(py) - cy[q];
                const float d = std::sqrt(dx * dx + dy * dy);
                const float co = std::clamp(ro + 0.5f - d, 0.f, 1.f);
                const float ci = std::clamp(ri + 0.5f - d, 0.f, 1.f);
                const float cov = co - ci;
                if (cov <= 0.002f) {
                    continue;
                }
                const uint8_t a = cov >= 1.f ? alpha : static_cast<uint8_t>(static_cast<float>(alpha) * cov + 0.5f);
                if (a > 0) {
                    dst[px] = BlendArgb(dst[px], color, a);
                }
            }
        }
    }
}

void Canvas::BlitImage(const ImageBuffer& img, int dstX, int dstY, int dstW, int dstH) {
    if (img.width <= 0 || img.height <= 0 || img.pixels.empty() || dstW <= 0 || dstH <= 0) {
        return;
    }
    const int x0 = std::max(0, dstX);
    const int y0 = std::max(0, dstY);
    const int x1 = std::min(Width, dstX + dstW);
    const int y1 = std::min(Height, dstY + dstH);
    for (int y = y0; y < y1; ++y) {
        const int sy = std::min(img.height - 1, ((y - dstY) * img.height) / dstH);
        const uint32_t* srcRow = img.pixels.data() + static_cast<size_t>(sy) * img.width;
        uint32_t* dstRow = pixels_.data() + static_cast<size_t>(y) * Width;
        for (int x = x0; x < x1; ++x) {
            const int sx = std::min(img.width - 1, ((x - dstX) * img.width) / dstW);
            const uint32_t px = srcRow[sx];
            const uint8_t a = static_cast<uint8_t>((px >> 24) & 0xFFu);
            if (a == 255) {
                dstRow[x] = px;
            } else if (a > 0) {
                dstRow[x] = BlendArgb(dstRow[x], px, a);
            }
        }
    }
}

const Canvas::Glyph& Canvas::GetGlyph(uint32_t codepoint, int pxSize) {
    const uint64_t key = (static_cast<uint64_t>(pxSize) << 32) | codepoint;
    auto it = glyphCache_.find(key);
    if (it != glyphCache_.end()) {
        return it->second;
    }
    if (glyphCache_.size() >= 2048) {
        glyphCache_.clear();
    }
    Glyph out{};
    if (!ftFace_) {
        return glyphCache_.emplace(key, std::move(out)).first->second;
    }
    FT_Set_Pixel_Sizes(ftFace_, 0, static_cast<FT_UInt>(pxSize));
    if (FT_Load_Char(ftFace_, codepoint, FT_LOAD_RENDER) != 0) {
        FT_Load_Char(ftFace_, '?', FT_LOAD_RENDER);
    }
    FT_GlyphSlot g = ftFace_->glyph;
    out.width = static_cast<int>(g->bitmap.width);
    out.height = static_cast<int>(g->bitmap.rows);
    out.left = g->bitmap_left;
    out.top = g->bitmap_top;
    out.advance = static_cast<int>(g->advance.x >> 6);
    out.alpha.resize(static_cast<size_t>(out.width) * out.height);
    for (int row = 0; row < out.height; ++row) {
        const uint8_t* line = (g->bitmap.pitch >= 0)
                                  ? (g->bitmap.buffer + row * g->bitmap.pitch)
                                  : (g->bitmap.buffer + (out.height - row - 1) * (-g->bitmap.pitch));
        std::memcpy(out.alpha.data() + static_cast<size_t>(row) * out.width, line, static_cast<size_t>(out.width));
    }
    return glyphCache_.emplace(key, std::move(out)).first->second;
}

int Canvas::MeasureText(const std::string& text, int pxSize) {
    if (!ftFace_) {
        return 0;
    }
    int pen = 0;
    for (size_t i = 0; i < text.size();) {
        const Glyph& g = GetGlyph(NextUtf8(text, i), pxSize);
        pen += g.advance;
    }
    return pen;
}

void Canvas::DrawText(const std::string& text, int x, int baselineY, int pxSize, uint32_t color, int maxWidth, uint8_t opacity) {
    if (!ftFace_ || maxWidth <= 0) {
        return;
    }
    const int rightLimit = std::min(Width, x + maxWidth);
    int pen = x;
    for (size_t i = 0; i < text.size();) {
        const Glyph& g = GetGlyph(NextUtf8(text, i), pxSize);
        if (pen + g.advance > rightLimit) {
            const Glyph& ell = GetGlyph(0x2026u, pxSize);
            if (pen + ell.advance <= rightLimit) {
                for (int r = 0; r < ell.height; ++r) {
                    const int dy = baselineY - ell.top + r;
                    if (dy < 0 || dy >= Height) {
                        continue;
                    }
                    for (int c = 0; c < ell.width; ++c) {
                        const int dx = pen + ell.left + c;
                        if (dx < 0 || dx >= rightLimit) {
                            continue;
                        }
                        const uint8_t a = static_cast<uint8_t>((static_cast<unsigned>(ell.alpha[static_cast<size_t>(r) * ell.width + c]) * opacity) / 255u);
                        if (a > 0) {
                            pixels_[static_cast<size_t>(dy) * Width + dx] = BlendArgb(pixels_[static_cast<size_t>(dy) * Width + dx], color, a);
                        }
                    }
                }
            }
            break;
        }
        for (int r = 0; r < g.height; ++r) {
            const int dy = baselineY - g.top + r;
            if (dy < 0 || dy >= Height) {
                continue;
            }
            for (int c = 0; c < g.width; ++c) {
                const int dx = pen + g.left + c;
                if (dx < 0 || dx >= rightLimit) {
                    continue;
                }
                const uint8_t a = static_cast<uint8_t>((static_cast<unsigned>(g.alpha[static_cast<size_t>(r) * g.width + c]) * opacity) / 255u);
                if (a > 0) {
                    pixels_[static_cast<size_t>(dy) * Width + dx] = BlendArgb(pixels_[static_cast<size_t>(dy) * Width + dx], color, a);
                }
            }
        }
        pen += g.advance;
    }
}

bool DecodePngOrJpg(const void* data, size_t size, ImageBuffer& out) {
    out = ImageBuffer{};
    if (!data || size == 0) {
        return false;
    }
    int w = 0, h = 0, ch = 0;
    stbi_uc* rgba = stbi_load_from_memory(static_cast<const stbi_uc*>(data), static_cast<int>(size), &w, &h, &ch, 4);
    if (!rgba || w <= 0 || h <= 0) {
        if (rgba) {
            stbi_image_free(rgba);
        }
        return false;
    }
    out.width = w;
    out.height = h;
    out.pixels.resize(static_cast<size_t>(w) * h);
    for (size_t i = 0; i < out.pixels.size(); ++i) {
        const uint32_t r = rgba[i * 4 + 0];
        const uint32_t g = rgba[i * 4 + 1];
        const uint32_t b = rgba[i * 4 + 2];
        const uint32_t a = rgba[i * 4 + 3];
        out.pixels[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
    stbi_image_free(rgba);
    return true;
}

} // namespace smkd
