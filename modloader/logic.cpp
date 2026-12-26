// modloader/logic.cpp
// C++17 / Mod loader core: installed game scan, mod scan, GoldHEN plugins.ini + file install / PS4 + Host
#include "logic.hpp"
#include "system.hpp"
#include "log.hpp"
#include "sha256.hpp"
#include "update.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <functional>
#include <map>
#include <set>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <zlib.h>

namespace smkd::ml {
namespace {

struct IniBlock {
    std::string name; // empty = lines before the first [section]
    std::vector<std::string> lines;
};

std::string ToLowerCopy(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool EndsWithCI(const std::string& s, const char* suffix) {
    const size_t n = std::strlen(suffix);
    if (s.size() < n) return false;
    return ToLowerCopy(s.substr(s.size() - n)) == ToLowerCopy(suffix);
}

std::string StemOf(const std::string& fileName) {
    const size_t dot = fileName.rfind('.');
    return (dot == std::string::npos) ? fileName : fileName.substr(0, dot);
}

bool StartsWith(const std::string& s, const char* prefix) {
    return s.rfind(prefix, 0) == 0;
}

uint16_t ReadU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// Finds "key": "value" in a JSON text, key case-insensitive. Good enough for param.json.
std::string JsonStringField(const std::string& json, const std::string& key) {
    const std::string lower = ToLowerCopy(json);
    const std::string needle = "\"" + ToLowerCopy(key) + "\"";
    size_t pos = 0;
    while ((pos = lower.find(needle, pos)) != std::string::npos) {
        size_t i = pos + needle.size();
        while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
        if (i < json.size() && json[i] == ':') {
            ++i;
            while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
            if (i < json.size() && json[i] == '"') {
                ++i;
                std::string out;
                while (i < json.size() && json[i] != '"') {
                    if (json[i] == '\\' && i + 1 < json.size()) ++i;
                    out.push_back(json[i]);
                    ++i;
                }
                if (!out.empty()) return out;
            }
        }
        pos += needle.size();
    }
    return {};
}

std::string ReadJsonGameTitle(const std::string& jsonPath) {
    std::string raw;
    if (!ReadWholeFile(jsonPath, raw)) return {};
    for (const char* key : {"title", "titleName", "name"}) {
        std::string v = JsonStringField(raw, key);
        if (!v.empty()) return v;
    }
    return {};
}

std::string ReadJsonGameVersion(const std::string& jsonPath) {
    std::string raw;
    if (!ReadWholeFile(jsonPath, raw)) return {};
    for (const char* key : {"appVersion", "appVer", "APP_VER", "version", "contentVersion"}) {
        std::string v = JsonStringField(raw, key);
        if (!v.empty()) return v;
    }
    return {};
}

std::string ReadSfoGameTitle(const std::string& sfoPath) {
    std::string raw, title, ver, cat;
    if (ReadWholeFile(sfoPath, raw) && ParseSfoFields(raw, &title, &ver, &cat)) return title;
    return {};
}

std::string ReadSfoGameVersion(const std::string& sfoPath) {
    std::string raw, title, ver, cat;
    if (ReadWholeFile(sfoPath, raw) && ParseSfoFields(raw, &title, &ver, &cat)) return ver;
    return {};
}

std::vector<IniBlock> ParseIniBlocks(const std::string& text) {
    std::vector<IniBlock> blocks(1); // blocks[0] = preamble (may stay empty)
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? text.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();

        const std::string t = Trim(line);
        if (t.size() >= 2 && t.front() == '[' && t.back() == ']') {
            IniBlock b;
            b.name = Trim(t.substr(1, t.size() - 2));
            blocks.push_back(std::move(b));
        } else {
            blocks.back().lines.push_back(line);
        }
    }
    return blocks;
}

// Parses one plugin line: "/path/plugin.prx", optional "=true"/"=false".
bool ParsePluginEntry(const std::string& line, std::string& outKey, bool& outEnabled) {
    const std::string t = Trim(line);
    outKey.clear();
    outEnabled = true;
    if (t.empty() || t[0] == ';' || t[0] == '#' || t[0] == '[') return false;

    const size_t eq = t.find('=');
    const std::string key = Trim(eq == std::string::npos ? t : t.substr(0, eq));
    const std::string val = Trim(eq == std::string::npos ? std::string() : t.substr(eq + 1));
    if (key.empty()) return false;

    outKey = key;
    if (!val.empty()) {
        const std::string v = ToLowerCopy(val);
        outEnabled = !(v == "false" || v == "0" || v == "off" || v == "no");
    }
    return true;
}

std::string NormalizeMode(std::string v) {
    v = ToLowerCopy(Trim(v));
    if (v == "story" || v == "story only" || v == "story_only" || v == "story mode only" || v == "singleplayer" || v == "sp") return "story";
    if (v == "online" || v == "online supported" || v == "online_supported" || v == "multiplayer" || v == "mp") return "online";
    if (v == "tool" || v == "tools" || v == "tool / data" || v == "data") return "tool";
    if (v == "both" || v == "story + online" || v == "story+online" || v == "all") return "both";
    return {};
}

// Converts CRLF / CR line endings to LF and trims the text. Caps the size.
std::string NormalizeControlsText(std::string s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\r') {
            if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
            out.push_back('\n');
        } else {
            out.push_back(s[i]);
        }
    }
    out = Trim(out);
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ' || out.back() == '\t')) out.pop_back();
    constexpr size_t kMaxControls = 2048;
    if (out.size() > kMaxControls) out.resize(kMaxControls);
    return out;
}

