// src/ui/screens.hpp
// C++17 / Screen renderers and per-screen input handlers / PS4 + Host / SmackdLibrary target
#pragma once

#include "draw.hpp"
#include "platform.hpp"
#include "state.hpp"
#include <cstdint>

namespace smkd {

void RenderChrome(DrawContext& ctx, const AppState& state);

void RenderHomeScreen(DrawContext& ctx, const AppState& state);
bool HandleHomeInput(AppState& state, PadButton button, uint64_t nowUs);

void RenderBrowseScreen(DrawContext& ctx, const AppState& state);
bool HandleBrowseInput(AppState& state, PadButton button, uint64_t nowUs);

void RenderModsTab(DrawContext& ctx, const AppState& state);
bool HandleModsInput(AppState& state, PadButton button, uint64_t nowUs);

void RenderCheatsTab(DrawContext& ctx, const AppState& state);
bool HandleCheatsInput(AppState& state, PadButton button, uint64_t nowUs);

void RenderInstalledTab(DrawContext& ctx, const AppState& state);
bool HandleInstalledInput(AppState& state, PadButton button, uint64_t nowUs);

void RenderDetailModal(DrawContext& ctx, const AppState& state);
bool HandleDetailInput(AppState& state, PadButton button, uint64_t nowUs);

void RenderSettingsScreen(DrawContext& ctx, const AppState& state);
bool HandleSettingsInput(AppState& state, PadButton button, uint64_t nowUs);

void RenderSourcesScreen(DrawContext& ctx, const AppState& state);
bool HandleSourcesInput(AppState& state, PadButton button, uint64_t nowUs);

void RenderFiltersScreen(DrawContext& ctx, const AppState& state);
bool HandleFiltersInput(AppState& state, PadButton button, uint64_t nowUs);

void RenderOnlineInfoScreen(DrawContext& ctx, const AppState& state);
bool HandleOnlineInfoInput(AppState& state, PadButton button, uint64_t nowUs);

void RenderQueueScreen(DrawContext& ctx, const AppState& state);
bool HandleQueueInput(AppState& state, PadButton button, uint64_t nowUs);

void RenderAboutScreen(DrawContext& ctx, const AppState& state);
bool HandleAboutInput(AppState& state, PadButton button, uint64_t nowUs);

void RenderActiveOverlay(DrawContext& ctx, const AppState& state);
bool HandleOverlayInput(AppState& state, PadButton button, uint64_t nowUs);
void RenderToast(DrawContext& ctx, const ToastState& toast);

} // namespace smkd
