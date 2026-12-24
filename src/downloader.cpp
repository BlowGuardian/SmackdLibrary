// src/downloader.cpp
// C++17 / Adaptive parallel ranged HTTP downloader with 206 Content-Range/ETag resume, .part atomic rename, and SHA-256 verify / PS4 + Host / SmackdLibrary target
#include "downloader.hpp"
#include "http.hpp"
#include "log.hpp"
#include "sha256.hpp"
#include "system.hpp"
#include "cJSON.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <sys/stat.h>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef __ORBIS__
#include <curl/curl.h>
#include <sys/socket.h>
#endif

namespace smkd {
namespace {

constexpr uint64_t kPieceSize = 2ull * 1024ull * 1024ull; // 2 MB pieces for low memory & ordered sequential write

std::mutex g_dlMutex;
DownloadRangeFn g_mockRangeFn;
std::unordered_map<std::string, int> g_hostConns; // starts at 4, ceiling 16

std::string ExtractHost(const std::string& url) {
    size_t pos = url.find("://");
    size_t start = (pos == std::string::npos) ? 0 : (pos + 3);
    size_t slash = url.find('/', start);
    return url.substr(start, slash == std::string::npos ? std::string::npos : (slash - start));
}

int RecordHostOutcome(const std::string& url, long status, bool success, int maxCap) {
    const std::string host = ExtractHost(url);
    std::lock_guard<std::mutex> lock(g_dlMutex);
    int& conns = g_hostConns[host];
    if (conns <= 0) conns = 4;
    const int cap = std::clamp(maxCap, 1, 16);

    if (status == 429 || (status >= 500 && status < 600)) {
        conns = std::max(1, conns / 2);
        LogMessage(LogLevel::Warn, "Downloader backoff for %s (HTTP %ld) -> %d connections", host.c_str(), status, conns);
    } else if (success && conns < cap) {
        conns = std::min(cap, conns + 2);
    }
    return conns;
}

struct PartMeta {
    std::string url;
    std::string etag;
    uint64_t totalBytes = 0;
};

void LoadPartMeta(const std::string& metaPath, PartMeta& out) {
    out = PartMeta{};
    std::string raw;
    if (!ReadWholeFile(metaPath, raw)) return;
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_ParseWithLength(raw.c_str(), raw.size()), cJSON_Delete);
    if (!root || !cJSON_IsObject(root.get())) return;
    if (const cJSON* u = cJSON_GetObjectItemCaseSensitive(root.get(), "url"); cJSON_IsString(u) && u->valuestring)
        out.url = u->valuestring;
    if (const cJSON* e = cJSON_GetObjectItemCaseSensitive(root.get(), "etag"); cJSON_IsString(e) && e->valuestring)
        out.etag = e->valuestring;
    if (const cJSON* t = cJSON_GetObjectItemCaseSensitive(root.get(), "totalBytes"); cJSON_IsNumber(t))
        out.totalBytes = static_cast<uint64_t>(t->valuedouble);
}

void SavePartMeta(const std::string& metaPath, const PartMeta& meta) {
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_CreateObject(), cJSON_Delete);
    if (!root) return;
    cJSON_AddStringToObject(root.get(), "url", meta.url.c_str());
    cJSON_AddStringToObject(root.get(), "etag", meta.etag.c_str());
    cJSON_AddNumberToObject(root.get(), "totalBytes", static_cast<double>(meta.totalBytes));
    char* txt = cJSON_PrintUnformatted(root.get());
    if (txt) {
        WriteWholeFile(metaPath, txt);
        cJSON_free(txt);
    }
}

uint64_t FileSizeBytes(const std::string& path) {
    struct stat st{};
    if (stat(path.c_str(), &st) != 0 || st.st_size < 0) return 0;
    return static_cast<uint64_t>(st.st_size);
}

void DiscardPartFiles(const std::string& partPath, const std::string& metaPath) {
    std::remove(partPath.c_str());
    std::remove(metaPath.c_str());
}

#ifdef __ORBIS__
struct CurlBufCtx {
    std::string* body = nullptr;
    FILE* directFile = nullptr;
    std::atomic<bool>* pauseFlag = nullptr;
    std::atomic<bool>* cancelFlag = nullptr;
    DownloadProgressInfo* prog = nullptr;
    uint64_t baseOffset = 0;
    uint64_t written = 0;
};

