// src/platform_ps4.cpp
// C++17 / PS4 sceVideoOut (60fps vsync), scePad, and kernel statfs backend / OpenOrbis / PS4 target
#ifdef __ORBIS__

#include "platform.hpp"
#include "log.hpp"
#include "theme.hpp"

#include <array>
#include <cstring>
#include <fcntl.h>
#include <orbis/Pad.h>
#include <orbis/Sysmodule.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>
#include <unistd.h>

extern "C" int smkdFstatfs(int fd, void* result) __asm__("_fstatfs");

namespace smkd {
namespace {

constexpr uint32_t MaskOf(PadButton b) {
    return static_cast<uint32_t>(b);
}

} // namespace

PlatformDisplay::~PlatformDisplay() {
    Shutdown();
}

bool PlatformDisplay::Init() {
    if (initialized_) {
        return true;
    }

    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_USER_SERVICE);
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_PAD);

    OrbisUserServiceInitializeParams userParams{};
    userParams.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    int uInit = sceUserServiceInitialize(&userParams);
    if (uInit < 0 && static_cast<uint32_t>(uInit) != 0x80960003u) {
        LogMessage(LogLevel::Warn, "sceUserServiceInitialize: 0x%08X", static_cast<unsigned>(uInit));
    }
    if (sceUserServiceGetInitialUser(&userId_) < 0) {
        LogMessage(LogLevel::Error, "sceUserServiceGetInitialUser failed");
        return false;
    }
    if (scePadInit() < 0) {
        LogMessage(LogLevel::Error, "scePadInit failed");
        return false;
    }
    padHandle_ = scePadOpen(userId_, 0, 0, nullptr);
    if (padHandle_ < 0) {
        LogMessage(LogLevel::Error, "scePadOpen failed: 0x%08X", static_cast<unsigned>(padHandle_));
        return false;
    }

    videoHandle_ = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, nullptr);
    if (videoHandle_ < 0) {
        LogMessage(LogLevel::Error, "sceVideoOutOpen failed: 0x%08X", static_cast<unsigned>(videoHandle_));
        Shutdown();
        return false;
    }

    constexpr size_t kAlign = 2u * 1024u * 1024u;
    constexpr size_t kFrameBytes = static_cast<size_t>(theme::kScreenW) * theme::kScreenH * 4u;
    directMemSize_ = (kFrameBytes * 2u + kAlign - 1u) & ~(kAlign - 1u);

    if (sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), directMemSize_, kAlign, 3, &directMemOffset_) < 0 ||
        sceKernelMapDirectMemory(&directMem_, directMemSize_, 0x33, 0, directMemOffset_, kAlign) < 0) {
        LogMessage(LogLevel::Error, "Direct video memory allocation failed");
        Shutdown();
        return false;
    }

    std::memset(directMem_, 0, directMemSize_);
    buffers_[0] = directMem_;
    buffers_[1] = static_cast<uint8_t*>(directMem_) + kFrameBytes;

    OrbisVideoOutBufferAttribute attr{};
    sceVideoOutSetBufferAttribute(&attr, 0x80000000, 1, 0, theme::kScreenW, theme::kScreenH, theme::kScreenW);
    if (sceVideoOutRegisterBuffers(videoHandle_, 0, buffers_, 2, &attr) < 0) {
        LogMessage(LogLevel::Error, "sceVideoOutRegisterBuffers failed");
        Shutdown();
        return false;
    }
    sceVideoOutSetFlipRate(videoHandle_, 0); // 60Hz vsync target
    initialized_ = true;
    LogMessage(LogLevel::Info, "PS4 display + pad initialized (1920x1080 @ 60Hz vsync)");
    return true;
}

void PlatformDisplay::Shutdown() {
    if (padHandle_ >= 0) {
        scePadClose(padHandle_);
        padHandle_ = -1;
    }
    if (videoHandle_ >= 0) {
        sceVideoOutClose(videoHandle_);
        videoHandle_ = -1;
    }
    if (directMem_) {
        sceKernelMunmap(directMem_, directMemSize_);
        directMem_ = nullptr;
    }
    if (directMemSize_ > 0) {
        sceKernelReleaseDirectMemory(directMemOffset_, directMemSize_);
        directMemSize_ = 0;
        directMemOffset_ = 0;
    }
    initialized_ = false;
}

