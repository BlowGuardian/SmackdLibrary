// src/http.hpp
// C++17 / libcurl + mbedTLS HTTP fetcher with conditional cache and stale fallback / PS4 + Host / SmackdLibrary target
#pragma once

#include "sources.hpp"
#include <cstdint>
#include <functional>
#include <string>

namespace smkd {

constexpr size_t kMaxHttpResponseBytes = 8ull * 1024ull * 1024ull; // 8 MB cap per source

struct HttpFetchResult {
    bool ok = false;
    long httpStatus = 0;
    bool fromCache = false;
    bool staleCache = false;
    std::string body;
    std::string etag;
    std::string lastModified;
    std::string error;
};

struct HttpRequestHeaders {
    std::string ifNoneMatch;
    std::string ifModifiedSince;
};

using HttpTransportFn = std::function<bool(const std::string& url,
                                           const HttpRequestHeaders& reqHeaders,
                                           long& outStatus,
                                           std::string& outBody,
                                           std::string& outEtag,
                                           std::string& outLastModified,
                                           std::string& outError)>;

void HttpSetMockTransport(HttpTransportFn fn);
bool EnsurePs4NetworkInit();

// Fetch source with conditional cache (ETag / Last-Modified, 304 hit, 2 retries w/ exponential backoff, stale cache fallback).
HttpFetchResult FetchSourceWithCache(const CatalogSource& src, const std::string& cacheDir, const std::string& caFile);
void ClearSourceCache(const std::string& cacheDir, const CatalogSource& src);

} // namespace smkd
