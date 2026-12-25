// src/app.cpp
// C++17 / Application lifecycle, CoverCache, QueueManager, InstallerInit, and 60fps UI loop / PS4 + Host / SmackdLibrary target
#include "app.hpp"
#include "canvas.hpp"
#include "catalog.hpp"
#include "cheats.hpp"
#include "covers.hpp"
#include "draw.hpp"
#include "http.hpp"
#include "ime.hpp"
#include "input.hpp"
#include "installed.hpp"
#include "installer.hpp"
#include "log.hpp"
#include "mods.hpp"
#include "platform.hpp"
#include "queue.hpp"
#include "self_update.hpp"
#include "state.hpp"
#include "theme.hpp"

#ifdef __ORBIS__
#include <orbis/SystemService.h>
#include <orbis/libkernel.h>
#endif

namespace smkd {
namespace {

void PollNativeIme(AppState& state, uint64_t nowUs) {
    if (state.overlay != OverlayId::Keyboard || !state.oskNativeActive) {
        return;
    }
    std::string result;
    const ImePollStatus status = ImeDialogPoll(result);
    if (status == ImePollStatus::Running) {
        return;
    }
    if (status == ImePollStatus::Confirmed) {
        if (state.oskTarget == OskTarget::SettingRow &&
            state.oskTargetIdx >= 0 &&
            state.oskTargetIdx < static_cast<int>(state.settingsRows.size())) {
            SettingRow& row = state.settingsRows[static_cast<size_t>(state.oskTargetIdx)];
            row.textVal = result;
            state.settingsFocus = state.oskTargetIdx;
            SyncConfigFromSettings(state);
            ShowToast(state, std::string("Updated ") + row.label, theme::kStatusOk, nowUs);
        } else if (state.oskTarget == OskTarget::SearchQuery) {
            state.searchQuery = result;
            state.searchDirty = true;
            state.searchDebounceAtUs = nowUs + 120000ull;
        } else if (state.oskTarget == OskTarget::SourceEditUrl &&
                   state.oskTargetIdx >= 0 &&
                   state.oskTargetIdx < static_cast<int>(state.sources.size())) {
            state.sources[static_cast<size_t>(state.oskTargetIdx)].url = result;
            SaveSources(state.dataDir + "/sources.json", state.sources);
            state.refreshRequested = true;
        } else if (state.oskTarget == OskTarget::SourceAddUrl && !result.empty()) {
            CatalogSource s;
            s.id = "custom-" + std::to_string(state.sources.size() + 1);
            s.url = result;
            s.category = "games";
            s.enabled = true;
            s.priority = 70;
            state.sources.push_back(std::move(s));
            SaveSources(state.dataDir + "/sources.json", state.sources);
            state.refreshRequested = true;
        }
    } else if (state.oskTarget == OskTarget::SettingRow &&
               state.oskTargetIdx >= 0 &&
               state.oskTargetIdx < static_cast<int>(state.settingsRows.size())) {
        state.settingsFocus = state.oskTargetIdx;
        ShowToast(state, "Edit cancelled", theme::kTextSecondary, nowUs);
    }
    state.oskTarget = OskTarget::None;
    state.oskTargetIdx = -1;
    state.oskNativeActive = false;
    state.overlay = OverlayId::None;
    state.dirty = true;
}

} // namespace

int RunApplication(const SystemAssets& assets) {
    PlatformDisplay display;
    if (!display.Init()) {
        LogMessage(LogLevel::Error, "Display initialization failed");
        return 1;
    }

    DrawContext draw;
    if (!draw.InitFontAtlas(assets.fontData)) {
        LogMessage(LogLevel::Error, "Font atlas initialization failed");
        display.Shutdown();
        return 1;
    }

    ImageBuffer splashImg;
    const bool hasSplash = !assets.splashPng.empty() &&
                           DecodePngOrJpg(assets.splashPng.data(), assets.splashPng.size(), splashImg);
    ImageBuffer placeholderCover;
    const bool hasCover = !assets.placeholderCoverPng.empty() &&
                          DecodePngOrJpg(assets.placeholderCoverPng.data(), assets.placeholderCoverPng.size(), placeholderCover);
    draw.InitBackdrop(hasSplash ? &splashImg : nullptr, hasCover ? &placeholderCover : nullptr);

    AppState state;
    InitAppState(state, GetFirmwareString(), GetFirmwareNumber(), display.FreeSpaceBytes("/user"), "/data/SmackdLibrary");
    display.SetSafeAreaPercent(state.config.safeAreaPercent);
    EnsurePs4NetworkInit();

    // Check BGFT / GoldHEN availability at startup
    state.bgftAvailable = InstallerInit();
    state.bgftBanner = InstallerDisableReason();

    CoverCache coverCache;
    coverCache.Init(state.dataDir + "/covers", state.caFile);
    state.coverCache = &coverCache;

    QueueManager queueMgr;
    queueMgr.Init(state.dataDir, state.caFile, state.config.maxConnections);
    state.queueMgr = &queueMgr;

    CatalogEngine catalogEngine;
    catalogEngine.StartRefresh(state.sources, state.cacheDir, state.caFile, state.consoleFw, state.config.favorites);

    SelfUpdateManager selfUpdater;
#ifdef __ORBIS__
    selfUpdater.StartCheck(kLibraryVersion, state.cacheDir, state.config.downloadPath, state.caFile, state.bgftAvailable);
#endif

    ModsManager modsMgr;
    state.modsMgr = &modsMgr;
    CheatsManager cheatsMgr;
    state.cheatsMgr = &cheatsMgr;

    std::string patchUrl, cheatUrl;
    for (const auto& s : state.sources) {
        if (s.category == "patches" && s.enabled && patchUrl.empty()) patchUrl = s.url;
        if (s.category == "cheats" && s.enabled && cheatUrl.empty()) cheatUrl = s.url;
    }
    modsMgr.StartRefresh(patchUrl, state.cacheDir, state.caFile, state.goldhenDir);
    cheatsMgr.StartRefresh(cheatUrl, state.cacheDir, state.caFile, state.goldhenDir);

    state.installedTitles = ScanInstalledTitles(nullptr, "/user/appmeta", "/system_data/priv/appmeta", state.goldhenDir);
    state.status.installedCount = static_cast<int>(state.installedTitles.size());

    InputController input;

#ifdef __ORBIS__
    sceSystemServiceHideSplashScreen();
#endif

    uint64_t lastQueuePollUs = 0;
    bool running = true;
    while (running) {
        const uint64_t frameStartUs = display.NowMicros();

        auto latestSnap = catalogEngine.Snapshot();
        if (latestSnap && latestSnap->versionSeq != state.catalogVersionSeen) {
            state.catalog = latestSnap;
            state.catalogVersionSeen = latestSnap->versionSeq;
            state.sources = latestSnap->sources;
            state.installedTitles = ScanInstalledTitles(state.catalog.get(), "/user/appmeta", "/system_data/priv/appmeta", state.goldhenDir);
            state.status.installedCount = static_cast<int>(state.installedTitles.size());
            RefreshActiveQuery(state);
            RebuildDetailGroup(state, false);
            if (latestSnap->anyStaleCache) {
                ShowToast(state, "OFFLINE CACHE: serving cached catalogs", theme::kStatusWarn, frameStartUs);
            } else if (latestSnap->allFailed && !latestSnap->errorBanner.empty()) {
                ShowToast(state, latestSnap->errorBanner, theme::kStatusError, frameStartUs, 5000000ull);
            }
        }

        if (state.modsSnapshot.empty() && !modsMgr.IsLoading()) {
            auto ms = modsMgr.Snapshot(state.searchQuery);
            if (!ms.empty()) state.modsSnapshot = std::move(ms);
        }
        {
            std::string updMsg;
            uint32_t updCol = 0;
            if (selfUpdater.PollToast(updMsg, updCol)) {
                ShowToast(state, updMsg, updCol, frameStartUs, 6000000ull);
            }
        }
        if (state.cheatsSnapshot.empty() && !cheatsMgr.IsLoading()) {
            auto cs = cheatsMgr.Snapshot(state.searchQuery, state.cheatsInstalledOnly);
            if (!cs.empty()) state.cheatsSnapshot = std::move(cs);
        }

        if (state.refreshRequested && !catalogEngine.IsLoading()) {
            state.refreshRequested = false;
            catalogEngine.StartRefresh(state.sources, state.cacheDir, state.caFile, state.consoleFw, state.config.favorites);
        }

        if (state.searchDirty && frameStartUs >= state.searchDebounceAtUs) {
            state.searchDirty = false;
            RefreshActiveQuery(state);
            RebuildDetailGroup(state, false);
        }

        if (frameStartUs - lastQueuePollUs >= 150000ull) {
            lastQueuePollUs = frameStartUs;
            state.queueSnapshot = queueMgr.Snapshot();
            state.queueThroughputBps = queueMgr.AggregateThroughputBps();
            queueMgr.SetMaxConnections(state.config.maxConnections);
        }

        PollNativeIme(state, frameStartUs);

        RawPadState raw{};
        display.ReadRawPad(raw);
        const auto buttons = input.ProcessRaw(raw, frameStartUs);
        for (PadButton b : buttons) {
            if (!input.DispatchButton(state, b, frameStartUs)) {
                running = false;
                break;
            }
        }
        if (!running) {
            break;
        }

        if (state.config.animateFocus) {
            state.focusAnimPhase += 0.12f;
            if (state.focusAnimPhase > 6.2831853f) {
                state.focusAnimPhase -= 6.2831853f;
            }
        }

        display.SetSafeAreaPercent(state.config.safeAreaPercent);
        DrawFrame(draw, state, frameStartUs);
        display.PresentPixels(draw.Pixels());

        const uint64_t frameElapsedUs = display.NowMicros() - frameStartUs;
        state.lastFrameUs = frameElapsedUs;
        if (frameElapsedUs > state.maxFrameUs) {
            state.maxFrameUs = frameElapsedUs;
        }
        for (const auto& qi : state.queueSnapshot) {
            if (qi.phase == QueuePhase::Downloading && frameElapsedUs > state.dlMaxFrameUs) {
                state.dlMaxFrameUs = frameElapsedUs;
            } else if (qi.phase == QueuePhase::Installing && frameElapsedUs > state.instMaxFrameUs) {
                state.instMaxFrameUs = frameElapsedUs;
            }
        }
        ++state.frameCounter;

#ifndef __ORBIS__
        running = false;
#endif
    }

    queueMgr.Shutdown();
    coverCache.Shutdown();
    InstallerShutdown();
    LogMessage(LogLevel::Info,
               "Exiting cleanly (frames=%llu, lastFrameUs=%llu, maxFrameUs=%llu, dlMaxFrameUs=%llu, instMaxFrameUs=%llu)",
               static_cast<unsigned long long>(state.frameCounter),
               static_cast<unsigned long long>(state.lastFrameUs),
               static_cast<unsigned long long>(state.maxFrameUs),
               static_cast<unsigned long long>(state.dlMaxFrameUs),
               static_cast<unsigned long long>(state.instMaxFrameUs));
    display.Shutdown();
    return 0;
}

} // namespace smkd
