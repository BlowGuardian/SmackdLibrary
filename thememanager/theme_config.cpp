// thememanager/theme_config.cpp
// C++17 / Theme presets, config persistence, PS4 param.sfo + trophy->Gamerscore + account sync, GoldHEN installer / PS4 + Host
#include "theme_config.hpp"
#include "log.hpp"
#include "system.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>

#ifdef __ORBIS__
#include <orbis/Sysmodule.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>
namespace {
int64_t GoldHenSys500(int64_t cmd, void* arg) {
    int64_t rax = 500;
    int64_t rdi = cmd;
    int64_t rsi = reinterpret_cast<int64_t>(arg);
    __asm__ volatile("syscall; jnc 1f; negq %%rax; 1:"
                     : "+a"(rax), "+D"(rdi), "+S"(rsi)
                     :
                     : "rcx", "r11", "cc", "memory");
    return rax;
}
struct GhPrxLoad {
    char process_name[32];
    char prx_path[100];
    uint64_t res;
} __attribute__((packed));
int GoldHenProcPrxLoad(const char* procName, const char* prxPath) {
    GhPrxLoad args{};
    std::snprintf(args.process_name, sizeof(args.process_name), "%s", procName);
    std::snprintf(args.prx_path, sizeof(args.prx_path), "%s", prxPath);
    int64_t rc = GoldHenSys500(6 /* GOLDHEN_SDK_CMD_PROCESS_PRX_LOAD */, &args);
    if (rc < 0) return static_cast<int>(rc);
    return static_cast<int>(args.res);
}
} // namespace
#endif

namespace smkd::tm {
namespace {

int ClampInt(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

float ClampFloat(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

std::string TrimStr(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string ToLowerStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string SanitizeSingleLine(std::string s) {
    for (char& c : s) {
        if (c == '\r' || c == '\n' || c == '|') c = ' ';
    }
    return s;
}

std::string SanitizeProfileName(const std::string& name) {
    std::string out;
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == ' ') {
            out.push_back(c);
        }
    }
    out = TrimStr(out);
    if (out.empty()) out = "CustomProfile";
    if (out.size() > 36) out.resize(36);
    return out;
}

std::string HexStr(uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08X", v);
    return buf;
}

std::string UserIdToHex8(uint32_t uid) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08x", static_cast<unsigned>(uid));
    return buf;
}

uint32_t ParseHex(const std::string& s, uint32_t fallback) {
    std::string t = TrimStr(s);
    if (t.empty()) return fallback;
    if (t.rfind("0x", 0) == 0 || t.rfind("0X", 0) == 0) t = t.substr(2);
    else if (t[0] == '#') t = t.substr(1);
    char* end = nullptr;
    unsigned long v = std::strtoul(t.c_str(), &end, 16);
    return (end && end != t.c_str()) ? static_cast<uint32_t>(v) : fallback;
}

bool IsValidTitleId(const std::string& tid) {
    if (tid.size() != 9) return false;
    for (int i = 0; i < 4; ++i) {
        if (!std::isupper(static_cast<unsigned char>(tid[static_cast<size_t>(i)]))) return false;
    }
    for (int i = 4; i < 9; ++i) {
        if (!std::isdigit(static_cast<unsigned char>(tid[static_cast<size_t>(i)]))) return false;
    }
    return true;
}

bool IsHex8(const char* s, uint32_t& outUid) {
    if (!s || std::strlen(s) != 8) return false;
    for (int i = 0; i < 8; ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(s[i]))) return false;
    }
    char* end = nullptr;
    unsigned long v = std::strtoul(s, &end, 16);
    if (!end || *end != '\0' || v == 0 || v == 0xFFFFFFFFul) return false;
    outUid = static_cast<uint32_t>(v);
    return true;
}

std::string g_bundledShellPrx;
std::string g_bundledHookPrx;
std::vector<NamedAssetBytes> g_bundledAssets;

bool WriteBundledOrFile(const std::string& memBytes, const std::string& srcFile,
                        const std::string& dst, mode_t mode, std::string& outErr) {
    const std::string* ptr = &memBytes;
    std::string diskBytes;
    if (ptr->empty()) {
        if (!ReadWholeFile(srcFile, diskBytes) || diskBytes.empty()) {
            outErr = "Missing bundled file: " + srcFile;
            return false;
        }
        ptr = &diskBytes;
    }
    const std::string tmp = dst + ".tmp";
    if (!WriteWholeFile(tmp, *ptr)) {
        outErr = "Failed to write: " + dst;
        return false;
    }
    ::chmod(tmp.c_str(), mode);
    if (::rename(tmp.c_str(), dst.c_str()) != 0) {
        ::unlink(tmp.c_str());
        outErr = "Failed to replace: " + dst;
        return false;
    }
    ::chmod(dst.c_str(), mode);
    return true;
}

void AppendLogFileLines(const std::string& label, const std::string& path,
                        std::vector<std::string>& out, size_t maxPerFile) {
    std::string raw;
    if (!ReadWholeFile(path, raw) || raw.empty()) return;
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t nl = raw.find('\n', pos);
        std::string ln = (nl == std::string::npos) ? raw.substr(pos) : raw.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? raw.size() : nl + 1;
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        if (!ln.empty()) lines.push_back(ln);
    }
    size_t start = lines.size() > maxPerFile ? (lines.size() - maxPerFile) : 0;
    for (size_t i = start; i < lines.size(); ++i) {
        out.push_back("[" + label + "] " + lines[i]);
    }
}

// ─── Minimal JSON String Extractor (no cJSON dependency for host-test) ───────

std::string ExtractJsonStringField(const std::string& json, const char* key) {
    std::string pat = std::string("\"") + key + "\"";
    size_t p = json.find(pat);
    while (p != std::string::npos) {
        size_t q = p + pat.size();
        while (q < json.size() && std::isspace(static_cast<unsigned char>(json[q]))) ++q;
        if (q < json.size() && json[q] == ':') {
            ++q;
            while (q < json.size() && std::isspace(static_cast<unsigned char>(json[q]))) ++q;
            if (q < json.size() && json[q] == '"') {
                ++q;
                std::string val;
                while (q < json.size() && json[q] != '"') {
                    if (json[q] == '\\' && q + 1 < json.size()) {
                        ++q;
                        char esc = json[q];
                        if (esc == 'n' || esc == 'r' || esc == 't') val.push_back(' ');
                        else val.push_back(esc);
                    } else {
                        val.push_back(json[q]);
                    }
                    ++q;
                }
                val = SanitizeSingleLine(TrimStr(val));
                if (!val.empty()) return val;
            }
        }
        p = json.find(pat, p + pat.size());
    }
    return {};
}

// ─── Pure C++ Read-Only SQLite3 B-Tree Reader (for PS4 trophy_local.db) ──────

uint16_t ReadBe16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint32_t ReadBe32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

size_t ReadVarint(const uint8_t* p, const uint8_t* end, uint64_t& out) {
    out = 0;
    size_t i = 0;
    while (i < 8 && (p + i) < end) {
        uint8_t b = p[i++];
        out = (out << 7) | (b & 0x7Fu);
        if ((b & 0x80u) == 0) return i;
    }
    if (i == 8 && (p + i) < end) {
        out = (out << 8) | p[i++];
        return i;
    }
    return 0;
}

struct SqlField {
    bool isInt = false;
    int64_t intVal = 0;
    std::string strVal;
};

bool ReadSqlitePayload(const std::string& db, uint32_t pageSize, uint32_t usableSize,
                       const uint8_t* cellPtr, const uint8_t* pageEnd,
                       uint64_t payloadLen, std::string& outPayload) {
    outPayload.clear();
    if (payloadLen == 0 || payloadLen > 1024ull * 1024ull) return false;
    const uint32_t maxLocal = usableSize > 35 ? (usableSize - 35) : 0;
    if (payloadLen <= maxLocal) {
        if (cellPtr + payloadLen > pageEnd) return false;
        outPayload.assign(reinterpret_cast<const char*>(cellPtr), static_cast<size_t>(payloadLen));
        return true;
    }
    const uint32_t minLocal = ((usableSize - 12) * 32u / 255u) > 23 ? (((usableSize - 12) * 32u / 255u) - 23) : 0;
    const uint32_t k = minLocal + static_cast<uint32_t>((payloadLen - minLocal) % (usableSize - 4));
    const uint32_t localLen = (k <= maxLocal) ? k : minLocal;
    if (cellPtr + localLen + 4 > pageEnd) return false;

    outPayload.reserve(static_cast<size_t>(payloadLen));
    outPayload.append(reinterpret_cast<const char*>(cellPtr), localLen);
    uint32_t ovPage = ReadBe32(cellPtr + localLen);

    const uint32_t totalPages = static_cast<uint32_t>(db.size() / pageSize);
    int hops = 0;
    while (ovPage != 0 && outPayload.size() < payloadLen && hops++ < 512) {
        if (ovPage > totalPages) break;
        const size_t off = static_cast<size_t>(ovPage - 1) * pageSize;
        if (off + usableSize > db.size()) break;
        const uint8_t* op = reinterpret_cast<const uint8_t*>(db.data() + off);
        uint32_t nextOv = ReadBe32(op);
        size_t take = std::min<size_t>(usableSize - 4, static_cast<size_t>(payloadLen) - outPayload.size());
        outPayload.append(reinterpret_cast<const char*>(op + 4), take);
        ovPage = nextOv;
    }
    return outPayload.size() == payloadLen;
}

