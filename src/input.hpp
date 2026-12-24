// src/input.hpp
// C++17 / DualShock 4 deadzone, stick repeat, and navigation focus model / PS4 + Host / SmackdLibrary target
#pragma once

#include "platform.hpp"
#include "state.hpp"
#include <cstdint>
#include <vector>

namespace smkd {

class InputController {
public:
    static constexpr int kStickDeadzone = 48;         // out of [-128..127]
    static constexpr uint64_t kInitialDelayUs = 350000ull;
    static constexpr uint64_t kRepeatIntervalUs = 90000ull;

    std::vector<PadButton> ProcessRaw(const RawPadState& raw, uint64_t nowUs);
    void Reset();

    // Applies navigation / focus movement / tab switching / back stack rules.
    // Returns false if the user requested application exit from Home.
    bool DispatchButton(AppState& state, PadButton button, uint64_t nowUs);

private:
    uint32_t prevButtons_ = 0;
    uint32_t repeatingDir_ = 0;
    uint64_t nextRepeatUs_ = 0;
};

int WrapIndex(int idx, int delta, int count);

} // namespace smkd
