// src/ime.cpp
// C++17 / PS4 sceImeDialog (UTF-16 ABI) with host/controller fallback OSK / PS4 + Host / SmackdLibrary target
#include "ime.hpp"
#include "log.hpp"

#include <cstdint>
#include <cstring>

#ifdef __ORBIS__
#include <orbis/Sysmodule.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>
#endif

namespace smkd {
namespace {

#ifdef __ORBIS__
struct ImeParam {
    int32_t userId;
    int32_t type;
    uint64_t supportedLanguages;
    int32_t enterLabel;
    int32_t inputMethod;
    void* filter;
    uint32_t option;
    uint32_t maxTextLength;
    uint16_t* inputTextBuffer;
    float posx;
    float posy;
    int32_t horizontalAlignment;
    int32_t verticalAlignment;
    const uint16_t* placeholder;
    const uint16_t* title;
    int8_t reserved[16];
};
static_assert(sizeof(ImeParam) == 96, "PS4 SceImeDialogParam layout must be 96 bytes");

struct ImeResult {
    int32_t endStatus; // 0 ok, 1 cancel, 2 aborted
    int8_t reserved[12];
};

typedef int (*FnCommonInit)();
typedef int (*FnImeInit)(const ImeParam*, const void*);
typedef int (*FnImeStatus)();
typedef int (*FnImeResult)(ImeResult*);
typedef int (*FnImeTerm)();

FnImeInit g_imeInit = nullptr;
FnImeStatus g_imeStatus = nullptr;
FnImeResult g_imeResult = nullptr;
FnImeTerm g_imeTerm = nullptr;
bool g_resolved = false;
bool g_available = false;
bool g_open = false;
uint16_t g_buf[256 + 1]{};
uint16_t g_title[64]{};

bool ResolveIme() {
    if (g_resolved) {
        return g_available;
    }
    g_resolved = true;
    sceSysmoduleLoadModule(ORBIS_SYSMODULE_IME_DIALOG);
    int common = static_cast<int>(sceKernelLoadStartModule("/system/common/lib/libSceCommonDialog.sprx", 0, nullptr, 0, nullptr, nullptr));
    int ime = static_cast<int>(sceKernelLoadStartModule("/system/common/lib/libSceImeDialog.sprx", 0, nullptr, 0, nullptr, nullptr));
    void* fnCommon = nullptr;
    if (common >= 0) {
        sceKernelDlsym(common, "sceCommonDialogInitialize", &fnCommon);
    }
    void *a = nullptr, *b = nullptr, *c = nullptr, *d = nullptr;
    if (ime >= 0) {
        sceKernelDlsym(ime, "sceImeDialogInit", &a);
        sceKernelDlsym(ime, "sceImeDialogGetStatus", &b);
        sceKernelDlsym(ime, "sceImeDialogGetResult", &c);
        sceKernelDlsym(ime, "sceImeDialogTerm", &d);
    }
    g_imeInit = reinterpret_cast<FnImeInit>(a);
    g_imeStatus = reinterpret_cast<FnImeStatus>(b);
    g_imeResult = reinterpret_cast<FnImeResult>(c);
    g_imeTerm = reinterpret_cast<FnImeTerm>(d);
    if (fnCommon) {
        reinterpret_cast<FnCommonInit>(fnCommon)();
    }
    g_available = g_imeInit && g_imeStatus && g_imeResult && g_imeTerm;
    LogMessage(g_available ? LogLevel::Info : LogLevel::Warn,
               "sceImeDialog %s", g_available ? "ready" : "unavailable, using built-in OSK");
    return g_available;
}

void Utf8ToUtf16(const std::string& in, uint16_t* out, size_t maxUnits) {
    size_t n = 0;
    for (size_t i = 0; i < in.size() && n < maxUnits;) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        int len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        unsigned cp = len == 1 ? c : len == 2 ? (c & 0x1Fu) : len == 3 ? (c & 0x0Fu) : (c & 0x07u);
        for (int k = 1; k < len && i + k < in.size(); ++k) {
            cp = (cp << 6) | (static_cast<unsigned char>(in[i + k]) & 0x3Fu);
        }
        i += static_cast<size_t>(len);
        if (cp < 0x10000u) {
            out[n++] = static_cast<uint16_t>(cp);
        }
    }
    out[n] = 0;
}

std::string Utf16ToUtf8(const uint16_t* in, size_t maxUnits) {
    std::string out;
    for (size_t i = 0; i < maxUnits && in[i] != 0; ++i) {
        const unsigned cp = in[i];
        if (cp >= 0xD800u && cp <= 0xDFFFu) {
            continue;
        }
        if (cp < 0x80u) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }
    return out;
}
#endif

} // namespace

bool ImeDialogBegin(const std::string& title, const std::string& initialText, int maxChars) {
#ifdef __ORBIS__
    if (g_open || !ResolveIme()) {
        return false;
    }
    if (maxChars < 1 || maxChars > 256) {
        maxChars = 256;
    }
    Utf8ToUtf16(initialText, g_buf, static_cast<size_t>(maxChars));
    Utf8ToUtf16(title, g_title, 63);

    int32_t userId = -1;
    sceUserServiceGetInitialUser(&userId);

    ImeParam p{};
    p.userId = userId >= 0 ? userId : 254;
    p.enterLabel = 0;
    p.maxTextLength = static_cast<uint32_t>(maxChars);
    p.inputTextBuffer = g_buf;
    p.posx = 960.0f;
    p.posy = 540.0f;
    p.horizontalAlignment = 1;
    p.verticalAlignment = 1;
    p.title = g_title;

    int rc = g_imeInit(&p, nullptr);
    if (rc != 0) {
        LogMessage(LogLevel::Warn, "sceImeDialogInit failed: 0x%08X", static_cast<unsigned>(rc));
        return false;
    }
    g_open = true;
    return true;
#else
    (void)title;
    (void)initialText;
    (void)maxChars;
    return false;
#endif
}

ImePollStatus ImeDialogPoll(std::string& outText) {
#ifdef __ORBIS__
    if (!g_open) {
        return ImePollStatus::Cancelled;
    }
    const int status = g_imeStatus();
    if (status == 1) {
        return ImePollStatus::Running;
    }
    ImeResult r{};
    const int rc = (status == 2) ? g_imeResult(&r) : -1;
    g_imeTerm();
    g_open = false;
    if (status == 2 && rc == 0 && r.endStatus == 0) {
        outText = Utf16ToUtf8(g_buf, 256);
        return ImePollStatus::Confirmed;
    }
    return ImePollStatus::Cancelled;
#else
    (void)outText;
    return ImePollStatus::Cancelled;
#endif
}

bool ImeDialogIsNativeActive() {
#ifdef __ORBIS__
    return g_open;
#else
    return false;
#endif
}

} // namespace smkd