// Reads optional meta.ini fields: name, version, mode, desc, open, controls, author.
void ParseMetaIni(const std::string& text, ModEntry& m) {
    size_t pos = 0;
    bool any = false;
    while (pos <= text.size()) {
        const size_t nl = text.find('\n', pos);
        std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? text.size() + 1 : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        const std::string t = Trim(line);
        if (t.empty() || t[0] == ';' || t[0] == '#' || t[0] == '[') continue;
        const size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = ToLowerCopy(Trim(t.substr(0, eq)));
        std::string val = Trim(t.substr(eq + 1));
        if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
            val = val.substr(1, val.size() - 2);
        }
        if (val.empty()) continue;
        if (key == "name") { m.name = val; any = true; }
        else if (key == "version") { m.version = val; any = true; }
        else if (key == "mode" || key == "type" || key == "category") {
            const std::string nm = NormalizeMode(val);
            if (!nm.empty()) { m.mode = nm; any = true; }
        }
        else if (key == "desc" || key == "description") { m.desc = val; any = true; }
        else if (key == "open" || key == "openkey" || key == "open_key" || key == "key") { m.openKey = val; any = true; }
        else if (key == "controls" || key == "control" || key == "help") { m.controls = val; any = true; }
        else if (key == "author" || key == "by") { m.author = val; any = true; }
    }
    if (any) m.hasMeta = true;
}

// Reads the pack manifest: one line per plugin, "<sha256>  <file name>".
std::map<std::string, std::string> LoadExpectedHashes(const Paths& paths) {
    std::map<std::string, std::string> out;
    std::string raw;
    if (!ReadWholeFile(paths.hashManifest(), raw)) return out;
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t nl = raw.find('\n', pos);
        std::string line = (nl == std::string::npos) ? raw.substr(pos) : raw.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? raw.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        line = Trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const size_t sp = line.find_first_of(" \t");
        if (sp == std::string::npos || sp < 32) continue;
        const std::string hash = ToLowerCopy(line.substr(0, sp));
        std::string name = Trim(line.substr(sp));
        if (name.size() > 1 && name.front() == '*' && name.find('/') == std::string::npos) {
            name.erase(0, 1); // sha256sum binary marker
        }
        if (!name.empty()) out[name] = hash;
    }
    return out;
}

std::string ModeString(uint32_t mode) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04o", static_cast<unsigned>(mode & 0777u));
    return buf;
}

std::set<std::string> ReadEnabledPluginPaths(const Paths& paths, const std::string& titleId) {
    std::set<std::string> out;
    std::string ini;
    if (!ReadWholeFile(paths.pluginsIni(), ini)) return out;
    const auto blocks = ParseIniBlocks(ini);
    for (const auto& b : blocks) {
        // For GTA V and Fortnite, a menu line in any region section means it is ON.
        const bool match = (b.name == titleId) ||
                           (IsGtaTitleId(titleId) && IsGtaTitleId(b.name)) ||
                           (IsFortniteTitleId(titleId) && IsFortniteTitleId(b.name));
        if (!match) continue;
        for (const auto& line : b.lines) {
            std::string key;
            bool enabled = false;
            if (ParsePluginEntry(line, key, enabled) && enabled) out.insert(key);
        }
    }
    return out;
}

bool CopyFileContents(const std::string& src, const std::string& dst) {
    FILE* in = std::fopen(src.c_str(), "rb");
    if (!in) return false;
    FILE* out = std::fopen(dst.c_str(), "wb");
    if (!out) {
        std::fclose(in);
        return false;
    }
    char buf[65536];
    bool ok = true;
    for (;;) {
        const size_t n = std::fread(buf, 1, sizeof(buf), in);
        if (n > 0 && std::fwrite(buf, 1, n, out) != n) {
            ok = false;
            break;
        }
        if (n < sizeof(buf)) {
            if (std::ferror(in)) ok = false;
            break;
        }
    }
    if (std::fclose(out) != 0) ok = false;
    std::fclose(in);
    if (!ok) {
        std::remove(dst.c_str());
    } else {
        ::chmod(dst.c_str(), 0666);
    }
    return ok;
}

bool CopyDirMergeImpl(const std::string& src, const std::string& dst, std::string* outFail) {
    if (!EnsureDirectoryTree(dst)) {
        if (outFail && outFail->empty()) *outFail = dst;
        return false;
    }
    ::chmod(dst.c_str(), 0777);
    DIR* d = opendir(src.c_str());
    if (!d) {
        if (outFail && outFail->empty()) *outFail = src;
        return false;
    }
    bool ok = true;
    while (struct dirent* ent = readdir(d)) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        const std::string s = src + "/" + ent->d_name;
        const std::string t = dst + "/" + ent->d_name;
        struct stat st {};
        if (lstat(s.c_str(), &st) != 0) {
            ok = false;
            if (outFail && outFail->empty()) *outFail = s;
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (!CopyDirMergeImpl(s, t, outFail)) ok = false;
        } else if (S_ISREG(st.st_mode)) {
            if (!CopyFileContents(s, t)) {
                ok = false;
                if (outFail && outFail->empty()) *outFail = s + " -> " + t;
            }
        }
        // Symlinks are skipped on purpose.
    }
    closedir(d);
    return ok;
}

bool CopyDirMerge(const std::string& src, const std::string& dst) {
    return CopyDirMergeImpl(src, dst, nullptr);
}

// A plugin line that points to a folder (".../plugins/") or to a name without an
// extension can stop GoldHEN's plugin loader from working. Drop such lines.
bool IsJunkPluginKey(const std::string& key) {
    if (key.empty()) return false;
    if (key.back() == '/' || key.back() == '\\') return true;
    const size_t slash = key.find_last_of("/\\");
    const std::string file = (slash == std::string::npos) ? key : key.substr(slash + 1);
    return file.find('.') == std::string::npos;
}