bool DecodeSqliteRecord(const std::string& payload, std::vector<SqlField>& outCols) {
    outCols.clear();
    const uint8_t* p = reinterpret_cast<const uint8_t*>(payload.data());
    const uint8_t* end = p + payload.size();
    uint64_t hdrLen = 0;
    size_t n = ReadVarint(p, end, hdrLen);
    if (n == 0 || hdrLen < n || hdrLen > payload.size()) return false;

    std::vector<uint64_t> stypes;
    const uint8_t* hp = p + n;
    const uint8_t* hdrEnd = p + hdrLen;
    while (hp < hdrEnd) {
        uint64_t st = 0;
        size_t sn = ReadVarint(hp, hdrEnd, st);
        if (sn == 0) return false;
        stypes.push_back(st);
        hp += sn;
    }

    const uint8_t* dp = hdrEnd;
    outCols.resize(stypes.size());
    for (size_t i = 0; i < stypes.size(); ++i) {
        uint64_t st = stypes[i];
        SqlField& f = outCols[i];
        auto readSignedBe = [&](size_t bytes) -> bool {
            if (dp + bytes > end) return false;
            uint64_t u = 0;
            for (size_t b = 0; b < bytes; ++b) u = (u << 8) | dp[b];
            uint64_t signBit = 1ull << (bytes * 8 - 1);
            if (u & signBit) u |= (~0ull << (bytes * 8));
            f.isInt = true;
            f.intVal = static_cast<int64_t>(u);
            dp += bytes;
            return true;
        };
        if (st == 0 || st == 10 || st == 11) {
            // NULL / internal
        } else if (st == 1) {
            if (!readSignedBe(1)) return false;
        } else if (st == 2) {
            if (!readSignedBe(2)) return false;
        } else if (st == 3) {
            if (!readSignedBe(3)) return false;
        } else if (st == 4) {
            if (!readSignedBe(4)) return false;
        } else if (st == 5) {
            if (!readSignedBe(6)) return false;
        } else if (st == 6) {
            if (!readSignedBe(8)) return false;
        } else if (st == 7) {
            if (dp + 8 > end) return false;
            dp += 8;
        } else if (st == 8) {
            f.isInt = true;
            f.intVal = 0;
        } else if (st == 9) {
            f.isInt = true;
            f.intVal = 1;
        } else if (st >= 12) {
            size_t len = static_cast<size_t>((st - 12) / 2);
            if (dp + len > end) return false;
            if ((st & 1u) != 0) {
                f.strVal.assign(reinterpret_cast<const char*>(dp), len);
            }
            dp += len;
        }
    }
    return true;
}

void CollectTableRows(const std::string& db, uint32_t pageSize, uint32_t usableSize,
                      uint32_t pageNum, std::vector<std::vector<SqlField>>& outRows, int depth = 0) {
    if (depth > 16 || pageNum == 0) return;
    const uint32_t totalPages = static_cast<uint32_t>(db.size() / pageSize);
    if (pageNum > totalPages) return;
    const size_t pageOff = static_cast<size_t>(pageNum - 1) * pageSize;
    const uint8_t* pageStart = reinterpret_cast<const uint8_t*>(db.data() + pageOff);
    const uint8_t* pageEnd   = pageStart + usableSize;
    const size_t hdrOff = (pageNum == 1) ? 100 : 0;
    if (pageOff + hdrOff + 12 > db.size()) return;
    const uint8_t* hdr = pageStart + hdrOff;
    const uint8_t pageType = hdr[0];
    const uint16_t cellCount = ReadBe16(hdr + 3);

    if (pageType == 0x05) {
        const uint32_t rightChild = ReadBe32(hdr + 8);
        const uint8_t* ptrs = hdr + 12;
        for (uint16_t i = 0; i < cellCount; ++i) {
            if (ptrs + (i + 1) * 2 > pageEnd) break;
            uint16_t coff = ReadBe16(ptrs + i * 2);
            if (coff + 4 > usableSize) continue;
            uint32_t leftChild = ReadBe32(pageStart + coff);
            CollectTableRows(db, pageSize, usableSize, leftChild, outRows, depth + 1);
        }
        CollectTableRows(db, pageSize, usableSize, rightChild, outRows, depth + 1);
    } else if (pageType == 0x0D) {
        const uint8_t* ptrs = hdr + 8;
        for (uint16_t i = 0; i < cellCount; ++i) {
            if (ptrs + (i + 1) * 2 > pageEnd) break;
            uint16_t coff = ReadBe16(ptrs + i * 2);
            if (coff >= usableSize) continue;
            const uint8_t* cp = pageStart + coff;
            uint64_t plen = 0, rowid = 0;
            size_t n1 = ReadVarint(cp, pageEnd, plen);
            if (n1 == 0) continue;
            size_t n2 = ReadVarint(cp + n1, pageEnd, rowid);
            if (n2 == 0) continue;
            std::string payload;
            if (!ReadSqlitePayload(db, pageSize, usableSize, cp + n1 + n2, pageEnd, plen, payload)) continue;
            std::vector<SqlField> cols;
            if (DecodeSqliteRecord(payload, cols)) {
                outRows.push_back(std::move(cols));
            }
        }
    }
}

std::vector<std::string> ParseCreateTableColumns(const std::string& sql) {
    std::vector<std::string> cols;
    size_t open = sql.find('(');
    size_t close = sql.rfind(')');
    if (open == std::string::npos || close == std::string::npos || close <= open) return cols;

    int paren = 0;
    size_t start = open + 1;
    auto pushToken = [&](size_t a, size_t b) {
        std::string item = TrimStr(sql.substr(a, b - a));
        if (item.empty()) return;
        std::string low = ToLowerStr(item);
        if (low.rfind("primary ", 0) == 0 || low.rfind("unique", 0) == 0 ||
            low.rfind("constraint", 0) == 0 || low.rfind("foreign", 0) == 0 ||
            low.rfind("check", 0) == 0) {
            return;
        }
        size_t sp = 0;
        if (item[0] == '"' || item[0] == '`' || item[0] == '[') {
            char endC = (item[0] == '[') ? ']' : item[0];
            size_t q = item.find(endC, 1);
            if (q != std::string::npos) item = item.substr(1, q - 1);
        } else {
            while (sp < item.size() && !std::isspace(static_cast<unsigned char>(item[sp]))) ++sp;
            item = item.substr(0, sp);
        }
        cols.push_back(ToLowerStr(item));
    };

    for (size_t i = open + 1; i < close; ++i) {
        if (sql[i] == '(') ++paren;
        else if (sql[i] == ')' && paren > 0) --paren;
        else if (sql[i] == ',' && paren == 0) {
            pushToken(start, i);
            start = i + 1;
        }
    }
    pushToken(start, close);
    return cols;
}

} // namespace

// ─── Presets & Stealth Metadata (Stock Retail vs NiNJA Stealth ONLY) ─────────

const std::vector<PresetInfo>& GetBuiltInPresets() {
    static const std::vector<PresetInfo> kPresets = {
        {"x360_nxe_retail",    "360 NXE",      "1:1 NXE 2008 Emerald Channels & Chrome Orb",     0xFF0C5E0Cu, 0xFF0D1418u},
        {"x360_nxe_ninja",     "NiNJA NXE",    "1:1 NXE + NiNJA Stealth Royal Purple & Cyan",   0xFF5E2B97u, 0xFF120E1Fu},
        {"x360_blades_retail", "360 Blades",   "1:1 Classic 2005 Curved Blades & Chrome Rails", 0xFF0C5E0Cu, 0xFF0D1812u},
        {"x360_blades_ninja",  "NiNJA Blades", "1:1 Classic 2005 Blades + NiNJA Stealth HUD",   0xFF5E2B97u, 0xFF120E1Fu},
    };
    return kPresets;
}

const StealthServerMeta& GetStealthServerMeta(int stealthServer) {
    static const StealthServerMeta kServers[2] = {
        {SMKD_STEALTH_RETAIL, "Stock Retail (Xbox Live)", "360",
         "XBOX LIVE CONNECTED  |  STOCK RETAIL HUD",
         "bg_nxe.png", "x360_trophy.png", "x360_orb.png",
         0xFF0C5E0Cu, 0xFF28B828u, 0xF20D1418u},
        {SMKD_STEALTH_NINJA, "NiNJA Stealth (XBLS)", "NiNJA",
         "NiNJA STEALTH XBLS  |  KV: UNBANNED  |  ONLINE",
         "bg_ninja.png", "crest_ninja.png", "orb_ninja.png",
         0xFF5E2B97u, 0xFF00F0FFu, 0xF2120E1Fu},
    };
    int idx = (stealthServer >= 1) ? 1 : 0;
    return kServers[idx];
}

const char* X360StyleName(int style) {
    switch (style) {
        case SMKD_X360_OVERLAY_ONLY: return "Overlay Only (PS4 Home)";
        case SMKD_X360_NXE:          return "NXE 2008 (1:1 Full Home)";
        case SMKD_X360_BLADES:       return "Classic Blades 2005 (1:1)";
        default:                     return "NXE 2008 (1:1 Full Home)";
    }
}

