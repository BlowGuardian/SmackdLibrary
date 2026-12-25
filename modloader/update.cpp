// modloader/update.cpp
// C++17 / libcurl fetch of the version file and update PKG / PS4 target
#include "update.hpp"
#include "log.hpp"

#include <cstdio>
#include <cstring>
#include <curl/curl.h>

namespace smkd::ml {
namespace {

size_t StringWriteCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    const size_t n = size * nmemb;
    if (out->size() + n > 64 * 1024) return 0;
    out->append(ptr, n);
    return n;
}

size_t FileWriteCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    FILE* f = static_cast<FILE*>(userdata);
    return std::fwrite(ptr, 1, size * nmemb, f);
}

int ProgressCb(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) {
    auto* pct = static_cast<std::atomic<int>*>(clientp);
    if (dltotal > 0 && dlnow >= 0) {
        long p = static_cast<long>((dlnow * 100) / dltotal);
        if (p < 0) p = 0;
        if (p > 100) p = 100;
        pct->store(static_cast<int>(p));
    }
    return 0;
}

void EnsureCurlInit() {
    static bool done = false;
    if (!done) {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        done = true;
    }
}

} // namespace

UpdateInfo FetchUpdateInfo() {
    UpdateInfo info;
    EnsureCurlInit();
    CURL* h = curl_easy_init();
    if (!h) {
        info.error = "curl init failed";
        return info;
    }
    std::string body;
    char errbuf[CURL_ERROR_SIZE] = {0};
    curl_easy_setopt(h, CURLOPT_URL, kUpdateVersionUrl);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 4L);
    curl_easy_setopt(h, CURLOPT_TIMEOUT, 8L);
    curl_easy_setopt(h, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(h, CURLOPT_USERAGENT, "SmackdModLoader");
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, StringWriteCb);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(h, CURLOPT_ERRORBUFFER, errbuf);
    const CURLcode rc = curl_easy_perform(h);
    long code = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(h);
    if (rc != CURLE_OK || code != 200) {
        info.error = std::string("HTTP ") + std::to_string(code) +
                     (errbuf[0] ? (std::string(": ") + errbuf) : std::string());
        return info;
    }
    ParseUpdateFile(body, info);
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
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(h, CURLOPT_TIMEOUT, 600L);
    curl_easy_setopt(h, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(h, CURLOPT_USERAGENT, "SmackdModLoader");
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, FileWriteCb);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, f);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, ProgressCb);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, static_cast<void*>(&percentOut));
    curl_easy_setopt(h, CURLOPT_ERRORBUFFER, errbuf);
    const CURLcode rc = curl_easy_perform(h);
    long code = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(h);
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

} // namespace smkd::ml
