// src/downloader.hpp
// C++17 / Adaptive parallel ranged HTTP downloader with 206 Content-Range/ETag resume, .part atomic rename, and SHA-256 verify / PS4 + Host / SmackdLibrary target
#pragma once

#include "errors.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace smkd {

struct DownloadProgressInfo {
    uint64_t downloadedBytes = 0;
    uint64_t totalBytes = 0;
    uint64_t speedBps = 0;
    uint32_t etaSeconds = 0;
    int activeConnections = 0;
};

struct DownloadResult {
    bool ok = false;
    bool paused = false;
    bool cancelled = false;
    long httpStatus = 0;
    ErrorCategory errorCat = ErrorCategory::None;
    std::string errorMessage;
    std::string finalPath;
};

struct RangeResponse {
    bool ok = false;
    long status = 0;
    uint64_t totalLength = 0;
    std::string contentRange;
    std::string etag;
    std::string body;
    std::string error;
};

// Mock hook for unit testing ranged download, 206/ETag/Content-Range validation, and 429/5xx backoff.
using DownloadRangeFn = std::function<RangeResponse(const std::string& url,
                                                    uint64_t rangeStart,
                                                    uint64_t rangeEnd,
                                                    bool headOnly)>;

void DownloadSetMockRangeTransport(DownloadRangeFn fn);

// Adaptive per-host connection count (starts at 4, ceiling 16, backs off on 429/5xx).
int GetAdaptiveHostConnections(const std::string& url);
void ResetAdaptiveHostProfiles();

// Parses HTTP Content-Range "bytes start-end/total" -> true if valid and start matches expectedStart.
bool ValidateContentRange(const std::string& header, uint64_t expectedStart, uint64_t& outEnd, uint64_t& outTotal);

// Downloads url -> destPath via destPath + ".part", validating 206/Content-Range/ETag on resume,
// atomic rename on completion, and optional SHA-256 verification (reject & delete on mismatch).
DownloadResult DownloadFileWithResume(const std::string& url,
                                      const std::string& destPath,
                                      const std::string& expectedSha256,
                                      const std::string& caFile,
                                      int maxConnectionsCap,
                                      std::atomic<bool>& pauseFlag,
                                      std::atomic<bool>& cancelFlag,
                                      DownloadProgressInfo& progressOut);

} // namespace smkd
