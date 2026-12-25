#pragma once
// OptiMenu visual style: animated gradient header, two-tone wordmark, accents.
namespace opti::style {
    extern bool g_animate;
    extern int  g_theme;              // index into the palette, see style.cpp
    constexpr int THEME_COUNT = 6;
    const char* theme_name(int i);
    void update();                    // pushes accent colours, call before drawing
    void draw_header();               // gradient + shimmer behind the title
    void draw_wordmark();
    void draw_frame(int rows);
    void draw_row_glow(float y);      // bright edge on the selected row
}