bool RewritePluginsIni(const Paths& paths, const std::string& titleId,
                       const std::set<std::string>& managedPaths,
                       const std::set<std::string>& enabledPaths,
                       std::string& outErr) {
    std::string existing;
    const bool hadExisting = ReadWholeFile(paths.pluginsIni(), existing);
    if (hadExisting && !existing.empty() && !FileExists(paths.pluginsIni() + ".bak")) {
        WriteWholeFile(paths.pluginsIni() + ".bak", existing);
    }

    auto blocks = ParseIniBlocks(existing);

    // Target sections: the game's own title ID. For GTA V, write the same menu lines into
    // both the US (CUSA00419) and EU (CUSA00411) sections, like the working Expulsion
    // installer. If the running game uses the other region ID, the menu still loads.
    std::set<std::string> targetIds;
    targetIds.insert(titleId);
    if (IsGtaTitleId(titleId)) {
        targetIds.insert("CUSA00411");
        targetIds.insert("CUSA00419");
    } else if (IsFortniteTitleId(titleId)) {
        targetIds.insert("CUSA07022");
        targetIds.insert("CUSA07669");
        targetIds.insert("CUSA07822");
    }

    std::vector<IniBlock> out;
    // Preamble: keep only comment lines (for example "; my plugins").
    if (!blocks.empty()) {
        IniBlock pre;
        for (const auto& line : blocks[0].lines) {
            const std::string t = Trim(line);
            if (!t.empty() && t[0] == ';') pre.lines.push_back(t);
        }
        if (!pre.lines.empty()) out.push_back(std::move(pre));
    }
    // [settings]: always present, always show the GoldHEN load popup, no other junk.
    {
        IniBlock sb;
        sb.name = "settings";
        sb.lines.push_back("show_load_notification=true");
        out.push_back(std::move(sb));
    }

    std::set<std::string> seenTargets;
    for (size_t bi = 1; bi < blocks.size(); ++bi) {
        const auto& b = blocks[bi];
        if (b.name.empty() || ToLowerCopy(b.name) == "settings") continue;
        const bool isTarget = targetIds.count(b.name) != 0;

        IniBlock nb;
        nb.name = b.name;
        if (isTarget) {
            if (!seenTargets.insert(b.name).second) continue; // drop duplicate section
            for (const auto& line : b.lines) {
                std::string key;
                bool enabled = false;
                if (ParsePluginEntry(line, key, enabled)) {
                    if (IsJunkPluginKey(key)) continue;
                    if (managedPaths.count(key) != 0) continue; // owned by this app; rebuilt below
                    if (!FileExists(key)) continue; // dead path or leftover junk line
                    nb.lines.push_back(key); // plain path line (no =true / =false)
                } else {
                    const std::string t = Trim(line);
                    if (!t.empty() && t[0] == ';') nb.lines.push_back(t); // safe comment
                    // Anything else is dropped so GoldHEN's parser stays clean.
                }
            }
            // Plain path lines, like the GoldHEN template and the Expulsion installer.
            for (const auto& p : enabledPaths) nb.lines.push_back(p);
        } else {
            // Other title sections: keep them, but still drop junk plugin lines.
            nb.lines = b.lines;
            nb.lines.erase(std::remove_if(nb.lines.begin(), nb.lines.end(), [](const std::string& line) {
                std::string key;
                bool enabled = false;
                return ParsePluginEntry(line, key, enabled) && IsJunkPluginKey(key);
            }), nb.lines.end());
        }

        bool hasContent = false;
        for (const auto& line : nb.lines) {
            if (!Trim(line).empty()) {
                hasContent = true;
                break;
            }
        }
        if (hasContent) out.push_back(std::move(nb));
    }

    // Add missing target sections. The set is sorted, so CUSA00411 comes before CUSA00419.
    if (!enabledPaths.empty()) {
        for (const auto& id : targetIds) {
            if (seenTargets.count(id) != 0) continue;
            IniBlock nb;
            nb.name = id;
            for (const auto& p : enabledPaths) nb.lines.push_back(p);
            out.push_back(std::move(nb));
        }
    }

    std::string result;
    for (const auto& b : out) {
        if (b.name.empty()) {
            for (const auto& line : b.lines) {
                result += line;
                result += '\n';
            }
            continue;
        }
        // One blank line between blocks for readability.
        if (!result.empty()) result += '\n';
        result += "[" + b.name + "]\n";
        for (const auto& line : b.lines) {
            result += line;
            result += '\n';
        }
    }

    struct stat oldSt {};
    if (stat(paths.pluginsIni().c_str(), &oldSt) == 0) {
        LogMessage(LogLevel::Info, "plugins.ini before: %zu bytes read, mode %s",
                   existing.size(), ModeString(oldSt.st_mode).c_str());
    } else {
        LogMessage(LogLevel::Info, "plugins.ini before: not found");
    }

    const std::string tmpPath = paths.pluginsIni() + ".tmp";
    if (!EnsureDirectoryTree(paths.goldhenDir) || !WriteWholeFile(tmpPath, result)) {
        outErr = "Cannot write " + paths.pluginsIni();
        return false;
    }
    if (std::rename(tmpPath.c_str(), paths.pluginsIni().c_str()) != 0) {
        std::remove(tmpPath.c_str());
        outErr = "Cannot replace plugins.ini";
        return false;
    }
    // Open permissions like the files the working Expulsion installer leaves behind.
    ::chmod(paths.pluginsIni().c_str(), 0666);
    struct stat iniSt {};
    if (stat(paths.pluginsIni().c_str(), &iniSt) == 0) {
        LogMessage(LogLevel::Info, "plugins.ini after: %zu bytes written, mode %s, section [%s]",
                   result.size(), ModeString(iniSt.st_mode).c_str(), titleId.c_str());
    }
    size_t lpos = 0;
    while (lpos < result.size()) {
        const size_t lnl = result.find('\n', lpos);
        const std::string line = (lnl == std::string::npos) ? result.substr(lpos) : result.substr(lpos, lnl - lpos);
        lpos = (lnl == std::string::npos) ? result.size() : lnl + 1;
        if (!line.empty()) LogMessage(LogLevel::Info, "plugins.ini | %s", line.c_str());
    }
    return true;
}

