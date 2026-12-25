// modloader/main.cpp
// C++17 / Smackd Mod Loader: lists installed games, local mods, toggles them and writes GoldHEN plugins.ini / PS4
#include "logic.hpp"
#include "canvas.hpp"
#include "log.hpp"
#include "platform.hpp"
#include "system.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#ifdef __ORBIS__
#include <orbis/SystemService.h>
#include <orbis/Sysmodule.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>
#endif

namespace {

using namespace smkd;

constexpr int kPanelTop = 140;
constexpr int kPanelH = 816;
constexpr int kLeftX = 48;
constexpr int kLeftW = 600;
constexpr int kRightX = 672;
constexpr int kRightW = 1200;

constexpr int kLeftRowStart = 206;
constexpr int kLeftRowH = 84;
constexpr int kLeftRowBoxH = 74;
constexpr int kLeftVisible = 8;

constexpr int kRightRowStart = 250;
constexpr int kRightRowH = 96;
constexpr int kRightRowBoxH = 86;
constexpr int kRightVisible = 6;

struct Ui {
    ml::Paths paths;
    std::vector<ml::GameEntry> games;
    std::vector<ml::ModEntry> mods;
    int gameSel = 0;
    int gameScroll = 0;
    int modSel = 0;
    int modScroll = 0;
    bool focusMods = false;
    std::string status;
    uint32_t statusColor = theme::kTextSecondary;
    std::string firmware;
};

void SetStatus(Ui& ui, const std::string& msg, uint32_t color) {
    ui.status = msg;
    ui.statusColor = color;
    LogMessage(color == theme::kStatusError ? LogLevel::Warn : LogLevel::Info, "%s", msg.c_str());
}

void ClampScroll(int sel, int count, int visible, int& scroll) {
    if (count <= 0) {
        scroll = 0;
        return;
    }
    if (sel < scroll) scroll = sel;
    if (sel >= scroll + visible) scroll = sel - visible + 1;
    const int maxScroll = std::max(0, count - visible);
    scroll = std::clamp(scroll, 0, maxScroll);
}

void LoadMods(Ui& ui) {
    if (ui.games.empty()) {
        ui.mods.clear();
        ui.modSel = 0;
        ui.modScroll = 0;
        return;
    }
    ui.mods = ml::ScanMods(ui.paths, ui.games[static_cast<size_t>(ui.gameSel)].titleId);
    if (ui.mods.empty()) {
        ui.modSel = 0;
    } else {
        ui.modSel = std::clamp(ui.modSel, 0, static_cast<int>(ui.mods.size()) - 1);
    }
    ClampScroll(ui.modSel, static_cast<int>(ui.mods.size()), kRightVisible, ui.modScroll);
}

void UpdateGameCounts(Ui& ui) {
    if (ui.games.empty()) return;
    ml::GameEntry& g = ui.games[static_cast<size_t>(ui.gameSel)];
    g.modCount = static_cast<int>(ui.mods.size());
    g.enabledCount = 0;
    for (const auto& m : ui.mods) {
        if (m.enabled) ++g.enabledCount;
    }
}

void RefreshGames(Ui& ui) {
    std::string keepTid;
    if (ui.gameSel >= 0 && ui.gameSel < static_cast<int>(ui.games.size())) {
        keepTid = ui.games[static_cast<size_t>(ui.gameSel)].titleId;
    }
    ui.games = ml::ScanGames(ui.paths);
    int sel = 0;
    if (!keepTid.empty()) {
        for (int i = 0; i < static_cast<int>(ui.games.size()); ++i) {
            if (ui.games[static_cast<size_t>(i)].titleId == keepTid) {
                sel = i;
                break;
            }
        }
    }
    ui.gameSel = sel;
    ClampScroll(ui.gameSel, static_cast<int>(ui.games.size()), kLeftVisible, ui.gameScroll);
    LoadMods(ui);
}

bool LaunchGame(const std::string& titleId, std::string& outErr) {
#ifdef __ORBIS__
    using FnLncInit = int (*)(void);
    using FnLncLaunch = int (*)(const char*, const char*, void*);

    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE);
    int userId = -1;
    sceUserServiceGetForegroundUser(&userId);