const char* StealthServerName(int server) {
    return GetStealthServerMeta(server).name;
}

ThemeConfig MakeXbox360Config(int x360Style, int stealthServer, const std::string& gamertag, int gamerscore) {
    int mappedStyle = (x360Style > 2) ? SMKD_X360_NXE : ClampInt(x360Style, 0, 2);
    int mappedStealth = (stealthServer >= 1) ? SMKD_STEALTH_NINJA : SMKD_STEALTH_RETAIL;
    const StealthServerMeta& sm = GetStealthServerMeta(mappedStealth);

    ThemeConfig c;
    c.x360Style     = mappedStyle;
    c.stealthServer = mappedStealth;
    c.gamertag      = gamertag.empty() ? "Player" : gamertag;
    c.gamerscore    = ClampInt(gamerscore, 0, 999999);

    const char* styleShort = (c.x360Style == SMKD_X360_BLADES) ? "Blades" :
                             (c.x360Style == SMKD_X360_OVERLAY_ONLY) ? "Overlay" : "NXE";
    c.presetName = std::string(sm.shortTag) + " " + styleShort;

    c.notifStyle    = (c.stealthServer == SMKD_STEALTH_RETAIL) ? SMKD_NOTIF_XBOX360_PILL : SMKD_NOTIF_STEALTH_BAR;
    c.notifPos      = (c.stealthServer == SMKD_STEALTH_RETAIL) ? SMKD_POS_BOTTOM_CENTER : SMKD_POS_TOP_RIGHT;
    c.notifDurMs    = 4500;
    c.notifW        = 620;
    c.notifH        = 94;
    c.notifBorderW  = 2;
    c.notifOpacity  = 0.96f;
    c.notifSuppress = true;
    c.notifBg       = (sm.dashBg & 0x00FFFFFFu) | 0xF5000000u;
    c.notifBorder   = sm.secondaryAccent;
    c.notifAccent   = sm.primaryAccent;
    c.notifTitleC   = 0xFFFFFFFFu;
    c.notifBodyC    = 0xFFE2E8F0u;
    c.notifBadge    = sm.shortTag;
    c.notifPrefix   = (c.stealthServer == SMKD_STEALTH_RETAIL) ? "Achievement Unlocked" : "NiNJA Stealth";

    c.barMode      = (c.x360Style == SMKD_X360_BLADES) ? SMKD_BAR_BOTTOM : SMKD_BAR_TOP;
    c.barH         = 48;
    c.barOpacity   = 0.94f;
    c.barShowClock = true;
    c.barShowTag   = true;
    c.barBg        = (sm.dashBg & 0x00FFFFFFu) | 0xF2000000u;
    c.barAccent    = sm.primaryAccent;
    c.barText      = 0xFFFFFFFFu;
    c.barLeft      = sm.kvText;
    c.barRight     = c.gamertag + " (" + std::to_string(c.gamerscore) + "G)";

    c.guideMode     = SMKD_GUIDE_COMBO_TOGGLE;
    c.guideSide     = 0;
    c.guideW        = 480;
    c.guideBg       = (sm.dashBg & 0x00FFFFFFu) | 0xF6000000u;
    c.guideBorder   = sm.secondaryAccent;
    c.guideAccent   = sm.primaryAccent;
    c.guideText     = 0xFFFFFFFFu;
    c.guideTitle    = (c.stealthServer == SMKD_STEALTH_RETAIL) ? "Xbox 360 Guide" : "NiNJA Guide";
    c.guideSubtitle = c.gamertag + "  |  " + std::to_string(c.gamerscore) + "G  |  " + sm.shortTag;

    c.frameMode    = SMKD_FRAME_TOP_BOT;
    c.frameThick   = 3;
    c.frameColor   = sm.primaryAccent;
    c.tintColor    = sm.dashBg & 0x00FFFFFFu;
    c.tintOpacity  = 0.08f;

    c.dashCard     = 1;
    c.dashBg       = sm.dashBg;
    c.dashAccent   = sm.primaryAccent;
    c.dashOpacity  = 0.88f;

    ClampThemeConfig(c);
    return c;
}

ThemeConfig MakePreset(int index) {
    switch (index) {
        case 0:  return MakeXbox360Config(SMKD_X360_NXE,    SMKD_STEALTH_RETAIL);
        case 1:  return MakeXbox360Config(SMKD_X360_NXE,    SMKD_STEALTH_NINJA);
        case 2:  return MakeXbox360Config(SMKD_X360_BLADES, SMKD_STEALTH_RETAIL);
        case 3:  return MakeXbox360Config(SMKD_X360_BLADES, SMKD_STEALTH_NINJA);
        default: return MakeXbox360Config(SMKD_X360_NXE,    SMKD_STEALTH_RETAIL);
    }
}

const std::vector<ColorSwatch>& GetColorSwatches() {
    static const std::vector<ColorSwatch> kSwatches = {
        {"Xbox Green",     0xFF107C10u},
        {"Xbox Bright",    0xFF28B828u},
        {"Xbox Lime",      0xFF7FBA00u},
        {"NiNJA Purple",   0xFF5E2B97u},
        {"NiNJA Violet",   0xFF9D4EDDu},
        {"NiNJA Cyan",     0xFF00F0FFu},
        {"Obsidian",       0xF20D1418u},
        {"Slate",          0xF2141923u},
        {"Pure White",     0xFFFFFFFFu},
    };
    return kSwatches;
}

int FindNearestSwatch(uint32_t argb) {
    const auto& sw = GetColorSwatches();
    for (size_t i = 0; i < sw.size(); ++i) {
        if ((sw[i].argb & 0x00FFFFFFu) == (argb & 0x00FFFFFFu)) {
            return static_cast<int>(i);
        }
    }
    return 0;
}

uint32_t CycleSwatch(uint32_t current, int delta) {
    const auto& sw = GetColorSwatches();
    const int n = static_cast<int>(sw.size());
    int idx = FindNearestSwatch(current);
    idx = (idx + delta % n + n) % n;
    return sw[static_cast<size_t>(idx)].argb;
}

const char* NotifStyleName(int style) {
    switch (style) {
        case SMKD_NOTIF_XBOX360_PILL: return "Xbox 360 Pill";
        case SMKD_NOTIF_STEALTH_BAR:  return "NiNJA Stealth Pill";
        case SMKD_NOTIF_PS4_GLASS:    return "PS4 Glass Card";
        case SMKD_NOTIF_MINIMAL:      return "Minimal";
        default:                      return "Xbox 360 Pill";
    }
}

const char* NotifPosName(int pos) {
    switch (pos) {
        case SMKD_POS_TOP_LEFT:      return "Top-Left";
        case SMKD_POS_TOP_CENTER:    return "Top-Center";
        case SMKD_POS_TOP_RIGHT:     return "Top-Right";
        case SMKD_POS_BOTTOM_LEFT:   return "Bottom-Left";
        case SMKD_POS_BOTTOM_CENTER: return "Bottom-Center";
        case SMKD_POS_BOTTOM_RIGHT:  return "Bottom-Right";
        default:                     return "Bottom-Center";
    }
}

const char* BarModeName(int mode) {
    switch (mode) {
        case SMKD_BAR_OFF:    return "Hidden";
        case SMKD_BAR_TOP:    return "Top Bar";
        case SMKD_BAR_BOTTOM: return "Bottom Bar";
        default:              return "Top Bar";
    }
}

const char* GuideModeName(int mode) {
    switch (mode) {
        case SMKD_GUIDE_OFF:          return "Disabled";
        case SMKD_GUIDE_COMBO_TOGGLE: return "Combo Toggle (L1+R1+Options)";
        case SMKD_GUIDE_ALWAYS_ON:    return "Always Visible";
        default:                      return "Combo Toggle (L1+R1+Options)";
    }
}

const char* FrameModeName(int mode) {
    switch (mode) {
        case SMKD_FRAME_NONE:    return "None";
        case SMKD_FRAME_TOP_BOT: return "Top & Bottom Bars";
        case SMKD_FRAME_FULL:    return "Full 4-Side Frame";
        default:                 return "Top & Bottom Bars";
    }
}

const char* DashCardName(int mode) {
    switch (mode) {
        case 0:  return "Hidden";
        case 1:  return "Stealth Status Card";
        case 2:  return "Compact Emblem";
        default: return "Stealth Status Card";
    }
}

