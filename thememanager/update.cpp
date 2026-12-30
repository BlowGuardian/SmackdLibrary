// thememanager/update.cpp
// C++17 / Auto-update check, libcurl download, and GoldHEN PayLoader ELF sender / PS4 + Host
#include "update.hpp"
#include "log.hpp"
#include "system.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <mutex>
#include <unistd.h>

#ifdef __ORBIS__
#include <arpa/inet.h>
#include <curl/curl.h>
#include <netinet/in.h>
#include <orbis/Net.h>
#include <orbis/NetCtl.h>
#include <orbis/Sysmodule.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>
#include <sys/socket.h>
#endif

namespace smkd::tm {
namespace {

std::string Trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string ToLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::pair<int, int> SplitVer(const std::string& v) {
    int maj = 0, min = 0;
    size_t dot = v.find('.');
    if (dot == std::string::npos) {
        maj = std::atoi(v.c_str());
    } else {
        maj = std::atoi(v.substr(0, dot).c_str());
        min = std::atoi(v.substr(dot + 1).c_str());
    }
    return {maj, min};
}

#ifdef __ORBIS__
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
        pct->store(static_cast<int>(std::max(0L, std::min(100L, p))));
    }
    return 0;
}

int OnSockOpt(void*, curl_socket_t fd, curlsocktype) {
    constexpr int kSoNoSigpipe = 0x0800;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, kSoNoSigpipe, &one, sizeof(one));
    return CURL_SOCKOPT_OK;
}

std::mutex g_netMutex;
bool g_netInit = false;

void InitCurlOnce() {
    std::lock_guard<std::mutex> lock(g_netMutex);
    if (g_netInit) return;
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET);
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NETCTL);
    sceNetInit();
    sceNetCtlInit();
    curl_global_init(CURL_GLOBAL_ALL);
    g_netInit = true;
}

void ApplyOpts(CURL* h, const std::string& url, long connectSec, long timeoutSec, char* errbuf) {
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
    curl_easy_setopt(h, CURLOPT_USERAGENT, "SmackdThemes/01.00 (PS4)");
    curl_easy_setopt(h, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(h, CURLOPT_SOCKOPTFUNCTION, OnSockOpt);
}

bool FetchText(const std::string& url, std::string& outBody, std::string& outErr, long timeoutSec) {
    outBody.clear();
    outErr.clear();
    InitCurlOnce();
    CURL* h = curl_easy_init();
    if (!h) { outErr = "curl init failed"; return false; }
    char errbuf[CURL_ERROR_SIZE] = {};
    StringBuf sb{&outBody, 64 * 1024, false};
    ApplyOpts(h, url, 8L, timeoutSec, errbuf);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, StringWriteCb);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &sb);
    CURLcode rc = curl_easy_perform(h);
    long code = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(h);
    if (sb.overflow || rc != CURLE_OK || code < 200 || code >= 300) {
        outErr = "HTTP " + std::to_string(code) + (errbuf[0] ? (std::string(": ") + errbuf) : "");
        return false;
    }
    return true;
}
#endif

} // namespace

bool ParseThemeUpdateFile(const std::string& text, ThemeUpdateInfo& out) {
    out = ThemeUpdateInfo{};
    std::string lines[4];
    int li = 0;
    size_t pos = 0;
    while (pos < text.size() && li < 4) {
        size_t nl = text.find('\n', pos);
        std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? text.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        line = Trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        lines[li++] = line;
    }
    if (li < 3) {
        out.error = "Invalid version manifest";
        return false;
    }
    std::string sha = ToLower(lines[2]);
    bool shaOk = (sha.size() == 64);
    for (size_t i = 0; shaOk && i < sha.size(); ++i) {
        char c = sha[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) shaOk = false;
    }
    if (!shaOk) {
        out.error = "Invalid SHA-256 in version manifest";
        return false;
    }
    if (lines[1].find('/') != std::string::npos || lines[1].find('\\') != std::string::npos ||
        lines[1].find("..") != std::string::npos) {
        out.error = "Invalid PKG name in manifest";
        return false;
    }
    out.ok      = true;
    out.version = lines[0];
    out.pkgName = lines[1];
    out.sha256  = sha;
    out.url     = (li >= 4 && !lines[3].empty())
                  ? lines[3]
                  : (std::string("https://raw.githubusercontent.com/BlowGuardian/SmackdLibrary/main/") + lines[1]);
    return true;
}

bool IsNewerThemeVersion(const std::string& remote, const std::string& current) {
    return SplitVer(remote) > SplitVer(current);
}

