// src/platform.hpp
// C++17 / Raw display, controller read, timing, and storage abstraction / PS4 + Host / SmackdLibrary target
#pragma once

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

struct RawPadState {
    bool connected = false;
    uint32_t buttons = 0;
    int8_t leftX = 0;  // signed [-128..127], 0 = center
    int8_t leftY = 0;  // signed [-128..127], 0 = center
};

class PlatformDisplay {
public:
    PlatformDisplay() = default;
    ~PlatformDisplay();

    PlatformDisplay(const PlatformDisplay&) = delete;
    PlatformDisplay& operator=(const PlatformDisplay&) = delete;

    bool Init();
    void Shutdown();
    void SetSafeAreaPercent(int pct);
    bool PresentPixels(const std::vector<uint32_t>& argbPixels);
    bool ReadRawPad(RawPadState& out);
    uint64_t NowMicros() const;
    uint64_t FreeSpaceBytes(const std::string& path);

#ifndef __ORBIS__
    void SetSimulatedRawPad(const RawPadState& raw);
    void PushSimulatedButtons(const std::vector<PadButton>& buttons);
#endif

private:
    bool initialized_ = false;
    int safeAreaPercent_ = 94;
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
    int outW_ = 1920;
    int outH_ = 1080;
    int outPitch_ = 1920;
    int cachedPct_ = 0;
    std::vector<int> xMap_;
#else
    RawPadState simulatedRaw_{};
    std::vector<PadButton> simulatedButtonQueue_;
#endif
};

} // namespace smkd