void ClampThemeConfig(ThemeConfig& cfg) {
    cfg.notifStyle   = ClampInt(cfg.notifStyle, 0, 3);
    cfg.notifPos     = ClampInt(cfg.notifPos, 0, 5);
    cfg.notifDurMs   = ClampInt(cfg.notifDurMs, 1500, 15000);
    cfg.notifW       = ClampInt(cfg.notifW, 360, 1100);
    cfg.notifH       = ClampInt(cfg.notifH, 64, 220);
    cfg.notifBorderW = ClampInt(cfg.notifBorderW, 0, 8);
    cfg.notifOpacity = ClampFloat(cfg.notifOpacity, 0.10f, 1.00f);

    cfg.barMode    = ClampInt(cfg.barMode, 0, 2);
    cfg.barH       = ClampInt(cfg.barH, 28, 96);
    cfg.barOpacity = ClampFloat(cfg.barOpacity, 0.10f, 1.00f);

    cfg.guideMode = ClampInt(cfg.guideMode, 0, 2);
    cfg.guideSide = cfg.guideSide ? 1 : 0;
    cfg.guideW    = ClampInt(cfg.guideW, 320, 680);

    cfg.frameMode   = ClampInt(cfg.frameMode, 0, 2);
    cfg.frameThick  = ClampInt(cfg.frameThick, 1, 16);
    cfg.tintOpacity = ClampFloat(cfg.tintOpacity, 0.00f, 0.45f);
    cfg.dashCard    = ClampInt(cfg.dashCard, 0, 2);
    cfg.dashOpacity = ClampFloat(cfg.dashOpacity, 0.00f, 0.95f);

    if (cfg.x360Style > 2) cfg.x360Style = SMKD_X360_NXE;
    cfg.x360Style = ClampInt(cfg.x360Style, 0, 2);
    cfg.stealthServer = (cfg.stealthServer >= 1) ? SMKD_STEALTH_NINJA : SMKD_STEALTH_RETAIL;

    cfg.gamertag = SanitizeSingleLine(TrimStr(cfg.gamertag));
    if (cfg.gamertag.empty()) cfg.gamertag = "Player";
    if (cfg.gamertag.size() > 24) cfg.gamertag.resize(24);
    cfg.gamerscore    = ClampInt(cfg.gamerscore, 0, 999999);
    cfg.trophyPlatinum = ClampInt(cfg.trophyPlatinum, 0, 99999);
    cfg.trophyGold     = ClampInt(cfg.trophyGold, 0, 99999);
    cfg.trophySilver   = ClampInt(cfg.trophySilver, 0, 99999);
    cfg.trophyBronze   = ClampInt(cfg.trophyBronze, 0, 99999);
    cfg.trophyGames    = ClampInt(cfg.trophyGames, 0, 9999);

    cfg.presetName    = SanitizeSingleLine(cfg.presetName);
    cfg.notifBadge    = SanitizeSingleLine(cfg.notifBadge);
    cfg.notifPrefix   = SanitizeSingleLine(cfg.notifPrefix);
    cfg.barLeft       = SanitizeSingleLine(cfg.barLeft);
    cfg.barRight      = SanitizeSingleLine(cfg.barRight);
    cfg.guideTitle    = SanitizeSingleLine(cfg.guideTitle);
    cfg.guideSubtitle = SanitizeSingleLine(cfg.guideSubtitle);
    if (cfg.notifBadge.size() > 14) cfg.notifBadge.resize(14);
    if (cfg.notifPrefix.size() > 44) cfg.notifPrefix.resize(44);
    if (cfg.barLeft.size() > 60) cfg.barLeft.resize(60);
    if (cfg.barRight.size() > 60) cfg.barRight.resize(60);
    if (cfg.guideTitle.size() > 44) cfg.guideTitle.resize(44);
    if (cfg.guideSubtitle.size() > 60) cfg.guideSubtitle.resize(60);
    if (cfg.sceneTarget.empty()) cfg.sceneTarget = "auto";
}

std::string SerializeThemeConfig(const ThemeConfig& cfg) {
    ThemeConfig c = cfg;
    ClampThemeConfig(c);
    char opNotif[24], opBar[24], opTint[24], opDash[24];
    std::snprintf(opNotif, sizeof(opNotif), "%.2f", c.notifOpacity);
    std::snprintf(opBar, sizeof(opBar), "%.2f", c.barOpacity);
    std::snprintf(opTint, sizeof(opTint), "%.2f", c.tintOpacity);
    std::snprintf(opDash, sizeof(opDash), "%.2f", c.dashOpacity);

    std::string out;
    out.reserve(1792);
    out += "# SmackdThemes Configuration\n";
    out += "revision=" + std::to_string(c.revision) + "\n";
    out += "preset_name=" + c.presetName + "\n";
    out += "notif_style=" + std::to_string(c.notifStyle) + "\n";
    out += "notif_pos=" + std::to_string(c.notifPos) + "\n";
    out += "notif_dur_ms=" + std::to_string(c.notifDurMs) + "\n";
    out += "notif_w=" + std::to_string(c.notifW) + "\n";
    out += "notif_h=" + std::to_string(c.notifH) + "\n";
    out += "notif_border_w=" + std::to_string(c.notifBorderW) + "\n";
    out += "notif_opacity=" + std::string(opNotif) + "\n";
    out += "notif_suppress=" + std::string(c.notifSuppress ? "1" : "0") + "\n";
    out += "notif_bg=" + HexStr(c.notifBg) + "\n";
    out += "notif_border=" + HexStr(c.notifBorder) + "\n";
    out += "notif_accent=" + HexStr(c.notifAccent) + "\n";
    out += "notif_title_c=" + HexStr(c.notifTitleC) + "\n";
    out += "notif_body_c=" + HexStr(c.notifBodyC) + "\n";
    out += "notif_badge=" + c.notifBadge + "\n";
    out += "notif_prefix=" + c.notifPrefix + "\n";
    out += "bar_mode=" + std::to_string(c.barMode) + "\n";
    out += "bar_h=" + std::to_string(c.barH) + "\n";
    out += "bar_opacity=" + std::string(opBar) + "\n";
    out += "bar_show_clock=" + std::string(c.barShowClock ? "1" : "0") + "\n";
    out += "bar_show_tag=" + std::string(c.barShowTag ? "1" : "0") + "\n";
    out += "bar_bg=" + HexStr(c.barBg) + "\n";
    out += "bar_accent=" + HexStr(c.barAccent) + "\n";
    out += "bar_text=" + HexStr(c.barText) + "\n";
    out += "bar_left=" + c.barLeft + "\n";
    out += "bar_right=" + c.barRight + "\n";
    out += "guide_mode=" + std::to_string(c.guideMode) + "\n";
    out += "guide_side=" + std::to_string(c.guideSide) + "\n";
    out += "guide_w=" + std::to_string(c.guideW) + "\n";
    out += "guide_bg=" + HexStr(c.guideBg) + "\n";
    out += "guide_border=" + HexStr(c.guideBorder) + "\n";
    out += "guide_accent=" + HexStr(c.guideAccent) + "\n";
    out += "guide_text=" + HexStr(c.guideText) + "\n";
    out += "guide_title=" + c.guideTitle + "\n";
    out += "guide_subtitle=" + c.guideSubtitle + "\n";
    out += "frame_mode=" + std::to_string(c.frameMode) + "\n";
    out += "frame_thick=" + std::to_string(c.frameThick) + "\n";
    out += "frame_color=" + HexStr(c.frameColor) + "\n";
    out += "tint_color=" + HexStr(c.tintColor) + "\n";
    out += "tint_opacity=" + std::string(opTint) + "\n";
    out += "dash_card=" + std::to_string(c.dashCard) + "\n";
    out += "dash_bg=" + HexStr(c.dashBg) + "\n";
    out += "dash_accent=" + HexStr(c.dashAccent) + "\n";
    out += "dash_opacity=" + std::string(opDash) + "\n";
    out += "x360_style=" + std::to_string(c.x360Style) + "\n";
    out += "stealth_server=" + std::to_string(c.stealthServer) + "\n";
    out += "user_id=" + HexStr(c.activeUserId) + "\n";
    out += "gamertag=" + c.gamertag + "\n";
    out += "gamerscore=" + std::to_string(c.gamerscore) + "\n";
    out += "trophy_plat=" + std::to_string(c.trophyPlatinum) + "\n";
    out += "trophy_gold=" + std::to_string(c.trophyGold) + "\n";
    out += "trophy_silver=" + std::to_string(c.trophySilver) + "\n";
    out += "trophy_bronze=" + std::to_string(c.trophyBronze) + "\n";
    out += "trophy_games=" + std::to_string(c.trophyGames) + "\n";
    out += "scene_target=" + c.sceneTarget + "\n";
    out += "auto_update=" + std::string(c.autoUpdate ? "1" : "0") + "\n";
    return out;
}