void ScanOneGameRoot(const Paths& paths, const std::string& root,
                     std::set<std::string>& seen, std::vector<GameEntry>& out) {
    DIR* d = opendir(root.c_str());
    if (!d) return;
    while (struct dirent* ent = readdir(d)) {
        if (ent->d_name[0] == '.') continue;
        const std::string tid(ent->d_name);
        if (!IsGameTitleId(tid)) continue;
        if (!seen.insert(tid).second) continue;

        GameEntry g;
        g.titleId = tid;
        const std::string base = root + "/" + tid;
        struct stat st {};
        if (stat(base.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) continue;

        const std::string userBase = paths.userAppmeta + "/" + tid;
        const std::string privBase = paths.privAppmeta + "/" + tid;

        g.name = ReadJsonGameTitle(userBase + "/param.json");
        if (g.name.empty()) g.name = ReadSfoGameTitle(userBase + "/param.sfo");
        if (g.name.empty()) g.name = ReadSfoGameTitle(privBase + "/param.sfo");
        if (g.name.empty()) g.name = tid;

        g.version = ReadJsonGameVersion(userBase + "/param.json");
        if (g.version.empty()) g.version = ReadSfoGameVersion(privBase + "/param.sfo");
        if (g.version.empty()) g.version = ReadSfoGameVersion(userBase + "/param.sfo");

        const auto mods = ScanMods(paths, tid);
        g.modCount = static_cast<int>(mods.size());
        for (const auto& m : mods) {
            if (m.enabled) ++g.enabledCount;
        }
        out.push_back(std::move(g));
    }
    closedir(d);
}

} // namespace

std::string Trim(const std::string& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

bool IsValidTitleId(const std::string& s) {
    if (s.size() != 9) return false;
    for (size_t i = 0; i < 4; ++i) {
        if (s[i] < 'A' || s[i] > 'Z') return false;
    }
    for (size_t i = 4; i < 9; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
    }
    return true;
}

bool IsGameTitleId(const std::string& s) {
    if (!IsValidTitleId(s)) return false;
    // PS4 retail/disc/hombrew game IDs: CUSA (US/EU), PCxx (Asia/Japan).
    return StartsWith(s, "CUSA") || StartsWith(s, "PC");
}

bool IsGlobalTitleId(const std::string& s) {
    return s == "default";
}

bool IsGtaTitleId(const std::string& s) {
    // GTA V US / EU / JP disc and digital title IDs.
    return s == "CUSA00419" || s == "CUSA00411" || s == "CUSA00880";
}

bool IsFortniteTitleId(const std::string& s) {
    // Fortnite US / EU / JP title IDs.
    return s == "CUSA07022" || s == "CUSA07669" || s == "CUSA07822";
}

bool IsPluginFileName(const std::string& s) {
    return EndsWithCI(s, ".sprx") || EndsWithCI(s, ".prx");
}

bool ParseSfoFields(const std::string& bytes, std::string* outTitle, std::string* outAppVer, std::string* outCategory) {
    if (outTitle) outTitle->clear();
    if (outAppVer) outAppVer->clear();
    if (outCategory) outCategory->clear();
    if (bytes.size() < 20) return false;
    const auto* b = reinterpret_cast<const uint8_t*>(bytes.data());
    if (b[0] != 0x00 || b[1] != 'P' || b[2] != 'S' || b[3] != 'F') return false;

    const uint32_t keyOff = ReadU32LE(b + 8);
    const uint32_t dataOff = ReadU32LE(b + 12);
    const uint32_t count = ReadU32LE(b + 16);
    if (count > 512) return false;
    if (20ull + static_cast<size_t>(count) * 16ull > bytes.size()) return false;

    bool any = false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* ent = b + 20 + static_cast<size_t>(i) * 16;
        const uint16_t kRel = ReadU16LE(ent);
        const uint16_t fmt = ReadU16LE(ent + 2);
        const uint32_t len = ReadU32LE(ent + 4);
        const uint32_t vRel = ReadU32LE(ent + 12);
        if (fmt != 0x0204 && fmt != 0x0004) continue; // UTF-8 string types

        const size_t kAbs = static_cast<size_t>(keyOff) + kRel;
        const size_t vAbs = static_cast<size_t>(dataOff) + vRel;
        if (kAbs >= bytes.size() || vAbs > bytes.size() || len > bytes.size() - vAbs) continue;

        const size_t maxKey = bytes.size() - kAbs;
        const size_t keyLen = strnlen(reinterpret_cast<const char*>(b + kAbs), maxKey);
        if (keyLen == 0 || keyLen >= maxKey) continue;
        const std::string key(reinterpret_cast<const char*>(b + kAbs), keyLen);

        std::string val(reinterpret_cast<const char*>(b + vAbs), len);
        while (!val.empty() && val.back() == '\0') val.pop_back();

        if (key == "TITLE") {
            if (outTitle) *outTitle = val;
            any = true;
        } else if (key == "APP_VER") {
            if (outAppVer) *outAppVer = val;
            any = true;
        } else if (key == "VERSION") {
            if (outAppVer && outAppVer->empty()) *outAppVer = val;
        } else if (key == "CATEGORY") {
            if (outCategory) *outCategory = val;
        }
    }
    return any;
}

std::vector<GameEntry> ScanGames(const Paths& paths) {
    std::vector<GameEntry> out;
    std::set<std::string> seen;
    ScanOneGameRoot(paths, paths.userAppmeta, seen, out);
    ScanOneGameRoot(paths, paths.userAppmeta + "/external", seen, out);
    ScanOneGameRoot(paths, paths.privAppmeta, seen, out);
    std::sort(out.begin(), out.end(), [](const GameEntry& a, const GameEntry& b) {
        const std::string la = ToLowerCopy(a.name);
        const std::string lb = ToLowerCopy(b.name);
        if (la != lb) return la < lb;
        return a.titleId < b.titleId;
    });
    return out;
}