    const int sysMod = static_cast<int>(sceKernelLoadStartModule(
        "/system/common/lib/libSceSystemService.sprx", 0, nullptr, 0, nullptr, nullptr));
    if (sysMod < 0) {
        outErr = "System service module failed to load";
        return false;
    }

    void* addr = nullptr;
    FnLncInit lncInit = nullptr;
    FnLncLaunch lncLaunch = nullptr;
    if (sceKernelDlsym(sysMod, "sceLncUtilInitialize", &addr) == 0) {
        lncInit = reinterpret_cast<FnLncInit>(addr);
    }
    addr = nullptr;
    if (sceKernelDlsym(sysMod, "sceLncUtilLaunchApp", &addr) == 0) {
        lncLaunch = reinterpret_cast<FnLncLaunch>(addr);
    }
    if (lncInit) lncInit();
    if (!lncLaunch) {
        outErr = "Launch API not found";
        return false;
    }
    struct {
        uint32_t size;
        int32_t userId;
        uint32_t flag;
    } param{12, userId, 1};
    const int rc = lncLaunch(titleId.c_str(), nullptr, &param);
    if (rc == 0) return true;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "Launch failed (0x%08X)", static_cast<unsigned>(rc));
    outErr = buf;
    return false;
#else
    (void)titleId;
    outErr.clear();
    return true;
#endif
}

void ToggleSelected(Ui& ui) {
    if (ui.games.empty() || ui.mods.empty()) return;
    if (ui.modSel < 0 || ui.modSel >= static_cast<int>(ui.mods.size())) return;

    const std::string tid = ui.games[static_cast<size_t>(ui.gameSel)].titleId;
    const ml::ModEntry cur = ui.mods[static_cast<size_t>(ui.modSel)];
    const bool want = !cur.enabled;
    const std::string keepId = cur.id;

    std::string err;
    if (!ml::SetModEnabled(ui.paths, tid, ui.mods, cur.id, want, err)) {
        SetStatus(ui, "ERROR: " + err, theme::kStatusError);
        ui.mods = ml::ScanMods(ui.paths, tid);
        UpdateGameCounts(ui);
        return;
    }

    ui.mods = ml::ScanMods(ui.paths, tid);
    for (int i = 0; i < static_cast<int>(ui.mods.size()); ++i) {
        if (ui.mods[static_cast<size_t>(i)].id == keepId) {
            ui.modSel = i;
            break;
        }
    }
    ClampScroll(ui.modSel, static_cast<int>(ui.mods.size()), kRightVisible, ui.modScroll);
    UpdateGameCounts(ui);

    if (want) {
        SetStatus(ui, cur.name + " is ON. plugins.ini saved. Fully close the game and start it again.",
                  theme::kStatusOk);
    } else {
        SetStatus(ui, cur.name + " is OFF. plugins.ini saved. Fully close the game and start it again.",
                  theme::kStatusWarn);
    }
}

