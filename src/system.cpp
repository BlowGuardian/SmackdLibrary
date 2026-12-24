// src/system.cpp
// C++17 / PS4 sandbox escape, FW version, storage, and asset helpers / PS4 + Host / SmackdLibrary target
#include "system.hpp"
#include "log.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

#ifdef __ORBIS__
#include <libjbc.h>
#include <orbis/Sysmodule.h>
#include <orbis/SystemService.h>
#include <orbis/libkernel.h>
#include <sys/statvfs.h>
#include <unistd.h>
#else
#include <sys/statvfs.h>
#endif

namespace smkd {
namespace {

#ifdef __ORBIS__
jbc_cred g_origCred{};
bool g_haveOrigCred = false;
bool g_escaped = false;

int BcdToInt(uint32_t v) {
    return static_cast<int>(((v >> 4) & 0xF) * 10 + (v & 0xF));
}
#endif

} // namespace

bool ReadWholeFile(const std::string& path, std::string& out) {
    out.clear();
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return false;
    }
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return false;
    }
    long sz = std::ftell(f);
    if (sz < 0) {
        std::fclose(f);
        return false;
    }
    if (std::fseek(f, 0, SEEK_SET) != 0) {
        std::fclose(f);
        return false;
    }
    out.resize(static_cast<size_t>(sz));
    if (sz > 0) {
        size_t got = std::fread(&out[0], 1, static_cast<size_t>(sz), f);
        if (got != static_cast<size_t>(sz)) {
            out.clear();
            std::fclose(f);
            return false;
        }
    }
    std::fclose(f);
    return true;
}

bool WriteWholeFile(const std::string& path, const std::string& data) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        return false;
    }
    bool ok = true;
    if (!data.empty()) {
        ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    }
    if (std::fclose(f) != 0) {
        ok = false;
    }
    return ok;
}

