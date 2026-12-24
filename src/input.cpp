// src/input.cpp
// C++17 / DualShock 4 deadzone, stick repeat, and navigation focus model / PS4 + Host / SmackdLibrary target
#include "input.hpp"
#include "theme.hpp"
#include "ui/screens.hpp"

#include <cstdlib>

namespace smkd {
namespace {

constexpr uint32_t MaskOf(PadButton b) {
    return static_cast<uint32_t>(b);
}

uint32_t StickToDirMask(int8_t lx, int8_t ly) {
    const int ax = std::abs(static_cast<int>(lx));
    const int ay = std::abs(static_cast<int>(ly));
    if (ax <= InputController::kStickDeadzone && ay <= InputController::kStickDeadzone) {
        return 0;
    }
    if (ax > ay) {
        return lx < 0 ? MaskOf(PadButton::Left) : MaskOf(PadButton::Right);
    }
    return ly < 0 ? MaskOf(PadButton::Up) : MaskOf(PadButton::Down);
}

} // namespace

int WrapIndex(int idx, int delta, int count) {
    if (count <= 0) {
        return 0;
    }
    return ((idx + delta) % count + count) % count;
}

void InputController::Reset() {
    prevButtons_ = 0;
    repeatingDir_ = 0;
    nextRepeatUs_ = 0;
}

std::vector<PadButton> InputController::ProcessRaw(const RawPadState& raw, uint64_t nowUs) {
    std::vector<PadButton> out;
    if (!raw.connected) {
        Reset();
        return out;
    }

    const uint32_t dirMask = MaskOf(PadButton::Up) | MaskOf(PadButton::Down) |
                             MaskOf(PadButton::Left) | MaskOf(PadButton::Right);
    uint32_t dpad = raw.buttons & dirMask;
    uint32_t nav = dpad ? dpad : StickToDirMask(raw.leftX, raw.leftY);
    if ((nav & (MaskOf(PadButton::Up) | MaskOf(PadButton::Down))) ==
        (MaskOf(PadButton::Up) | MaskOf(PadButton::Down))) {
        nav &= ~(MaskOf(PadButton::Up) | MaskOf(PadButton::Down));
    }
    if ((nav & (MaskOf(PadButton::Left) | MaskOf(PadButton::Right))) ==
        (MaskOf(PadButton::Left) | MaskOf(PadButton::Right))) {
        nav &= ~(MaskOf(PadButton::Left) | MaskOf(PadButton::Right));
    }

    const uint32_t held = (raw.buttons & ~dirMask) | nav;
    uint32_t pressed = held & ~prevButtons_;

    const uint32_t heldDirs = held & dirMask;
    if (heldDirs != repeatingDir_) {
        repeatingDir_ = heldDirs;
        nextRepeatUs_ = nowUs + kInitialDelayUs;
    } else if (heldDirs != 0 && nowUs >= nextRepeatUs_) {
        pressed |= heldDirs;
        nextRepeatUs_ = nowUs + kRepeatIntervalUs;
    }
    prevButtons_ = held;

    for (PadButton b : {PadButton::Circle, PadButton::Triangle, PadButton::Cross, PadButton::Square,
                        PadButton::Options, PadButton::L1, PadButton::R1, PadButton::L2, PadButton::R2,
                        PadButton::Up, PadButton::Down, PadButton::Left, PadButton::Right}) {
        if (pressed & MaskOf(b)) {
            out.push_back(b);
        }
    }
    return out;
}

bool InputController::DispatchButton(AppState& state, PadButton button, uint64_t nowUs) {
    if (state.overlay != OverlayId::None) {
        return HandleOverlayInput(state, button, nowUs);
    }

    if (button == PadButton::Triangle) {
        state.overlay = OverlayId::Options;
        state.optionsFocus = 0;
        state.dirty = true;
        return true;
    }

    if (button == PadButton::Circle) {
        if (!PopScreen(state)) {
            if (state.screen != ScreenId::Home) {
                state.screen = ScreenId::Home;
                state.dirty = true;
                return true;
            }
            return false;
        }
        return true;
    }

    if (state.screen == ScreenId::Browse || state.screen == ScreenId::Settings || state.screen == ScreenId::Home) {
        const int tabCount = static_cast<int>(TabId::Count);
        const int cur = static_cast<int>(state.activeTab);
        if (button == PadButton::L1) {
            SwitchTab(state, static_cast<TabId>(WrapIndex(cur, -1, tabCount)));
            return true;
        }
        if (button == PadButton::R1) {
            SwitchTab(state, static_cast<TabId>(WrapIndex(cur, +1, tabCount)));
            return true;
        }
        if (button == PadButton::L2) {
            SwitchTab(state, static_cast<TabId>(WrapIndex(cur, -5, tabCount)));
            return true;
        }
        if (button == PadButton::R2) {
            SwitchTab(state, static_cast<TabId>(WrapIndex(cur, +5, tabCount)));
            return true;
        }
    }

    switch (state.screen) {
        case ScreenId::Home:
            return HandleHomeInput(state, button, nowUs);
        case ScreenId::Browse:
            return HandleBrowseInput(state, button, nowUs);
        case ScreenId::Detail:
            return HandleDetailInput(state, button, nowUs);
        case ScreenId::Settings:
            return HandleSettingsInput(state, button, nowUs);
        case ScreenId::Sources:
            return HandleSourcesInput(state, button, nowUs);
        case ScreenId::Filters:
            return HandleFiltersInput(state, button, nowUs);
        case ScreenId::OnlineInfo:
            return HandleOnlineInfoInput(state, button, nowUs);
        case ScreenId::Queue:
            return HandleQueueInput(state, button, nowUs);
        case ScreenId::About:
            return HandleAboutInput(state, button, nowUs);
    }
    return true;
}

} // namespace smkd
