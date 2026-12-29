// src/platform_host.cpp
// C++17 / Headless host display, simulated pad, and steady clock / Linux & Host tests / SmackdLibrary target
#ifndef __ORBIS__

#include "platform.hpp"
#include "system.hpp"

#include <chrono>

namespace smkd {

PlatformDisplay::~PlatformDisplay() {
    Shutdown();
}

bool PlatformDisplay::Init() {
    initialized_ = true;
    simulatedRaw_.connected = true;
    return true;
}

void PlatformDisplay::Shutdown() {
    initialized_ = false;
}

void PlatformDisplay::SetSafeAreaPercent(int pct) {
    safeAreaPercent_ = pct;
}

bool PlatformDisplay::PresentPixels(const std::vector<uint32_t>& argbPixels) {
    return initialized_ && !argbPixels.empty();
}

bool PlatformDisplay::ReadRawPad(RawPadState& out) {
    if (!initialized_) {
        out = RawPadState{};
        return false;
    }
    if (!simulatedButtonQueue_.empty()) {
        out = RawPadState{};
        out.connected = true;
        out.buttons = static_cast<uint32_t>(simulatedButtonQueue_.front());
        simulatedButtonQueue_.erase(simulatedButtonQueue_.begin());
        return true;
    }
    out = simulatedRaw_;
    return out.connected;
}

uint64_t PlatformDisplay::NowMicros() const {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
}

uint64_t PlatformDisplay::FreeSpaceBytes(const std::string& path) {
    return GetFreeSpaceBytes(path);
}

void PlatformDisplay::SetSimulatedRawPad(const RawPadState& raw) {
    simulatedRaw_ = raw;
}

void PlatformDisplay::PushSimulatedButtons(const std::vector<PadButton>& buttons) {
    simulatedButtonQueue_.insert(simulatedButtonQueue_.end(), buttons.begin(), buttons.end());
}

} // namespace smkd

#endif // !__ORBIS__