void DrawUi(Canvas& c, const Ui& ui) {
    c.Clear(theme::kBgBase);

    // Header
    c.DrawText("Smackd Mod Loader", 64, 78, 46, theme::kTextPrimary, 1100);
    c.DrawText("#Get Smackd  ·  GoldHEN plugin manager", 64, 114, 22, theme::kAccentSoft, 1100);
    {
        const std::string right = "FW " + ui.firmware + "  ·  " + ui.paths.goldhenDir;
        const int w = c.MeasureText(right, 20);
        c.DrawText(right, 1856 - w, 88, 20, theme::kTextMuted, 1000);
    }

    // Left panel: installed games
    c.FillRoundedRect(kLeftX, kPanelTop, kLeftW, kPanelH, 16, theme::kBgSurface, 235);
    c.StrokeRoundedRect(kLeftX, kPanelTop, kLeftW, kPanelH, 16, 1, theme::kBorderSubtle);
    {
        char hdr[64];
        std::snprintf(hdr, sizeof(hdr), "INSTALLED GAMES  (%d)", static_cast<int>(ui.games.size()));
        c.DrawText(hdr, kLeftX + 28, kPanelTop + 44, 20, theme::kTextSecondary, kLeftW - 56);
        c.FillRect(kLeftX + 24, kPanelTop + 60, kLeftW - 48, 1, theme::kBorderSubtle);
    }

    if (ui.games.empty()) {
        c.DrawText("No games found.", kLeftX + 32, kPanelTop + 132, 26, theme::kTextPrimary, kLeftW - 64);
        c.DrawText("Check that /user/appmeta is readable.", kLeftX + 32, kPanelTop + 170, 18,
                   theme::kTextSecondary, kLeftW - 64);
        c.DrawText("Run this app with GoldHEN active.", kLeftX + 32, kPanelTop + 200, 18,
                   theme::kTextSecondary, kLeftW - 64);
    } else {
        const int n = static_cast<int>(ui.games.size());
        const int start = std::clamp(ui.gameScroll, 0, std::max(0, n - kLeftVisible));
        for (int row = 0; row < kLeftVisible; ++row) {
            const int idx = start + row;
            if (idx >= n) break;
            const ml::GameEntry& g = ui.games[static_cast<size_t>(idx)];
            const int y = kLeftRowStart + row * kLeftRowH;
            const bool sel = (idx == ui.gameSel);
            const bool focus = sel && !ui.focusMods;

            if (sel) {
                c.FillRoundedRect(kLeftX + 16, y, kLeftW - 32, kLeftRowBoxH, 12, theme::kBgSurfaceAlt, 255);
            }
            if (focus) {
                c.FillRect(kLeftX + 18, y + 10, 4, kLeftRowBoxH - 20, theme::kAccent);
                c.StrokeRoundedRect(kLeftX + 16, y, kLeftW - 32, kLeftRowBoxH, 12, 2, theme::kAccent);
            }
            c.DrawText(g.name, kLeftX + 38, y + 32, 24,
                       sel ? theme::kTextPrimary : theme::kTextSecondary, kLeftW - 76);

            std::string meta = g.titleId + "  ·  v" + (g.version.empty() ? std::string("?") : g.version) +
                               "  ·  " + std::to_string(g.modCount) +
                               (g.modCount == 1 ? " mod" : " mods");
            if (g.enabledCount > 0) meta += "  ·  " + std::to_string(g.enabledCount) + " on";
            c.DrawText(meta, kLeftX + 38, y + 58, 16,
                       sel ? theme::kTextSecondary : theme::kTextMuted, kLeftW - 76);
        }

        if (n > kLeftVisible) {
            const int trackX = kLeftX + kLeftW - 14;
            const int trackY = kLeftRowStart;
            const int trackH = kLeftVisible * kLeftRowH - 10;
            c.FillRoundedRect(trackX, trackY, 4, trackH, 2, theme::kBgCard, 255);
            const int thumbH = std::max(24, (trackH * kLeftVisible) / n);
            const int thumbY = trackY + ((trackH - thumbH) * ui.gameScroll) / std::max(1, n - kLeftVisible);
            c.FillRoundedRect(trackX, thumbY, 4, thumbH, 2, theme::kAccentSoft, 255);
        }
    }

    // Right panel: mods for the selected game
    c.FillRoundedRect(kRightX, kPanelTop, kRightW, kPanelH, 16, theme::kBgSurface, 235);
    c.StrokeRoundedRect(kRightX, kPanelTop, kRightW, kPanelH, 16, 1, theme::kBorderSubtle);

    if (!ui.games.empty()) {
        const ml::GameEntry& g = ui.games[static_cast<size_t>(ui.gameSel)];
        c.DrawText(g.name, kRightX + 28, kPanelTop + 48, 32, theme::kTextPrimary, kRightW - 56);

        const std::string ver = g.version.empty() ? std::string("?") : g.version;
        std::string meta = g.titleId + "  ·  version " + ver + "  ·  " +
                           std::to_string(ui.mods.size()) + (ui.mods.size() == 1 ? " mod" : " mods");
        if (g.enabledCount > 0) meta += "  ·  " + std::to_string(g.enabledCount) + " on";
        meta += "  ·  " + ui.paths.modsDir + "/" + g.titleId;
        c.DrawText(meta, kRightX + 28, kPanelTop + 80, 17, theme::kTextSecondary, kRightW - 56);
        c.FillRect(kRightX + 24, kPanelTop + 98, kRightW - 48, 1, theme::kBorderSubtle);

        if (ui.mods.empty()) {
            const int x = kRightX + 36;
            int y = kPanelTop + 150;
            c.DrawText("No mods for this game yet.", x, y, 28, theme::kTextPrimary, kRightW - 72);
            y += 46;
            c.DrawText("Put each menu here (FTP or file manager):", x, y, 20, theme::kTextSecondary, kRightW - 72);
            y += 36;
            const std::string folder = ui.paths.modsDir + "/" + g.titleId + "/";
            c.DrawText(folder, x, y, 23, theme::kAccentSoft, kRightW - 72);
            y += 54;
            c.DrawText("Mod folder layout:", x, y, 20, theme::kTextSecondary, kRightW - 72);
            y += 34;
            c.DrawText("<ModName>/", x + 14, y, 20, theme::kTextPrimary, kRightW - 90);
            y += 32;
            c.DrawText("<menu>.sprx        the menu plugin (one .sprx or .prx in the folder)", x + 44, y, 18,
                       theme::kTextMuted, kRightW - 120);
            y += 30;
            c.DrawText("data/              optional folder copied into /data/ (for example data/Crystalis/...)", x + 44, y, 18,
                       theme::kTextMuted, kRightW - 120);
            y += 30;
            c.DrawText("version.txt        optional menu version, for example 1.57", x + 44, y, 18,
                       theme::kTextMuted, kRightW - 120);
            y += 36;
            c.DrawText("You can also put a single .sprx or .prx file straight into that folder.", x, y, 18,
                       theme::kTextSecondary, kRightW - 72);
            y += 46;
            c.DrawText("Then press Triangle to refresh, select the mod and press Cross to turn it on.", x, y, 20,
                       theme::kAccentSoft, kRightW - 72);
        } else {
            const int n = static_cast<int>(ui.mods.size());
            const int start = std::clamp(ui.modScroll, 0, std::max(0, n - kRightVisible));
            for (int row = 0; row < kRightVisible; ++row) {
                const int idx = start + row;
                if (idx >= n) break;
                const ml::ModEntry& m = ui.mods[static_cast<size_t>(idx)];
                const int y = kRightRowStart + row * kRightRowH;
                const bool sel = (idx == ui.modSel);
                const bool focus = sel && ui.focusMods;

                if (focus) {
                    c.FillRoundedRect(kRightX + 16, y, kRightW - 32, kRightRowBoxH, 12, theme::kBgCard, 255);
                    c.FillRect(kRightX + 18, y + 10, 4, kRightRowBoxH - 20, theme::kAccent);
                    c.StrokeRoundedRect(kRightX + 16, y, kRightW - 32, kRightRowBoxH, 12, 2, theme::kAccent);
                }

                const int pillX = kRightX + 36;
                const int pillY = y + 24;
                const int pillW = 84;
                const int pillH = 38;
                if (m.enabled) {
                    c.FillRoundedRect(pillX, pillY, pillW, pillH, 10, theme::kStatusOk, 255);
                } else {
                    c.FillRoundedRect(pillX, pillY, pillW, pillH, 10, theme::kBgSurfaceAlt, 255);
                    c.StrokeRoundedRect(pillX, pillY, pillW, pillH, 10, 1, theme::kBorderSubtle);
                }
                const char* label = m.enabled ? "ON" : "OFF";
                const int lw = c.MeasureText(label, 19);
                c.DrawText(label, pillX + (pillW - lw) / 2, pillY + 26, 19,
                           m.enabled ? 0x06210Fu : theme::kTextSecondary, pillW);

                c.DrawText(m.name, kRightX + 150, y + 38, 26,
                           m.enabled ? theme::kTextPrimary : theme::kTextSecondary, kRightW - 420);

                std::string sub = m.pluginName;
                if (!m.version.empty()) sub += "  ·  v" + m.version;
                if (m.hasData) sub += "  ·  data folder";
                c.DrawText(sub, kRightX + 150, y + 64, 17, theme::kTextMuted, kRightW - 420);

                if (m.enabled) {
                    const char* st = "LOADS AT GAME START";
                    const int sw = c.MeasureText(st, 15);
                    c.DrawText(st, kRightX + kRightW - 36 - sw, y + 50, 15, theme::kStatusOk, kRightW - 160);
                }
            }

            if (n > kRightVisible) {
                const int trackX = kRightX + kRightW - 14;
                const int trackY = kRightRowStart;
                const int trackH = kRightVisible * kRightRowH - 10;
                c.FillRoundedRect(trackX, trackY, 4, trackH, 2, theme::kBgCard, 255);
                const int thumbH = std::max(24, (trackH * kRightVisible) / n);
                const int thumbY = trackY + ((trackH - thumbH) * ui.modScroll) / std::max(1, n - kRightVisible);
                c.FillRoundedRect(trackX, thumbY, 4, thumbH, 2, theme::kAccentSoft, 255);
            }

            c.DrawText("Cross toggles the mod: the app copies the .sprx to /data/GoldHEN/plugins/ (and data/ to /data/) and saves plugins.ini.",
                       kRightX + 28, kPanelTop + 752, 17, theme::kTextSecondary, kRightW - 56);
            c.DrawText("Fully close the game and start it again to load or unload a menu. Use one GTA V menu at a time.",
                       kRightX + 28, kPanelTop + 780, 17, theme::kTextMuted, kRightW - 56);
        }
    } else {
        c.DrawText("Select a game on the left to see its mods.", kRightX + 36, kPanelTop + 150, 24,
                   theme::kTextSecondary, kRightW - 72);
    }

    // Status line + footer
    if (!ui.status.empty()) {
        c.DrawText(ui.status, 64, 996, 20, ui.statusColor, 1792);
    }
    c.FillRect(48, 1012, 1824, 1, theme::kBorderSubtle);
    c.DrawText("D-pad: Move    Cross: Open / Toggle    Square: Start game    Triangle: Refresh    Circle: Back / Exit    Options: Exit",
               64, 1046, 18, theme::kTextMuted, 1800);
}

