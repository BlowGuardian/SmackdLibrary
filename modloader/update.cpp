// modloader/update.cpp
// C++17 / libcurl fetch of the version file, update PKG, and mod catalog assets / PS4 target
#include "update.hpp"
#include "log.hpp"
#include "sync.hpp"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <curl/curl.h>

#ifdef __ORBIS__
#include <orbis/Net.h>
#include <orbis/NetCtl.h>
#include <orbis/Sysmodule.h>
#include <sys/socket.h>
#endif

namespace smkd::ml {
namespace {

struct StringBuf {
    std::string* body = nullptr;
    size_t maxBytes = 0;
    bool overflow = false;
};

size_t StringWriteCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* sb = static_cast<StringBuf*>(userdata);
    const size_t n = size * nmemb;
    if (sb->body->size() + n > sb->maxBytes) {
        sb->overflow = true;
        return 0;
    }
    sb->body->append(ptr, n);
    return n;
}

size_t FileWriteCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    FILE* f = static_cast<FILE*>(userdata);
    return std::fwrite(ptr, 1, size * nmemb, f);
}

int ProgressCb(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) {
    auto* pct = static_cast<std::atomic<int>*>(clientp);
    if (pct && dltotal > 0 && dlnow >= 0) {
        long p = static_cast<long>((dlnow * 100) / dltotal);
        if (p < 0) p = 0;
        if (p > 100) p = 100;
        pct->store(static_cast<int>(p));
    }
    return 0;
}

#ifdef __ORBIS__
int OnSockOpt(void*, curl_socket_t fd, curlsocktype) {
    constexpr int kSoNoSigpipe = 0x0800;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, kSoNoSigpipe, &one, sizeof(one));
    return CURL_SOCKOPT_OK;
}
#endif

std::mutex g_netMutex;
std::mutex g_curlPerformMutex;
bool g_netDone = false;

void EnsureCurlInit() {
    std::lock_guard<std::mutex> lock(g_netMutex);
    if (g_netDone) return;
#ifdef __ORBIS__
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET);
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NETCTL);
    sceNetInit();
    sceNetCtlInit();
#endif
    curl_global_init(CURL_GLOBAL_ALL);
    g_netDone = true;
}

void ApplyCommonCurlOpts(CURL* h, const std::string& url, long connectSec, long timeoutSec, char* errbuf) {
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
    curl_easy_setopt(h, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 10L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, connectSec);
    curl_easy_setopt(h, CURLOPT_TIMEOUT, timeoutSec);
    curl_easy_setopt(h, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(h, CURLOPT_USERAGENT, "SmackdModLoader/01.24 (PS4)");
    curl_easy_setopt(h, CURLOPT_ERRORBUFFER, errbuf);
#ifdef __ORBIS__
    curl_easy_setopt(h, CURLOPT_SOCKOPTFUNCTION, OnSockOpt);
#endif
}

} // namespace

void EnsureNetworkInit() {
    EnsureCurlInit();
}

bool FetchUrlText(const std::string& url, size_t maxBytes, std::string& outBody, std::string& outErr, long timeoutSec) {
    outBody.clear();
    outErr.clear();
    EnsureCurlInit();
    CURL* h = curl_easy_init();
    if (!h) {
        outErr = "curl init failed";
        return false;
    }
    char errbuf[CURL_ERROR_SIZE] = {0};
    StringBuf sb{&outBody, maxBytes, false};
    ApplyCommonCurlOpts(h, url, 8L, timeoutSec, errbuf);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, StringWriteCb);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &sb);
    CURLcode rc = CURLE_FAILED_INIT;
    long code = 0;
    {
        std::lock_guard<std::mutex> lock(g_curlPerformMutex);
        rc = curl_easy_perform(h);
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
        curl_easy_cleanup(h);
    }
    if (sb.overflow) {
        outBody.clear();
        outErr = "Response exceeded max size";
        return false;
    }
    if (rc != CURLE_OK || code < 200 || code >= 300) {
        outBody.clear();
        outErr = std::string("HTTP ") + std::to_string(code) +
                 (errbuf[0] ? (std::string(": ") + errbuf) : std::string());
        return false;
    }
    return true;
}

