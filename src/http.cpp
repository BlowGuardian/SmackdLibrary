// src/http.cpp
// C++17 / libcurl + mbedTLS HTTP fetcher with conditional cache and stale fallback / PS4 + Host / SmackdLibrary target
#include "http.hpp"
#include "log.hpp"
#include "system.hpp"
#include "cJSON.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <thread>

#ifdef __ORBIS__
#include <curl/curl.h>
#include <orbis/Net.h>
#include <orbis/NetCtl.h>
#include <orbis/Sysmodule.h>
#include <sys/socket.h>
#endif

namespace smkd {
namespace {

std::mutex g_mockMutex;
HttpTransportFn g_mockTransport;

struct CacheMeta {
    std::string etag;
    std::string lastModified;
    uint64_t fetchedAt = 0;
    long httpStatus = 0;
    size_t byteCount = 0;
};

void LoadCacheMeta(const std::string& metaPath, CacheMeta& out) {
    out = CacheMeta{};
    std::string raw;
    if (!ReadWholeFile(metaPath, raw)) {
        return;
    }
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_ParseWithLength(raw.c_str(), raw.size()), cJSON_Delete);
    if (!root || !cJSON_IsObject(root.get())) {
        return;
    }
    auto str = [&](const char* k) -> std::string {
        const cJSON* it = cJSON_GetObjectItemCaseSensitive(root.get(), k);
        return (cJSON_IsString(it) && it->valuestring) ? it->valuestring : "";
    };
    out.etag = str("etag");
    out.lastModified = str("last_modified");
    if (const cJSON* fa = cJSON_GetObjectItemCaseSensitive(root.get(), "fetched_at"); cJSON_IsNumber(fa)) {
        out.fetchedAt = static_cast<uint64_t>(fa->valuedouble);
    }
    if (const cJSON* hs = cJSON_GetObjectItemCaseSensitive(root.get(), "http_status"); cJSON_IsNumber(hs)) {
        out.httpStatus = static_cast<long>(hs->valuedouble);
    }
    if (const cJSON* bc = cJSON_GetObjectItemCaseSensitive(root.get(), "byte_count"); cJSON_IsNumber(bc)) {
        out.byteCount = static_cast<size_t>(bc->valuedouble);
    }
}

void SaveCacheMeta(const std::string& metaPath, const CacheMeta& meta) {
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_CreateObject(), cJSON_Delete);
    if (!root) {
        return;
    }
    cJSON_AddStringToObject(root.get(), "etag", meta.etag.c_str());
    cJSON_AddStringToObject(root.get(), "last_modified", meta.lastModified.c_str());
    cJSON_AddNumberToObject(root.get(), "fetched_at", static_cast<double>(meta.fetchedAt));
    cJSON_AddNumberToObject(root.get(), "http_status", static_cast<double>(meta.httpStatus));
    cJSON_AddNumberToObject(root.get(), "byte_count", static_cast<double>(meta.byteCount));
    char* txt = cJSON_PrintUnformatted(root.get());
    if (txt) {
        WriteWholeFile(metaPath, txt);
        cJSON_free(txt);
    }
}

#ifdef __ORBIS__
std::mutex g_curlInitMutex;
std::mutex g_curlPerformMutex;
bool g_curlInitialized = false;
bool g_tlsInsecureFallback = false;

bool InitNetworkStackOnce() {
    std::lock_guard<std::mutex> lock(g_curlInitMutex);
    if (g_curlInitialized) {
        return true;
    }
    const uint32_t rNetMod = sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET);
    const uint32_t rCtlMod = sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NETCTL);
    const int32_t rNet = sceNetInit();
    const int32_t rCtl = sceNetCtlInit();
    const CURLcode rCurl = curl_global_init(CURL_GLOBAL_ALL);
    LogMessage(LogLevel::Info,
               "PS4 Net init: modNet=0x%08X modCtl=0x%08X sceNetInit=0x%08X sceNetCtlInit=0x%08X curl=%d",
               static_cast<unsigned>(rNetMod), static_cast<unsigned>(rCtlMod),
               static_cast<unsigned>(rNet), static_cast<unsigned>(rCtl), static_cast<int>(rCurl));
    g_curlInitialized = true;
    return true;
}