bool HandleButton(Ui& ui, PlatformDisplay& display, Canvas& canvas, PadButton button) {
    if (button == PadButton::Options) return false;

    if (button == PadButton::Up || button == PadButton::Down) {
        const int delta = (button == PadButton::Up) ? -1 : 1;
        if (!ui.focusMods) {
            const int n = static_cast<int>(ui.games.size());
            if (n == 0) return true;
            const int next = std::clamp(ui.gameSel + delta, 0, n - 1);
            if (next != ui.gameSel) {
                ui.gameSel = next;
                ClampScroll(ui.gameSel, n, kLeftVisible, ui.gameScroll);
                ui.modSel = 0;
                ui.modScroll = 0;
                LoadMods(ui);
            }
        } else {
            const int n = static_cast<int>(ui.mods.size());
            if (n == 0) return true;
            ui.modSel = std::clamp(ui.modSel + delta, 0, n - 1);
            ClampScroll(ui.modSel, n, kRightVisible, ui.modScroll);
        }
        return true;
    }

    if (button == PadButton::Left) {
        ui.focusMods = false;
        return true;
    }
    if (button == PadButton::Right) {
        if (!ui.games.empty()) ui.focusMods = true;
        return true;
    }
    if (button == PadButton::Cross) {
        if (!ui.games.empty()) {
            if (!ui.focusMods) {
                ui.focusMods = true;
            } else {
                ToggleSelected(ui);
            }
        }
        return true;
    }
    if (button == PadButton::Circle) {
        if (ui.focusMods) {
            ui.focusMods = false;
            return true;
        }
        return false; // exit
    }
    if (button == PadButton::Triangle) {
        RefreshGames(ui);
        SetStatus(ui, "Refreshed installed games and mods.", theme::kAccentSoft);
        return true;
    }
    if (button == PadButton::Square) {
        if (ui.games.empty()) return true;
        const ml::GameEntry g = ui.games[static_cast<size_t>(ui.gameSel)];
        SetStatus(ui, "Starting " + g.name + " (" + g.titleId + ") ...", theme::kAccentSoft);
        DrawUi(canvas, ui);
        display.PresentPixels(canvas.Pixels());
        std::string err;
        if (LaunchGame(g.titleId, err)) {
            ExitApplication(0);
        } else {
            SetStatus(ui, "ERROR: " + err, theme::kStatusError);
        }
        return true;
    }
    return true;
}