std::vector<ModEntry> ScanMods(const Paths& paths, const std::string& titleId) {
    std::vector<ModEntry> out;
    if (!IsValidTitleId(titleId) && !IsGlobalTitleId(titleId)) return out;

    std::vector<std::string> dirs;
    dirs.push_back(paths.modsDir + "/" + titleId);
    if (IsGtaTitleId(titleId)) {
        for (const char* tid : {"CUSA00419", "CUSA00411", "CUSA00880"}) {
            const std::string extra = paths.modsDir + "/" + tid;
            if (titleId != tid && std::find(dirs.begin(), dirs.end(), extra) == dirs.end()) {
                dirs.push_back(extra);
            }
        }
    } else if (IsFortniteTitleId(titleId)) {
        for (const char* tid : {"CUSA07022", "CUSA07669", "CUSA07822"}) {
            const std::string extra = paths.modsDir + "/" + tid;
            if (titleId != tid && std::find(dirs.begin(), dirs.end(), extra) == dirs.end()) {
                dirs.push_back(extra);
            }
        }
    }

    const std::set<std::string> enabledPaths = ReadEnabledPluginPaths(paths, titleId);
    std::set<std::string> seenIds;

    for (const std::string& dir : dirs) {
    DIR* d = opendir(dir.c_str());
    if (!d) continue;

    while (struct dirent* ent = readdir(d)) {
        if (ent->d_name[0] == '.') continue;
        const std::string id(ent->d_name);
        const std::string full = dir + "/" + id;
        struct stat st {};
        if (stat(full.c_str(), &st) != 0) continue;

        ModEntry m;
        m.mode = "both";
        if (S_ISREG(st.st_mode)) {
            if (!IsPluginFileName(id)) continue;
            m.id = id;
            m.name = StemOf(id);
            m.pluginSrc = full;
            m.pluginName = id;
        } else if (S_ISDIR(st.st_mode)) {
            std::vector<std::string> cands;
            DIR* md = opendir(full.c_str());
            if (!md) continue;
            while (struct dirent* me = readdir(md)) {
                if (me->d_name[0] == '.') continue;
                const std::string fn(me->d_name);
                if (!IsPluginFileName(fn)) continue;
                struct stat fst {};
                if (stat((full + "/" + fn).c_str(), &fst) != 0 || !S_ISREG(fst.st_mode)) continue;
                cands.push_back(fn);
            }
            closedir(md);
            // If a folder has more than one plugin (old + new copy), prefer the file that
            // matches the pack manifest, then a listed file, then .sprx before .prx.
            const auto expectedHashes = LoadExpectedHashes(paths);
            std::string chosen;
            std::string listed;
            std::string sprx;
            std::string prx;
            for (const auto& fn : cands) {
                if (EndsWithCI(fn, ".sprx")) {
                    if (sprx.empty() || fn < sprx) sprx = fn;
                } else {
                    if (prx.empty() || fn < prx) prx = fn;
                }
                const auto it = expectedHashes.find(fn);
                if (it == expectedHashes.end()) continue;
                if (listed.empty()) listed = fn;
                std::string h;
                if (chosen.empty() && Sha256FileHex(full + "/" + fn, h) && h == it->second) chosen = fn;
            }
            if (cands.size() > 1) {
                LogMessage(LogLevel::Warn, "Folder %s has %zu plugin files; selected %s", full.c_str(), cands.size(),
                           (!chosen.empty() ? chosen : (!listed.empty() ? listed : (!sprx.empty() ? sprx : prx))).c_str());
            }
            if (chosen.empty()) chosen = !listed.empty() ? listed : (!sprx.empty() ? sprx : prx);
            if (chosen.empty()) continue;

            m.id = id;
            m.name = id;
            m.pluginSrc = full + "/" + chosen;
            m.pluginName = chosen;

            const std::string dataDir = full + "/data";
            struct stat dst {};
            if (stat(dataDir.c_str(), &dst) == 0 && S_ISDIR(dst.st_mode)) {
                m.hasData = true;
                m.dataSrc = dataDir;
            }

            std::string vraw;
            if (ReadWholeFile(full + "/version.txt", vraw)) {
                const size_t nl = vraw.find('\n');
                m.version = Trim(nl == std::string::npos ? vraw : vraw.substr(0, nl));
            }
            std::string metaraw;
            if (ReadWholeFile(full + "/meta.ini", metaraw)) ParseMetaIni(metaraw, m);

            // Optional controls.txt: multi-line help text shown in the app for this menu.
            std::string controlsraw;
            if (ReadWholeFile(full + "/controls.txt", controlsraw)) {
                const std::string fromFile = NormalizeControlsText(controlsraw);
                if (!fromFile.empty()) {
                    if (!m.controls.empty()) m.controls += "\n";
                    m.controls += fromFile;
                }
            }
        } else {
            continue;
        }

        m.enabled = enabledPaths.count(paths.pluginsDir() + "/" + m.pluginName) != 0;
        if (!seenIds.insert(m.id).second) continue;
        out.push_back(std::move(m));
    }
    closedir(d);
    }

    std::sort(out.begin(), out.end(), [](const ModEntry& a, const ModEntry& b) {
        const std::string la = ToLowerCopy(a.name);
        const std::string lb = ToLowerCopy(b.name);
        if (la != lb) return la < lb;
        return a.id < b.id;
    });
    return out;
}

