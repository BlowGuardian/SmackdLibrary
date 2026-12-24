// src/platform_ps4.cpp
// C++17 / PS4 sceVideoOut, scePad, and kernel statfs backend / OpenOrbis / PS4 target
#ifdef __ORBIS__

#include "platform.hpp"
#include "log.hpp"

#include <array>
#include <cstdlib>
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

uint32_t ReadPadMask(const OrbisPadData& pad) {
    uint32_t mask = 0;
    if (pad.buttons & ORBIS_PAD_BUTTON_UP) mask |= MaskOf(PadButton::Up);
    if (pad.buttons & ORBIS_PAD_BUTTON_DOWN) mask |= MaskOf(PadButton::Down);
    if (pad.buttons & ORBIS_PAD_BUTTON_LEFT) mask |= MaskOf(PadButton::Left);
    if (pad.buttons & ORBIS_PAD_BUTTON_RIGHT) mask |= MaskOf(PadButton::Right);
    if (pad.buttons & ORBIS_PAD_BUTTON_CROSS) mask |= MaskOf(PadButton::Cross);
    if (pad.buttons & ORBIS_PAD_BUTTON_CIRCLE) mask |= MaskOf(PadButton::Circle);
    if (pad.buttons & ORBIS_PAD_BUTTON_SQUARE) mask |= MaskOf(PadButton::Square);
    if (pad.buttons & ORBIS_PAD_BUTTON_TRIANGLE) mask |= MaskOf(PadButton::Triangle);
    if (pad.buttons & ORBIS_PAD_BUTTON_L1) mask |= MaskOf(PadButton::L1);
    if (pad.buttons & ORBIS_PAD_BUTTON_R1) mask |= MaskOf(PadButton::R1);
    if (pad.buttons & ORBIS_PAD_BUTTON_L2) mask |= MaskOf(PadButton::L2);
    if (pad.buttons & ORBIS_PAD_BUTTON_R2) mask |= MaskOf(PadButton::R2);
    if (pad.buttons & ORBIS_PAD_BUTTON_OPTIONS) mask |= MaskOf(PadButton::Options);

    // Left stick digital fallback (0x80 center, 0..255 range)
    const int lx = static_cast<int>(pad.leftStick.x) - 128;
    const int ly = static_cast<int>(pad.leftStick.y) - 128;
    constexpr int kDeadzone = 48;
    if (std::abs(lx) > kDeadzone || std::abs(ly) > kDeadzone) {
        if (std::abs(lx) > std::abs(ly)) {
            mask |= (lx < 0) ? MaskOf(PadButton::Left) : MaskOf(PadButton::Right);
        } else {
            mask |= (ly < 0) ? MaskOf(PadButton::Up) : MaskOf(PadButton::Down);
        }
    }
    return mask;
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
    constexpr size_t kFrameBytes = static_cast<size_t>(Canvas::Width) * Canvas::Height * 4u;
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
    sceVideoOutSetBufferAttribute(&attr, 0x80000000, 1, 0, Canvas::Width, Canvas::Height, Canvas::Width);
    if (sceVideoOutRegisterBuffers(videoHandle_, 0, buffers_, 2, &attr) < 0) {
        LogMessage(LogLevel::Error, "sceVideoOutRegisterBuffers failed");
        Shutdown();
        return false;
    }
    sceVideoOutSetFlipRate(videoHandle_, 1);
    initialized_ = true;
    LogMessage(LogLevel::Info, "PS4 display + pad initialized (1920x1080)");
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

bool PlatformDisplay::Present(const Canvas& canvas) {
    if (!initialized_ || !buffers_[activeBuffer_]) {
        return false;
    }
    std::memcpy(buffers_[activeBuffer_], canvas.Pixels().data(), canvas.Pixels().size() * 4u);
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
        sceKernelUsleep(1000);
    } while (true);
    activeBuffer_ ^= 1;
    ++flipArg_;
    return true;
}

std::vector<PadButton> PlatformDisplay::PollInput() {
    std::vector<PadButton> out;
    if (!initialized_ || padHandle_ < 0) {
        return out;
    }
    OrbisPadData data{};
    if (scePadReadState(padHandle_, &data) < 0 || !data.connected) {
        prevButtons_ = 0;
        repeatingDir_ = 0;
        return out;
    }
    const uint32_t held = ReadPadMask(data);
    uint32_t pressed = held & ~prevButtons_;

    const uint32_t dirMask = MaskOf(PadButton::Up) | MaskOf(PadButton::Down) | MaskOf(PadButton::Left) | MaskOf(PadButton::Right);
    const uint32_t heldDirs = held & dirMask;
    const uint64_t now = sceKernelGetProcessTime();
    if (heldDirs != repeatingDir_) {
        repeatingDir_ = heldDirs;
        nextRepeatUs_ = now + 350000ull;
    } else if (heldDirs != 0 && now >= nextRepeatUs_) {
        pressed |= heldDirs;
        nextRepeatUs_ = now + 90000ull;
    }
    prevButtons_ = held;

    for (PadButton b : {PadButton::Circle, PadButton::Options, PadButton::Cross, PadButton::Square,
                        PadButton::Triangle, PadButton::Up, PadButton::Down, PadButton::Left,
                        PadButton::Right, PadButton::L1, PadButton::R1, PadButton::L2, PadButton::R2}) {
        if (pressed & MaskOf(b)) {
            out.push_back(b);
        }
    }
    return out;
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
