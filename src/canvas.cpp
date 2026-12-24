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

void Canvas::FillRoundedRect(int x, int y, int w, int h, int radius, uint32_t color, uint8_t alpha) {
    if (w <= 0 || h <= 0) {
        return;
    }
    radius = std::min(radius, std::min(w, h) / 2);
    if (radius <= 0) {
        FillRect(x, y, w, h, color, alpha);
        return;
    }
    FillRect(x + radius, y, w - 2 * radius, h, color, alpha);
    FillRect(x, y + radius, radius, h - 2 * radius, color, alpha);
    FillRect(x + w - radius, y + radius, radius, h - 2 * radius, color, alpha);
    for (int dy = 0; dy < radius; ++dy) {
        const double d = static_cast<double>(radius - dy - 1);
        const int off = radius - static_cast<int>(std::sqrt(std::max(0.0, static_cast<double>(radius) * radius - d * d)));
        FillRect(x + off, y + dy, radius - off, 1, color, alpha);
        FillRect(x + w - radius, y + dy, radius - off, 1, color, alpha);
        FillRect(x + off, y + h - dy - 1, radius - off, 1, color, alpha);
        FillRect(x + w - radius, y + h - dy - 1, radius - off, 1, color, alpha);
    }
}

void Canvas::StrokeRoundedRect(int x, int y, int w, int h, int radius, int thickness, uint32_t color, uint8_t alpha) {
    if (thickness <= 0 || w <= 0 || h <= 0) {
        return;
    }
    FillRect(x + radius, y, w - 2 * radius, thickness, color, alpha);
    FillRect(x + radius, y + h - thickness, w - 2 * radius, thickness, color, alpha);
    FillRect(x, y + radius, thickness, h - 2 * radius, color, alpha);
    FillRect(x + w - thickness, y + radius, thickness, h - 2 * radius, color, alpha);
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
