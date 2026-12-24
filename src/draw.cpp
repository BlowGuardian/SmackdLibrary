// src/draw.cpp
// C++17 / Pre-baked glyph atlas, layered 1920x1080 renderer, and zero-alloc frame pass / PS4 + Host / SmackdLibrary target
#include "draw.hpp"
#include "log.hpp"
#include "theme.hpp"
#include "ui/screens.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#ifdef __ORBIS__
#include <orbis/Sysmodule.h>
#include <proto-include.h>
#else
#include <ft2build.h>
#include FT_FREETYPE_H
#endif

namespace smkd {
namespace {

constexpr int kFontSizes[DrawContext::SizeCount] = {16, 18, 22, 26, 32, 48, 72};

inline uint32_t BlendPixel(uint32_t dst, uint32_t rgb, uint8_t alpha) {
    if (alpha == 255) {
        return 0xFF000000u | (rgb & 0x00FFFFFFu);
    }
    if (alpha == 0) {
        return dst;
    }
    const uint32_t inv = 255u - alpha;
    const uint32_t r = (((rgb >> 16) & 0xFFu) * alpha + ((dst >> 16) & 0xFFu) * inv) / 255u;
    const uint32_t g = (((rgb >> 8) & 0xFFu) * alpha + ((dst >> 8) & 0xFFu) * inv) / 255u;
    const uint32_t b = ((rgb & 0xFFu) * alpha + (dst & 0xFFu) * inv) / 255u;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

uint32_t NextCodepoint(const char*& p) {
    const uint8_t first = static_cast<uint8_t>(*p++);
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
        return '?';
    }
    uint32_t cp = first & ((1u << (6u - count)) - 1u);
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t c = static_cast<uint8_t>(p[0]);
        if (c == 0 || (c & 0xC0u) != 0x80u) {
            return '?';
        }
        ++p;
        cp = (cp << 6) | (c & 0x3Fu);
    }
    return cp;
}

} // namespace

DrawContext::DrawContext()
    : pixels_(static_cast<size_t>(kWidth) * kHeight, 0xFF000000u | theme::kBgBase),
      backdrop_(static_cast<size_t>(kWidth) * kHeight, 0xFF000000u | theme::kBgBase),
      glyphs_(static_cast<size_t>(SizeCount) * kGlyphSlots) {}

DrawContext::~DrawContext() = default;

bool DrawContext::InitFontAtlas(const std::string& fontBytes) {
    if (fontBytes.empty()) {
        LogMessage(LogLevel::Error, "InitFontAtlas: empty font buffer");
        return false;
    }

#ifdef __ORBIS__
    sceSysmoduleLoadModule(ORBIS_SYSMODULE_FREETYPE_OL);
#endif

    FT_Library lib = nullptr;
    if (FT_Init_FreeType(&lib) != 0) {
        LogMessage(LogLevel::Error, "FT_Init_FreeType failed");
        return false;
    }

    FT_Face face = nullptr;
    if (FT_New_Memory_Face(lib, reinterpret_cast<const FT_Byte*>(fontBytes.data()),
                           static_cast<FT_Long>(fontBytes.size()), 0, &face) != 0) {
        LogMessage(LogLevel::Error, "FT_New_Memory_Face failed");
        FT_Done_FreeType(lib);
        return false;
    }

    atlasAlpha_.clear();
    atlasAlpha_.reserve(512 * 1024);

    for (int sIdx = 0; sIdx < SizeCount; ++sIdx) {
        FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(kFontSizes[sIdx]));
        for (int slot = 0; slot < kGlyphSlots; ++slot) {
            const uint32_t cp = (slot == kEllipsisSlot) ? 0x2026u : static_cast<uint32_t>(kFirstAscii + slot);
            if (FT_Load_Char(face, cp, FT_LOAD_RENDER) != 0) {
                FT_Load_Char(face, '?', FT_LOAD_RENDER);
            }
            FT_GlyphSlot g = face->glyph;
            BakedGlyph bg{};
            bg.width = static_cast<uint16_t>(g->bitmap.width);
            bg.height = static_cast<uint16_t>(g->bitmap.rows);
            bg.left = static_cast<int16_t>(g->bitmap_left);
            bg.top = static_cast<int16_t>(g->bitmap_top);
            bg.advance = static_cast<int16_t>(g->advance.x >> 6);
            bg.atlasOffset = static_cast<uint32_t>(atlasAlpha_.size());

            const size_t nBytes = static_cast<size_t>(bg.width) * bg.height;
            if (nBytes > 0) {
                atlasAlpha_.resize(atlasAlpha_.size() + nBytes);
                uint8_t* dst = atlasAlpha_.data() + bg.atlasOffset;
                for (int r = 0; r < bg.height; ++r) {
                    const uint8_t* line = (g->bitmap.pitch >= 0)
                                              ? (g->bitmap.buffer + r * g->bitmap.pitch)
                                              : (g->bitmap.buffer + (bg.height - r - 1) * (-g->bitmap.pitch));
                    std::memcpy(dst + static_cast<size_t>(r) * bg.width, line, bg.width);
                }
            }
            glyphs_[static_cast<size_t>(sIdx) * kGlyphSlots + slot] = bg;
        }
    }

    FT_Done_Face(face);
    FT_Done_FreeType(lib);
    atlasReady_ = true;
    LogMessage(LogLevel::Info, "Pre-baked FreeType glyph atlas (%zu bytes, %d sizes)", atlasAlpha_.size(), SizeCount);
    return true;
}

