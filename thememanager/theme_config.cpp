// thememanager/theme_config.cpp
// C++17 / Theme presets, config persistence, GoldHEN plugin installer & crash log bundle / PS4 + Host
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

#ifdef __ORBIS__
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

std::string SanitizeSingleLine(std::string s) {
    for (char& c : s) {
        if (c == '\r' || c == '\n') c = ' ';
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

uint32_t ParseHex(const std::string& s, uint32_t fallback) {
    std::string t = TrimStr(s);
    if (t.empty()) return fallback;
    if (t.rfind("0x", 0) == 0 || t.rfind("0X", 0) == 0) t = t.substr(2);
    else if (t[0] == '#') t = t.substr(1);
    char* end = nullptr;
    unsigned long v = std::strtoul(t.c_str(), &end, 16);
    return (end && end != t.c_str()) ? static_cast<uint32_t>(v) : fallback;
}

std::string g_bundledShellPrx;
std::string g_bundledHookPrx;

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

} // namespace

const std::vector<PresetInfo>& GetBuiltInPresets() {
    static const std::vector<PresetInfo> kPresets = {
        {"x360_ninja",    "Xbox 360 + NiNJA Stealth",    "1:1 NXE Channels + NiNJA Royal Violet & Cyan XBLS",   0xFF9D4EDDu, 0xFF141024u},
        {"x360_teapot",   "Xbox 360 + Teapot Live",      "1:1 NXE Channels + Teapot Gold & Crimson Bypass",     0xFFFFB800u, 0xFF1A1612u},
        {"x360_nxe",      "Xbox 360 NXE (Retail Stock)", "1:1 2008 NXE Emerald Channels, 3D Cards & Orb",       0xFF28B828u, 0xFF102414u},
        {"x360_blades",   "Xbox 360 Classic Blades",     "1:1 2005 Xenon Curved Vertical Blades & Lime/Orange", 0xFF7FBA00u, 0xFF1C2228u},
        {"x360_xbguard",  "Xbox 360 + xbGuard Stealth",  "1:1 NXE + xbGuard Cobalt Blue & Ice Cyan HUD",        0xFF38BDF8u, 0xFF0E182Cu},
        {"x360_tethered", "Xbox 360 + Tethered Live",    "1:1 NXE + Tethered Crimson & Chrome Stealth",         0xFFFF3B5Cu, 0xFF221016u},
    };
    return kPresets;
}

const StealthServerMeta& GetStealthServerMeta(int stealthServer) {
    static const StealthServerMeta kServers[6] = {
        {SMKD_STEALTH_RETAIL,   "Retail Xbox Live (Stock)", "360",     "XBOX LIVE CONNECTED  |  STOCK RETAIL HUD",
         "bg_nxe.png",      "x360_orb.png",       "x360_orb.png",  0xFF28B828u, 0xFF7FBA00u, 0xF0102214u},
        {SMKD_STEALTH_NINJA,    "NiNJA Stealth (XBLS)",     "NiNJA",   "NiNJA STEALTH v3.8  |  KV: UNBANNED  |  DAYS: LIFETIME",
         "bg_ninja.png",    "crest_ninja.png",    "orb_ninja.png", 0xFF9D4EDDu, 0xFF00F0FFu, 0xF2121024u},
        {SMKD_STEALTH_TEAPOT,   "Teapot Live Stealth",      "TEAPOT",  "TEAPOT LIVE v4.2  |  KV: UNBANNED  |  BYPASS: ACTIVE",
         "bg_teapot.png",   "crest_teapot.png",   "orb_teapot.png",0xFFFFB800u, 0xFFFF2E63u, 0xF2191512u},
        {SMKD_STEALTH_PROTO,    "Proto Stealth (Clean)",    "PROTO",   "PROTO XBLS  |  CLEAN BYPASS  |  NO BLOAT",
         "bg_proto.png",    "crest_proto.png",    "x360_orb.png",  0xFF22C55Eu, 0xFFE2E8F0u, 0xF00E1E14u},
        {SMKD_STEALTH_XBGUARD,  "xbGuard Stealth",          "GUARD",   "xbGuard LIVE  |  KV DAYS: 420  |  XOSC: SPOOFED",
         "bg_xbguard.png",  "crest_xbguard.png",  "x360_orb.png",  0xFF38BDF8u, 0xFF2563EBu, 0xF20D182Cu},
        {SMKD_STEALTH_TETHERED, "Tethered Live Stealth",    "TETHR",   "TETHERED LIVE  |  SPOOF: ON  |  PROTECTIONS: OK",
         "bg_tethered.png", "crest_tethered.png", "x360_orb.png",  0xFFFF3B5Cu, 0xFFE2E8F0u, 0xF2201016u},
    };
    int idx = ClampInt(stealthServer, 0, 5);
    return kServers[idx];
}

const char* X360StyleName(int style) {
    switch (style) {
        case SMKD_X360_OVERLAY_ONLY: return "Overlay Only (Keep PS4 Home)";
        case SMKD_X360_NXE:          return "Xbox 360 NXE (1:1 Full Home)";
        case SMKD_X360_BLADES:       return "Xbox 360 Classic Blades (1:1)";
        case SMKD_X360_METRO:        return "Xbox 360 Metro Tiles (1:1)";
        default:                     return "Xbox 360 NXE (1:1 Full Home)";
    }
}

const char* StealthServerName(int server) {
    return GetStealthServerMeta(server).name;
}

ThemeConfig MakeXbox360Config(int x360Style, int stealthServer, const std::string& gamertag, int gamerscore) {
    const StealthServerMeta& sm = GetStealthServerMeta(stealthServer);
    ThemeConfig c;
    c.x360Style     = ClampInt(x360Style, 0, 3);
    c.stealthServer = ClampInt(stealthServer, 0, 5);
    c.gamertag      = gamertag.empty() ? "Smackd" : gamertag;
    c.gamerscore    = ClampInt(gamerscore, 0, 999999);

    const char* styleShort = (c.x360Style == SMKD_X360_BLADES) ? "Blades" :
                             (c.x360Style == SMKD_X360_METRO)  ? "Metro"  :
                             (c.x360Style == SMKD_X360_OVERLAY_ONLY) ? "Overlay" : "NXE";
    c.presetName = std::string(sm.shortTag) + " " + styleShort;

    c.notifStyle   = (c.stealthServer == SMKD_STEALTH_RETAIL || c.stealthServer == SMKD_STEALTH_PROTO)
                     ? SMKD_NOTIF_XBOX360_PILL : SMKD_NOTIF_STEALTH_BAR;
    c.notifPos     = (c.stealthServer == SMKD_STEALTH_RETAIL || c.stealthServer == SMKD_STEALTH_PROTO)
                     ? SMKD_POS_BOTTOM_CENTER : SMKD_POS_TOP_RIGHT;
    c.notifDurMs   = 4500;
    c.notifW       = 640;
    c.notifH       = 98;
    c.notifBorderW = 2;
    c.notifOpacity = 0.96f;
    c.notifSuppress = true;
    c.notifBg      = (sm.dashBg & 0x00FFFFFFu) | 0xF5000000u;
    c.notifBorder  = sm.primaryAccent;
    c.notifAccent  = sm.secondaryAccent;
    c.notifTitleC  = 0xFFFFFFFFu;
    c.notifBodyC   = 0xFFE8EEF8u;
    c.notifBadge   = sm.shortTag;
    c.notifPrefix  = (c.stealthServer == SMKD_STEALTH_RETAIL) ? "Achievement Unlocked" : (std::string(sm.shortTag) + " Live");

    c.barMode      = (c.x360Style == SMKD_X360_BLADES) ? SMKD_BAR_BOTTOM : SMKD_BAR_TOP;
    c.barH         = 48;
    c.barOpacity   = 0.94f;
    c.barShowClock = true;
    c.barShowTag   = true;
    c.barBg        = (sm.dashBg & 0x00FFFFFFu) | 0xF2000000u;
    c.barAccent    = sm.primaryAccent;
    c.barText      = 0xFFFFFFFFu;
    c.barLeft      = sm.kvText;
    c.barRight     = c.gamertag + "  (" + std::to_string(c.gamerscore) + "G)";

    c.guideMode     = SMKD_GUIDE_COMBO_TOGGLE;
    c.guideSide     = 0;
    c.guideW        = 480;
    c.guideBg       = (sm.dashBg & 0x00FFFFFFu) | 0xF6000000u;
    c.guideBorder   = sm.secondaryAccent;
    c.guideAccent   = sm.primaryAccent;
    c.guideText     = 0xFFFFFFFFu;
    c.guideTitle    = (c.stealthServer == SMKD_STEALTH_RETAIL) ? "Xbox 360 Guide" : (std::string(sm.shortTag) + " Guide");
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
        case 0: return MakeXbox360Config(SMKD_X360_NXE,    SMKD_STEALTH_NINJA);
        case 1: return MakeXbox360Config(SMKD_X360_NXE,    SMKD_STEALTH_TEAPOT);
        case 2: return MakeXbox360Config(SMKD_X360_NXE,    SMKD_STEALTH_RETAIL);
        case 3: return MakeXbox360Config(SMKD_X360_BLADES, SMKD_STEALTH_RETAIL);
        case 4: return MakeXbox360Config(SMKD_X360_NXE,    SMKD_STEALTH_XBGUARD);
        case 5: return MakeXbox360Config(SMKD_X360_METRO,  SMKD_STEALTH_TETHERED);
        default: return MakeXbox360Config(SMKD_X360_NXE,   SMKD_STEALTH_NINJA);
    }
}