bool IsCurlTlsError(CURLcode rc) {
    return rc == CURLE_PEER_FAILED_VERIFICATION ||
           rc == CURLE_SSL_CACERT_BADFILE ||
           rc == CURLE_SSL_CONNECT_ERROR ||
           rc == CURLE_SSL_CIPHER;
}

struct CurlWriteCtx {
    std::string* body = nullptr;
    bool overflow = false;
};

size_t OnCurlWrite(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* ctx = static_cast<CurlWriteCtx*>(userdata);
    const size_t n = size * nmemb;
    if (ctx->body->size() + n > kMaxHttpResponseBytes) {
        ctx->overflow = true;
        return 0;
    }
    ctx->body->append(ptr, n);
    return n;
}

struct CurlHeaderCtx {
    std::string etag;
    std::string lastModified;
};

std::string TrimHttpVal(const char* s, size_t len) {
    std::string out(s, len);
    while (!out.empty() && (out.back() == '\r' || out.back() == '\n' || out.back() == ' ' || out.back() == '\t')) {
        out.pop_back();
    }
    size_t start = 0;
    while (start < out.size() && (out[start] == ' ' || out[start] == '\t')) {
        ++start;
    }
    return out.substr(start);
}

size_t OnCurlHeader(char* buffer, size_t size, size_t nitems, void* userdata) {
    const size_t len = size * nitems;
    auto* hdr = static_cast<CurlHeaderCtx*>(userdata);
    auto startsWithCI = [&](const char* prefix) -> bool {
        const size_t plen = std::strlen(prefix);
        if (len < plen) return false;
        for (size_t i = 0; i < plen; ++i) {
            char a = buffer[i];
            char b = prefix[i];
            if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
            if (a != b) return false;
        }
        return true;
    };
    if (startsWithCI("etag:")) {
        hdr->etag = TrimHttpVal(buffer + 5, len - 5);
    } else if (startsWithCI("last-modified:")) {
        hdr->lastModified = TrimHttpVal(buffer + 14, len - 14);
    }
    return len;
}

int OnSockOpt(void*, curl_socket_t fd, curlsocktype) {
    constexpr int kSoNoSigpipe = 0x0800;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, kSoNoSigpipe, &one, sizeof(one));
    return CURL_SOCKOPT_OK;
}