void DrawContext::InitBackdrop(const ImageBuffer* splashOrPic, const ImageBuffer* placeholderCover) {
    if (placeholderCover && !placeholderCover->pixels.empty()) {
        placeholderCover_ = *placeholderCover;
    }

    if (splashOrPic && splashOrPic->width == kWidth && splashOrPic->height == kHeight &&
        splashOrPic->pixels.size() == backdrop_.size()) {
        // Darken backdrop slightly so foreground cards remain crisp and legible.
        for (size_t i = 0; i < backdrop_.size(); ++i) {
            const uint32_t px = splashOrPic->pixels[i];
            const uint32_t r = (((px >> 16) & 0xFFu) * 48u) / 100u;
            const uint32_t g = (((px >> 8) & 0xFFu) * 48u) / 100u;
            const uint32_t b = ((px & 0xFFu) * 52u) / 100u;
            backdrop_[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
        return;
    }

    // Clean near-black base with subtle diagonal gradient if no pic1 image was supplied.
    for (int y = 0; y < kHeight; ++y) {
        const uint32_t baseR = static_cast<uint32_t>(9 + (y * 6) / kHeight);
        const uint32_t baseG = static_cast<uint32_t>(12 + (y * 7) / kHeight);
        const uint32_t baseB = static_cast<uint32_t>(20 + (y * 12) / kHeight);
        const uint32_t rowColor = 0xFF000000u | (baseR << 16) | (baseG << 8) | baseB;
        std::fill_n(backdrop_.data() + static_cast<size_t>(y) * kWidth, kWidth, rowColor);
    }
}

void DrawContext::BlitBackdrop() {
    std::memcpy(pixels_.data(), backdrop_.data(), backdrop_.size() * sizeof(uint32_t));
}

void DrawContext::FillRect(int x, int y, int w, int h, uint32_t rgb, uint8_t alpha) {
    if (w <= 0 || h <= 0 || alpha == 0) {
        return;
    }
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(kWidth, x + w);
    const int y1 = std::min(kHeight, y + h);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    const uint32_t solid = 0xFF000000u | (rgb & 0x00FFFFFFu);
    for (int row = y0; row < y1; ++row) {
        uint32_t* dst = pixels_.data() + static_cast<size_t>(row) * kWidth;
        if (alpha == 255) {
            std::fill(dst + x0, dst + x1, solid);
        } else {
            for (int col = x0; col < x1; ++col) {
                dst[col] = BlendPixel(dst[col], rgb, alpha);
            }
        }
    }
}

void DrawContext::FillRoundedRect(int x, int y, int w, int h, int radius, uint32_t rgb, uint8_t alpha) {
    if (w <= 0 || h <= 0 || alpha == 0) {
        return;
    }
    radius = std::min(radius, std::min(w, h) / 2);
    if (radius <= 0) {
        FillRect(x, y, w, h, rgb, alpha);
        return;
    }
    FillRect(x + radius, y, w - 2 * radius, h, rgb, alpha);
    FillRect(x, y + radius, radius, h - 2 * radius, rgb, alpha);
    FillRect(x + w - radius, y + radius, radius, h - 2 * radius, rgb, alpha);
    for (int dy = 0; dy < radius; ++dy) {
        const double d = static_cast<double>(radius - dy - 1);
        const int off = radius - static_cast<int>(std::sqrt(std::max(0.0, static_cast<double>(radius) * radius - d * d)));
        FillRect(x + off, y + dy, radius - off, 1, rgb, alpha);
        FillRect(x + w - radius, y + dy, radius - off, 1, rgb, alpha);
        FillRect(x + off, y + h - dy - 1, radius - off, 1, rgb, alpha);
        FillRect(x + w - radius, y + h - dy - 1, radius - off, 1, rgb, alpha);
    }
}

void DrawContext::StrokeRoundedRect(int x, int y, int w, int h, int radius, int thickness, uint32_t rgb, uint8_t alpha) {
    if (thickness <= 0 || w <= 0 || h <= 0 || alpha == 0) {
        return;
    }
    radius = std::min(radius, std::min(w, h) / 2);
    FillRect(x + radius, y, w - 2 * radius, thickness, rgb, alpha);
    FillRect(x + radius, y + h - thickness, w - 2 * radius, thickness, rgb, alpha);
    FillRect(x, y + radius, thickness, h - 2 * radius, rgb, alpha);
    FillRect(x + w - thickness, y + radius, thickness, h - 2 * radius, rgb, alpha);
    // Corner ticks
    if (radius > 0) {
        FillRect(x + 2, y + 2, radius, thickness, rgb, alpha);
        FillRect(x + w - radius - 2, y + 2, radius, thickness, rgb, alpha);
        FillRect(x + 2, y + h - thickness - 2, radius, thickness, rgb, alpha);
        FillRect(x + w - radius - 2, y + h - thickness - 2, radius, thickness, rgb, alpha);
    }
}

void DrawContext::DrawFocusRing(int x, int y, int w, int h, int radius, float animPhase) {
    const float pulse = 0.5f + 0.5f * std::sin(animPhase);
    const uint8_t alpha = static_cast<uint8_t>(205 + static_cast<int>(pulse * 50.0f));
    StrokeRoundedRect(x - theme::kFocusRingPx, y - theme::kFocusRingPx,
                      w + theme::kFocusRingPx * 2, h + theme::kFocusRingPx * 2,
                      radius + 2, theme::kFocusRingPx, theme::kAccent, alpha);
}

void DrawContext::BlitImageBuffer(const ImageBuffer& img, int x, int y, int w, int h) {
    if (img.width <= 0 || img.height <= 0 || img.pixels.empty() || w <= 0 || h <= 0) {
        BlitPlaceholderCover(x, y, w, h);
        return;
    }
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(kWidth, x + w);
    const int y1 = std::min(kHeight, y + h);
    for (int row = y0; row < y1; ++row) {
        const int sy = std::min(img.height - 1, ((row - y) * img.height) / h);
        const uint32_t* srcRow = img.pixels.data() + static_cast<size_t>(sy) * img.width;
        uint32_t* dstRow = pixels_.data() + static_cast<size_t>(row) * kWidth;
        for (int col = x0; col < x1; ++col) {
            const int sx = std::min(img.width - 1, ((col - x) * img.width) / w);
            dstRow[col] = srcRow[sx];
        }
    }
}

void DrawContext::BlitPlaceholderCover(int x, int y, int w, int h) {
    if (placeholderCover_.width <= 0 || placeholderCover_.height <= 0 || placeholderCover_.pixels.empty()) {
        FillRoundedRect(x, y, w, h, 8, theme::kBgSurfaceAlt);
        return;
    }
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(kWidth, x + w);
    const int y1 = std::min(kHeight, y + h);
    for (int row = y0; row < y1; ++row) {
        const int sy = std::min(placeholderCover_.height - 1, ((row - y) * placeholderCover_.height) / h);
        const uint32_t* srcRow = placeholderCover_.pixels.data() + static_cast<size_t>(sy) * placeholderCover_.width;
        uint32_t* dstRow = pixels_.data() + static_cast<size_t>(row) * kWidth;
        for (int col = x0; col < x1; ++col) {
            const int sx = std::min(placeholderCover_.width - 1, ((col - x) * placeholderCover_.width) / w);
            dstRow[col] = srcRow[sx];
        }
    }
}

const DrawContext::BakedGlyph& DrawContext::LookupGlyph(uint32_t codepoint, FontSizeIdx sizeIdx) const {
    int slot = kEllipsisSlot;
    if (codepoint != 0x2026u) {
        if (codepoint >= static_cast<uint32_t>(kFirstAscii) && codepoint <= static_cast<uint32_t>(kLastAscii)) {
            slot = static_cast<int>(codepoint) - kFirstAscii;
        } else {
            slot = '?' - kFirstAscii;
        }
    }
    return glyphs_[static_cast<size_t>(sizeIdx) * kGlyphSlots + slot];
}

int DrawContext::MeasureText(const char* text, FontSizeIdx sizeIdx) const {
    if (!atlasReady_ || !text) {
        return 0;
    }
    int pen = 0;
    const char* p = text;
    while (*p != '\0') {
        const uint32_t cp = NextCodepoint(p);
        pen += LookupGlyph(cp, sizeIdx).advance;
    }
    return pen;
}

void DrawContext::DrawText(const char* text, int x, int baselineY, FontSizeIdx sizeIdx, uint32_t rgb,
                           int maxWidth, uint8_t opacity) {
    if (!atlasReady_ || !text || maxWidth <= 0 || opacity == 0) {
        return;
    }
    const int rightLimit = std::min(kWidth, x + maxWidth);
    const BakedGlyph& ell = glyphs_[static_cast<size_t>(sizeIdx) * kGlyphSlots + kEllipsisSlot];
    int pen = x;
    const char* p = text;

    auto drawOne = [&](const BakedGlyph& g, int gx) {
        const uint8_t* src = atlasAlpha_.data() + g.atlasOffset;
        for (int r = 0; r < g.height; ++r) {
            const int dy = baselineY - g.top + r;
            if (dy < 0 || dy >= kHeight) {
                continue;
            }
            uint32_t* dstRow = pixels_.data() + static_cast<size_t>(dy) * kWidth;
            const uint8_t* srcRow = src + static_cast<size_t>(r) * g.width;
            for (int c = 0; c < g.width; ++c) {
                const int dx = gx + g.left + c;
                if (dx < 0 || dx >= rightLimit) {
                    continue;
                }
                const uint8_t a = (opacity == 255)
                                      ? srcRow[c]
                                      : static_cast<uint8_t>((static_cast<unsigned>(srcRow[c]) * opacity) / 255u);
                if (a > 0) {
                    dstRow[dx] = BlendPixel(dstRow[dx], rgb, a);
                }
            }
        }
    };

    while (*p != '\0') {
        const uint32_t cp = NextCodepoint(p);
        const BakedGlyph& g = LookupGlyph(cp, sizeIdx);
        if (pen + g.advance > rightLimit) {
            if (pen + ell.advance <= rightLimit) {
                drawOne(ell, pen);
            }
            break;
        }
        drawOne(g, pen);
        pen += g.advance;
    }
}

void DrawFrame(DrawContext& ctx, const AppState& state, uint64_t nowUs) {
    // Layer 0: Background
    ctx.BlitBackdrop();

    // Layer 1: Active Screen Content
    switch (state.screen) {
        case ScreenId::Home:
            RenderHomeScreen(ctx, state);
            break;
        case ScreenId::Browse:
            RenderBrowseScreen(ctx, state);
            break;
        case ScreenId::Detail:
            RenderBrowseScreen(ctx, state);
            RenderDetailModal(ctx, state);
            break;
        case ScreenId::Settings:
            RenderSettingsScreen(ctx, state);
            break;
        case ScreenId::Sources:
            RenderSourcesScreen(ctx, state);
            break;
        case ScreenId::Filters:
            RenderFiltersScreen(ctx, state);
            break;
        case ScreenId::OnlineInfo:
            RenderOnlineInfoScreen(ctx, state);
            break;
        case ScreenId::Queue:
            RenderQueueScreen(ctx, state);
            break;
        case ScreenId::About:
            RenderAboutScreen(ctx, state);
            break;
    }

    // Layer 2: Chrome (Top header, 14-tab bar, Footer controller legend)
    RenderChrome(ctx, state);

    // Layer 3: Overlay (Options / built-in OSK)
    if (state.overlay != OverlayId::None) {
        RenderActiveOverlay(ctx, state);
    }

    // Layer 4: Toast
    if (!state.toast.message.empty() && nowUs < state.toast.expiresAtUs) {
        RenderToast(ctx, state.toast);
    }
}

} // namespace smkd
