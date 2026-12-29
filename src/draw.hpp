// src/draw.hpp
// C++17 / Pre-baked glyph atlas, layered 1920x1080 renderer, and zero-alloc frame pass / PS4 + Host / SmackdLibrary target
#pragma once

#include "canvas.hpp"
#include "state.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace smkd {

class DrawContext {
public:
    static constexpr int kWidth = 1920;
    static constexpr int kHeight = 1080;

    enum FontSizeIdx : int {
        Size16 = 0,
        Size18,
        Size22,
        Size26,
        Size32,
        Size48,
        Size72,
        SizeCount
    };

    DrawContext();
    ~DrawContext();

    DrawContext(const DrawContext&) = delete;
    DrawContext& operator=(const DrawContext&) = delete;

    bool InitFontAtlas(const std::string& fontBytes);
    void InitBackdrop(const ImageBuffer* splashOrPic, const ImageBuffer* placeholderCover);

    void BlitBackdrop();
    void FillRect(int x, int y, int w, int h, uint32_t rgb, uint8_t alpha = 255);
    void FillRoundedRect(int x, int y, int w, int h, int radius, uint32_t rgb, uint8_t alpha = 255);
    void StrokeRoundedRect(int x, int y, int w, int h, int radius, int thickness, uint32_t rgb, uint8_t alpha = 255);
    void DrawFocusRing(int x, int y, int w, int h, int radius, float animPhase);
    void BlitImageBuffer(const ImageBuffer& img, int x, int y, int w, int h);
    void BlitPlaceholderCover(int x, int y, int w, int h);

    int MeasureText(const char* text, FontSizeIdx sizeIdx) const;
    void DrawText(const char* text, int x, int baselineY, FontSizeIdx sizeIdx, uint32_t rgb,
                  int maxWidth = kWidth, uint8_t opacity = 255);

    const std::vector<uint32_t>& Pixels() const { return pixels_; }
    bool HasAtlas() const { return atlasReady_; }

private:
    struct BakedGlyph {
        uint16_t width = 0;
        uint16_t height = 0;
        int16_t left = 0;
        int16_t top = 0;
        int16_t advance = 0;
        uint32_t atlasOffset = 0;
    };

    static constexpr int kFirstAscii = 0x20;
    static constexpr int kLastAscii = 0x7E;
    static constexpr int kAsciiCount = (kLastAscii - kFirstAscii + 1);
    static constexpr int kEllipsisSlot = kAsciiCount;
    static constexpr int kGlyphSlots = kAsciiCount + 1;

    const BakedGlyph& LookupGlyph(uint32_t codepoint, FontSizeIdx sizeIdx) const;

    std::vector<uint32_t> pixels_;
    std::vector<uint32_t> backdrop_;
    ImageBuffer placeholderCover_;
    std::vector<BakedGlyph> glyphs_;
    std::vector<uint8_t> atlasAlpha_;
    bool atlasReady_ = false;
};

// Executes the single z-ordered draw pass: Background -> Content -> Chrome -> Overlay -> Toast.
void DrawFrame(DrawContext& ctx, const AppState& state, uint64_t nowUs);

} // namespace smkd
