// src/theme.hpp
// C++17 / UI color palette and 1920x1080 layout metrics / PS4 + Host / SmackdLibrary target
#pragma once

#include <cstdint>

namespace smkd::theme {

// Near-black base, single hot accent (#Get Smackd), muted greys for secondary text.
constexpr uint32_t kBgBase        = 0x090C14u;
constexpr uint32_t kBgSurface     = 0x101524u;
constexpr uint32_t kBgSurfaceAlt  = 0x161D30u;
constexpr uint32_t kBgCard        = 0x141A2Bu;
constexpr uint32_t kBgOverlay     = 0x06080Eu;
constexpr uint32_t kBorderSubtle  = 0x242D45u;

constexpr uint32_t kAccent        = 0xFF2E63u; // #Get Smackd hot accent
constexpr uint32_t kAccentSoft    = 0xFF5E84u;

constexpr uint32_t kTextPrimary   = 0xF4F7FFu;
constexpr uint32_t kTextSecondary = 0x8F9BB3u;
constexpr uint32_t kTextMuted     = 0x5A6680u;

constexpr uint32_t kStatusOk      = 0x3BD189u;
constexpr uint32_t kStatusWarn    = 0xF5A623u;
constexpr uint32_t kStatusError   = 0xFF4D6Du;

// Layout constants (1920x1080)
constexpr int kScreenW       = 1920;
constexpr int kScreenH       = 1080;
constexpr int kHeaderH       = 78;
constexpr int kTabBarY       = 84;
constexpr int kTabBarH       = 56;
constexpr int kContentY      = 156;
constexpr int kFooterY       = 1012;
constexpr int kFooterH       = 68;
constexpr int kFocusRingPx   = 3;

// Browse grid + right detail panel
constexpr int kGridX         = 48;
constexpr int kGridY         = 168;
constexpr int kGridCols      = 6;
constexpr int kGridVisibleRows = 3;
constexpr int kCellW         = 200;
constexpr int kCellH         = 258;
constexpr int kCellGapX      = 16;
constexpr int kCellGapY      = 16;

constexpr int kDetailX       = 1364;
constexpr int kDetailY       = 168;
constexpr int kDetailW       = 508;
constexpr int kDetailH       = 820;

} // namespace smkd::theme
