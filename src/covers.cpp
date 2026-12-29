// src/covers.cpp
// C++17 / Async cover image fetcher, Sony TMDB2 fallback, SHA-256 disk cache, downscaler, and 64-entry LRU / PS4 + Host / SmackdLibrary target
#include "covers.hpp"
#include "http.hpp"
#include "log.hpp"
#include "sha256.hpp"
#include "system.hpp"
#include "cJSON.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef __ORBIS__
#include <curl/curl.h>
#include <orbis/NetCtl.h>
#include <sys/socket.h>
#endif

namespace smkd {
namespace {

constexpr uint8_t kTmdbHmacKey[64] = {
    0xF5, 0xDE, 0x66, 0xD2, 0x68, 0x0E, 0x25, 0x5B, 0x2D, 0xF7, 0x9E, 0x74, 0xF8, 0x90, 0xEB, 0xF3,
    0x49, 0x26, 0x2F, 0x61, 0x8B, 0xCA, 0xE2, 0xA9, 0xAC, 0xCD, 0xEE, 0x51, 0x56, 0xCE, 0x8D, 0xF2,
    0xCD, 0xF2, 0xD4, 0x8C, 0x71, 0x17, 0x3C, 0xDC, 0x25, 0x94, 0x46, 0x5B, 0x87, 0x40, 0x5D, 0x19,
    0x7C, 0xF1, 0xAE, 0xD3, 0xB7, 0xE9, 0x67, 0x1E, 0xEB, 0x56, 0xCA, 0x67, 0x53, 0xC2, 0xE6, 0xB0
};

inline uint32_t Sha1RotL(uint32_t x, unsigned n) {
    return (x << n) | (x >> (32u - n));
}

void Sha1Raw(const uint8_t* data, size_t len, uint8_t outDigest[20]) {
    uint32_t h0 = 0x67452301u;
    uint32_t h1 = 0xEFCDAB89u;
    uint32_t h2 = 0x98BADCFEu;
    uint32_t h3 = 0x10325476u;
    uint32_t h4 = 0xC3D2E1F0u;

    uint8_t block[64]{};
    size_t pos = 0;
    auto processBlock = [&](const uint8_t* b) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(b[i * 4]) << 24) |
                   (static_cast<uint32_t>(b[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(b[i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(b[i * 4 + 3]);
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = Sha1RotL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }
        uint32_t a = h0, b0 = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20) {
                f = (b0 & c) | ((~b0) & d);
                k = 0x5A827999u;
            } else if (i < 40) {
                f = b0 ^ c ^ d;
                k = 0x6ED9EBA1u;
            } else if (i < 60) {
                f = (b0 & c) | (b0 & d) | (c & d);
                k = 0x8F1BBCDCu;
            } else {
                f = b0 ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            const uint32_t temp = Sha1RotL(a, 5) + f + e + k + w[i];
            e = d; d = c; c = Sha1RotL(b0, 30); b0 = a; a = temp;
        }
        h0 += a; h1 += b0; h2 += c; h3 += d; h4 += e;
    };

    for (size_t i = 0; i < len; ++i) {
        block[pos++] = data[i];
        if (pos == 64) {
            processBlock(block);
            pos = 0;
        }
    }
    block[pos++] = 0x80u;
    if (pos > 56) {
        while (pos < 64) block[pos++] = 0;
        processBlock(block);
        pos = 0;
    }
    while (pos < 56) block[pos++] = 0;
    const uint64_t totalBits = static_cast<uint64_t>(len) * 8ull;
    for (int i = 0; i < 8; ++i) {
        block[56 + i] = static_cast<uint8_t>((totalBits >> ((7 - i) * 8)) & 0xFFu);
    }
    processBlock(block);

    const uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        outDigest[i * 4] = static_cast<uint8_t>((hs[i] >> 24) & 0xFFu);
        outDigest[i * 4 + 1] = static_cast<uint8_t>((hs[i] >> 16) & 0xFFu);
        outDigest[i * 4 + 2] = static_cast<uint8_t>((hs[i] >> 8) & 0xFFu);
        outDigest[i * 4 + 3] = static_cast<uint8_t>(hs[i] & 0xFFu);
    }
}

std::string TmdbHmacSha1UpperHex(const std::string& message) {
    std::vector<uint8_t> innerInput(64 + message.size(), 0);
    for (size_t i = 0; i < 64; ++i) {
        innerInput[i] = static_cast<uint8_t>(kTmdbHmacKey[i] ^ 0x36u);
    }
    std::memcpy(innerInput.data() + 64, message.data(), message.size());
    uint8_t innerDigest[20]{};
    Sha1Raw(innerInput.data(), innerInput.size(), innerDigest);

    uint8_t outerInput[64 + 20]{};
    for (size_t i = 0; i < 64; ++i) {
        outerInput[i] = static_cast<uint8_t>(kTmdbHmacKey[i] ^ 0x5Cu);
    }
    std::memcpy(outerInput + 64, innerDigest, 20);
    uint8_t outerDigest[20]{};
    Sha1Raw(outerInput, sizeof(outerInput), outerDigest);

    char hex[41];
    for (int i = 0; i < 20; ++i) {
        std::snprintf(hex + i * 2, 3, "%02X", outerDigest[i]);
    }
    hex[40] = '\0';
    return hex;
}

bool IsStandardPs4TitleId(const std::string& id, std::string& outUpper) {
    if (id.size() != 9) {
        return false;
    }
    outUpper.resize(9);
    for (int i = 0; i < 4; ++i) {
        const unsigned char ch = static_cast<unsigned char>(id[static_cast<size_t>(i)]);
        if (!std::isalpha(ch)) {
            return false;
        }
        outUpper[static_cast<size_t>(i)] = static_cast<char>(std::toupper(ch));
    }
    for (int i = 4; i < 9; ++i) {
        const unsigned char ch = static_cast<unsigned char>(id[static_cast<size_t>(i)]);
        if (!std::isdigit(ch)) {
            return false;
        }
        outUpper[static_cast<size_t>(i)] = static_cast<char>(ch);
    }
    return true;
}

bool IsKnownBrokenCoverHost(const std::string& url) {
    // archive.org icon mirrors currently return HTTP 401/403 for bulk catalog assets.
    return url.find("archive.org/0/items/ps4-fpkg") != std::string::npos ||
           url.find("archive.org/download/ps4-fpkg") != std::string::npos;
}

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

std::string CoverCache::Tmdb2MetadataUrl(const std::string& titleId) {
    std::string upper;
    if (!IsStandardPs4TitleId(titleId, upper)) {
        return "";
    }
    const std::string npTid = upper + "_00";
    const std::string hmacHex = TmdbHmacSha1UpperHex(npTid);
    return "https://tmdb.np.dl.playstation.net/tmdb2/" + npTid + "_" + hmacHex + "/" + npTid + ".json";
}

std::shared_ptr<const CoverImages> CoverCache::RequestOrGet(const std::string& url,
                                                            int gridIdx,
                                                            int focusIdx,
                                                            const std::string& titleId) {
    focusIdx_.store(focusIdx);
    const std::string cacheKey = !url.empty() ? url : (!titleId.empty() ? ("tid://" + titleId) : "");
    if (cacheKey.empty()) {
        return nullptr;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    auto it = lru_.find(cacheKey);
    if (it != lru_.end()) {
        return it->second;
    }
    if (inFlightOrFailed_.find(cacheKey) != inFlightOrFailed_.end()) {
        return nullptr; // already queued or permanently failed; keep showing placeholder with no flicker
    }
    while (queue_.size() >= kMaxLruEntries) {
        inFlightOrFailed_.erase(queue_.front().cacheKey);
        queue_.pop_front();
    }
    inFlightOrFailed_[cacheKey] = 1;
    queue_.push_back({cacheKey, url, titleId, gridIdx});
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
        curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "");
        curl_easy_setopt(h, CURLOPT_SOCKOPTFUNCTION, OnCoverSockOpt);
        curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, OnCoverWrite);
        curl_easy_setopt(h, CURLOPT_WRITEDATA, &ctx);