bool DeserializeThemeConfig(const std::string& text, ThemeConfig& out) {
    if (text.empty()) return false;
    ThemeConfig c = out;
    size_t pos = 0;
    int keys = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? text.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = TrimStr(line.substr(0, eq));
        std::string v = line.substr(eq + 1);
        ++keys;

        if      (k == "revision")       c.revision = static_cast<uint32_t>(std::strtoul(v.c_str(), nullptr, 10));
        else if (k == "preset_name")    c.presetName = v;
        else if (k == "notif_style")    c.notifStyle = std::atoi(v.c_str());
        else if (k == "notif_pos")      c.notifPos = std::atoi(v.c_str());
        else if (k == "notif_dur_ms")   c.notifDurMs = std::atoi(v.c_str());
        else if (k == "notif_w")        c.notifW = std::atoi(v.c_str());
        else if (k == "notif_h")        c.notifH = std::atoi(v.c_str());
        else if (k == "notif_border_w") c.notifBorderW = std::atoi(v.c_str());
        else if (k == "notif_opacity")  c.notifOpacity = static_cast<float>(std::atof(v.c_str()));
        else if (k == "notif_suppress") c.notifSuppress = std::atoi(v.c_str()) != 0;
        else if (k == "notif_bg")       c.notifBg = ParseHex(v, c.notifBg);
        else if (k == "notif_border")   c.notifBorder = ParseHex(v, c.notifBorder);
        else if (k == "notif_accent")   c.notifAccent = ParseHex(v, c.notifAccent);
        else if (k == "notif_title_c")  c.notifTitleC = ParseHex(v, c.notifTitleC);
        else if (k == "notif_body_c")   c.notifBodyC = ParseHex(v, c.notifBodyC);
        else if (k == "notif_badge")    c.notifBadge = v;
        else if (k == "notif_prefix")   c.notifPrefix = v;
        else if (k == "bar_mode")       c.barMode = std::atoi(v.c_str());
        else if (k == "bar_h")          c.barH = std::atoi(v.c_str());
        else if (k == "bar_opacity")    c.barOpacity = static_cast<float>(std::atof(v.c_str()));
        else if (k == "bar_show_clock") c.barShowClock = std::atoi(v.c_str()) != 0;
        else if (k == "bar_show_tag")   c.barShowTag = std::atoi(v.c_str()) != 0;
        else if (k == "bar_bg")         c.barBg = ParseHex(v, c.barBg);
        else if (k == "bar_accent")     c.barAccent = ParseHex(v, c.barAccent);
        else if (k == "bar_text")       c.barText = ParseHex(v, c.barText);
        else if (k == "bar_left")       c.barLeft = v;
        else if (k == "bar_right")      c.barRight = v;
        else if (k == "guide_mode")     c.guideMode = std::atoi(v.c_str());
        else if (k == "guide_side")     c.guideSide = std::atoi(v.c_str());
        else if (k == "guide_w")        c.guideW = std::atoi(v.c_str());
        else if (k == "guide_bg")       c.guideBg = ParseHex(v, c.guideBg);
        else if (k == "guide_border")   c.guideBorder = ParseHex(v, c.guideBorder);
        else if (k == "guide_accent")   c.guideAccent = ParseHex(v, c.guideAccent);
        else if (k == "guide_text")     c.guideText = ParseHex(v, c.guideText);
        else if (k == "guide_title")    c.guideTitle = v;
        else if (k == "guide_subtitle") c.guideSubtitle = v;
        else if (k == "frame_mode")     c.frameMode = std::atoi(v.c_str());
        else if (k == "frame_thick")    c.frameThick = std::atoi(v.c_str());
        else if (k == "frame_color")    c.frameColor = ParseHex(v, c.frameColor);
        else if (k == "tint_color")     c.tintColor = ParseHex(v, c.tintColor);
        else if (k == "tint_opacity")   c.tintOpacity = static_cast<float>(std::atof(v.c_str()));
        else if (k == "dash_card")      c.dashCard = std::atoi(v.c_str());
        else if (k == "dash_bg")        c.dashBg = ParseHex(v, c.dashBg);
        else if (k == "dash_accent")    c.dashAccent = ParseHex(v, c.dashAccent);
        else if (k == "dash_opacity")   c.dashOpacity = static_cast<float>(std::atof(v.c_str()));
        else if (k == "x360_style")     c.x360Style = std::atoi(v.c_str());
        else if (k == "stealth_server") c.stealthServer = std::atoi(v.c_str());
        else if (k == "user_id")        c.activeUserId = ParseHex(v, c.activeUserId);
        else if (k == "gamertag")       c.gamertag = v;
        else if (k == "gamerscore")     c.gamerscore = std::atoi(v.c_str());
        else if (k == "trophy_plat")    c.trophyPlatinum = std::atoi(v.c_str());
        else if (k == "trophy_gold")    c.trophyGold = std::atoi(v.c_str());
        else if (k == "trophy_silver")  c.trophySilver = std::atoi(v.c_str());
        else if (k == "trophy_bronze")  c.trophyBronze = std::atoi(v.c_str());
        else if (k == "trophy_games")   c.trophyGames = std::atoi(v.c_str());
        else if (k == "scene_target")   c.sceneTarget = v;
        else if (k == "auto_update")    c.autoUpdate = std::atoi(v.c_str()) != 0;
    }
    if (keys == 0) return false;
    ClampThemeConfig(c);
    out = c;
    return true;
}

bool SaveThemeConfig(const ThemePaths& paths, ThemeConfig& cfg, std::string& outErr) {
    EnsureDirectoryTree(paths.themeDir);
    EnsureDirectoryTree(paths.logsDir);
    EnsureDirectoryTree(paths.profilesDir);

    uint32_t diskRev = 0;
    {
        ThemeConfig existing;
        if (LoadThemeConfig(paths, existing)) {
            diskRev = existing.revision;
        }
    }
    cfg.revision = std::max(cfg.revision, diskRev) + 1u;
    if (cfg.revision == 0) cfg.revision = 1u;
    const std::string body = SerializeThemeConfig(cfg);
    const std::string tmp = paths.cfgPath + ".tmp";
    if (!WriteWholeFile(tmp, body)) {
        outErr = "Failed to write " + tmp;
        return false;
    }
    if (::rename(tmp.c_str(), paths.cfgPath.c_str()) != 0) {
        ::unlink(tmp.c_str());
        outErr = "Failed to commit " + paths.cfgPath;
        return false;
    }
    LogMessage(LogLevel::Info, "Saved theme.cfg rev=%u (%s)", cfg.revision, cfg.presetName.c_str());
    return true;
}

bool LoadThemeConfig(const ThemePaths& paths, ThemeConfig& out) {
    std::string raw;
    if (!ReadWholeFile(paths.cfgPath, raw)) return false;
    return DeserializeThemeConfig(raw, out);
}

std::vector<std::string> ListProfiles(const ThemePaths& paths) {
    std::vector<std::string> out;
    DIR* d = opendir(paths.profilesDir.c_str());
    if (!d) return out;
    struct dirent* e = nullptr;
    while ((e = readdir(d)) != nullptr) {
        std::string n = e->d_name;
        if (n.size() > 4 && n.substr(n.size() - 4) == ".cfg") {
            out.push_back(n.substr(0, n.size() - 4));
        }
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

bool SaveProfile(const ThemePaths& paths, const std::string& name, const ThemeConfig& cfg, std::string& outErr) {
    EnsureDirectoryTree(paths.profilesDir);
    const std::string safe = SanitizeProfileName(name);
    const std::string dst = paths.profilesDir + "/" + safe + ".cfg";
    if (!WriteWholeFile(dst, SerializeThemeConfig(cfg))) {
        outErr = "Cannot save profile: " + dst;
        return false;
    }
    return true;
}

bool LoadProfile(const ThemePaths& paths, const std::string& name, ThemeConfig& out, std::string& outErr) {
    const std::string safe = SanitizeProfileName(name);
    const std::string src = paths.profilesDir + "/" + safe + ".cfg";
    std::string raw;
    if (!ReadWholeFile(src, raw) || !DeserializeThemeConfig(raw, out)) {
        outErr = "Cannot load profile: " + safe;
        return false;
    }
    return true;
}

bool DeleteProfile(const ThemePaths& paths, const std::string& name) {
    const std::string safe = SanitizeProfileName(name);
    const std::string p = paths.profilesDir + "/" + safe + ".cfg";
    return ::unlink(p.c_str()) == 0;
}

bool PushCustomNotification(const ThemePaths& paths, const std::string& title,
                            const std::string& body, const std::string& badge, std::string& outErr) {
    EnsureDirectoryTree(paths.themeDir);
    int fd = ::open(paths.queuePath.c_str(), O_RDWR | O_CREAT, 0666);
    if (fd < 0) {
        outErr = "Failed to open notify queue: " + paths.queuePath;
        return false;
    }
    SmkdNotifyQueue q{};
    ssize_t rd = ::read(fd, &q, sizeof(q));
    if (rd != static_cast<ssize_t>(sizeof(q)) || q.magic != SMKD_QUEUE_MAGIC || q.version != SMKD_QUEUE_VERSION) {
        std::memset(&q, 0, sizeof(q));
        q.magic = SMKD_QUEUE_MAGIC;
        q.version = SMKD_QUEUE_VERSION;
    }
    uint32_t idx = q.write_idx;
    SmkdNotifySlot& s = q.slots[idx % SMKD_QUEUE_CAP];
    std::memset(&s, 0, sizeof(s));
    s.seq = idx + 1u;
    s.flags = title.empty() ? 0u : 1u;
    std::snprintf(s.title, sizeof(s.title), "%s", title.c_str());
    std::snprintf(s.body,  sizeof(s.body),  "%s", body.c_str());
    std::snprintf(s.badge, sizeof(s.badge), "%s", badge.c_str());
    q.write_idx = idx + 1u;

    ::lseek(fd, 0, SEEK_SET);
    ssize_t wr = ::write(fd, &q, sizeof(q));
    ::close(fd);
    if (wr != static_cast<ssize_t>(sizeof(q))) {
        outErr = "Failed to write notify queue slot";
        return false;
    }
    return true;
}

bool TriggerGuideToggle(const ThemePaths& paths) {
    EnsureDirectoryTree(paths.themeDir);
    return WriteWholeFile(paths.togglePath, "1\n");
}

ShellStatus ReadShellStatus(const ThemePaths& paths) {
    ShellStatus st;
    struct stat fileSt{};
    if (::stat(paths.alivePath.c_str(), &fileSt) != 0) return st;
    st.aliveFilePresent = true;
    int64_t unixTs = 0;
    std::string raw;
    if (ReadWholeFile(paths.alivePath, raw)) {
        size_t pos = 0;
        while (pos < raw.size()) {
            size_t nl = raw.find('\n', pos);
            std::string line = (nl == std::string::npos) ? raw.substr(pos) : raw.substr(pos, nl - pos);
            pos = (nl == std::string::npos) ? raw.size() : nl + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq);
            std::string v = line.substr(eq + 1);
            if      (k == "pid")       st.pid = std::atoi(v.c_str());
            else if (k == "mono")      st.monoOk = std::atoi(v.c_str()) != 0;
            else if (k == "widgets")   st.widgetsOk = std::atoi(v.c_str()) != 0;
            else if (k == "detour")    st.detourOk = std::atoi(v.c_str()) != 0;
            else if (k == "scene")     st.scene = v;
            else if (k == "rev")       st.rev = static_cast<uint32_t>(std::strtoul(v.c_str(), nullptr, 10));
            else if (k == "preset")    st.preset = v;
            else if (k == "heartbeat") st.heartbeat = static_cast<uint64_t>(std::strtoull(v.c_str(), nullptr, 10));
            else if (k == "unix_ts")   unixTs = std::strtoll(v.c_str(), nullptr, 10);
        }
    }
    if (unixTs > 0) {
        int64_t nowTs = 0;
#ifdef __ORBIS__
        OrbisKernelTimeval tv{};
        if (sceKernelGettimeofday(&tv) == 0) nowTs = static_cast<int64_t>(tv.tv_sec);
#else
        nowTs = static_cast<int64_t>(std::time(nullptr));
#endif
        if (nowTs > 0 && (nowTs - unixTs) >= -2 && (nowTs - unixTs) <= 10) {
            st.recentlyActive = true;
        }
    } else {
        std::time_t now = std::time(nullptr);
        if (now > 0 && fileSt.st_mtime > 0 && (now - fileSt.st_mtime) <= 8) {
            st.recentlyActive = true;
        }
    }
    return st;
}

bool IsDefaultHookEnabled(const ThemePaths& paths) {
    std::string raw;
    if (!ReadWholeFile(paths.pluginsIni, raw)) return false;
    bool inDefault = false;
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t nl = raw.find('\n', pos);
        std::string line = TrimStr((nl == std::string::npos) ? raw.substr(pos) : raw.substr(pos, nl - pos));
        pos = (nl == std::string::npos) ? raw.size() : nl + 1;
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            inDefault = (line == "[default]");
            continue;
        }
        if (inDefault && line.find(SMKD_HOOK_PRX_NAME) != std::string::npos) {
            size_t eq = line.find('=');
            if (eq != std::string::npos) {
                std::string val = TrimStr(line.substr(eq + 1));
                if (val == "false" || val == "0" || val == "off") return false;
            }
            return true;
        }
    }
    return false;
}