const std::vector<ColorSwatch>& GetColorSwatches() {
    static const std::vector<ColorSwatch> kSwatches = {
        {"Xbox Green",     0xFF107C10u},
        {"Xbox Bright",    0xFF28B828u},
        {"Xbox Lime",      0xFF7FBA00u},
        {"Stealth Violet", 0xFF9B5CFFu},
        {"Stealth Cyan",   0xFF00E5FFu},
        {"Smackd Pink",    0xFFFF3DA6u},
        {"Electric Blue",  0xFF38A8FFu},
        {"Cobalt Blue",    0xFF3A86FFu},
        {"Orange Blade",   0xFFF26522u},
        {"Crimson Red",    0xFFFF4D6Du},
        {"Solar Gold",     0xFFFFC857u},
        {"Obsidian",       0xF2090B16u},
        {"Charcoal",       0xF014171Eu},
        {"Midnight Navy",  0xEE08102Au},
        {"Ice Silver",     0xFFC8D4E6u},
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
        case SMKD_NOTIF_STEALTH_BAR:  return "Stealth Neon Bar";
        case SMKD_NOTIF_PS4_GLASS:    return "PS4 Glass Card";
        case SMKD_NOTIF_MINIMAL:      return "Minimal Cyber";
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

    cfg.x360Style     = ClampInt(cfg.x360Style, 0, 3);
    cfg.stealthServer = ClampInt(cfg.stealthServer, 0, 5);
    cfg.gamertag      = SanitizeSingleLine(cfg.gamertag);
    if (cfg.gamertag.empty()) cfg.gamertag = "Smackd";
    if (cfg.gamertag.size() > 20) cfg.gamertag.resize(20);
    cfg.gamerscore    = ClampInt(cfg.gamerscore, 0, 999999);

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
    out.reserve(1536);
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
    out += "gamertag=" + c.gamertag + "\n";
    out += "gamerscore=" + std::to_string(c.gamerscore) + "\n";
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
        else if (k == "gamertag")       c.gamertag = v;
        else if (k == "gamerscore")     c.gamerscore = std::atoi(v.c_str());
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

    // Always advance revision monotonically past any existing theme.cfg revision
    // so SceShellUI detects every preset switch as a fresh hot-reload.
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

    // Read existing plugins.ini and preserve every section and other plugin entry.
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

    // Ensure /data/GoldHEN exists before writing plugins.ini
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

static std::vector<NamedAssetBytes> g_bundledAssets;

void SetBundledPluginBytes(const std::string& shellPrxBytes, const std::string& hookPrxBytes) {
    g_bundledShellPrx = shellPrxBytes;
    g_bundledHookPrx  = hookPrxBytes;
}

void SetBundledAssets(const std::vector<NamedAssetBytes>& assets) {
    g_bundledAssets = assets;
}

bool StageX360Assets(const ThemePaths& paths) {
    EnsureDirectoryTree(paths.themeDir);
    EnsureDirectoryTree(SMKD_THEME_ASSETS_DIR);
    bool any = false;
    for (const auto& a : g_bundledAssets) {
        if (a.name.empty() || a.bytes.empty()) continue;
        std::string dst = std::string(SMKD_THEME_ASSETS_DIR) + "/" + a.name;
        if (WriteWholeFile(dst, a.bytes)) {
            ::chmod(dst.c_str(), 0666);
            any = true;
        }
    }
    return any;
}

static uint32_t ReadLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
static uint16_t ReadLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

static std::string ExtractSfoTitle(const std::string& raw, const std::string& fallbackTid) {
    if (raw.size() < 20) return fallbackTid;
    const uint8_t* b = reinterpret_cast<const uint8_t*>(raw.data());
    if (b[0] != 0x00 || b[1] != 'P' || b[2] != 'S' || b[3] != 'F') return fallbackTid;
    uint32_t keyTbl  = ReadLe32(b + 8);
    uint32_t dataTbl = ReadLe32(b + 12);
    uint32_t count   = ReadLe32(b + 16);
    if (20 + count * 16 > raw.size()) return fallbackTid;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* ent = b + 20 + i * 16;
        uint16_t keyOff = ReadLe16(ent);
        uint32_t valLen = ReadLe32(ent + 8);
        uint32_t valOff = ReadLe32(ent + 12);
        if (keyTbl + keyOff >= raw.size()) continue;
        const char* k = reinterpret_cast<const char*>(b + keyTbl + keyOff);
        if (std::strcmp(k, "TITLE") == 0 && dataTbl + valOff < raw.size() && valLen > 0) {
            size_t avail = std::min<size_t>(valLen, raw.size() - (dataTbl + valOff));
            std::string t(reinterpret_cast<const char*>(b + dataTbl + valOff), avail);
            while (!t.empty() && t.back() == '\0') t.pop_back();
            t = SanitizeSingleLine(TrimStr(t));
            if (!t.empty()) return t;
        }
    }
    return fallbackTid;
}

std::vector<InstalledGameEntry> ScanInstalledGames(const ThemePaths& paths, bool writeIndexFile) {
    std::vector<InstalledGameEntry> list;
    DIR* d = opendir("/user/app");
    if (d) {
        struct dirent* e = nullptr;
        while ((e = readdir(d)) != nullptr) {
            std::string tid = e->d_name;
            if (tid == "." || tid == ".." || tid.size() != 9) continue;
            if (tid.rfind("NPXS", 0) == 0) continue;
            InstalledGameEntry ge;
            ge.titleId = tid;
            std::string sfo;
            if (ReadWholeFile("/user/appmeta/" + tid + "/param.sfo", sfo) ||
                ReadWholeFile("/user/app/" + tid + "/sce_sys/param.sfo", sfo)) {
                ge.title = ExtractSfoTitle(sfo, tid);
            } else {
                ge.title = tid;
            }
            if (FileExists("/user/appmeta/" + tid + "/icon0.png")) {
                ge.iconPath = "/user/appmeta/" + tid + "/icon0.png";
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
    if (list.empty()) {
        list.push_back({"CUSA07022", "Fortnite", ""});
        list.push_back({"CUSA00419", "Grand Theft Auto V", ""});
        list.push_back({"CUSA02290", "Call of Duty: BO3", ""});
        list.push_back({"SMKD00004", "#GetSmackd FN Loader", ""});
        list.push_back({"SMKD00003", "#GetSmackd Mod Loader", ""});
        list.push_back({"SMKD00005", "#GetSmackd Themes", ""});
    }
    if (writeIndexFile) {
        EnsureDirectoryTree(paths.themeDir);
        std::string out;
        for (size_t i = 0; i < list.size() && i < 16; ++i) {
            out += list[i].titleId + "|" + list[i].title + "|" + list[i].iconPath + "\n";
        }
        WriteWholeFile(SMKD_THEME_GAMES_PATH, out);
    }
    return list;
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
        std::snprintf(buf, sizeof(buf), "GoldHEN SceShellUI load failed (0x%08X). See System & Logs.",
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