bool PlatformDisplay::PresentPixels(const std::vector<uint32_t>& argbPixels) {
    if (!initialized_ || !buffers_[activeBuffer_] || argbPixels.empty()) {
        return false;
    }
    std::memcpy(buffers_[activeBuffer_], argbPixels.data(), argbPixels.size() * 4u);
    if (sceVideoOutSubmitFlip(videoHandle_, activeBuffer_, ORBIS_VIDEO_OUT_FLIP_VSYNC, flipArg_) < 0) {
        return false;
    }
    const uint64_t deadline = sceKernelGetProcessTime() + 3000000ull;
    OrbisVideoOutFlipStatus status{};
    do {
        if (sceVideoOutGetFlipStatus(videoHandle_, &status) < 0) {
            return false;
        }
        if (status.flipArg == flipArg_) {
            break;
        }
        if (sceKernelGetProcessTime() > deadline) {
            return false;
        }
        sceKernelUsleep(500);
    } while (true);
    activeBuffer_ ^= 1;
    ++flipArg_;
    return true;
}

bool PlatformDisplay::ReadRawPad(RawPadState& out) {
    out = RawPadState{};
    if (!initialized_ || padHandle_ < 0) {
        return false;
    }
    OrbisPadData pad{};
    if (scePadReadState(padHandle_, &pad) < 0 || !pad.connected) {
        return false;
    }
    out.connected = true;
    if (pad.buttons & ORBIS_PAD_BUTTON_UP) out.buttons |= MaskOf(PadButton::Up);
    if (pad.buttons & ORBIS_PAD_BUTTON_DOWN) out.buttons |= MaskOf(PadButton::Down);
    if (pad.buttons & ORBIS_PAD_BUTTON_LEFT) out.buttons |= MaskOf(PadButton::Left);
    if (pad.buttons & ORBIS_PAD_BUTTON_RIGHT) out.buttons |= MaskOf(PadButton::Right);
    if (pad.buttons & ORBIS_PAD_BUTTON_CROSS) out.buttons |= MaskOf(PadButton::Cross);
    if (pad.buttons & ORBIS_PAD_BUTTON_CIRCLE) out.buttons |= MaskOf(PadButton::Circle);
    if (pad.buttons & ORBIS_PAD_BUTTON_SQUARE) out.buttons |= MaskOf(PadButton::Square);
    if (pad.buttons & ORBIS_PAD_BUTTON_TRIANGLE) out.buttons |= MaskOf(PadButton::Triangle);
    if (pad.buttons & ORBIS_PAD_BUTTON_L1) out.buttons |= MaskOf(PadButton::L1);
    if (pad.buttons & ORBIS_PAD_BUTTON_R1) out.buttons |= MaskOf(PadButton::R1);
    if (pad.buttons & ORBIS_PAD_BUTTON_L2) out.buttons |= MaskOf(PadButton::L2);
    if (pad.buttons & ORBIS_PAD_BUTTON_R2) out.buttons |= MaskOf(PadButton::R2);
    if (pad.buttons & ORBIS_PAD_BUTTON_OPTIONS) out.buttons |= MaskOf(PadButton::Options);

    out.leftX = static_cast<int8_t>(static_cast<int>(pad.leftStick.x) - 128);
    out.leftY = static_cast<int8_t>(static_cast<int>(pad.leftStick.y) - 128);
    return true;
}

uint64_t PlatformDisplay::NowMicros() const {
    return sceKernelGetProcessTime();
}

uint64_t PlatformDisplay::FreeSpaceBytes(const std::string& path) {
    const int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        return 0;
    }
    std::array<uint64_t, 512> raw{};
    const int rc = smkdFstatfs(fd, raw.data());
    close(fd);
    if (rc != 0) {
        return 0;
    }
    struct StatPrefix {
        uint32_t version, type;
        uint64_t flags, blockSize, ioSize, blocks, freeBlocks;
        int64_t availableBlocks;
    } info{};
    std::memcpy(&info, raw.data(), sizeof(info));
    if ((info.flags & 1u) != 0 || info.blockSize == 0 || info.availableBlocks <= 0) {
        return 0;
    }
    return static_cast<uint64_t>(info.availableBlocks) * info.blockSize;
}

} // namespace smkd

#endif // __ORBIS__