bool DownloadUrlToFile(const std::string& url, const std::string& partPath, std::string& outErr, long timeoutSec) {
    outErr.clear();
    EnsureCurlInit();
    FILE* f = std::fopen(partPath.c_str(), "wb");
    if (!f) {
        outErr = "Cannot open " + partPath;
        return false;
    }
    CURL* h = curl_easy_init();
    if (!h) {
        std::fclose(f);
        std::remove(partPath.c_str());
        outErr = "curl init failed";
        return false;
    }
    char errbuf[CURL_ERROR_SIZE] = {0};
    ApplyCommonCurlOpts(h, url, 10L, timeoutSec, errbuf);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, FileWriteCb);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, f);
    CURLcode rc = CURLE_FAILED_INIT;
    long code = 0;
    {
        std::lock_guard<std::mutex> lock(g_curlPerformMutex);
        rc = curl_easy_perform(h);
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
        curl_easy_cleanup(h);
    }
    const bool closed = std::fclose(f) == 0;
    if (rc != CURLE_OK || code < 200 || code >= 300 || !closed) {
        outErr = std::string("HTTP ") + std::to_string(code) +
                 (errbuf[0] ? (std::string(": ") + errbuf) : std::string());
        std::remove(partPath.c_str());
        return false;
    }
    return true;
}

UpdateInfo FetchUpdateInfo() {
    UpdateInfo info;
    std::string body;
    std::string err;
    // Prefer GitHub first so pushing a new release/PKG to GitHub auto-updates immediately.
    if (FetchUrlText(kGithubUpdateVersionUrl, 64 * 1024, body, err, 10L) && ParseUpdateFile(body, info)) {
        if (info.url.rfind(kUpdateBaseUrl, 0) == 0) {
            info.url = std::string(kGithubUpdateBaseUrl) + info.pkgName;
        }
        return info;
    }
    // Fallback to primary host.
    if (FetchUrlText(kUpdateVersionUrl, 64 * 1024, body, err, 8L) && ParseUpdateFile(body, info)) {
        return info;
    }
    info.ok = false;
    info.error = err.empty() ? "Update check failed" : err;
    return info;
}

bool DownloadUpdatePkg(const std::string& url, const std::string& partPath, std::atomic<int>& percentOut) {
    EnsureCurlInit();
    percentOut.store(0);
    FILE* f = std::fopen(partPath.c_str(), "wb");
    if (!f) {
        LogMessage(LogLevel::Warn, "Update: cannot open %s", partPath.c_str());
        return false;
    }
    CURL* h = curl_easy_init();
    if (!h) {
        std::fclose(f);
        return false;
    }
    char errbuf[CURL_ERROR_SIZE] = {0};
    ApplyCommonCurlOpts(h, url, 10L, 600L, errbuf);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, FileWriteCb);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, f);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, ProgressCb);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, static_cast<void*>(&percentOut));
    CURLcode rc = CURLE_FAILED_INIT;
    long code = 0;
    {
        std::lock_guard<std::mutex> lock(g_curlPerformMutex);
        rc = curl_easy_perform(h);
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
        curl_easy_cleanup(h);
    }
    const bool closed = std::fclose(f) == 0;
    if (rc != CURLE_OK || code != 200 || !closed) {
        LogMessage(LogLevel::Warn, "Update download failed: HTTP %ld curl=%d %s",
                   code, static_cast<int>(rc), errbuf);
        std::remove(partPath.c_str());
        return false;
    }
    percentOut.store(100);
    return true;
}

SyncTransport MakeDefaultSyncTransport() {
    SyncTransport tr;
    tr.getText = [](const std::string& url, std::string& outBody, std::string& outErr) {
        return FetchUrlText(url, 4ull * 1024ull * 1024ull, outBody, outErr, 25L);
    };
    tr.downloadFile = [](const std::string& url, const std::string& partPath, std::string& outErr) {
        return DownloadUrlToFile(url, partPath, outErr, 300L);
    };
    return tr;
}

} // namespace smkd::ml