bool FileExists(const std::string& path) {
    struct stat st {};
    return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool EnsureDirectoryTree(const std::string& path) {
    if (path.empty()) {
        return false;
    }
    std::string cur;
    cur.reserve(path.size());
    for (size_t i = 0; i < path.size(); ++i) {
        char ch = path[i];
        cur.push_back(ch);
        if ((ch == '/' || i + 1 == path.size()) && cur.size() > 1) {
            if (mkdir(cur.c_str(), 0777) != 0 && errno != EEXIST) {
                struct stat st{};
                if (stat(cur.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
                    return false;
                }
            }
        }
    }
    return true;
}

bool PreloadAppAssets(const std::string& appRoot, SystemAssets& outAssets) {
    const std::string base = (!appRoot.empty() && appRoot.back() == '/') ? appRoot : (appRoot + "/");
    bool okFont = ReadWholeFile(base + "assets/fonts/NotoSans-Regular.ttf", outAssets.fontData);
    bool okSplash = ReadWholeFile(base + "assets/images/splash.png", outAssets.splashPng);
    bool okCover = ReadWholeFile(base + "assets/images/placeholder_cover.png", outAssets.placeholderCoverPng);
    bool okCa = ReadWholeFile(base + "assets/misc/cacert.pem", outAssets.caBundlePem);

    LogMessage(okFont ? LogLevel::Info : LogLevel::Error,
               "Preload font: %s (%zu bytes)", okFont ? "ok" : "FAILED", outAssets.fontData.size());
    LogMessage(okSplash ? LogLevel::Info : LogLevel::Warn,
               "Preload splash: %s (%zu bytes)", okSplash ? "ok" : "missing", outAssets.splashPng.size());
    LogMessage(okCover ? LogLevel::Info : LogLevel::Warn,
               "Preload placeholder cover: %s (%zu bytes)", okCover ? "ok" : "missing", outAssets.placeholderCoverPng.size());
    LogMessage(okCa ? LogLevel::Info : LogLevel::Warn,
               "Preload cacert.pem: %s (%zu bytes)", okCa ? "ok" : "missing", outAssets.caBundlePem.size());
    return okFont;
}

bool EscapeSandbox() {
#ifdef __ORBIS__
    if (g_escaped) {
        return true;
    }
    if (jbc_get_cred(&g_origCred) != 0) {
        LogMessage(LogLevel::Error, "jbc_get_cred failed");
        return false;
    }
    g_haveOrigCred = true;
    jbc_cred elevated = g_origCred;
    if (jbc_jailbreak_cred(&elevated) != 0) {
        LogMessage(LogLevel::Error, "jbc_jailbreak_cred failed");
        return false;
    }
    if (jbc_set_cred(&elevated) != 0) {
        LogMessage(LogLevel::Error, "jbc_set_cred failed");
        return false;
    }
    g_escaped = true;
    LogMessage(LogLevel::Info, "Sandbox escaped cleanly via libjbc");
    return true;
#else
    return true;
#endif
}

void RestoreSandbox() {
#ifdef __ORBIS__
    if (g_escaped && g_haveOrigCred) {
        int rc = jbc_set_cred(&g_origCred);
        LogMessage(rc == 0 ? LogLevel::Info : LogLevel::Warn, "RestoreSandbox: 0x%08X", static_cast<unsigned>(rc));
        if (rc == 0) {
            g_escaped = false;
        }
    }
#endif
}

bool IsSandboxEscaped() {
#ifdef __ORBIS__
    return g_escaped;
#else
    return true;
#endif
}

std::string GetFirmwareString() {
#ifdef __ORBIS__
    OrbisKernelSwVersion ver{};
    ver.Size = sizeof(ver);
    if (sceKernelGetSystemSwVersion(&ver) >= 0 && ver.VersionString[0] != '\0') {
        return std::string(ver.VersionString);
    }
    return "09.00";
#else
    return "11.00-host";
#endif
}

double GetFirmwareNumber() {
#ifdef __ORBIS__
    OrbisKernelSwVersion ver{};
    ver.Size = sizeof(ver);
    if (sceKernelGetSystemSwVersion(&ver) >= 0 && ver.Version != 0) {
        return BcdToInt(ver.Version >> 24) + BcdToInt(ver.Version >> 16) / 100.0;
    }
    return 9.00;
#else
    return 11.00;
#endif
}

uint64_t GetFreeSpaceBytes(const std::string& path) {
    struct statvfs st{};
    if (statvfs(path.c_str(), &st) != 0) {
        return 0;
    }
    return static_cast<uint64_t>(st.f_bavail) * static_cast<uint64_t>(st.f_frsize ? st.f_frsize : st.f_bsize);
}

uint64_t GetTotalSpaceBytes(const std::string& path) {
    struct statvfs st{};
    if (statvfs(path.c_str(), &st) != 0) {
        return 0;
    }
    return static_cast<uint64_t>(st.f_blocks) * static_cast<uint64_t>(st.f_frsize ? st.f_frsize : st.f_bsize);
}

#ifdef __ORBIS__
extern "C" int mbedtls_hardware_poll(void*, unsigned char* output, size_t len, size_t* olen) {
    if (!output || !olen) {
        return -1;
    }
    *olen = 0;
    FILE* f = std::fopen("/dev/urandom", "rb");
    if (f) {
        size_t got = std::fread(output, 1, len, f);
        std::fclose(f);
        if (got > 0) {
            *olen = got;
            return 0;
        }
    }
    // Fallback mixer using high-resolution process timer if /dev/urandom is unavailable pre-escape.
    uint64_t state = sceKernelGetProcessTime() ^ 0x9E3779B97F4A7C15ull;
    for (size_t i = 0; i < len; ++i) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        output[i] = static_cast<unsigned char>(state & 0xFFu);
    }
    *olen = len;
    return 0;
}
#endif

void SendSystemNotification(const std::string& message) {
    LogMessage(LogLevel::Info, "Notify: %s", message.c_str());
#ifdef __ORBIS__
    typedef void (*FnNotify)(int, const char*);
    static FnNotify fnNotify = nullptr;
    static bool lookedUp = false;
    if (!lookedUp) {
        lookedUp = true;
        int handle = static_cast<int>(sceKernelLoadStartModule("/system/common/lib/libSceSysUtil.sprx", 0, nullptr, 0, nullptr, nullptr));
        void* sym = nullptr;
        if (handle >= 0 && sceKernelDlsym(handle, "sceSysUtilSendSystemNotificationWithText", &sym) == 0) {
            fnNotify = reinterpret_cast<FnNotify>(sym);
        }
    }
    if (fnNotify) {
        fnNotify(222, message.c_str());
    }
#endif
}

[[noreturn]] void ExitApplication(int code) {
    (void)code;
    LogFlush();
    LogClose();
    RestoreSandbox();
#ifdef __ORBIS__
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE);
    sceSystemServiceLoadExec("exit", nullptr);
    for (;;) {
        sceKernelUsleep(1000000);
    }
#else
    std::exit(code);
#endif
}

} // namespace smkd
