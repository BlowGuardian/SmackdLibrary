// src/main.cpp
// C++17 / Application entry point and splash loop / PS4 + Host / SmackdLibrary target
#include "canvas.hpp"
#include "log.hpp"
#include "platform.hpp"
#include "system.hpp"

#include <csignal>
#include <cstdio>
#include <string>

#ifdef __ORBIS__
#include <orbis/SystemService.h>
#include <orbis/libkernel.h>
#endif

namespace {

constexpr const char* kAppVersion = "01.00";
constexpr const char* kDataDir = "/data/SmackdLibrary";
constexpr const char* kUserDataDir = "/user/data/SmackdLibrary";

std::string FormatBytesCompact(uint64_t bytes) {
    char buf[64];
    const double gb = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
    if (gb >= 1.0) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", gb);
    } else {
        const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
        std::snprintf(buf, sizeof(buf), "%.1f MB", mb);
    }
    return buf;
}

void DrawSplashScreen(smkd::Canvas& canvas, const smkd::ImageBuffer* splashImg,
                      const std::string& fw, uint64_t freeUserBytes) {
    canvas.Clear(0x090C14u);
    if (splashImg && !splashImg->pixels.empty()) {
        canvas.BlitImage(*splashImg, 0, 0, smkd::Canvas::Width, smkd::Canvas::Height);
    }

    canvas.FillRoundedRect(460, 740, 1000, 210, 18, 0x111626u, 225);
    canvas.StrokeRoundedRect(460, 740, 1000, 210, 18, 2, 0xFF2E63u, 255);

    char infoLine[256];
    std::snprintf(infoLine, sizeof(infoLine),
                  "SmackdLibrary v%s (#Get Smackd)  |  FW %s  |  /user Free: %s",
                  kAppVersion, fw.c_str(), FormatBytesCompact(freeUserBytes).c_str());
    canvas.DrawText(infoLine, 500, 810, 26, 0xF4F7FFu, 920);
    canvas.DrawText("Milestone 1 Ready: Sandbox, Display, FreeType & Branding Initialized",
                    500, 860, 22, 0xFF5E84u, 920);
    canvas.DrawText("Press Circle (O) to exit cleanly", 500, 912, 22, 0x9CB0D4u, 920);
}

} // namespace

int main() {
    std::signal(SIGPIPE, SIG_IGN);
    smkd::LogInit();
    smkd::LogMessage(smkd::LogLevel::Info, "SmackdLibrary v%s starting (#Get Smackd)", kAppVersion);

    smkd::SystemAssets assets;
    smkd::PreloadAppAssets("/app0", assets);

    if (!smkd::EscapeSandbox()) {
        smkd::LogMessage(smkd::LogLevel::Warn, "Running without sandbox escape");
    }

    smkd::EnsureDirectoryTree(std::string(kDataDir) + "/cache");
    smkd::EnsureDirectoryTree(std::string(kDataDir) + "/covers");
    smkd::EnsureDirectoryTree(std::string(kUserDataDir) + "/downloads");
    smkd::LogEnableFile(std::string(kDataDir) + "/smackd.log");

    if (!assets.caBundlePem.empty()) {
        const std::string caPath = std::string(kDataDir) + "/cacert.pem";
        if (!smkd::WriteWholeFile(caPath, assets.caBundlePem)) {
            smkd::LogMessage(smkd::LogLevel::Warn, "Failed to stage CA bundle at %s", caPath.c_str());
        }
    }

    smkd::PlatformDisplay display;
    if (!display.Init()) {
        smkd::LogMessage(smkd::LogLevel::Error, "Display initialization failed");
        smkd::ExitApplication(1);
    }

    smkd::Canvas canvas;
    if (!canvas.InitFont(assets.fontData)) {
        smkd::LogMessage(smkd::LogLevel::Warn, "Font initialization failed; text disabled");
    }

    smkd::ImageBuffer splashImg;
    bool hasSplash = !assets.splashPng.empty() &&
                     smkd::DecodePngOrJpg(assets.splashPng.data(), assets.splashPng.size(), splashImg);

    const std::string fw = smkd::GetFirmwareString();
    const uint64_t freeUser = display.FreeSpaceBytes("/user");

#ifdef __ORBIS__
    sceSystemServiceHideSplashScreen();
#endif

    DrawSplashScreen(canvas, hasSplash ? &splashImg : nullptr, fw, freeUser);
    display.Present(canvas);

    bool running = true;
    while (running) {
        const auto buttons = display.PollInput();
        for (smkd::PadButton b : buttons) {
            if (b == smkd::PadButton::Circle) {
                running = false;
                break;
            }
        }
#ifdef __ORBIS__
        sceKernelUsleep(16000);
#else
        running = false;
#endif
    }

    display.Shutdown();
    smkd::LogMessage(smkd::LogLevel::Info, "SmackdLibrary exiting cleanly");
    smkd::ExitApplication(0);
}