bool PerformCurlGet(const std::string& url,
                    const std::string& caFile,
                    const HttpRequestHeaders& reqHeaders,
                    long& outStatus,
                    std::string& outBody,
                    std::string& outEtag,
                    std::string& outLastModified,
                    std::string& outError) {
    InitNetworkStackOnce();
    outStatus = 0;
    outBody.clear();
    outEtag.clear();
    outLastModified.clear();
    outError.clear();

    const bool canVerify = !g_tlsInsecureFallback && !caFile.empty() && FileExists(caFile);
    const int maxTlsPass = canVerify ? 2 : 1;

    CURLcode rc = CURLE_FAILED_INIT;
    for (int tlsPass = 0; tlsPass < maxTlsPass; ++tlsPass) {
        const bool verifyPeer = canVerify && (tlsPass == 0);
        outBody.clear();
        outEtag.clear();
        outLastModified.clear();

        CURL* h = curl_easy_init();
        if (!h) {
            outError = "curl_easy_init failed";
            return false;
        }

        struct curl_slist* hdrs = nullptr;
        if (!reqHeaders.ifNoneMatch.empty()) {
            hdrs = curl_slist_append(hdrs, ("If-None-Match: " + reqHeaders.ifNoneMatch).c_str());
        }
        if (!reqHeaders.ifModifiedSince.empty()) {
            hdrs = curl_slist_append(hdrs, ("If-Modified-Since: " + reqHeaders.ifModifiedSince).c_str());
        }

        CurlWriteCtx wctx{&outBody, false};
        CurlHeaderCtx hctx{};

        curl_easy_setopt(h, CURLOPT_URL, url.c_str());
        curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(h, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
        curl_easy_setopt(h, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
        curl_easy_setopt(h, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
        curl_easy_setopt(h, CURLOPT_USERAGENT, "SmackdLibrary/01.00 (PS4)");
        curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(h, CURLOPT_MAXREDIRS, 10L);
        curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 20L);
        curl_easy_setopt(h, CURLOPT_TIMEOUT, 60L);
        curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "");
        curl_easy_setopt(h, CURLOPT_SOCKOPTFUNCTION, OnSockOpt);
        curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, OnCurlWrite);
        curl_easy_setopt(h, CURLOPT_WRITEDATA, &wctx);
        curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, OnCurlHeader);
        curl_easy_setopt(h, CURLOPT_HEADERDATA, &hctx);
        if (hdrs) {
            curl_easy_setopt(h, CURLOPT_HTTPHEADER, hdrs);
        }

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

        if (verifyPeer) {
            curl_easy_setopt(h, CURLOPT_CAINFO, caFile.c_str());
            curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L);
            curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L);
        } else {
            curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 0L);
        }

        {
            // OpenOrbis mbedTLS/libcurl builds without threaded resolver or TLS locking; serialize performs.
            std::lock_guard<std::mutex> curlLock(g_curlPerformMutex);
            rc = curl_easy_perform(h);
        }
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &outStatus);
        curl_easy_cleanup(h);
        if (hdrs) {
            curl_slist_free_all(hdrs);
        }

        outEtag = hctx.etag;
        outLastModified = hctx.lastModified;

        if (wctx.overflow) {
            outBody.clear();
            outError = "Response exceeded 8 MB cap";
            return false;
        }
        if (rc == CURLE_OK) {
            break;
        }
        if (verifyPeer && IsCurlTlsError(rc)) {
            LogMessage(LogLevel::Warn, "TLS verify failed on PS4 (rc=%d: %s); retrying without strict cert check",
                       static_cast<int>(rc), curl_easy_strerror(rc));
            g_tlsInsecureFallback = true;
            continue;
        }
        break;
    }

    if (rc != CURLE_OK) {
        outBody.clear();
        outError = curl_easy_strerror(rc);
        LogMessage(LogLevel::Warn, "HTTP GET %s failed (rc=%d): %s", url.c_str(), static_cast<int>(rc), outError.c_str());
        return false;
    }
    if (outStatus == 304 || (outStatus >= 200 && outStatus < 300)) {
        return true;
    }
    outBody.clear();
    outError = "HTTP " + std::to_string(outStatus);
    LogMessage(LogLevel::Warn, "HTTP GET %s returned status %ld", url.c_str(), outStatus);
    return false;
}
#endif

bool PerformHttpGet(const std::string& url,
                    const std::string& caFile,
                    const HttpRequestHeaders& reqHeaders,
                    long& outStatus,
                    std::string& outBody,
                    std::string& outEtag,
                    std::string& outLastModified,
                    std::string& outError) {
    {
        std::lock_guard<std::mutex> lock(g_mockMutex);
        if (g_mockTransport) {
            return g_mockTransport(url, reqHeaders, outStatus, outBody, outEtag, outLastModified, outError);
        }
    }
#ifdef __ORBIS__
    return PerformCurlGet(url, caFile, reqHeaders, outStatus, outBody, outEtag, outLastModified, outError);
#else
    (void)url;
    (void)caFile;
    (void)reqHeaders;
    outStatus = 0;
    outBody.clear();
    outEtag.clear();
    outLastModified.clear();
    outError = "Offline host build (no mock transport)";
    return false;
#endif
}

} // namespace

