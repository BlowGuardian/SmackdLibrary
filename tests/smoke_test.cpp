// tests/smoke_test.cpp
// C++17 / Host smoke tests for branding assets, Canvas, FreeType, stb_image, and cJSON / Host target
#include "canvas.hpp"
#include "log.hpp"
#include "platform.hpp"
#include "system.hpp"
#include "cJSON.h"

#include <cassert>
#include <cstdio>
#include <string>

int main() {
    smkd::LogInit();

    std::string fontBytes;
    assert(smkd::ReadWholeFile("assets/fonts/NotoSans-Regular.ttf", fontBytes));
    assert(!fontBytes.empty());

    std::string iconBytes;
    assert(smkd::ReadWholeFile("sce_sys/icon0.png", iconBytes));
    smkd::ImageBuffer iconImg;
    assert(smkd::DecodePngOrJpg(iconBytes.data(), iconBytes.size(), iconImg));
    assert(iconImg.width == 512 && iconImg.height == 512);

    std::string pic1Bytes;
    assert(smkd::ReadWholeFile("sce_sys/pic1.png", pic1Bytes));
    smkd::ImageBuffer pic1Img;
    assert(smkd::DecodePngOrJpg(pic1Bytes.data(), pic1Bytes.size(), pic1Img));
    assert(pic1Img.width == 1920 && pic1Img.height == 1080);

    std::string splashBytes;
    assert(smkd::ReadWholeFile("assets/images/splash.png", splashBytes));
    smkd::ImageBuffer splashImg;
    assert(smkd::DecodePngOrJpg(splashBytes.data(), splashBytes.size(), splashImg));
    assert(splashImg.width == 1920 && splashImg.height == 1080);

    smkd::Canvas canvas;
    assert(canvas.InitFont(fontBytes));
    canvas.Clear(0x0B0E17u);
    canvas.BlitImage(splashImg, 0, 0, 1920, 1080);
    canvas.FillRoundedRect(100, 100, 600, 120, 16, 0x161B2Eu, 220);
    canvas.DrawText("SmackdLibrary #Get Smackd", 130, 175, 32, 0xF4F7FFu, 540);
    assert(canvas.MeasureText("SmackdLibrary", 32) > 50);

    const char* sampleJson = "{\"DATA\":{\"https://example.com/test.pkg\":{\"title_id\":\"CUSA00000\",\"name\":\"Test\"}}}";
    cJSON* doc = cJSON_Parse(sampleJson);
    assert(doc != nullptr);
    cJSON* data = cJSON_GetObjectItemCaseSensitive(doc, "DATA");
    assert(cJSON_IsObject(data));
    cJSON_Delete(doc);

    smkd::PlatformDisplay display;
    assert(display.Init());
    assert(display.Present(canvas));
    display.PushSimulatedButtons({smkd::PadButton::Cross, smkd::PadButton::Circle});
    auto polled = display.PollInput();
    assert(polled.size() == 2 && polled[0] == smkd::PadButton::Cross && polled[1] == smkd::PadButton::Circle);
    display.Shutdown();

    std::printf("SmackdLibrary Milestone 1 host smoke tests PASSED\n");
    return 0;
}