bool WriteUpdateRequestFile(const std::string& reqPath, int pid, uint32_t userId,
                            const std::string& titleId, const std::string& pkgPath, int delayMs) {
    char buf[640];
    int n = std::snprintf(buf, sizeof(buf),
                          "pid=%d\nuser=%u\ntitle=%s\npkg=%s\ndelay_ms=%d\n",
                          pid, userId, titleId.c_str(), pkgPath.c_str(), delayMs);
    if (n <= 0 || n >= static_cast<int>(sizeof(buf))) return false;
    return WriteWholeFile(reqPath, std::string(buf, static_cast<size_t>(n)));
}

void EnsureUpdateNetInit() {
#ifdef __ORBIS__
    InitCurlOnce();
#endif
}

ThemeUpdateInfo FetchThemeUpdateInfo() {
    ThemeUpdateInfo info;
#ifdef __ORBIS__
    std::string body, err;
    if (FetchText(kGithubThemeVerUrl, body, err, 10L) && ParseThemeUpdateFile(body, info)) {
        return info;
    }
    if (FetchText(kFallbackThemeVerUrl, body, err, 8L) && ParseThemeUpdateFile(body, info)) {
        return info;
    }
    info.ok = false;
    info.error = err.empty() ? "Update check failed" : err;
#else
    info.ok = false;
    info.error = "Host build";
#endif
    return info;
}

bool DownloadThemeUpdatePkg(const std::string& url, const std::string& partPath, std::atomic<int>& percentOut) {
    percentOut.store(0);
#ifdef __ORBIS__
    InitCurlOnce();
    FILE* f = std::fopen(partPath.c_str(), "wb");
    if (!f) return false;
    CURL* h = curl_easy_init();
    if (!h) { std::fclose(f); return false; }

    char errbuf[CURL_ERROR_SIZE] = {};
    ApplyOpts(h, url, 10L, 600L, errbuf);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, FileWriteCb);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, f);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, ProgressCb);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, static_cast<void*>(&percentOut));

    CURLcode rc = curl_easy_perform(h);
    long code = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(h);
    bool closed = (std::fclose(f) == 0);
    if (rc != CURLE_OK || code < 200 || code >= 300 || !closed) {
        LogMessage(LogLevel::Warn, "Theme update download failed: HTTP %ld curl=%d %s",
                   code, static_cast<int>(rc), errbuf);
        std::remove(partPath.c_str());
        return false;
    }
    percentOut.store(100);
    return true;
#else
    (void)url; (void)partPath;
    return false;
#endif
}

uint32_t ResolveForegroundUserId() {
#ifdef __ORBIS__
    int32_t uid = -1;
    if (sceUserServiceGetForegroundUser(&uid) >= 0 && uid > 0) return static_cast<uint32_t>(uid);
    if (sceUserServiceGetInitialUser(&uid) >= 0 && uid > 0) return static_cast<uint32_t>(uid);
#endif
    return 0;
}

bool DispatchUpdaterPayload(const std::string& updaterElfBytes, const std::string& ackPath, std::string& outErr) {
    outErr.clear();
    if (updaterElfBytes.empty()) {
        outErr = "updater.elf not bundled in PKG";
        return false;
    }
#ifdef __ORBIS__
    ::unlink(ackPath.c_str());

    int sock = ::socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        outErr = "PayLoader socket creation failed";
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(9090);
    addr.sin_addr.s_addr = htonl(0x7F000001u); // 127.0.0.1

    if (::connect(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(sock);
        outErr = "GoldHEN BinLoader/PayLoader (port 9090) not listening";
        return false;
    }

    size_t sent = 0;
    while (sent < updaterElfBytes.size()) {
        ssize_t n = ::send(sock, updaterElfBytes.data() + sent, updaterElfBytes.size() - sent, 0);
        if (n <= 0) {
            ::close(sock);
            outErr = "PayLoader send failed";
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    ::shutdown(sock, SHUT_WR);
    ::close(sock);
    LogMessage(LogLevel::Info, "Sent updater.elf (%zu bytes) to 127.0.0.1:9090", updaterElfBytes.size());

    // Poll for updater_ack.txt (up to 2.5 seconds)
    for (int i = 0; i < 25; ++i) {
        std::string ack;
        if (ReadWholeFile(ackPath, ack) && ack.find("ok=1") != std::string::npos) {
            LogMessage(LogLevel::Info, "Received updater ACK: ok=1");
            return true;
        }
        sceKernelUsleep(100000);
    }
    outErr = "Updater payload did not acknowledge within 2.5s";
    return false;
#else
    (void)ackPath;
    return true;
#endif
}

} // namespace smkd::tm