bool SetDefaultHookEnabled(const ThemePaths& paths, bool enable, std::string& outErr) {
    if (enable) {
        EnsureDirectoryTree(paths.pluginsDir);
        const std::string src = paths.appRoot + "/assets/" + SMKD_HOOK_PRX_NAME;
        const std::string dst = paths.pluginsDir + "/" + SMKD_HOOK_PRX_NAME;
        if (!WriteBundledOrFile(g_bundledHookPrx, src, dst, 0777, outErr)) {
            return false;
        }
    }

    std::string raw;
    ReadWholeFile(paths.pluginsIni, raw);

    struct Block {
        std::string header;
        std::vector<std::string> lines;
    };
    std::vector<Block> blocks(1);
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t nl = raw.find('\n', pos);
        std::string line = (nl == std::string::npos) ? raw.substr(pos) : raw.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? raw.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string t = TrimStr(line);
        if (t.size() >= 2 && t.front() == '[' && t.back() == ']') {
            Block b;
            b.header = t;
            blocks.push_back(std::move(b));
        } else {
            blocks.back().lines.push_back(line);
        }
    }

    int defIdx = -1;
    for (size_t i = 1; i < blocks.size(); ++i) {
        if (blocks[i].header == "[default]") {
            defIdx = static_cast<int>(i);
            break;
        }
    }
    if (defIdx < 0 && enable) {
        Block b;
        b.header = "[default]";
        blocks.push_back(std::move(b));
        defIdx = static_cast<int>(blocks.size()) - 1;
    }

    if (defIdx >= 0) {
        auto& lines = blocks[static_cast<size_t>(defIdx)].lines;
        lines.erase(std::remove_if(lines.begin(), lines.end(), [](const std::string& l) {
            return l.find(SMKD_HOOK_PRX_NAME) != std::string::npos;
        }), lines.end());
        if (enable) {
            lines.push_back(SMKD_HOOK_PRX_PATH);
        }
    }

    std::string out;
    for (size_t i = 0; i < blocks.size(); ++i) {
        if (i > 0) {
            if (!out.empty() && out.back() != '\n') out.push_back('\n');
            out += blocks[i].header + "\n";
        }
        for (const auto& l : blocks[i].lines) {
            if (i == 0 && l.empty() && out.empty()) continue;
            out += l + "\n";
        }
    }

    size_t slash = paths.pluginsIni.rfind('/');
    if (slash != std::string::npos) {
        EnsureDirectoryTree(paths.pluginsIni.substr(0, slash));
    }
    const std::string tmp = paths.pluginsIni + ".tmp";
    if (!WriteWholeFile(tmp, out) || ::rename(tmp.c_str(), paths.pluginsIni.c_str()) != 0) {
        ::unlink(tmp.c_str());
        outErr = "Failed to update " + paths.pluginsIni;
        return false;
    }
    LogMessage(LogLevel::Info, "plugins.ini updated: SmackdThemeHook=%s", enable ? "ON" : "OFF");
    return true;
}

void SetBundledPluginBytes(const std::string& shellPrxBytes, const std::string& hookPrxBytes) {
    g_bundledShellPrx = shellPrxBytes;
    g_bundledHookPrx  = hookPrxBytes;
}

void SetBundledAssets(const std::vector<NamedAssetBytes>& assets) {
    g_bundledAssets = assets;
}

bool StageX360Assets(const ThemePaths& paths) {
    EnsureDirectoryTree(paths.themeDir);
    EnsureDirectoryTree(paths.assetsDir);
    static const char* kObsolete[] = {
        "bg_metro.png", "bg_proto.png", "bg_teapot.png", "bg_tethered.png", "bg_xbguard.png",
        "crest_proto.png", "crest_teapot.png", "crest_tethered.png", "crest_xbguard.png",
        "orb_teapot.png", nullptr
    };
    for (int i = 0; kObsolete[i]; ++i) {
        ::unlink((paths.assetsDir + "/" + kObsolete[i]).c_str());
    }
    bool any = false;
    for (const auto& a : g_bundledAssets) {
        if (a.name.empty() || a.bytes.empty()) continue;
        std::string dst = paths.assetsDir + "/" + a.name;
        if (WriteWholeFile(dst, a.bytes)) {
            ::chmod(dst.c_str(), 0666);
            any = true;
        }
    }
    return any;
}

// ─── Fixed PS4 param.sfo TITLE Parsing & Multi-Root Game Scanner ─────────────

static uint32_t ReadLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
static uint16_t ReadLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

std::string ExtractParamSfoTitle(const std::string& raw, const std::string& fallbackTid) {
    if (raw.size() < 20) return fallbackTid;
    const uint8_t* b = reinterpret_cast<const uint8_t*>(raw.data());
    if (b[0] != 0x00 || b[1] != 'P' || b[2] != 'S' || b[3] != 'F') return fallbackTid;
    uint32_t keyTbl  = ReadLe32(b + 8);
    uint32_t dataTbl = ReadLe32(b + 12);
    uint32_t count   = ReadLe32(b + 16);
    if (keyTbl >= raw.size() || dataTbl > raw.size() || 20ull + static_cast<uint64_t>(count) * 16ull > raw.size()) {
        return fallbackTid;
    }

    std::string localizedTitle;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* ent = b + 20 + i * 16;
        uint16_t keyOff  = ReadLe16(ent);
        uint16_t fmt     = ReadLe16(ent + 2);
        uint32_t dataLen = ReadLe32(ent + 4);
        uint32_t maxLen  = ReadLe32(ent + 8);
        uint32_t valOff  = ReadLe32(ent + 12);

        const size_t kAbs = static_cast<size_t>(keyTbl) + keyOff;
        if (kAbs >= raw.size()) continue;
        const size_t kMax = raw.size() - kAbs;
        const void* kNul = std::memchr(b + kAbs, '\0', kMax);
        const std::string key = kNul
            ? std::string(reinterpret_cast<const char*>(b + kAbs), static_cast<const uint8_t*>(kNul) - (b + kAbs))
            : std::string(reinterpret_cast<const char*>(b + kAbs), kMax);

        const bool isTitleKey = (key == "TITLE") || (key.rfind("TITLE_", 0) == 0 && key.size() <= 8);
        if (!isTitleKey) continue;
        if (fmt != 0x0204 && fmt != 0x0004 && fmt != 0x0000) continue;

        const size_t vAbs = static_cast<size_t>(dataTbl) + valOff;
        if (vAbs >= raw.size()) continue;
        uint32_t rawLen = (dataLen > 0) ? dataLen : maxLen;
        if (rawLen == 0) continue;
        size_t avail = std::min<size_t>(rawLen, raw.size() - vAbs);
        std::string t(reinterpret_cast<const char*>(b + vAbs), avail);
        size_t nul = t.find('\0');
        if (nul != std::string::npos) t.resize(nul);
        t = SanitizeSingleLine(TrimStr(t));
        if (!t.empty()) {
            if (key == "TITLE") return t;
            if (localizedTitle.empty()) localizedTitle = t;
        }
    }
    return localizedTitle.empty() ? fallbackTid : localizedTitle;
}