struct CurlHdrInfo {
    std::string contentRange;
    std::string etag;
};

std::string TrimHdr(const char* s, size_t n) {
    std::string out(s, n);
    while (!out.empty() && (out.back() == '\r' || out.back() == '\n' || out.back() == ' ' || out.back() == '\t'))
        out.pop_back();
    size_t p = 0;
    while (p < out.size() && (out[p] == ' ' || out[p] == '\t')) ++p;
    return out.substr(p);
}

size_t OnDlHeader(char* buf, size_t size, size_t nmemb, void* ud) {
    const size_t n = size * nmemb;
    auto* hdr = static_cast<CurlHdrInfo*>(ud);
    auto startsCI = [&](const char* pref) {
        const size_t pl = std::strlen(pref);
        if (n < pl) return false;
        for (size_t i = 0; i < pl; ++i) {
            if (std::tolower(static_cast<unsigned char>(buf[i])) != pref[i]) return false;
        }
        return true;
    };
    if (startsCI("content-range:")) hdr->contentRange = TrimHdr(buf + 14, n - 14);
    else if (startsCI("etag:")) hdr->etag = TrimHdr(buf + 5, n - 5);
    return n;
}

size_t OnDlWrite(char* ptr, size_t size, size_t nmemb, void* ud) {
    auto* ctx = static_cast<CurlBufCtx*>(ud);
    if ((ctx->pauseFlag && ctx->pauseFlag->load()) || (ctx->cancelFlag && ctx->cancelFlag->load())) {
        return 0;
    }
    const size_t n = size * nmemb;
    if (ctx->directFile) {
        if (std::fwrite(ptr, 1, n, ctx->directFile) != n) return 0;
    } else if (ctx->body) {
        ctx->body->append(ptr, n);
    }
    ctx->written += n;
    if (ctx->prog) {
        ctx->prog->downloadedBytes = ctx->baseOffset + ctx->written;
    }
    return n;
}

int OnDlSockOpt(void*, curl_socket_t fd, curlsocktype) {
    constexpr int kSoNoSigpipe = 0x0800;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, kSoNoSigpipe, &one, sizeof(one));
    return CURL_SOCKOPT_OK;
}
#endif

RangeResponse PerformRangeRequest(const std::string& url,
                                  uint64_t rangeStart,
                                  uint64_t rangeEnd,
                                  bool headOnly,
                                  const std::string& caFile) {
    {
        std::lock_guard<std::mutex> lock(g_dlMutex);
        if (g_mockRangeFn) {
            return g_mockRangeFn(url, rangeStart, rangeEnd, headOnly);
        }
    }

    RangeResponse res;
#ifdef __ORBIS__
    EnsurePs4NetworkInit();
    const bool canVerify = !caFile.empty() && FileExists(caFile);
    for (int tlsPass = 0; tlsPass < (canVerify ? 2 : 1); ++tlsPass) {
        const bool strict = canVerify && (tlsPass == 0);
        res = RangeResponse{};
        CURL* h = curl_easy_init();
        if (!h) {
            res.error = "curl_easy_init failed";
            return res;
        }
        CurlHdrInfo hdr{};
        CurlBufCtx bctx{&res.body, nullptr, nullptr, nullptr, nullptr, 0, 0};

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
        curl_easy_setopt(h, CURLOPT_SOCKOPTFUNCTION, OnDlSockOpt);
        curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, OnDlHeader);
        curl_easy_setopt(h, CURLOPT_HEADERDATA, &hdr);
        if (headOnly) {
            curl_easy_setopt(h, CURLOPT_NOBODY, 1L);
        } else {
            char rangeStr[64];
            std::snprintf(rangeStr, sizeof(rangeStr), "%llu-%llu",
                          static_cast<unsigned long long>(rangeStart),
                          static_cast<unsigned long long>(rangeEnd));
            curl_easy_setopt(h, CURLOPT_RANGE, rangeStr);
            curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, OnDlWrite);
            curl_easy_setopt(h, CURLOPT_WRITEDATA, &bctx);
        }
        if (strict) {
            curl_easy_setopt(h, CURLOPT_CAINFO, caFile.c_str());
            curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L);
            curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L);
        } else {
            curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 0L);
        }

        const CURLcode rc = curl_easy_perform(h);
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &res.status);
        double cl = -1.0;
        curl_easy_getinfo(h, CURLINFO_CONTENT_LENGTH_DOWNLOAD, &cl);
        curl_easy_cleanup(h);

        if (cl > 0.0) res.totalLength = static_cast<uint64_t>(cl);
        res.contentRange = hdr.contentRange;
        res.etag = hdr.etag;
        if (rc != CURLE_OK) {
            res.error = curl_easy_strerror(rc);
            res.ok = false;
            if (strict && (rc == CURLE_PEER_FAILED_VERIFICATION || rc == CURLE_SSL_CACERT_BADFILE ||
                           rc == CURLE_SSL_CONNECT_ERROR || rc == CURLE_SSL_CIPHER)) {
                continue;
            }
            return res;
        }
        res.ok = (res.status == 200 || res.status == 206);
        if (!res.ok) res.error = "HTTP " + std::to_string(res.status);
        return res;
    }
