// src/platform.hpp
// C++17 / Display, controller input, and storage abstraction / PS4 + Host / SmackdLibrary target
#pragma once

#include "canvas.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace smkd {

enum class PadButton : uint32_t {
    None = 0,
    Up = 1u << 0,
    Down = 1u << 1,
    Left = 1u << 2,
    Right = 1u << 3,
    Cross = 1u << 4,
    Circle = 1u << 5,
    Square = 1u << 6,
    Triangle = 1u << 7,
    L1 = 1u << 8,
    R1 = 1u << 9,
    L2 = 1u << 10,
    R2 = 1u << 11,
    Options = 1u << 12
};

class PlatformDisplay {
public:
    PlatformDisplay() = default;
    ~PlatformDisplay();

    PlatformDisplay(const PlatformDisplay&) = delete;
    PlatformDisplay& operator=(const PlatformDisplay&) = delete;

    bool Init();
    void Shutdown();
    bool Present(const Canvas& canvas);
    std::vector<PadButton> PollInput();

    uint64_t FreeSpaceBytes(const std::string& path);

#ifndef __ORBIS__
    void PushSimulatedButtons(const std::vector<PadButton>& buttons);
#endif

private:
    bool initialized_ = false;
#ifdef __ORBIS__
    int videoHandle_ = -1;
    int padHandle_ = -1;
    int userId_ = -1;
    void* directMem_ = nullptr;
    size_t directMemSize_ = 0;
    off_t directMemOffset_ = 0;
    void* buffers_[2]{nullptr, nullptr};
    int activeBuffer_ = 0;
    int64_t flipArg_ = 0;
    uint32_t prevButtons_ = 0;
    uint32_t repeatingDir_ = 0;
    uint64_t nextRepeatUs_ = 0;
#else
    std::vector<PadButton> simulatedQueue_;
#endif
};

} // namespace smkd
