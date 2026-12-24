// tests/download_test.cpp
// C++17 / Milestone 4 CoverCache LRU, ranged 206/ETag resume, SHA-256 verify, 429 backoff, and Queue 0x80990033 fallback / Host target
#include "covers.hpp"
#include "downloader.hpp"
#include "installer.hpp"
#include "log.hpp"
#include "queue.hpp"
#include "sha256.hpp"
#include "system.hpp"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

void TestCoverCacheLruAndDecode() {
    const std::string covDir = "build/host/cover_test_cache";
    smkd::EnsureDirectoryTree(covDir);

    std::string samplePng;
    assert(smkd::ReadWholeFile("assets/images/placeholder_cover.png", samplePng));

    smkd::CoverCache cache;
    cache.Init(covDir, "");
    cache.SetMockFetch([&](const std::string& url, std::string& out) -> bool {
        if (url.find("oversized") != std::string::npos) {
            out.assign(smkd::CoverCache::kMaxDownloadBytes + 128, 'X');
            return true;
        }
        out = samplePng;
        return true;
    });

    // Request 65 distinct covers while focus moves to 64 -> LRU cap 64 evicts furthest (idx 0)
    for (int i = 0; i < 65; ++i) {
        const std::string url = "https://covers.example.com/item_" + std::to_string(i) + ".png";
        std::remove(smkd::CoverCache::DiskCachePath(covDir, url).c_str());
        cache.RequestOrGet(url, i, i);
        for (int w = 0; w < 50; ++w) {
            if (cache.RequestOrGet(url, i, i) != nullptr) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    assert(cache.CachedCount() == smkd::CoverCache::kMaxLruEntries);

    // Oversized > 2 MB rejected gracefully
    assert(cache.RequestOrGet("https://covers.example.com/oversized.png", 64, 64) == nullptr);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    assert(cache.RequestOrGet("https://covers.example.com/oversized.png", 64, 64) == nullptr);

    cache.Shutdown();
    std::printf("CoverCache async decode & 64-entry furthest-from-focus LRU tests PASSED\n");
}

void TestCoverCacheTmdbFallbackAndQueueEviction() {
    // 1. Exact Sony TMDB2 HMAC-SHA1 verification for CUSA10812_00
    assert(smkd::CoverCache::Tmdb2MetadataUrl("CUSA10812") ==
           "https://tmdb.np.dl.playstation.net/tmdb2/"
           "CUSA10812_00_A7A2D0B319980EC28935ACD7D27C7765E7823C95/CUSA10812_00.json");
    assert(smkd::CoverCache::Tmdb2MetadataUrl("INVALID").empty());

    const std::string covDir = "build/host/cover_tmdb_cache";
    smkd::EnsureDirectoryTree(covDir);

    std::string samplePng;
    assert(smkd::ReadWholeFile("assets/images/placeholder_cover.png", samplePng));

    const std::string deadArchiveUrl =
        "https://dn710101.ca.archive.org/0/items/ps4-fpkg-collection-english-icons/CUSA10812.png";
    std::remove(smkd::CoverCache::DiskCachePath(covDir, deadArchiveUrl).c_str());
    std::remove(smkd::CoverCache::DiskCachePath(covDir, "tid://CUSA00572").c_str());

    smkd::CoverCache cache;
    cache.Init(covDir, "");
    bool hitArchive = false;
    cache.SetMockFetch([&](const std::string& url, std::string& out) -> bool {
        if (url.find("archive.org") != std::string::npos) {
            hitArchive = true;
            return false;
        }
        if (url.find("tmdb.np.dl.playstation.net/tmdb2/CUSA10812_00_") != std::string::npos) {
            out = "{\"icons\":[{\"icon\":\"http://gs2-sec.ww.prod.dl.playstation.net/i/CUSA10812/icon0.png\",\"type\":\"512x512\"}]}";
            return true;
        }
        if (url.find("tmdb.np.dl.playstation.net/tmdb2/CUSA00572_00_") != std::string::npos) {
            out = "{\"icons\":[{\"icon\":\"http://gs2-sec.ww.prod.dl.playstation.net/i/CUSA00572/icon0.png\",\"type\":\"512x512\"}]}";
            return true;
        }
        if (url.find("gs2-sec.ww.prod.dl.playstation.net") != std::string::npos) {
            out = samplePng;
            return true;
        }
        return false;
    });

    // Dead archive.org icon URL must bypass 401 host, resolve via Sony TMDB2, and decode tiles
    cache.RequestOrGet(deadArchiveUrl, 0, 0, "CUSA10812");
    std::shared_ptr<const smkd::CoverImages> resolvedArchive;
    for (int w = 0; w < 50; ++w) {
        resolvedArchive = cache.RequestOrGet(deadArchiveUrl, 0, 0, "CUSA10812");
        if (resolvedArchive) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    assert(resolvedArchive != nullptr);
    assert(resolvedArchive->tile.width == smkd::CoverCache::kTileW);
    assert(resolvedArchive->detail.width == smkd::CoverCache::kDetailW);
    assert(!hitArchive);

    // Empty catalog cover_url still resolves from Title ID via TMDB2
    cache.RequestOrGet("", 1, 1, "CUSA00572");
    std::shared_ptr<const smkd::CoverImages> resolvedTidOnly;
    for (int w = 0; w < 50; ++w) {
        resolvedTidOnly = cache.RequestOrGet("", 1, 1, "CUSA00572");
        if (resolvedTidOnly) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    assert(resolvedTidOnly != nullptr);

    // Flood > 64 queued requests; evicted items must remain re-requestable (not stuck in inFlightOrFailed_)
    std::atomic<bool> blockWorker{true};
    cache.SetMockFetch([&](const std::string&, std::string& out) -> bool {
        while (blockWorker.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        out = samplePng;
        return true;
    });
    const std::string floodedUrl = "https://covers.example.com/flood_10.png";
    for (int i = 0; i < 160; ++i) {
        const std::string fUrl = "https://covers.example.com/flood_" + std::to_string(i) + ".png";
        std::remove(smkd::CoverCache::DiskCachePath(covDir, fUrl).c_str());
        cache.RequestOrGet(fUrl, i, i);
    }
    blockWorker.store(false);
    // Wait until workers drain queued items, then re-request flood_10 (evicted by queue cap)
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    std::shared_ptr<const smkd::CoverImages> refetched;
    for (int w = 0; w < 50; ++w) {
        refetched = cache.RequestOrGet(floodedUrl, 10, 10);
        if (refetched) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    assert(refetched != nullptr);

    cache.Shutdown();
    std::printf("CoverCache Sony TMDB2 fallback and queue eviction tests PASSED\n");
}

void TestDownloaderResumeMismatchShaAndBackoff() {
    smkd::EnsureDirectoryTree("build/host/dl_test");
    smkd::ResetAdaptiveHostProfiles();

    // Build a valid 3 MB mock PKG payload ("\x7FCNT" + pattern)
    std::string payload(3ull * 1024 * 1024, 'P');
    payload[0] = 0x7F; payload[1] = 'C'; payload[2] = 'N'; payload[3] = 'T';
    const std::string expectedSha = smkd::Sha256HexString(payload);

    const std::string url = "https://cdn.example.com/pkg/game.pkg";
    const std::string dest = "build/host/dl_test/game.pkg";
    std::remove(dest.c_str());
    std::remove((dest + ".part").c_str());
    std::remove((dest + ".part.meta").c_str());

    // 1. Seed a stale partial file with mismatched ETag -> must discard and restart clean from 0
    smkd::WriteWholeFile(dest + ".part", std::string(4096, 'Z'));
    smkd::WriteWholeFile(dest + ".part.meta", "{\"url\":\"https://cdn.example.com/pkg/game.pkg\",\"etag\":\"\\\"old\\\"\",\"totalBytes\":3145728}");

    bool injected429 = false;
    smkd::DownloadSetMockRangeTransport([&](const std::string&, uint64_t rs, uint64_t re, bool headOnly) -> smkd::RangeResponse {
        smkd::RangeResponse r;
        r.etag = "\"new-v2\"";
        r.totalLength = payload.size();
        if (headOnly) {
            r.ok = true;
            r.status = 200;
            return r;
        }
        if (!injected429 && rs == 0) {
            injected429 = true;
            r.ok = false;
            r.status = 429;
            r.error = "HTTP 429";
            return r;
        }
        const uint64_t end = std::min<uint64_t>(re, payload.size() - 1);
        r.ok = true;
        r.status = 206;
        char cr[96];
        std::snprintf(cr, sizeof(cr), "bytes %llu-%llu/%zu",
                      static_cast<unsigned long long>(rs), static_cast<unsigned long long>(end), payload.size());
        r.contentRange = cr;
        r.body = payload.substr(static_cast<size_t>(rs), static_cast<size_t>(end - rs + 1));
        return r;
    });

    std::atomic<bool> pauseFlag{false}, cancelFlag{false};
    smkd::DownloadProgressInfo prog{};
    auto res1 = smkd::DownloadFileWithResume(url, dest, expectedSha, "", 16, pauseFlag, cancelFlag, prog);
    // First attempt hit 429 at piece 0 and backed off 4 -> 2 connections
    assert(!res1.ok && res1.errorCat == smkd::ErrorCategory::Network);
    assert(smkd::GetAdaptiveHostConnections(url) == 2);

    // Retry completes cleanly and verifies SHA-256
    auto res2 = smkd::DownloadFileWithResume(url, dest, expectedSha, "", 16, pauseFlag, cancelFlag, prog);
    assert(res2.ok && prog.downloadedBytes == payload.size());
    assert(smkd::IsValidPkgMagic(dest));

    // 2. SHA-256 mismatch must reject and delete output file
    std::remove(dest.c_str());
    auto resBadSha = smkd::DownloadFileWithResume(url, dest, std::string(64, '0'), "", 16, pauseFlag, cancelFlag, prog);
    assert(!resBadSha.ok && resBadSha.errorCat == smkd::ErrorCategory::Hash);
    std::string checkGone;
    assert(!smkd::ReadWholeFile(dest, checkGone));

    // 3. Valid 206 resume from paused .part
    smkd::WriteWholeFile(dest + ".part", payload.substr(0, 1024));
    smkd::WriteWholeFile(dest + ".part.meta", "{\"url\":\"https://cdn.example.com/pkg/game.pkg\",\"etag\":\"\\\"new-v2\\\"\",\"totalBytes\":3145728}");
    auto resResume = smkd::DownloadFileWithResume(url, dest, expectedSha, "", 16, pauseFlag, cancelFlag, prog);
    assert(resResume.ok);

    smkd::DownloadSetMockRangeTransport(nullptr);
    std::printf("Downloader 206/ETag resume, 429 backoff, and SHA-256 verify tests PASSED\n");
}

void TestQueueOrphanCleanupSpaceAnd0x80990033Fallback() {
    const std::string qData = "build/host/queue_test_data";
    const std::string intDl = qData + "/dl_int";
    const std::string usbDl = qData + "/dl_usb";
    std::remove((qData + "/queue.json").c_str());
    smkd::EnsureDirectoryTree(intDl);
    smkd::EnsureDirectoryTree(usbDl);

    // Seed orphaned .part file before QueueManager::Init
    const std::string orphan = intDl + "/orphan_dead.pkg.part";
    smkd::WriteWholeFile(orphan, "dead");

    std::string pkgPayload(256 * 1024, 'K');
    pkgPayload[0] = 0x7F; pkgPayload[1] = 'C'; pkgPayload[2] = 'N'; pkgPayload[3] = 'T';

    smkd::DownloadSetMockRangeTransport([&](const std::string&, uint64_t rs, uint64_t re, bool headOnly) -> smkd::RangeResponse {
        smkd::RangeResponse r;
        r.etag = "\"pkg1\"";
        r.totalLength = pkgPayload.size();
        if (headOnly) { r.ok = true; r.status = 200; return r; }
        const uint64_t end = std::min<uint64_t>(re, pkgPayload.size() - 1);
        r.ok = true; r.status = 206;
        char cr[96];
        std::snprintf(cr, sizeof(cr), "bytes %llu-%llu/%zu",
                      static_cast<unsigned long long>(rs), static_cast<unsigned long long>(end), pkgPayload.size());
        r.contentRange = cr;
        r.body = pkgPayload.substr(static_cast<size_t>(rs), static_cast<size_t>(end - rs + 1));
        return r;
    });

    smkd::QueueManager qm;
    qm.Init(qData, "", 8, intDl, usbDl);
    std::string orphanCheck;
    assert(!smkd::ReadWholeFile(orphan, orphanCheck)); // orphan cleaned at startup

    bool saw0x80990033 = false;
    bool sawLocalInstall = false;
    smkd::QueueHooks hooks;
    hooks.freeSpace = [](const std::string&) -> uint64_t { return 50ull * 1024 * 1024 * 1024; };
    hooks.isValidPkg = [](const std::string& p) { return smkd::IsValidPkgMagic(p); };
    hooks.registerRemote = [&](const smkd::QueueItem&) {
        saw0x80990033 = true;
        smkd::InstallRegisterResult r;
        r.ok = false;
        r.needsLocalDownload = true;
        r.rawCode = smkd::kBgftNotSupportedExtension;
        r.errorCat = smkd::ErrorCategory::BgftCode;
        r.message = "0x80990033";
        return r;
    };
    hooks.registerLocal = [&](const smkd::QueueItem&, const std::string& p) {
        sawLocalInstall = smkd::IsValidPkgMagic(p);
        smkd::InstallRegisterResult r;
        r.ok = true;
        r.taskId = 77;
        return r;
    };
    hooks.pollTask = [](int) {
        smkd::InstallPollInfo p;
        p.active = true;
        p.completed = true;
        p.percent = 100;
        return p;
    };
    qm.SetHooks(hooks);

    const uint64_t id = qm.EnqueueDirect("CUSA99999", "GitHub Release Homebrew",
                                         "https://github.com/user/repo/releases/download/v1/app.pkg",
                                         "", "", pkgPayload.size(), "homebrew", smkd::QueueDest::Internal, true, false);
    for (int i = 0; i < 100; ++i) {
        auto snap = qm.Snapshot();
        if (!snap.empty() && snap[0].phase == smkd::QueuePhase::Completed) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    auto snap = qm.Snapshot();
    assert(snap.size() == 1 && snap[0].id == id && snap[0].phase == smkd::QueuePhase::Completed);
    assert(saw0x80990033 && sawLocalInstall);

    // No-space refusal test
    hooks.freeSpace = [](const std::string&) -> uint64_t { return 1024ull; }; // 1 KB free
    qm.SetHooks(hooks);
    const uint64_t failId = qm.EnqueueDirect("CUSA99999", "GitHub Release Homebrew",
                                             "https://example.com/huge.pkg", "", "",
                                             10ull * 1024 * 1024 * 1024, "games", smkd::QueueDest::Usb0, false, true);
    for (int i = 0; i < 100; ++i) {
        auto s2 = qm.Snapshot();
        if (s2.size() >= 2 && s2[1].phase == smkd::QueuePhase::Failed) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    auto s2 = qm.Snapshot();
    assert(s2.size() >= 2 && s2[1].id == failId && s2[1].phase == smkd::QueuePhase::Failed);
    assert(s2[1].errorCat == smkd::ErrorCategory::Disk);

    qm.Shutdown();
    smkd::DownloadSetMockRangeTransport(nullptr);
    std::printf("Queue orphan cleanup, 0x80990033 fallback, and disk-space refusal tests PASSED\n");
}

} // namespace

int main() {
    smkd::LogInit();
    TestCoverCacheLruAndDecode();
    TestCoverCacheTmdbFallbackAndQueueEviction();
    TestDownloaderResumeMismatchShaAndBackoff();
    TestQueueOrphanCleanupSpaceAnd0x80990033Fallback();
    std::printf("SmackdLibrary Milestone 4 download/covers/install tests PASSED\n");
    return 0;
}
