// src/platform_host.cpp
// C++17 / Headless host display and input backend / Linux & Host tests / SmackdLibrary target
#ifndef __ORBIS__

#include "platform.hpp"
#include "system.hpp"

namespace smkd {

PlatformDisplay::~PlatformDisplay() {
    Shutdown();
}

bool PlatformDisplay::Init() {
    initialized_ = true;
    return true;
}

void PlatformDisplay::Shutdown() {
    initialized_ = false;
}

bool PlatformDisplay::Present(const Canvas&) {
    return initialized_;
}

std::vector<PadButton> PlatformDisplay::PollInput() {
    std::vector<PadButton> out = simulatedQueue_;
    simulatedQueue_.clear();
    return out;
}

uint64_t PlatformDisplay::FreeSpaceBytes(const std::string& path) {
    return GetFreeSpaceBytes(path);
}

void PlatformDisplay::PushSimulatedButtons(const std::vector<PadButton>& buttons) {
    simulatedQueue_.insert(simulatedQueue_.end(), buttons.begin(), buttons.end());
}

} // namespace smkd

#endif // !__ORBIS__