        OrbisNetCtlInfo proxyCfg{};
        if (sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_HTTP_PROXY_CONFIG, &proxyCfg) == 0 && proxyCfg.http_proxy_config == 1) {
            OrbisNetCtlInfo proxyHost{}, proxyPort{};
            if (sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_HTTP_PROXY_SERVER, &proxyHost) == 0 &&
                sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_HTTP_PROXY_PORT, &proxyPort) == 0 &&
                proxyHost.http_proxy_server[0] != '\0') {
                curl_easy_setopt(h, CURLOPT_PROXY, proxyHost.http_proxy_server);
                curl_easy_setopt(h, CURLOPT_PROXYPORT, static_cast<long>(proxyPort.http_proxy_port));
            }
        }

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

bool CoverCache::FetchTmdb2CoverBytes(const std::string& titleId, std::string& outBytes) {
    outBytes.clear();
    const std::string metaUrl = Tmdb2MetadataUrl(titleId);
    if (metaUrl.empty()) {
        return false;
    }

    std::string jsonBody;
    if (!FetchCoverBytes(metaUrl, jsonBody) || jsonBody.empty()) {
        return false;
    }

    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(
        cJSON_ParseWithLength(jsonBody.c_str(), jsonBody.size()), cJSON_Delete);
    if (!root || !cJSON_IsObject(root.get())) {
        return false;
    }

    std::string iconUrl;
    const cJSON* icons = cJSON_GetObjectItemCaseSensitive(root.get(), "icons");
    if (cJSON_IsArray(icons)) {
        for (const cJSON* item = icons->child; item; item = item->next) {
            if (!cJSON_IsObject(item)) {
                continue;
            }
            const cJSON* icon = cJSON_GetObjectItemCaseSensitive(item, "icon");
            if (cJSON_IsString(icon) && icon->valuestring && icon->valuestring[0] != '\0') {
                iconUrl = icon->valuestring;
                const cJSON* type = cJSON_GetObjectItemCaseSensitive(item, "type");
                if (cJSON_IsString(type) && type->valuestring && std::strcmp(type->valuestring, "512x512") == 0) {
                    break;
                }
            }
        }
    }
    if (iconUrl.empty()) {
        const cJSON* bg = cJSON_GetObjectItemCaseSensitive(root.get(), "backgroundImage");
        if (cJSON_IsString(bg) && bg->valuestring && bg->valuestring[0] != '\0') {
            iconUrl = bg->valuestring;
        }
    }
    if (iconUrl.empty()) {
        return false;
    }
    return FetchCoverBytes(iconUrl, outBytes);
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

        const std::string path = DiskCachePath(cacheDir_, job.cacheKey);
        std::string rawBytes;
        ImageBuffer full;
        bool decoded = false;

        if (ReadWholeFile(path, rawBytes) && !rawBytes.empty() && rawBytes.size() <= kMaxDownloadBytes) {
            decoded = DecodePngOrJpg(rawBytes.data(), rawBytes.size(), full);
            if (!decoded) {
                std::remove(path.c_str());
                rawBytes.clear();
            }
        }

        auto tryFetchAndDecode = [&](auto&& fetchFn) -> bool {
            rawBytes.clear();
            if (!fetchFn(rawBytes) || rawBytes.empty() || rawBytes.size() > kMaxDownloadBytes) {
                return false;
            }
            if (!DecodePngOrJpg(rawBytes.data(), rawBytes.size(), full)) {
                return false;
            }
            WriteWholeFile(path, rawBytes);
            return true;
        };

        const bool skipBrokenPrimary = !job.url.empty() && IsKnownBrokenCoverHost(job.url);
        if (!decoded && !job.url.empty() && !skipBrokenPrimary) {
            decoded = tryFetchAndDecode([&](std::string& out) { return FetchCoverBytes(job.url, out); });
        }
        if (!decoded && !job.titleId.empty()) {
            decoded = tryFetchAndDecode([&](std::string& out) { return FetchTmdb2CoverBytes(job.titleId, out); });
        }
        if (!decoded && skipBrokenPrimary) {
            decoded = tryFetchAndDecode([&](std::string& out) { return FetchCoverBytes(job.url, out); });
        }

        if (decoded) {
            auto imgs = std::make_shared<CoverImages>();
            imgs->tile = DownscaleBilinear(full, kTileW, kTileH);
            imgs->detail = DownscaleBilinear(full, kDetailW, kDetailH);
            imgs->lastGridIdx = job.gridIdx;
            // Full decoded buffer & rawBytes freed on scope exit; only compact downscaled tiles kept.
            InsertWithLruEviction(job.cacheKey, imgs, job.gridIdx);
        } else {
            std::lock_guard<std::mutex> lock(mutex_);
            inFlightOrFailed_[job.cacheKey] = 2;
        }
    }
}

} // namespace smkd
