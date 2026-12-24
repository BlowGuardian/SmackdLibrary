// src/ui/about_screen.cpp
// C++17 / About screen with version, commit, credits, and non-hosting notice / PS4 + Host / SmackdLibrary target
#include "ui/screens.hpp"
#include "theme.hpp"

#include <cstdio>

#ifndef SMKD_BUILD_COMMIT
#define SMKD_BUILD_COMMIT "dev"
#endif

namespace smkd {

void RenderAboutScreen(DrawContext& ctx, const AppState& state) {
    (void)state;
    ctx.FillRoundedRect(140, 180, 1640, 790, 18, theme::kBgSurface, 240);
    ctx.StrokeRoundedRect(140, 180, 1640, 790, 18, 2, theme::kAccent);

    ctx.DrawText("About SmackdLibrary", 200, 265, DrawContext::Size48, theme::kTextPrimary, 800);
    ctx.DrawText("#Get Smackd — Native PS4 FPKG Catalog, Mods & Cheats", 200, 318, DrawContext::Size26, theme::kAccentSoft, 1200);

    char buildLine[192];
    std::snprintf(buildLine, sizeof(buildLine),
                  "Version: 01.00   |   Build Commit: %s   |   Title ID: SMKD00001",
                  SMKD_BUILD_COMMIT);
    ctx.DrawText(buildLine, 200, 392, DrawContext::Size22, theme::kTextPrimary, 1400);

    ctx.DrawText("Credits & Open-Source Foundations", 200, 470, DrawContext::Size26, theme::kAccentSoft, 900);
    ctx.DrawText("- OpenOrbis PS4 Toolchain, ps4-libjbc, cJSON, stb_image, FreeType, libcurl + mbedTLS",
                 200, 514, DrawContext::Size22, theme::kTextSecondary, 1480);
    ctx.DrawText("- Catalog & tooling research: FPKGi / FPKGi-V2, FPKGi-Catalog-Hub, PS4-Games-Installer,",
                 200, 552, DrawContext::Size22, theme::kTextSecondary, 1480);
    ctx.DrawText("  GoldHEN Cheat Repository, and illusionyy PS-Game-Patch.",
                 200, 590, DrawContext::Size22, theme::kTextSecondary, 1480);

    ctx.FillRoundedRect(200, 650, 1520, 180, 14, theme::kBgCard, 240);
    ctx.StrokeRoundedRect(200, 650, 1520, 180, 14, 1, theme::kStatusWarn);
    ctx.DrawText("Important Notice", 236, 702, DrawContext::Size26, theme::kStatusWarn, 400);
    ctx.DrawText("SmackdLibrary hosts nothing. All catalogs, cheat indexes, and patch files live on external",
                 236, 748, DrawContext::Size22, theme::kTextPrimary, 1440);
    ctx.DrawText("third-party URLs that can rot, rate-limit, move, or disappear at any time.",
                 236, 788, DrawContext::Size22, theme::kTextPrimary, 1440);

    ctx.DrawText("Press Circle (O) to go back.", 200, 916, DrawContext::Size22, theme::kTextMuted, 600);
}

bool HandleAboutInput(AppState& state, PadButton button, uint64_t nowUs) {
    (void)state;
    (void)button;
    (void)nowUs;
    return true;
}

} // namespace smkd
