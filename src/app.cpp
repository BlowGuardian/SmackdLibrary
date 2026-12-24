// src/app.cpp
// C++17 / Application lifecycle, 60fps UI loop, and frame timing / PS4 + Host / SmackdLibrary target
#include "app.hpp"
#include "canvas.hpp"
#include "draw.hpp"
#include "ime.hpp"
#include "input.hpp"
#include "log.hpp"
#include "platform.hpp"
#include "state.hpp"
#include "theme.hpp"

#ifdef __ORBIS__
#include <orbis/SystemService.h>
#include <orbis/libkernel.h>
#endif

namespace smkd {
namespace {

bool IsFocusAnimEnabled(const AppState& state) {
    for (const auto& r : state.settingsRows) {
        if (r.kind == SettingRowKind::Toggle && std::string(r.label) == "Animate Focus Ring") {
            return r.boolVal;
        }
    }
    return true;
}

void PollNativeIme(AppState& state, uint64_t nowUs) {
    if (state.overlay != OverlayId::Keyboard || !state.oskNativeActive) {
        return;
    }
    std::string result;
    const ImePollStatus status = ImeDialogPoll(result);
    if (status == ImePollStatus::Running) {
        return;
    }
    if (status == ImePollStatus::Confirmed &&
        state.oskTargetSettingRow >= 0 &&
        state.oskTargetSettingRow < static_cast<int>(state.settingsRows.size())) {
        SettingRow& row = state.settingsRows[static_cast<size_t>(state.oskTargetSettingRow)];
        row.textVal = result;
        state.settingsFocus = state.oskTargetSettingRow;
        ShowToast(state, std::string("Updated ") + row.label, theme::kStatusOk, nowUs);
    } else if (state.oskTargetSettingRow >= 0 &&
               state.oskTargetSettingRow < static_cast<int>(state.settingsRows.size())) {
        state.settingsFocus = state.oskTargetSettingRow;
        ShowToast(state, "Edit cancelled", theme::kTextSecondary, nowUs);
    }
    state.oskTargetSettingRow = -1;
    state.oskNativeActive = false;
    state.overlay = OverlayId::None;
    state.dirty = true;
}

} // namespace

int RunApplication(const SystemAssets& assets) {
    PlatformDisplay display;
    if (!display.Init()) {
        LogMessage(LogLevel::Error, "Display initialization failed");
        return 1;
    }

    DrawContext draw;
    if (!draw.InitFontAtlas(assets.fontData)) {
        LogMessage(LogLevel::Error, "Font atlas initialization failed");
        display.Shutdown();
        return 1;
    }

    ImageBuffer splashImg;
    const bool hasSplash = !assets.splashPng.empty() &&
                           DecodePngOrJpg(assets.splashPng.data(), assets.splashPng.size(), splashImg);
    ImageBuffer placeholderCover;
    const bool hasCover = !assets.placeholderCoverPng.empty() &&
                          DecodePngOrJpg(assets.placeholderCoverPng.data(), assets.placeholderCoverPng.size(), placeholderCover);
    draw.InitBackdrop(hasSplash ? &splashImg : nullptr, hasCover ? &placeholderCover : nullptr);

    AppState state;
    InitAppState(state, GetFirmwareString(), display.FreeSpaceBytes("/user"));

    InputController input;

#ifdef __ORBIS__
    sceSystemServiceHideSplashScreen();
#endif

    bool running = true;
    while (running) {
        const uint64_t frameStartUs = display.NowMicros();

        PollNativeIme(state, frameStartUs);

        RawPadState raw{};
        display.ReadRawPad(raw);
        const auto buttons = input.ProcessRaw(raw, frameStartUs);
        for (PadButton b : buttons) {
            if (!input.DispatchButton(state, b, frameStartUs)) {
                running = false;
                break;
            }
        }
        if (!running) {
            break;
        }

        if (IsFocusAnimEnabled(state)) {
            state.focusAnimPhase += 0.12f;
            if (state.focusAnimPhase > 6.2831853f) {
                state.focusAnimPhase -= 6.2831853f;
            }
        }

        DrawFrame(draw, state, frameStartUs);
        display.PresentPixels(draw.Pixels());

        const uint64_t frameElapsedUs = display.NowMicros() - frameStartUs;
        state.lastFrameUs = frameElapsedUs;
        if (frameElapsedUs > state.maxFrameUs) {
            state.maxFrameUs = frameElapsedUs;
        }
        ++state.frameCounter;

#ifndef __ORBIS__
        // Headless host builds exit immediately after one loop unless driven by tests.
        running = false;
#endif
    }

    LogMessage(LogLevel::Info, "Exiting cleanly (frames=%llu, lastFrameUs=%llu, maxFrameUs=%llu)",
               static_cast<unsigned long long>(state.frameCounter),
               static_cast<unsigned long long>(state.lastFrameUs),
               static_cast<unsigned long long>(state.maxFrameUs));
    display.Shutdown();
    return 0;
}

} // namespace smkd
