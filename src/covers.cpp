// src/covers.cpp
// C++17 / Async cover image fetcher, SHA-256 disk cache, downscaler, and 64-entry furthest-from-focus LRU / PS4 + Host / SmackdLibrary target
#include "covers.hpp"
#include "http.hpp"
#include "log.hpp"
#include "sha256.hpp"
#include "system.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#ifdef __ORBIS__
#include <curl/curl.h>
#include <sys/socket.h>
#endif

namespace smkd {
namespace {

#ifdef __ORBIS__
struct CoverCurlCtx {
    std::string* out = nullptr;
    bool overflow = false;
};

size_t OnCoverWrite(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* ctx = static_cast<CoverCurlCtx*>(userdata);
    const size_t n = size * nmemb;
    if (ctx->out->size() + n > CoverCache::kMaxDownloadBytes) {
        ctx->overflow = true;
        return 0;
    }
    ctx->out->append(ptr, n);
    return n;
}

int OnCoverSockOpt(void*, curl_socket_t fd, curlsocktype) {
    constexpr int kSoNoSigpipe = 0x0800;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, kSoNoSigpipe, &one, sizeof(one));
    return CURL_SOCKOPT_OK;
}
#endif

} // namespace

CoverCache::~CoverCache() {
    Shutdown();
}

void CoverCache::Init(const std::string& cacheDir, const std::string& caFile) {
    Shutdown();
    cacheDir_ = cacheDir;
    caFile_ = caFile;
    EnsureDirectoryTree(cacheDir_);
    stop_.store(false);
    started_ = true;
    for (int i = 0; i < kWorkerCount; ++i) {
        workers_.emplace_back(&CoverCache::WorkerLoop, this);
    }
}

void CoverCache::Shutdown() {
    if (!started_) return;
    stop_.store(true);
    cv_.notify_all();
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
    workers_.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.clear();
    inFlightOrFailed_.clear();
    lru_.clear();
    started_ = false;
}

void CoverCache::SetMockFetch(CoverFetchFn fn) {
    std::lock_guard<std::mutex> lock(mutex_);
    mockFetch_ = std::move(fn);
}

std::string CoverCache::DiskCachePath(const std::string& cacheDir, const std::string& url) {
    return cacheDir + "/" + Sha256HexString(url) + ".img";
}

void CoverCache::UpdateFocus(int focusIdx) {
    focusIdx_.store(focusIdx);
}

size_t CoverCache::CachedCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lru_.size();
}

std::shared_ptr<const CoverImages> CoverCache::RequestOrGet(const std::string& url, int gridIdx, int focusIdx) {
    focusIdx_.store(focusIdx);
    if (url.empty()) {
        return nullptr;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    auto it = lru_.find(url);
    if (it != lru_.end()) {
        return it->second;
    }
    if (inFlightOrFailed_.find(url) != inFlightOrFailed_.end()) {
        return nullptr; // already queued or permanently failed; keep showing placeholder with no flicker
    }
    if (queue_.size() > 64) {
        queue_.pop_front();
    }
    inFlightOrFailed_[url] = 1;
    queue_.push_back({url, gridIdx});
    cv_.notify_one();
    return nullptr;
}

ImageBuffer CoverCache::DownscaleBilinear(const ImageBuffer& src, int dstW, int dstH) {
    ImageBuffer out;
    if (src.width <= 0 || src.height <= 0 || src.pixels.empty() || dstW <= 0 || dstH <= 0) {
        return out;
    }
    out.width = dstW;
    out.height = dstH;
    out.pixels.resize(static_cast<size_t>(dstW) * dstH);

    for (int y = 0; y < dstH; ++y) {
        const float fy = (static_cast<float>(y) + 0.5f) * static_cast<float>(src.height) / static_cast<float>(dstH) - 0.5f;
        const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, src.height - 1);
        const int y1 = std::min(src.height - 1, y0 + 1);
        const float wy = std::clamp(fy - static_cast<float>(y0), 0.0f, 1.0f);

        for (int x = 0; x < dstW; ++x) {
            const float fx = (static_cast<float>(x) + 0.5f) * static_cast<float>(src.width) / static_cast<float>(dstW) - 0.5f;
            const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, src.width - 1);
            const int x1 = std::min(src.width - 1, x0 + 1);
            const float wx = std::clamp(fx - static_cast<float>(x0), 0.0f, 1.0f);

            const uint32_t c00 = src.pixels[static_cast<size_t>(y0) * src.width + x0];
            const uint32_t c10 = src.pixels[static_cast<size_t>(y0) * src.width + x1];
            const uint32_t c01 = src.pixels[static_cast<size_t>(y1) * src.width + x0];
            const uint32_t c11 = src.pixels[static_cast<size_t>(y1) * src.width + x1];

            auto interp = [&](int shift) -> uint32_t {
                const float v00 = static_cast<float>((c00 >> shift) & 0xFFu);
                const float v10 = static_cast<float>((c10 >> shift) & 0xFFu);
                const float v01 = static_cast<float>((c01 >> shift) & 0xFFu);
                const float v11 = static_cast<float>((c11 >> shift) & 0xFFu);
                const float top = v00 + (v10 - v00) * wx;
                const float bot = v01 + (v11 - v01) * wx;
                return static_cast<uint32_t>(std::clamp(static_cast<int>(top + (bot - top) * wy + 0.5f), 0, 255));
            };
            out.pixels[static_cast<size_t>(y) * dstW + x] =
                (interp(24) << 24) | (interp(16) << 16) | (interp(8) << 8) | interp(0);
        }
    }
    return out;
}