#else
    (void)url; (void)rangeStart; (void)rangeEnd; (void)headOnly; (void)caFile;
    res.error = "Host build without mock range transport";
#endif
    return res;
}

} // namespace

void DownloadSetMockRangeTransport(DownloadRangeFn fn) {
    std::lock_guard<std::mutex> lock(g_dlMutex);
    g_mockRangeFn = std::move(fn);
}

int GetAdaptiveHostConnections(const std::string& url) {
    const std::string host = ExtractHost(url);
    std::lock_guard<std::mutex> lock(g_dlMutex);
    auto it = g_hostConns.find(host);
    return (it == g_hostConns.end() || it->second <= 0) ? 4 : it->second;
}

void ResetAdaptiveHostProfiles() {
    std::lock_guard<std::mutex> lock(g_dlMutex);
    g_hostConns.clear();
}

bool ValidateContentRange(const std::string& header, uint64_t expectedStart, uint64_t& outEnd, uint64_t& outTotal) {
    outEnd = 0;
    outTotal = 0;
    unsigned long long s = 0, e = 0, tot = 0;
    if (std::sscanf(header.c_str(), "bytes %llu-%llu/%llu", &s, &e, &tot) != 3) {
        return false;
    }
    if (s != expectedStart || e < s || tot <= e) {
        return false;
    }
    outEnd = static_cast<uint64_t>(e);
    outTotal = static_cast<uint64_t>(tot);
    return true;
}