int RunModLoader(const SystemAssets& assets) {
    PlatformDisplay display;
    if (!display.Init()) {
        LogMessage(LogLevel::Error, "Display initialization failed");
        return 1;
    }

    Canvas canvas;
    if (!canvas.InitFont(assets.fontData)) {
        LogMessage(LogLevel::Error, "Font initialization failed");
        display.Shutdown();
        return 1;
    }

#ifdef __ORBIS__
    sceSystemServiceHideSplashScreen();
#endif

    Ui ui;
    ui.firmware = GetFirmwareString();
    RefreshGames(ui);
    LoadMods(ui);
    UpdateGameCounts(ui);

    uint32_t prevButtons = 0;
    uint32_t heldDir = 0;
    uint64_t nextRepeatUs = 0;
    bool running = true;

    while (running) {
        RawPadState raw {};
        display.ReadRawPad(raw);
        const uint32_t cur = raw.buttons;
        uint32_t edge = cur & ~prevButtons;
        prevButtons = cur;

        const uint64_t now = display.NowMicros();
        const uint32_t dirMask = static_cast<uint32_t>(PadButton::Up) | static_cast<uint32_t>(PadButton::Down);
        if (edge & dirMask) {
            heldDir = edge & dirMask;
            nextRepeatUs = now + 380000ull;
        } else if (!(cur & dirMask)) {
            heldDir = 0;
        } else if ((cur & dirMask) != heldDir) {
            heldDir = cur & dirMask;
            nextRepeatUs = now + 380000ull;
        } else if (heldDir != 0 && now >= nextRepeatUs) {
            edge |= heldDir;
            nextRepeatUs = now + 90000ull;
        }

        static const PadButton kOrder[] = {
            PadButton::Cross, PadButton::Square, PadButton::Triangle, PadButton::Circle,
            PadButton::Options, PadButton::Left, PadButton::Right, PadButton::Up, PadButton::Down
        };
        for (PadButton b : kOrder) {
            if ((edge & static_cast<uint32_t>(b)) == 0) continue;
            if (!HandleButton(ui, display, canvas, b)) {
                running = false;
                break;
            }
        }
        if (!running) break;

        DrawUi(canvas, ui);
        display.PresentPixels(canvas.Pixels());
    }

    display.Shutdown();
    return 0;
}

} // namespace

int main() {
    smkd::LogInit();
    smkd::LogMessage(smkd::LogLevel::Info, "Smackd Mod Loader v01.00 starting");

    smkd::SystemAssets assets;
    smkd::PreloadAppAssets("/app0", assets);

    if (!smkd::EscapeSandbox()) {
        smkd::LogMessage(smkd::LogLevel::Warn, "Running without sandbox escape");
    }

    ml::Paths paths;
    smkd::EnsureDirectoryTree(paths.homeDir);
    smkd::EnsureDirectoryTree(paths.modsDir);
    smkd::LogEnableFile(paths.homeDir + "/modloader.log");

    const int rc = RunModLoader(assets);
    smkd::ExitApplication(rc);
}
