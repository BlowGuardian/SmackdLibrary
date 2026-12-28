// src/canvas.hpp
// C++17 / 1920x1080 ARGB software canvas and FreeType renderer / PS4 + Host / SmackdLibrary target
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef __ORBIS__
#include <proto-include.h>
#else
#include <ft2build.h>
#include FT_FREETYPE_H
#endif

namespace smkd {

struct ImageBuffer {
    int width = 0;
    int height = 0;
    std::vector<uint32_t> pixels; // ARGB8888
};

class Canvas {
public:
    static constexpr int Width = 1920;
    static constexpr int Height = 1080;

    Canvas();
    ~Canvas();

    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    bool InitFont(const std::string& fontBytes);
    void Clear(uint32_t color);
    void FillRect(int x, int y, int w, int h, uint32_t color, uint8_t alpha = 255);
    void FillRoundedRect(int x, int y, int w, int h, int radius, uint32_t color, uint8_t alpha = 255);
    void StrokeRoundedRect(int x, int y, int w, int h, int radius, int thickness, uint32_t color, uint8_t alpha = 255);
    // Smooth horizontal gradients (linear colorA -> colorB, or animated colorA -> colorB -> colorA flow).
    void FillRectGradH(int x, int y, int w, int h, uint32_t colorA, uint32_t colorB, uint8_t alpha = 255);
    void FillRectFlowH(int x, int y, int w, int h, uint32_t colorA, uint32_t colorB, float phase, uint8_t alpha = 255);
    void FillRoundedRectGradH(int x, int y, int w, int h, int radius, uint32_t colorA, uint32_t colorB, uint8_t alpha = 255);
    void FillRoundedRectFlowH(int x, int y, int w, int h, int radius, uint32_t colorA, uint32_t colorB, float phase, uint8_t alpha = 255);
    void BlitImage(const ImageBuffer& img, int dstX, int dstY, int dstW, int dstH);

    int MeasureText(const std::string& text, int pxSize);
    void DrawText(const std::string& text, int x, int baselineY, int pxSize, uint32_t color, int maxWidth = Width, uint8_t opacity = 255);

    const std::vector<uint32_t>& Pixels() const { return pixels_; }
    std::vector<uint32_t>& MutablePixels() { return pixels_; }

private:
    struct Glyph {
        int width = 0;
        int height = 0;
        int left = 0;
        int top = 0;
        int advance = 0;
        std::vector<uint8_t> alpha;
    };

    const Glyph& GetGlyph(uint32_t codepoint, int pxSize);
    void FillGradRect(int x, int y, int w, int h, int radius, uint32_t colorA, uint32_t colorB, bool flow, float phase, uint8_t alpha);

    std::vector<uint32_t> pixels_;
    std::string fontStorage_;
    FT_Library ftLib_ = nullptr;
    FT_Face ftFace_ = nullptr;
    std::unordered_map<uint64_t, Glyph> glyphCache_;
};

bool DecodePngOrJpg(const void* data, size_t size, ImageBuffer& out);

} // namespace smkd