bool SetModEnabled(const Paths& paths, const std::string& titleId,
                   const std::vector<ModEntry>& mods, const std::string& modId,
                   bool enable, std::string& outErr, bool exclusive,
                   const std::string& helperPluginPath, bool enableHelper) {
    outErr.clear();
    const ModEntry* target = nullptr;
    for (const auto& m : mods) {
        if (m.id == modId) {
            target = &m;
            break;
        }
    }
    if (!target) {
        outErr = "Mod not found";
        return false;
    }

    if (enable) {
        std::string srcData;
        const bool haveSrc = ReadWholeFile(target->pluginSrc, srcData);
        const std::string srcHash = haveSrc ? Sha256HexString(srcData) : std::string();
        const bool haveHash = haveSrc;
        const size_t srcSize = srcData.size();
        srcData.clear();
        srcData.shrink_to_fit();
        LogMessage(LogLevel::Info, "Enabling %s: source=%s size=%zu sha256=%s", target->name.c_str(),
                   target->pluginSrc.c_str(), srcSize, haveHash ? srcHash.c_str() : "(read failed)");
        const std::string dst = paths.pluginsDir() + "/" + target->pluginName;
        const auto expected = LoadExpectedHashes(paths);
        const auto it = expected.find(target->pluginName);
        bool reuseDst = false;
        if (it != expected.end()) {
            if (!haveHash || srcHash != it->second) {
                // The pack copy on the PS4 is old or broken. If the plugin in GoldHEN's folder
                // is already the correct file (for example installed by an installer), keep it.
                std::string dstHash;
                if (FileExists(dst) && Sha256FileHex(dst, dstHash) && dstHash == it->second) {
                    LogMessage(LogLevel::Warn, "Pack file is old/broken (%s), but %s is already correct; keeping it",
                               target->pluginSrc.c_str(), dst.c_str());
                    reuseDst = true;
                } else {
                    outErr = "Old or broken file: " + target->pluginSrc + ". Re-copy the mod pack to the PS4.";
                    LogMessage(LogLevel::Warn, "Hash check FAILED for %s: want=%s got=%s", target->pluginName.c_str(),
                               it->second.c_str(), haveHash ? srcHash.c_str() : "(read failed)");
                    return false;
                }
            } else {
                LogMessage(LogLevel::Info, "Hash check OK for %s", target->pluginName.c_str());
            }
        } else {
            LogMessage(LogLevel::Info, "No hash entry for %s; check skipped", target->pluginName.c_str());
        }
        if (!EnsureDirectoryTree(paths.pluginsDir())) {
            outErr = "Cannot create " + paths.pluginsDir();
            return false;
        }
        if (!reuseDst) {
            if (!haveSrc) {
                outErr = "Cannot read menu file: " + target->pluginSrc;
                return false;
            }
            if (!CopyFileContents(target->pluginSrc, dst)) {
                outErr = "Cannot copy plugin to " + paths.pluginsDir();
                return false;
            }
            ::chmod(dst.c_str(), 0777);
            std::string dstData;
            const bool dstRead = ReadWholeFile(dst, dstData);
            const bool copiedOk = dstRead && dstData.size() == srcSize &&
                                  Sha256HexString(dstData) == srcHash;
            const size_t dstSize = dstData.size();
            dstData.clear();
            dstData.shrink_to_fit();
            if (!copiedOk) {
                outErr = "Copy check failed: " + dst + ". Copy the mod pack to the PS4 again.";
                LogMessage(LogLevel::Warn, "Copy verify FAILED: %s", dst.c_str());
                return false;
            }
            struct stat dstSt {};
            const bool haveDstSt = stat(dst.c_str(), &dstSt) == 0;
            LogMessage(LogLevel::Info, "Copied %s (%zu bytes, sha256=%s, mode %s)", dst.c_str(), dstSize,
                       srcHash.c_str(), haveDstSt ? ModeString(dstSt.st_mode).c_str() : "?");
        } else {
            ::chmod(dst.c_str(), 0777);
            LogMessage(LogLevel::Info, "Kept existing good plugin %s", dst.c_str());
        }
        if (target->hasData) {
            if (reuseDst) {
                LogMessage(LogLevel::Warn, "Skipped data copy for %s because the pack file is old", target->name.c_str());
            } else {
                std::string fail;
                if (!CopyDirMergeImpl(target->dataSrc, paths.dataRoot, &fail)) {
                    outErr = "Cannot copy data folder to " + paths.dataRoot;
                    if (!fail.empty()) outErr += " (failed: " + fail + ")";
                    return false;
                }
            }
        }
    }

    std::set<std::string> managed;
    std::set<std::string> enabled;
    if (!helperPluginPath.empty()) managed.insert(helperPluginPath);
    for (const auto& m : mods) {
        const std::string dst = paths.pluginsDir() + "/" + m.pluginName;
        managed.insert(dst);
        if (exclusive) {
            if (m.id == modId && enable) enabled.insert(dst);
        } else {
            const bool on = (m.id == modId) ? enable : m.enabled;
            if (on) enabled.insert(dst);
        }
    }
    if (enableHelper && !helperPluginPath.empty() && !enabled.empty()) enabled.insert(helperPluginPath);
    if (!RewritePluginsIni(paths, titleId, managed, enabled, outErr)) return false;

    if (IsGlobalTitleId(titleId)) {
        const std::string dst = paths.pluginsDir() + "/" + target->pluginName;
        if (!enable) {
            // Remove the global PRX from GoldHEN's plugins dir and write the runtime kill-switch
            // so even if GoldHEN cached [default] at boot, FPS Unlocker stays inactive on relaunch.
            std::remove(dst.c_str());
        }
        EnsureDirectoryTree(paths.homeDir);
        const std::string flagPath = paths.homeDir + "/fps_enabled.txt";
        if (WriteWholeFile(flagPath, enable ? "1\n" : "0\n")) {
            ::chmod(flagPath.c_str(), 0666);
        }
    }
    return true;
}

const char* ModeLabel(const std::string& mode) {
    if (mode == "story") return "STORY MODE ONLY";
    if (mode == "online") return "ONLINE SUPPORTED";
    if (mode == "tool") return "TOOL / DATA";
    return "STORY + ONLINE";
}

bool ModMatchesFilter(const ModEntry& mod, ModFilter filter) {
    switch (filter) {
        case ModFilter::StoryOnly: return mod.mode == "story";
        case ModFilter::Online: return mod.mode == "online" || mod.mode == "both";
        case ModFilter::Tools: return mod.mode == "tool";
        case ModFilter::All:
        default: return true;
    }
}

bool CopyDirectoryTree(const std::string& src, const std::string& dst) {
    return CopyDirMerge(src, dst);
}