bool EnsurePs4NetworkInit() {
#ifdef __ORBIS__
    return InitNetworkStackOnce();
#else
    return true;
#endif
}

void HttpSetMockTransport(HttpTransportFn fn) {
    std::lock_guard<std::mutex> lock(g_mockMutex);
    g_mockTransport = std::move(fn);
}

HttpFetchResult FetchSourceWithCache(const CatalogSource& src, const std::string& cacheDir, const std::string& caFile) {
    HttpFetchResult res;
    EnsureDirectoryTree(cacheDir);
    const std::string hash = SourceCacheHash(src);
    const std::string dataPath = cacheDir + "/" + hash + ".json";
    const std::string metaPath = cacheDir + "/" + hash + ".meta";

    CacheMeta meta;
    LoadCacheMeta(metaPath, meta);

    std::string cachedBody;
    const bool hasCache = ReadWholeFile(dataPath, cachedBody) && !cachedBody.empty();

    HttpRequestHeaders reqHdr;
    if (hasCache) {
        reqHdr.ifNoneMatch = meta.etag;
        reqHdr.ifModifiedSince = meta.lastModified;
    }

    // Up to 2 retries (3 total attempts) with exponential backoff: 500ms, 1500ms.
    const int kDelaysMs[2] = {500, 1500};
    long status = 0;
    std::string body, etag, lastMod, err;
    bool networkOk = false;

    for (int attempt = 0; attempt < 3; ++attempt) {
        if (PerformHttpGet(src.url, caFile, reqHdr, status, body, etag, lastMod, err)) {
            networkOk = true;
            break;
        }
        if (body.size() > kMaxHttpResponseBytes || err == "Response exceeded 8 MB cap") {
            break;
        }
        if (attempt < 2) {
            std::this_thread::sleep_for(std::chrono::milliseconds(kDelaysMs[attempt]));
        }
    }

    if (networkOk && status == 304 && hasCache) {
        res.ok = true;
        res.httpStatus = 304;
        res.fromCache = true;
        res.staleCache = false;
        res.body = std::move(cachedBody);
        res.etag = meta.etag;
        res.lastModified = meta.lastModified;
        meta.fetchedAt = static_cast<uint64_t>(std::time(nullptr));
        meta.httpStatus = 304;
        SaveCacheMeta(metaPath, meta);
        return res;
    }

    if (networkOk && status >= 200 && status < 300) {
        if (body.size() > kMaxHttpResponseBytes) {
            err = "Response exceeded 8 MB cap";
        } else {
            WriteWholeFile(dataPath, body);
            CacheMeta nextMeta;
            nextMeta.etag = etag;
            nextMeta.lastModified = lastMod;
            nextMeta.fetchedAt = static_cast<uint64_t>(std::time(nullptr));
            nextMeta.httpStatus = status;
            nextMeta.byteCount = body.size();
            SaveCacheMeta(metaPath, nextMeta);

            res.ok = true;
            res.httpStatus = status;
            res.fromCache = false;
            res.staleCache = false;
            res.body = std::move(body);
            res.etag = std::move(etag);
            res.lastModified = std::move(lastMod);
            return res;
        }
    }

    // Fetch failed — serve stale cache if available
    if (hasCache) {
        res.ok = true;
        res.httpStatus = status;
        res.fromCache = true;
        res.staleCache = true;
        res.body = std::move(cachedBody);
        res.error = err.empty() ? "Fetch failed; serving stale cache" : err;
        return res;
    }

    res.ok = false;
    res.httpStatus = status;
    res.error = err.empty() ? "Network unavailable and no cache present" : err;
    return res;
}

void ClearSourceCache(const std::string& cacheDir, const CatalogSource& src) {
    const std::string hash = SourceCacheHash(src);
    std::remove((cacheDir + "/" + hash + ".json").c_str());
    std::remove((cacheDir + "/" + hash + ".meta").c_str());
}

} // namespace smkd
