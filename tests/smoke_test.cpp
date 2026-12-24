// tests/smoke_test.cpp
// C++17 / Host smoke tests for branding assets, Canvas, DrawContext, cJSON, and InputController / Host target
#include "canvas.hpp"
#include "draw.hpp"
#include "input.hpp"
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

    smkd::DrawContext draw;
    assert(draw.InitFontAtlas(fontBytes));
    draw.InitBackdrop(&pic1Img, &iconImg);
    assert(draw.HasAtlas());
    assert(draw.MeasureText("SmackdLibrary", smkd::DrawContext::Size32) > 50);

    const char* sampleJson = "{\"DATA\":{\"https://example.com/test.pkg\":{\"title_id\":\"CUSA00000\",\"name\":\"Test\"}}}";
    cJSON* doc = cJSON_Parse(sampleJson);
    assert(doc != nullptr);
    cJSON* data = cJSON_GetObjectItemCaseSensitive(doc, "DATA");
    assert(cJSON_IsObject(data));
    cJSON_Delete(doc);

    smkd::PlatformDisplay display;
    assert(display.Init());
    assert(display.PresentPixels(draw.Pixels()));
    display.Shutdown();

    std::printf("SmackdLibrary host smoke tests PASSED\n");
    return 0;
}