DownloadResult DownloadFileWithResume(const std::string& url,
                                      const std::string& destPath,
                                      const std::string& expectedSha256,
                                      const std::string& caFile,
                                      int maxConnectionsCap,
                                      std::atomic<bool>& pauseFlag,
                                      std::atomic<bool>& cancelFlag,
                                      DownloadProgressInfo& progressOut) {
    DownloadResult result;
    const size_t slash = destPath.rfind('/');
    if (slash != std::string::npos) {
        EnsureDirectoryTree(destPath.substr(0, slash));
    }

    const std::string partPath = destPath + ".part";
    const std::string metaPath = destPath + ".part.meta";

    PartMeta meta;
    LoadPartMeta(metaPath, meta);
    uint64_t offset = FileSizeBytes(partPath);
    if (offset > 0 && meta.url != url) {
        DiscardPartFiles(partPath, metaPath);
        offset = 0;
        meta = PartMeta{};
    }

    // Probe server metadata / range support first (or resume validation).
    RangeResponse probe = PerformRangeRequest(url, offset, offset, true, caFile);
    if (!probe.ok && probe.status == 0) {
        // Retry HEAD/probe once if mock/server only responds to GET Range.
        probe = PerformRangeRequest(url, 0, kPieceSize - 1, false, caFile);
        if (!probe.ok) {
            RecordHostOutcome(url, probe.status, false, maxConnectionsCap);
            result.httpStatus = probe.status;
            result.errorCat = ErrorCategory::Network;
            result.errorMessage = probe.error.empty() ? "Connection failed" : probe.error;
            return result;
        }
    }

    uint64_t totalSize = probe.totalLength;
    std::string activeEtag = probe.etag;
    if (probe.status == 206) {
        uint64_t pe = 0, pt = 0;
        if (ValidateContentRange(probe.contentRange, 0, pe, pt)) {
            totalSize = pt;
        }
    }

    // If resuming from offset > 0, validate 206 + Content-Range + ETag match on a range probe!
    if (offset > 0) {
        const uint64_t probeEnd = (totalSize > 0 && offset + 1024 > totalSize) ? (totalSize - 1) : (offset + 1023);
        RangeResponse rchk = PerformRangeRequest(url, offset, probeEnd, false, caFile);
        uint64_t rEnd = 0, rTotal = 0;
        const bool rangeMatch = (rchk.status == 206) && ValidateContentRange(rchk.contentRange, offset, rEnd, rTotal);
        const bool etagMatch = meta.etag.empty() || rchk.etag.empty() || (meta.etag == rchk.etag);
        const bool totalMatch = (meta.totalBytes == 0) || (rTotal == 0) || (meta.totalBytes == rTotal);

        if (!rchk.ok || !rangeMatch || !etagMatch || !totalMatch) {
            LogMessage(LogLevel::Warn, "Resume mismatch on %s (status=%ld, cr='%s', etag='%s' vs '%s'): restarting clean",
                       destPath.c_str(), rchk.status, rchk.contentRange.c_str(), rchk.etag.c_str(), meta.etag.c_str());
            DiscardPartFiles(partPath, metaPath);
            offset = 0;
            if (rTotal > 0) totalSize = rTotal;
            activeEtag = rchk.etag;
        } else {
            if (rTotal > 0) totalSize = rTotal;
            if (!rchk.etag.empty()) activeEtag = rchk.etag;
        }
    }

    if (totalSize > 0) {
        progressOut.totalBytes = totalSize;
    }
    progressOut.downloadedBytes = offset;

    PartMeta nextMeta{url, activeEtag, totalSize};
    SavePartMeta(metaPath, nextMeta);

    FILE* fp = std::fopen(partPath.c_str(), offset > 0 ? "r+b" : "wb");
    if (!fp) {
        result.errorCat = ErrorCategory::Permission;
        result.errorMessage = "Cannot open part file for writing: " + partPath;
        return result;
    }
    if (offset > 0 && std::fseek(fp, static_cast<long>(offset), SEEK_SET) != 0) {
        std::fclose(fp);
        DiscardPartFiles(partPath, metaPath);
        result.errorCat = ErrorCategory::Disk;
        result.errorMessage = "Seek failed on part file";
        return result;
    }

    const auto startClock = std::chrono::steady_clock::now();
    const uint64_t initialOffset = offset;

    while (totalSize == 0 || offset < totalSize) {
        if (cancelFlag.load()) {
            std::fclose(fp);
            DiscardPartFiles(partPath, metaPath);
            result.cancelled = true;
            result.errorMessage = "Cancelled";
            return result;
        }
        if (pauseFlag.load()) {
            std::fflush(fp);
            std::fclose(fp);
            result.paused = true;
            result.errorMessage = "Paused";
            return result;
        }

        const int conns = GetAdaptiveHostConnections(url);
        progressOut.activeConnections = conns;

        // Fetch up to `conns` consecutive pieces in parallel, then append strictly in order to .part.
        const uint64_t remaining = (totalSize > 0) ? (totalSize - offset) : kPieceSize;
        const int batchCount = (totalSize > 0)
                                   ? static_cast<int>(std::min<uint64_t>(static_cast<uint64_t>(conns),
                                                                         (remaining + kPieceSize - 1) / kPieceSize))
                                   : 1;

        std::vector<RangeResponse> pieces(static_cast<size_t>(batchCount));
        std::vector<uint64_t> pStarts(static_cast<size_t>(batchCount));
        std::vector<uint64_t> pEnds(static_cast<size_t>(batchCount));
        std::vector<std::thread> workers;
        workers.reserve(static_cast<size_t>(batchCount));

        for (int b = 0; b < batchCount; ++b) {
            const uint64_t ps = offset + static_cast<uint64_t>(b) * kPieceSize;
            const uint64_t pe = (totalSize > 0) ? std::min(totalSize - 1, ps + kPieceSize - 1) : (ps + kPieceSize - 1);
            pStarts[static_cast<size_t>(b)] = ps;
            pEnds[static_cast<size_t>(b)] = pe;
            workers.emplace_back([&, b, ps, pe]() {
                pieces[static_cast<size_t>(b)] = PerformRangeRequest(url, ps, pe, false, caFile);
            });
        }
        for (auto& t : workers) {
            if (t.joinable()) t.join();
        }

        for (int b = 0; b < batchCount; ++b) {
            const RangeResponse& piece = pieces[static_cast<size_t>(b)];
            const uint64_t ps = pStarts[static_cast<size_t>(b)];
            if (!piece.ok) {
                RecordHostOutcome(url, piece.status, false, maxConnectionsCap);
                std::fflush(fp);
                std::fclose(fp);
                result.httpStatus = piece.status;
                result.errorCat = ErrorCategory::Network;
                result.errorMessage = piece.error.empty() ? "Piece transfer failed" : piece.error;
                return result;
            }

            if (piece.status == 206) {
                uint64_t ce = 0, ct = 0;
                if (!ValidateContentRange(piece.contentRange, ps, ce, ct) ||
                    (!activeEtag.empty() && !piece.etag.empty() && activeEtag != piece.etag)) {
                    std::fclose(fp);
                    DiscardPartFiles(partPath, metaPath);
                    result.httpStatus = piece.status;
                    result.errorCat = ErrorCategory::Network;
                    result.errorMessage = "Content-Range or ETag mismatch during transfer; part discarded";
                    return result;
                }
                if (totalSize == 0 && ct > 0) {
                    totalSize = ct;
                    progressOut.totalBytes = ct;
                    nextMeta.totalBytes = ct;
                    SavePartMeta(metaPath, nextMeta);
                }
            } else if (piece.status == 200 && ps == 0) {
                // Server ignored Range and returned full 200 stream
                totalSize = piece.body.size();
                progressOut.totalBytes = totalSize;
            } else if (piece.status == 200 && ps > 0) {
                std::fclose(fp);
                DiscardPartFiles(partPath, metaPath);
                result.errorCat = ErrorCategory::Network;
                result.errorMessage = "Server returned 200 instead of 206 on Range resume";
                return result;
            }

            if (!piece.body.empty()) {
                if (std::fwrite(piece.body.data(), 1, piece.body.size(), fp) != piece.body.size()) {
                    std::fclose(fp);
                    result.errorCat = ErrorCategory::Disk;
                    result.errorMessage = "Disk write failed on part file";
                    return result;
                }
                offset += piece.body.size();
                progressOut.downloadedBytes = offset;
            } else if (totalSize == 0) {
                totalSize = offset;
                break;
            }
        }

        RecordHostOutcome(url, 206, true, maxConnectionsCap);

        const double elapsedSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - startClock).count();
        if (elapsedSec > 0.05 && offset > initialOffset) {
            const uint64_t bps = static_cast<uint64_t>(static_cast<double>(offset - initialOffset) / elapsedSec);
            progressOut.speedBps = bps;
            if (totalSize > offset && bps > 0) {
                progressOut.etaSeconds = static_cast<uint32_t>((totalSize - offset) / bps);
            } else {
                progressOut.etaSeconds = 0;
            }
        }
    }

    std::fflush(fp);
    std::fclose(fp);

    // Optional SHA-256 verification before or after atomic rename (reject and delete on mismatch).
    if (!expectedSha256.empty()) {
        std::string actualHex;
        if (!Sha256FileHex(partPath, actualHex) || actualHex != expectedSha256) {
            DiscardPartFiles(partPath, metaPath);
            result.errorCat = ErrorCategory::Hash;
            result.errorMessage = "SHA-256 mismatch (expected " + expectedSha256.substr(0, 12) + "..., got " +
                                  (actualHex.empty() ? "read-err" : actualHex.substr(0, 12)) + "...)";
            LogMessage(LogLevel::Error, "Download rejected: %s", result.errorMessage.c_str());
            return result;
        }
    }

    std::remove(destPath.c_str());
    if (std::rename(partPath.c_str(), destPath.c_str()) != 0) {
        result.errorCat = ErrorCategory::Disk;
        result.errorMessage = "Atomic rename failed: " + partPath + " -> " + destPath;
        return result;
    }
    std::remove(metaPath.c_str());

    result.ok = true;
    result.httpStatus = 200;
    result.finalPath = destPath;
    return result;
}

} // namespace smkd