bool UnbanFortniteHwid(const Paths& paths, const std::string& activeTitleId,
                       std::string& outDetails, std::string& outErr) {
    outDetails.clear();
    outErr.clear();

    std::vector<std::string> tids = {"CUSA07022", "CUSA07669", "CUSA07822"};
    if (IsValidTitleId(activeTitleId) &&
        std::find(tids.begin(), tids.end(), activeTitleId) == tids.end()) {
        tids.push_back(activeTitleId);
    }

    static const char* const kFiles[] = {
        "download0.dat",
        "download0_info.dat",
        "download0_infomation.dat",
        "download0_information.dat",
    };

    std::vector<std::string> deleted;
    for (const std::string& tid : tids) {
        const std::string dir = paths.userDownload + "/" + tid;
        for (const char* fname : kFiles) {
            const std::string full = dir + "/" + fname;
            if (!FileExists(full)) continue;
            if (std::remove(full.c_str()) != 0) {
                outErr = "Failed to delete " + full;
                LogMessage(LogLevel::Warn, "Fortnite HWID unban failed: %s", outErr.c_str());
                return false;
            }
            LogMessage(LogLevel::Info, "Fortnite HWID unban: deleted %s", full.c_str());
            deleted.push_back(tid + "/" + fname);
        }
    }

    if (deleted.empty()) {
        outDetails = "No download0*.dat files found in " + paths.userDownload + " (already clean).";
    } else {
        outDetails = "Deleted " + std::to_string(deleted.size()) + " file(s): ";
        for (size_t i = 0; i < deleted.size(); ++i) {
            if (i > 0) outDetails += ", ";
            outDetails += deleted[i];
        }
    }
    return true;
}

namespace {
// Heap-allocated 64 KiB inflate buffer keeps worker thread stacks tiny on PS4.
bool GunzipBytes(const std::string& gz, std::string& outTar, std::string& outErr) {
    outTar.clear();
    if (gz.empty()) {
        outErr = "Empty gzip stream";
        return false;
    }
    z_stream zs{};
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) {
        outErr = "inflateInit2 failed";
        return false;
    }
    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(gz.data()));
    zs.avail_in = static_cast<uInt>(gz.size());

    constexpr size_t kMaxTarBytes = 96ull * 1024ull * 1024ull;
    std::vector<char> buf(65536);
    int rc = Z_OK;
    do {
        zs.next_out = reinterpret_cast<Bytef*>(buf.data());
        zs.avail_out = static_cast<uInt>(buf.size());
        rc = inflate(&zs, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END) {
            inflateEnd(&zs);
            outErr = "gzip inflate error";
            return false;
        }
        const size_t have = buf.size() - zs.avail_out;
        if (outTar.size() + have > kMaxTarBytes) {
            inflateEnd(&zs);
            outErr = "Tar archive exceeds 96 MB safety limit";
            return false;
        }
        outTar.append(buf.data(), have);
    } while (rc != Z_STREAM_END);

    inflateEnd(&zs);
    return true;
}

bool ParseOctalField(const char* p, size_t len, size_t& out) {
    out = 0;
    size_t i = 0;
    while (i < len && (p[i] == ' ' || p[i] == '\0')) ++i;
    bool any = false;
    while (i < len && p[i] != ' ' && p[i] != '\0') {
        if (p[i] < '0' || p[i] > '7') return false;
        out = (out << 3) + static_cast<size_t>(p[i] - '0');
        any = true;
        ++i;
    }
    return any;
}

bool IsSafeTarRelPath(const std::string& rel) {
    if (rel.empty() || rel.front() == '/' || rel.front() == '\\') return false;
    if (rel.find('\\') != std::string::npos) return false;
    if (rel.find('\0') != std::string::npos) return false;
    size_t pos = 0;
    while (pos <= rel.size()) {
        const size_t slash = rel.find('/', pos);
        const std::string seg = (slash == std::string::npos) ? rel.substr(pos) : rel.substr(pos, slash - pos);
        if (seg == ".." || seg == ".") return false;
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    return true;
}

// Stream reader returns bytes read (>=0, 0 on clean EOF) or -1 on read error.
bool ExtractTarStream(const std::function<int(void* dst, size_t len)>& readChunk,
                      const std::string& dstDir,
                      std::string& outErr) {
    outErr.clear();
    if (!EnsureDirectoryTree(dstDir)) {
        outErr = "Cannot create " + dstDir;
        return false;
    }
    ::chmod(dstDir.c_str(), 0777);

    auto readExact = [&](void* dst, size_t len, bool& eofAtStart) -> bool {
        eofAtStart = false;
        char* p = static_cast<char*>(dst);
        size_t got = 0;
        while (got < len) {
            const int n = readChunk(p + got, len - got);
            if (n < 0) {
                outErr = "Tar read error";
                return false;
            }
            if (n == 0) {
                if (got == 0) {
                    eofAtStart = true;
                    return false;
                }
                outErr = "Truncated tar archive";
                return false;
            }
            got += static_cast<size_t>(n);
        }
        return true;
    };

    auto skipBytes = [&](size_t len, std::vector<char>& scratch) -> bool {
        size_t left = len;
        while (left > 0) {
            const size_t step = std::min(left, scratch.size());
            bool eof = false;
            if (!readExact(scratch.data(), step, eof)) return false;
            left -= step;
        }
        return true;
    };

    std::vector<char> buf(65536);
    std::string nextLongName;
    char hdr[512];
    size_t totalBytes = 0;
    constexpr size_t kMaxTarBytes = 96ull * 1024ull * 1024ull;

    while (true) {
        bool eof = false;
        if (!readExact(hdr, 512, eof)) {
            return eof;
        }

        bool allZero = true;
        for (size_t i = 0; i < 512; ++i) {
            if (hdr[i] != '\0') {
                allZero = false;
                break;
            }
        }
        if (allZero) break;

        size_t fileSize = 0;
        if (!ParseOctalField(hdr + 124, 12, fileSize)) {
            outErr = "Invalid tar size field";
            return false;
        }
        const size_t padded = ((fileSize + 511) / 512) * 512;
        if (padded > kMaxTarBytes || totalBytes + padded > kMaxTarBytes) {
            outErr = "Tar archive exceeds 96 MB safety limit";
            return false;
        }
        totalBytes += 512 + padded;

        const char typeFlag = hdr[156];
        if (typeFlag == 'L') {
            if (fileSize > 4096) {
                outErr = "Tar long name exceeds 4096 bytes";
                return false;
            }
            nextLongName.assign(fileSize, '\0');
            if (fileSize > 0 && !readExact(&nextLongName[0], fileSize, eof)) return false;
            while (!nextLongName.empty() && nextLongName.back() == '\0') nextLongName.pop_back();
            if (!skipBytes(padded - fileSize, buf)) return false;
            continue;
        }

        std::string rel;
        if (!nextLongName.empty()) {
            rel = std::move(nextLongName);
            nextLongName.clear();
        } else {
            const std::string name(hdr, strnlen(hdr, 100));
            const std::string prefix(hdr + 345, strnlen(hdr + 345, 155));
            rel = prefix.empty() ? name : (prefix + "/" + name);
        }
        while (rel.size() >= 2 && rel[0] == '.' && rel[1] == '/') rel.erase(0, 2);
        while (!rel.empty() && rel.back() == '/') rel.pop_back();

        if (typeFlag == '0' || typeFlag == '\0') {
            if (!IsSafeTarRelPath(rel)) {
                outErr = "Unsafe path in tar archive: " + rel;
                return false;
            }
            const std::string full = dstDir + "/" + rel;
            const size_t sl = full.rfind('/');
            if (sl != std::string::npos && !EnsureDirectoryTree(full.substr(0, sl))) {
                outErr = "Cannot create parent directory for " + full;
                return false;
            }
            FILE* f = std::fopen(full.c_str(), "wb");
            if (!f) {
                outErr = "Cannot write extracted file: " + full;
                return false;
            }
            size_t left = fileSize;
            bool okWrite = true;
            while (left > 0) {
                const size_t step = std::min(left, buf.size());
                if (!readExact(buf.data(), step, eof)) {
                    okWrite = false;
                    break;
                }
                if (std::fwrite(buf.data(), 1, step, f) != step) {
                    outErr = "Failed writing extracted file: " + full;
                    okWrite = false;
                    break;
                }
                left -= step;
            }
            const bool closed = (std::fclose(f) == 0);
            if (!okWrite || !closed) {
                std::remove(full.c_str());
                if (outErr.empty()) outErr = "Failed writing extracted file: " + full;
                return false;
            }
            ::chmod(full.c_str(), 0666);
            if (!skipBytes(padded - fileSize, buf)) return false;
        } else {
            if (typeFlag == '5' && !rel.empty() && IsSafeTarRelPath(rel)) {
                const std::string d = dstDir + "/" + rel;
                EnsureDirectoryTree(d);
                ::chmod(d.c_str(), 0777);
            }
            if (!skipBytes(padded, buf)) return false;
        }
    }
    return true;
}
} // namespace