std::vector<InstalledGameEntry> ScanInstalledGames(const ThemePaths& paths, bool writeIndexFile) {
    std::vector<InstalledGameEntry> list;
    std::unordered_set<std::string> seen;

    const std::string scanRoots[4] = {
        paths.appmetaRoot,
        paths.appmetaRoot + "/external",
        paths.privAppmetaRoot,
        paths.appRootDir
    };

    for (const std::string& root : scanRoots) {
        DIR* d = opendir(root.c_str());
        if (!d) continue;
        struct dirent* e = nullptr;
        while ((e = readdir(d)) != nullptr) {
            std::string tid = e->d_name;
            if (!IsValidTitleId(tid)) continue;
            if (tid.rfind("NPXS", 0) == 0) continue;
            if (!seen.insert(tid).second) continue;

            InstalledGameEntry ge;
            ge.titleId = tid;
            ge.title   = tid;

            const std::string sfoCandidates[4] = {
                paths.appmetaRoot + "/" + tid + "/param.sfo",
                paths.appmetaRoot + "/external/" + tid + "/param.sfo",
                paths.privAppmetaRoot + "/" + tid + "/param.sfo",
                paths.appRootDir + "/" + tid + "/sce_sys/param.sfo"
            };
            for (const std::string& sp : sfoCandidates) {
                std::string sfo;
                if (ReadWholeFile(sp, sfo)) {
                    std::string parsed = ExtractParamSfoTitle(sfo, "");
                    if (!parsed.empty()) {
                        ge.title = parsed;
                        break;
                    }
                }
            }

            if (ge.title == tid) {
                const std::string jsonCandidates[3] = {
                    paths.appmetaRoot + "/" + tid + "/param.json",
                    paths.appmetaRoot + "/external/" + tid + "/param.json",
                    paths.privAppmetaRoot + "/" + tid + "/param.json"
                };
                for (const std::string& jp : jsonCandidates) {
                    std::string rawJson;
                    if (ReadWholeFile(jp, rawJson)) {
                        for (const char* k : {"title", "titleName", "name", "TITLE"}) {
                            std::string jTitle = ExtractJsonStringField(rawJson, k);
                            if (!jTitle.empty()) {
                                ge.title = jTitle;
                                break;
                            }
                        }
                        if (ge.title != tid) break;
                    }
                }
            }

            const std::string iconCandidates[4] = {
                paths.appmetaRoot + "/" + tid + "/icon0.png",
                paths.appmetaRoot + "/external/" + tid + "/icon0.png",
                paths.privAppmetaRoot + "/" + tid + "/icon0.png",
                paths.appRootDir + "/" + tid + "/sce_sys/icon0.png"
            };
            for (const std::string& ip : iconCandidates) {
                if (FileExists(ip)) {
                    ge.iconPath = ip;
                    break;
                }
            }

            list.push_back(std::move(ge));
        }
        closedir(d);
    }

    std::sort(list.begin(), list.end(), [](const InstalledGameEntry& a, const InstalledGameEntry& b) {
        bool aSmkd = (a.titleId.rfind("SMKD", 0) == 0);
        bool bSmkd = (b.titleId.rfind("SMKD", 0) == 0);
        if (aSmkd != bSmkd) return !aSmkd;
        return a.title < b.title;
    });

    if (writeIndexFile) {
        EnsureDirectoryTree(paths.themeDir);
        std::string out;
        for (size_t i = 0; i < list.size() && i < 24; ++i) {
            out += list[i].titleId + "|" + SanitizeSingleLine(list[i].title) + "|" + list[i].iconPath + "\n";
        }
        WriteWholeFile(paths.gamesPath, out);
    }
    return list;
}

// ─── PS4 Local Accounts & Real Trophy Stats -> Xbox 360 Gamerscore ───────────

bool ReadTrophyDbStats(const std::string& dbPath, Ps4AccountStats& out) {
    std::string db;
    if (!ReadWholeFile(dbPath, db) || db.size() < 100) return false;
    if (std::memcmp(db.data(), "SQLite format 3\0", 16) != 0) return false;

    const uint8_t* hdr = reinterpret_cast<const uint8_t*>(db.data());
    uint32_t pageSize = ReadBe16(hdr + 16);
    if (pageSize == 1) pageSize = 65536u;
    if (pageSize < 512u || pageSize > 65536u || (pageSize & (pageSize - 1u)) != 0) return false;
    uint32_t reserved = hdr[20];
    if (reserved >= pageSize - 35u) return false;
    uint32_t usableSize = pageSize - reserved;
    if (db.size() < pageSize) return false;

    std::vector<std::vector<SqlField>> masterRows;
    CollectTableRows(db, pageSize, usableSize, 1, masterRows);

    uint32_t titleRoot = 0;
    std::string createSql;
    for (const char* tblName : {"tbl_trophy_title", "user_title_map"}) {
        for (const auto& r : masterRows) {
            if (r.size() >= 5 && r[0].strVal == "table" && r[1].strVal == tblName) {
                titleRoot = static_cast<uint32_t>(r[3].intVal);
                createSql = r[4].strVal;
                break;
            }
        }
        if (titleRoot != 0) break;
    }
    if (titleRoot == 0 || createSql.empty()) return false;

    const std::vector<std::string> colNames = ParseCreateTableColumns(createSql);
    auto findCol = [&](const char* c0, const char* c1, const char* c2, const char* c3) -> int {
        const char* cands[4] = {c0, c1, c2, c3};
        for (const char* cand : cands) {
            if (!cand) continue;
            for (size_t i = 0; i < colNames.size(); ++i) {
                if (colNames[i] == cand) return static_cast<int>(i);
            }
        }
        return -1;
    };

    const int iPlat   = findCol("unlocked_platinum", "unlocked_platinum_num", "platinum", "platinum_num");
    const int iGold   = findCol("unlocked_gold",     "unlocked_gold_num",     "gold",     "gold_num");
    const int iSilver = findCol("unlocked_silver",   "unlocked_silver_num",   "silver",   "silver_num");
    const int iBronze = findCol("unlocked_bronze",   "unlocked_bronze_num",   "bronze",   "bronze_num");
    if (iPlat < 0 && iGold < 0 && iSilver < 0 && iBronze < 0) return false;

    std::vector<std::vector<SqlField>> titleRows;
    CollectTableRows(db, pageSize, usableSize, titleRoot, titleRows);

    out.platinum = 0;
    out.gold     = 0;
    out.silver   = 0;
    out.bronze   = 0;
    out.trophyGames = static_cast<int>(titleRows.size());

    auto colInt = [](const std::vector<SqlField>& r, int idx) -> int {
        if (idx < 0 || static_cast<size_t>(idx) >= r.size() || !r[static_cast<size_t>(idx)].isInt) return 0;
        return static_cast<int>(std::max<int64_t>(0, r[static_cast<size_t>(idx)].intVal));
    };

    for (const auto& r : titleRows) {
        out.platinum += colInt(r, iPlat);
        out.gold     += colInt(r, iGold);
        out.silver   += colInt(r, iSilver);
        out.bronze   += colInt(r, iBronze);
    }
    out.totalTrophies = out.platinum + out.gold + out.silver + out.bronze;
    out.gamerscore    = out.platinum * 300 + out.gold * 90 + out.silver * 30 + out.bronze * 15;
    return true;
}

