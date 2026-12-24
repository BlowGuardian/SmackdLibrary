// src/covers.hpp
// C++17 / Async cover image fetcher, SHA-256 disk cache, downscaler, and 64-entry furthest-from-focus LRU / PS4 + Host / SmackdLibrary target
#pragma once

#include "canvas.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace smkd {

struct CoverImages {
    ImageBuffer tile;   // 164x146 downscaled for grid
    ImageBuffer detail; // 156x156 downscaled for detail panel
    int lastGridIdx = 0;
};

using CoverFetchFn = std::function<bool(const std::string& url, std::string& outBytes)>;

class CoverCache {
public:
    static constexpr size_t kMaxLruEntries = 64;
    static constexpr size_t kMaxDownloadBytes = 2ull * 1024ull * 1024ull; // 2 MB cap
    static constexpr int kWorkerCount = 4;                                 // 4 concurrent fetches max
    static constexpr int kTileW = 164;
    static constexpr int kTileH = 146;
    static constexpr int kDetailW = 156;
    static constexpr int kDetailH = 156;

    CoverCache() = default;
    ~CoverCache();

    CoverCache(const CoverCache&) = delete;
    CoverCache& operator=(const CoverCache&) = delete;

    void Init(const std::string& cacheDir, const std::string& caFile);
    void Shutdown();
    void SetMockFetch(CoverFetchFn fn);

    // Non-blocking call from render thread: returns cached cover if ready, else queues background fetch/decode.
    // Returns nullptr when pending/failed (caller renders placeholder without flicker).
    std::shared_ptr<const CoverImages> RequestOrGet(const std::string& url,
                                                    int gridIdx,
                                                    int focusIdx,
                                                    const std::string& titleId = "");

    // Updates current focus for furthest-from-focus LRU eviction.
    void UpdateFocus(int focusIdx);

    size_t CachedCount() const;
    static std::string DiskCachePath(const std::string& cacheDir, const std::string& url);
    static std::string Tmdb2MetadataUrl(const std::string& titleId);

private:
    struct PendingJob {
        std::string cacheKey;
        std::string url;
        std::string titleId;
        int gridIdx = 0;
    };

    void WorkerLoop();
    void InsertWithLruEviction(const std::string& url, std::shared_ptr<const CoverImages> img, int gridIdx);
    static ImageBuffer DownscaleBilinear(const ImageBuffer& src, int dstW, int dstH);
    bool FetchCoverBytes(const std::string& url, std::string& outBytes);
    bool FetchTmdb2CoverBytes(const std::string& titleId, std::string& outBytes);

    std::string cacheDir_;
    std::string caFile_;
    std::atomic<bool> stop_{false};
    std::atomic<int> focusIdx_{0};
    bool started_ = false;

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<PendingJob> queue_;
    std::unordered_map<std::string, int> inFlightOrFailed_; // 1 = in-flight, 2 = failed
    std::unordered_map<std::string, std::shared_ptr<const CoverImages>> lru_;
    std::vector<std::thread> workers_;
    CoverFetchFn mockFetch_;
};

} // namespace smkd