bool ExtractTarGz(const std::string& targzBytes, const std::string& dstDir, std::string& outErr) {
    outErr.clear();
    std::string tar;
    if (!GunzipBytes(targzBytes, tar, outErr)) return false;
    size_t pos = 0;
    return ExtractTarStream(
        [&](void* dst, size_t len) -> int {
            if (pos >= tar.size()) return 0;
            const size_t n = std::min(len, tar.size() - pos);
            std::memcpy(dst, tar.data() + pos, n);
            pos += n;
            return static_cast<int>(n);
        },
        dstDir,
        outErr);
}

bool ExtractTarGzFile(const std::string& gzPath, const std::string& dstDir, std::string& outErr) {
    outErr.clear();
    gzFile gf = gzopen(gzPath.c_str(), "rb");
    if (!gf) {
        outErr = "Cannot open gzip archive: " + gzPath;
        return false;
    }
    gzbuffer(gf, 32768);
    const bool ok = ExtractTarStream(
        [&](void* dst, size_t len) -> int {
            const int n = gzread(gf, dst, static_cast<unsigned int>(len));
            if (n < 0) {
                int zerr = Z_OK;
                (void)gzerror(gf, &zerr);
                return -1;
            }
            return n;
        },
        dstDir,
        outErr);
    gzclose(gf);
    return ok;
}

bool ParseUpdateFile(const std::string& text, UpdateInfo& out) {
    out = UpdateInfo{};
    std::string lines[4];
    int li = 0;
    size_t pos = 0;
    while (pos < text.size() && li < 4) {
        const size_t nl = text.find('\n', pos);
        std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? text.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        line = Trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        lines[li++] = line;
    }
    if (li < 3) {
        out.error = "Bad version file";
        return false;
    }
    const std::string sha = ToLowerCopy(lines[2]);
    bool shaOk = sha.size() == 64;
    for (size_t i = 0; shaOk && i < sha.size(); ++i) {
        const char ch = sha[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) shaOk = false;
    }
    if (!shaOk) {
        out.error = "Bad sha256 in version file";
        return false;
    }
    if (lines[1].find('/') != std::string::npos || lines[1].find('\\') != std::string::npos ||
        lines[1].find("..") != std::string::npos) {
        out.error = "Bad pkg name in version file";
        return false;
    }
    out.version = lines[0];
    out.pkgName = lines[1];
    out.sha256 = sha;
    if (li >= 4 && (lines[3].rfind("https://", 0) == 0 || lines[3].rfind("http://", 0) == 0)) {
        out.url = lines[3];
    } else {
        out.url = std::string(kUpdateBaseUrl) + out.pkgName;
    }
    out.ok = true;
    return true;
}

namespace {
int ParseVersionPart(const std::string& s) {
    int n = 0;
    bool any = false;
    for (char ch : s) {
        if (ch >= '0' && ch <= '9') {
            n = n * 10 + (ch - '0');
            any = true;
        } else if (any) {
            break;
        }
    }
    return n;
}

int VersionNumber(const std::string& v) {
    const size_t dot = v.find('.');
    const int major = ParseVersionPart(dot == std::string::npos ? v : v.substr(0, dot));
    const int minor = dot == std::string::npos ? 0 : ParseVersionPart(v.substr(dot + 1));
    return major * 10000 + minor;
}
} // namespace

bool IsNewerVersion(const std::string& remote, const std::string& current) {
    return VersionNumber(remote) > VersionNumber(current);
}

} // namespace smkd::ml