std::vector<Ps4AccountStats> ScanLocalPs4Accounts(const ThemePaths& paths, bool writeIndexFile) {
    std::vector<Ps4AccountStats> accounts;
    std::unordered_map<uint32_t, size_t> byUid;

    auto addOrTouch = [&](uint32_t uid, bool fg) -> Ps4AccountStats& {
        auto it = byUid.find(uid);
        if (it != byUid.end()) {
            if (fg) accounts[it->second].isForeground = true;
            return accounts[it->second];
        }
        Ps4AccountStats st;
        st.userId = uid;
        st.userHex = UserIdToHex8(uid);
        st.isForeground = fg;
        byUid[uid] = accounts.size();
        accounts.push_back(std::move(st));
        return accounts.back();
    };

#ifdef __ORBIS__
    sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_USER_SERVICE);
    OrbisUserServiceInitializeParams up{};
    up.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    sceUserServiceInitialize(&up);

    int32_t fgUid = -1;
    if (sceUserServiceGetForegroundUser(&fgUid) < 0 || fgUid == -1) {
        sceUserServiceGetInitialUser(&fgUid);
    }
    if (fgUid != -1 && fgUid != 0 && fgUid != 0xFF) {
        addOrTouch(static_cast<uint32_t>(fgUid), true);
    }

    OrbisUserServiceLoginUserIdList idList{};
    std::memset(&idList, 0xFF, sizeof(idList));
    if (sceUserServiceGetLoginUserIdList(&idList) == 0) {
        for (int i = 0; i < 4; ++i) {
            int32_t uid = idList.userId[i];
            if (uid != -1 && uid != 0 && uid != 0xFF) {
                addOrTouch(static_cast<uint32_t>(uid), uid == fgUid);
            }
        }
    }
#endif

    // Also discover all local PS4 profile folders under /user/home/<8-hex>/
    if (DIR* d = opendir(paths.homeRoot.c_str())) {
        struct dirent* e = nullptr;
        while ((e = readdir(d)) != nullptr) {
            uint32_t uid = 0;
            if (!IsHex8(e->d_name, uid)) continue;
            addOrTouch(uid, false);
        }
        closedir(d);
    }

    for (auto& acc : accounts) {
#ifdef __ORBIS__
        char nameBuf[64] = {};
        if (sceUserServiceGetUserName(static_cast<int32_t>(acc.userId), nameBuf, sizeof(nameBuf) - 1) == 0 && nameBuf[0] != '\0') {
            acc.userName = SanitizeSingleLine(TrimStr(nameBuf));
        }
#endif
        if (acc.userName.empty()) {
            std::string hostName;
            if (ReadWholeFile(paths.homeRoot + "/" + acc.userHex + "/username.txt", hostName)) {
                acc.userName = SanitizeSingleLine(TrimStr(hostName));
            }
        }
        if (acc.userName.empty()) {
            acc.userName = "User_" + acc.userHex;
        }
        const std::string localDbPath = paths.homeRoot + "/" + acc.userHex + "/trophy/db/trophy_local.db";
        const std::string netDbPath   = paths.homeRoot + "/" + acc.userHex + "/trophy/db/trophy_net.db";
        Ps4AccountStats localStats = acc;
        Ps4AccountStats netStats   = acc;
        const bool okLocal = ReadTrophyDbStats(localDbPath, localStats);
        const bool okNet   = ReadTrophyDbStats(netDbPath, netStats);
        if (okLocal && okNet) {
            acc = (netStats.totalTrophies >= localStats.totalTrophies) ? netStats : localStats;
        } else if (okNet) {
            acc = netStats;
        } else if (okLocal) {
            acc = localStats;
        }
    }

    std::sort(accounts.begin(), accounts.end(), [](const Ps4AccountStats& a, const Ps4AccountStats& b) {
        if (a.isForeground != b.isForeground) return a.isForeground;
        if (a.gamerscore != b.gamerscore) return a.gamerscore > b.gamerscore;
        return a.userId < b.userId;
    });

    if (accounts.empty()) {
        Ps4AccountStats fallback;
        fallback.userId = 0x10000000u;
        fallback.userHex = "10000000";
        fallback.userName = "Player";
        fallback.isForeground = true;
        accounts.push_back(std::move(fallback));
    }

    if (writeIndexFile) {
        EnsureDirectoryTree(paths.themeDir);
        std::string out;
        for (const auto& a : accounts) {
            out += UserIdToHex8(a.userId) + "|" + SanitizeSingleLine(a.userName) + "|" +
                   std::to_string(a.gamerscore) + "|" +
                   std::to_string(a.platinum) + "|" +
                   std::to_string(a.gold) + "|" +
                   std::to_string(a.silver) + "|" +
                   std::to_string(a.bronze) + "\n";
        }
        WriteWholeFile(paths.accountsPath, out);
    }
    return accounts;
}

bool InstallAndActivateShellPlugin(const ThemePaths& paths, std::string& outStatus, std::string& outErr) {
    EnsureDirectoryTree(paths.pluginsDir);
    EnsureDirectoryTree(paths.themeDir);
    EnsureDirectoryTree(paths.logsDir);

    const std::string src = paths.appRoot + "/assets/" + SMKD_SHELL_PRX_NAME;
    const std::string dst = paths.pluginsDir + "/" + SMKD_SHELL_PRX_NAME;
    if (!WriteBundledOrFile(g_bundledShellPrx, src, dst, 0777, outErr)) {
        return false;
    }

    static bool s_injectedThisSession = false;
    ShellStatus st = ReadShellStatus(paths);
    if (st.recentlyActive || s_injectedThisSession) {
        outStatus = "Shell already live (PID " + std::to_string(st.pid) + ") — live theme hot-reloaded";
        return true;
    }

#ifdef __ORBIS__
    int rc = GoldHenProcPrxLoad("SceShellUI", dst.c_str());
    LogMessage(rc >= 0 ? LogLevel::Info : LogLevel::Error,
               "GoldHenProcPrxLoad(SceShellUI, %s) -> 0x%08X", dst.c_str(), static_cast<unsigned>(rc));
    if (rc < 0) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "GoldHEN SceShellUI load failed (0x%08X). See Logs.",
                      static_cast<unsigned>(rc));
        outErr = buf;
        return false;
    }
    s_injectedThisSession = true;
    outStatus = "Loaded SmackdThemeShell into SceShellUI!";
    return true;
#else
    outStatus = "Staged " + dst + " (Host simulation)";
    return true;
#endif
}

bool HasAnyCrashLogs(const ThemePaths& paths, std::string& outSummary) {
    std::vector<std::string> hits;
    auto chk = [&](const char* name, const std::string& p) {
        std::string raw;
        if (ReadWholeFile(p, raw) && !raw.empty()) hits.push_back(name);
    };
    chk("app_crash",   paths.logsDir + "/app_crash.log");
    chk("shell_crash", paths.logsDir + "/shell_crash.log");
    chk("hook_crash",  paths.logsDir + "/hook_crash.log");
    if (hits.empty()) {
        outSummary.clear();
        return false;
    }
    outSummary = "Crash log detected: ";
    for (size_t i = 0; i < hits.size(); ++i) {
        if (i > 0) outSummary += ", ";
        outSummary += hits[i];
    }
    return true;
}

std::vector<std::string> ReadCombinedLogTail(const ThemePaths& paths, size_t maxLines) {
    std::vector<std::string> all;
    AppendLogFileLines("SHELL-CRASH", paths.logsDir + "/shell_crash.log", all, 30);
    AppendLogFileLines("HOOK-CRASH",  paths.logsDir + "/hook_crash.log",  all, 30);
    AppendLogFileLines("APP-CRASH",   paths.logsDir + "/app_crash.log",   all, 30);
    AppendLogFileLines("SHELL-BOOT",  paths.logsDir + "/shell_boot.log",  all, 45);
    AppendLogFileLines("UPDATER",     paths.logsDir + "/updater.log",     all, 30);
    AppendLogFileLines("HOOK",        paths.logsDir + "/hook.log",        all, 25);
    AppendLogFileLines("EVENTS",      paths.logsDir + "/ipc_events.log",  all, 25);
    AppendLogFileLines("APP",         paths.logsDir + "/app.log",         all, 35);
    if (all.size() > maxLines) {
        all.erase(all.begin(), all.end() - static_cast<std::ptrdiff_t>(maxLines));
    }
    return all;
}

bool ExportDebugBundle(const ThemePaths& paths, std::string& outWrittenPath, std::string& outErr) {
    std::vector<std::string> lines = ReadCombinedLogTail(paths, 400);
    ShellStatus st = ReadShellStatus(paths);

    std::string report;
    report += "=== SmackdThemes Debug & Crash Bundle ===\n";
    report += "Shell Alive: " + std::string(st.recentlyActive ? "YES" : "NO") +
              " pid=" + std::to_string(st.pid) +
              " mono=" + (st.monoOk ? "1" : "0") +
              " widgets=" + (st.widgetsOk ? "1" : "0") +
              " detour=" + (st.detourOk ? "1" : "0") +
              " scene=" + st.scene + "\n\n";
    for (const auto& ln : lines) {
        report += ln + "\n";
    }
    if (lines.empty()) {
        report += "(No log lines recorded yet)\n";
    }

    if (WriteWholeFile(paths.usbExport, report)) {
        outWrittenPath = paths.usbExport;
        return true;
    }
    EnsureDirectoryTree(paths.themeDir);
    if (WriteWholeFile(paths.localExport, report)) {
        outWrittenPath = paths.localExport;
        return true;
    }
    outErr = "Failed to export debug bundle to USB or local storage";
    return false;
}

void ClearAllLogs(const ThemePaths& paths) {
    const char* files[] = {
        "/app.log", "/app_crash.log", "/shell_boot.log",
        "/shell_crash.log", "/ipc_events.log", "/hook.log", "/hook_crash.log", "/updater.log"
    };
    for (const char* f : files) {
        ::unlink((paths.logsDir + f).c_str());
    }
}

} // namespace smkd::tm