bool CoverCache::FetchCoverBytes(const std::string& url, std::string& outBytes) {
    outBytes.clear();
    CoverFetchFn fn;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        fn = mockFetch_;
    }
    if (fn) {
        if (!fn(url, outBytes)) {
            return fn(url, outBytes); // 1 retry
        }
        return outBytes.size() <= kMaxDownloadBytes;
    }

#ifdef __ORBIS__
    EnsurePs4NetworkInit();
    for (int attempt = 0; attempt < 2; ++attempt) {
        outBytes.clear();
        CURL* h = curl_easy_init();
        if (!h) return false;
        CoverCurlCtx ctx{&outBytes, false};
        curl_easy_setopt(h, CURLOPT_URL, url.c_str());
        curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(h, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
        curl_easy_setopt(h, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
        curl_easy_setopt(h, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
        curl_easy_setopt(h, CURLOPT_USERAGENT, "SmackdLibrary/01.00 (PS4)");
        curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(h, CURLOPT_MAXREDIRS, 8L);
        curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 6L);
        curl_easy_setopt(h, CURLOPT_TIMEOUT, 6L);
        curl_easy_setopt(h, CURLOPT_SOCKOPTFUNCTION, OnCoverSockOpt);
        curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, OnCoverWrite);
        curl_easy_setopt(h, CURLOPT_WRITEDATA, &ctx);
        const bool strict = (attempt == 0) && !caFile_.empty() && FileExists(caFile_);
        if (strict) {
            curl_easy_setopt(h, CURLOPT_CAINFO, caFile_.c_str());
            curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L);
            curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L);
        } else {
            curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 0L);
        }
        const CURLcode rc = curl_easy_perform(h);
        long code = 0;
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
        curl_easy_cleanup(h);
        if (rc == CURLE_OK && code >= 200 && code < 300 && !ctx.overflow && !outBytes.empty()) {
            return true;
        }
    }
#endif
    return false;
}

void CoverCache::InsertWithLruEviction(const std::string& url, std::shared_ptr<const CoverImages> img, int gridIdx) {
    std::lock_guard<std::mutex> lock(mutex_);
    inFlightOrFailed_.erase(url);

    if (lru_.size() >= kMaxLruEntries && lru_.find(url) == lru_.end()) {
        const int curFocus = focusIdx_.load();
        auto worstIt = lru_.begin();
        int worstDist = -1;
        for (auto it = lru_.begin(); it != lru_.end(); ++it) {
            const int dist = std::abs(it->second->lastGridIdx - curFocus);
            if (dist > worstDist) {
                worstDist = dist;
                worstIt = it;
            }
        }
        if (worstIt != lru_.end()) {
            lru_.erase(worstIt);
        }
    }

    auto mutableImg = std::const_pointer_cast<CoverImages>(img);
    mutableImg->lastGridIdx = gridIdx;
    lru_[url] = std::move(mutableImg);
}

void CoverCache::WorkerLoop() {
    for (;;) {
        PendingJob job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [&]() { return stop_.load() || !queue_.empty(); });
            if (stop_.load()) {
                return;
            }
            job = std::move(queue_.back()); // LIFO prefers most recently visible focus
            queue_.pop_back();
        }

        const std::string path = DiskCachePath(cacheDir_, job.url);
        std::string rawBytes;
        bool loaded = ReadWholeFile(path, rawBytes) && !rawBytes.empty() && rawBytes.size() <= kMaxDownloadBytes;
        if (!loaded) {
            if (FetchCoverBytes(job.url, rawBytes) && !rawBytes.empty() && rawBytes.size() <= kMaxDownloadBytes) {
                WriteWholeFile(path, rawBytes);
                loaded = true;
            }
        }

        ImageBuffer full;
        if (loaded && DecodePngOrJpg(rawBytes.data(), rawBytes.size(), full)) {
            auto imgs = std::make_shared<CoverImages>();
            imgs->tile = DownscaleBilinear(full, kTileW, kTileH);
            imgs->detail = DownscaleBilinear(full, kDetailW, kDetailH);
            imgs->lastGridIdx = job.gridIdx;
            // Full decoded buffer & rawBytes freed on scope exit; only compact downscaled tiles kept.
            InsertWithLruEviction(job.url, imgs, job.gridIdx);
        } else {
            std::lock_guard<std::mutex> lock(mutex_);
            inFlightOrFailed_[job.url] = 2;
        }
    }
}

} // namespace smkd
