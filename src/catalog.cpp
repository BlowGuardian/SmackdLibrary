// src/catalog.cpp
// C++17 / Lean jsmn arena catalog parser, lazy sidecars, merge/dedupe, search, and worker / PS4 + Host / SmackdLibrary target
#include "catalog.hpp"
#include "http.hpp"
#include "log.hpp"
#include "system.hpp"
#include "cJSON.h"

#define JSMN_PARENT_LINKS
#define JSMN_STATIC
#include "jsmn.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace smkd {
namespace {

void FormatSizeTextBuf(uint64_t bytes, char* buf, size_t cap) {
    if (bytes == 0) {
        std::snprintf(buf, cap, "?");
        return;
    }
    const double gb = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
    if (gb >= 1.0) {
        std::snprintf(buf, cap, "%.1f GB", gb);
    } else {
        const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
        std::snprintf(buf, cap, "%.0f MB", mb);
    }
}

uint64_t ParseReleaseKey(const std::string& rel) {
    unsigned a = 0, b = 0, c = 0;
    if (std::sscanf(rel.c_str(), "%u-%u-%u", &a, &b, &c) == 3) {
        if (a > 1000) {
            return static_cast<uint64_t>(a) * 10000ull + b * 100ull + c;
        }
        return static_cast<uint64_t>(c) * 10000ull + a * 100ull + b;
    }
    return 0;
}

std::string UnescapeJsonString(const char* src, int start, int end) {
    std::string out;
    if (end <= start) {
        return out;
    }
    out.reserve(static_cast<size_t>(end - start));
    for (int i = start; i < end; ++i) {
        const char ch = src[i];
        if (ch == '\\' && i + 1 < end) {
            const char nxt = src[++i];
            switch (nxt) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u':
                    if (i + 4 < end) {
                        char hex[5] = {src[i + 1], src[i + 2], src[i + 3], src[i + 4], 0};
                        const unsigned cp = static_cast<unsigned>(std::strtoul(hex, nullptr, 16));
                        i += 4;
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
                    break;
                default:
                    out.push_back(nxt);
                    break;
            }
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

bool TokenEquals(const char* js, const jsmntok_t& tok, const char* lit) {
    if (tok.type != JSMN_STRING) {
        return false;
    }
    const size_t len = static_cast<size_t>(tok.end - tok.start);
    return std::strlen(lit) == len && std::strncmp(js + tok.start, lit, len) == 0;
}

int SkipTokenSubtree(const jsmntok_t* toks, int count, int idx) {
    if (idx >= count) {
        return count;
    }
    const jsmntok_t& t = toks[idx];
    int cur = idx + 1;
    if (t.type == JSMN_OBJECT) {
        for (int i = 0; i < t.size && cur < count; ++i) {
            cur = SkipTokenSubtree(toks, count, cur);
            cur = SkipTokenSubtree(toks, count, cur);
        }
    } else if (t.type == JSMN_ARRAY) {
        for (int i = 0; i < t.size && cur < count; ++i) {
            cur = SkipTokenSubtree(toks, count, cur);
        }
    }
    return cur;
}

uint64_t ParseSizeToken(const char* js, const jsmntok_t& tok) {
    if (tok.type != JSMN_PRIMITIVE && tok.type != JSMN_STRING) {
        return 0;
    }
    std::string s(js + tok.start, static_cast<size_t>(tok.end - tok.start));
    if (s.empty() || s == "null" || s[0] == '-') {
        return 0;
    }
    char* end = nullptr;
    const double d = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(d) || d <= 0.0 || d > 1e15) {
        return 0;
    }
    return static_cast<uint64_t>(d);
}

bool ParseBoolToken(const char* js, const jsmntok_t& tok, bool fallback) {
    if (tok.type == JSMN_PRIMITIVE) {
        const char c = js[tok.start];
        if (c == 't') return true;
        if (c == 'f') return false;
    }
    return fallback;
}

OnlineState ParseOnlineToken(const char* js, const jsmntok_t& tok) {
    if (tok.type == JSMN_PRIMITIVE) {
        if (js[tok.start] == 't') return OnlineState::Risky;
        if (js[tok.start] == 'f') return OnlineState::Offline;
        return OnlineState::Unknown;
    }
    if (tok.type == JSMN_STRING) {
        const std::string s = FoldAccentLower(UnescapeJsonString(js, tok.start, tok.end));
        if (s == "offline" || s == "false" || s == "no" || s == "0") return OnlineState::Offline;
        if (s == "risky" || s == "online" || s == "true" || s == "yes" || s == "1") return OnlineState::Risky;
    }
    return OnlineState::Unknown;
}

void SaveTitleSidecar(const std::string& sidecarDir, const std::string& titleId, const TitleSidecar& sc) {
    if (sidecarDir.empty() || (sc.description.empty() && sc.screenshots.empty())) {
        return;
    }
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_CreateObject(), cJSON_Delete);
    if (!root) return;
    if (!sc.description.empty()) {
        cJSON_AddStringToObject(root.get(), "description", sc.description.c_str());
    }
    if (!sc.screenshots.empty()) {
        cJSON* arr = cJSON_AddArrayToObject(root.get(), "screenshots");
        for (size_t i = 0; i < sc.screenshots.size() && i < 4; ++i) {
            cJSON_AddItemToArray(arr, cJSON_CreateString(sc.screenshots[i].c_str()));
        }
    }
    char* txt = cJSON_PrintUnformatted(root.get());
    if (txt) {
        WriteWholeFile(sidecarDir + "/" + titleId + ".json", txt);
        cJSON_free(txt);
    }
}

bool ParseEntryObject(const char* js,
                      const jsmntok_t* toks,
                      int tokCount,
                      int objIdx,
                      const std::string& defaultUrl,
                      const CatalogSource& source,
                      uint16_t catId,
                      uint16_t srcId,
                      StringInterner& interner,
                      const std::string& sidecarDir,
                      CatalogEntry& outEntry,
                      int& outNextIdx) {
    const jsmntok_t& obj = toks[objIdx];
    outNextIdx = SkipTokenSubtree(toks, tokCount, objIdx);
    if (obj.type != JSMN_OBJECT) {
        return false;
    }

    outEntry = CatalogEntry{};
    outEntry.categoryId = catId;
    outEntry.url = defaultUrl;
    outEntry.topPriority = source.priority;
    outEntry.sourceIds.push_back(srcId);
    outEntry.online = OnlineState::Unknown;
    outEntry.backport = false;

    std::string rawTitleId;
    std::string rawRegion = "UNK";
    TitleSidecar sidecar;
    int cur = objIdx + 1;

    for (int p = 0; p < obj.size && cur < outNextIdx; ++p) {
        const jsmntok_t& kTok = toks[cur];
        const int valIdx = cur + 1;
        if (valIdx >= outNextIdx) break;
        const jsmntok_t& vTok = toks[valIdx];
        const int nextCur = SkipTokenSubtree(toks, tokCount, valIdx);

        if (TokenEquals(js, kTok, "title_id") || TokenEquals(js, kTok, "titleId")) {
            if (vTok.type == JSMN_STRING) rawTitleId = UnescapeJsonString(js, vTok.start, vTok.end);
        } else if (TokenEquals(js, kTok, "name") || TokenEquals(js, kTok, "title")) {
            if (vTok.type == JSMN_STRING) {
                outEntry.name = UnescapeJsonString(js, vTok.start, vTok.end);
                if (outEntry.name.size() > 512) outEntry.name.resize(512);
            }
        } else if (TokenEquals(js, kTok, "version")) {
            if (vTok.type == JSMN_STRING) outEntry.version = UnescapeJsonString(js, vTok.start, vTok.end);
        } else if (TokenEquals(js, kTok, "region")) {
            if (vTok.type == JSMN_STRING) {
                std::string r = UnescapeJsonString(js, vTok.start, vTok.end);
                for (char& ch : r) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                if (!r.empty()) rawRegion = r;
            }
        } else if (TokenEquals(js, kTok, "release")) {
            if (vTok.type == JSMN_STRING) outEntry.release = UnescapeJsonString(js, vTok.start, vTok.end);
        } else if (TokenEquals(js, kTok, "size")) {
            outEntry.sizeBytes = ParseSizeToken(js, vTok);
        } else if (TokenEquals(js, kTok, "min_fw")) {
            if (vTok.type == JSMN_STRING || vTok.type == JSMN_PRIMITIVE) {
                outEntry.minFw = ParseFwValue(std::string(js + vTok.start, static_cast<size_t>(vTok.end - vTok.start)));
            }
        } else if (TokenEquals(js, kTok, "cover_url") || TokenEquals(js, kTok, "posterUrl")) {
            if (vTok.type == JSMN_STRING) outEntry.coverUrl = UnescapeJsonString(js, vTok.start, vTok.end);
        } else if (TokenEquals(js, kTok, "content_id")) {
            if (vTok.type == JSMN_STRING) outEntry.contentId = UnescapeJsonString(js, vTok.start, vTok.end);
        } else if (TokenEquals(js, kTok, "sha256") || TokenEquals(js, kTok, "pkg_sha256")) {
            if (vTok.type == JSMN_STRING) outEntry.sha256 = FoldAccentLower(UnescapeJsonString(js, vTok.start, vTok.end));
        } else if (TokenEquals(js, kTok, "backport")) {
            outEntry.backport = ParseBoolToken(js, vTok, false);
        } else if (TokenEquals(js, kTok, "online")) {
            outEntry.online = ParseOnlineToken(js, vTok);
        } else if (TokenEquals(js, kTok, "downloadSource")) {
            if (vTok.type == JSMN_STRING && outEntry.url.empty()) {
                outEntry.url = UnescapeJsonString(js, vTok.start, vTok.end);
            }
        } else if (TokenEquals(js, kTok, "description")) {
            if (vTok.type == JSMN_STRING && !sidecarDir.empty()) {
                sidecar.description = UnescapeJsonString(js, vTok.start, vTok.end);
                if (sidecar.description.size() > 4096) sidecar.description.resize(4096);
            }
        } else if (TokenEquals(js, kTok, "screenshots") && vTok.type == JSMN_ARRAY && !sidecarDir.empty()) {
            int sCur = valIdx + 1;
            for (int s = 0; s < vTok.size && sCur < nextCur && sidecar.screenshots.size() < 4; ++s) {
                if (toks[sCur].type == JSMN_STRING) {
                    sidecar.screenshots.push_back(UnescapeJsonString(js, toks[sCur].start, toks[sCur].end));
                }
                sCur = SkipTokenSubtree(toks, tokCount, sCur);
            }
        } else if (TokenEquals(js, kTok, "genres") && vTok.type == JSMN_ARRAY) {
            int gCur = valIdx + 1;
            for (int g = 0; g < vTok.size && gCur < nextCur; ++g) {
                if (toks[gCur].type == JSMN_STRING) {
                    outEntry.genreIds.push_back(interner.Intern(UnescapeJsonString(js, toks[gCur].start, toks[gCur].end)));
                }
                gCur = SkipTokenSubtree(toks, tokCount, gCur);
            }
        }
        cur = nextCur;
    }

    if (outEntry.url.empty() || outEntry.name.empty()) {
        return false;
    }
    if (!TryPackTitleId(rawTitleId.data(), rawTitleId.size(), outEntry.titleId)) {
        return false;
    }
    if (outEntry.version.empty()) {
        outEntry.version = "00.00";
    }
    outEntry.regionId = interner.Intern(rawRegion);
    outEntry.versionKey = ParseVersionKey(outEntry.version);
    outEntry.releaseKey = ParseReleaseKey(outEntry.release);
    FormatSizeTextBuf(outEntry.sizeBytes, outEntry.sizeText, sizeof(outEntry.sizeText));
    outEntry.foldedName = FoldAccentLower(outEntry.name);

    if (!sidecarDir.empty() && (!sidecar.description.empty() || !sidecar.screenshots.empty())) {
        SaveTitleSidecar(sidecarDir, outEntry.titleId.CStr(), sidecar);
        outEntry.hasSidecar = true;
    }
    return true;
}

std::string MakeMergeKey(const CatalogEntry& e, const StringInterner& interner) {
    const std::string& cat = interner.Get(e.categoryId);
    if (cat == "updates") {
        return cat + "|" + e.titleId.CStr() + "|" + std::to_string(e.versionKey);
    }
    if (cat == "dlc") {
        return cat + "|" + e.titleId.CStr() + "|" + e.foldedName;
    }
    return cat + "|" + e.titleId.CStr();
}

bool TitleIdStartsWithCaseInsensitive(const char* titleId, const std::string& qLower) {
    if (qLower.empty() || qLower.size() > 9) return false;
    for (size_t i = 0; i < qLower.size(); ++i) {
        const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(titleId[i])));
        if (c == '\0' || c != qLower[i]) return false;
    }
    return true;
}

bool TitleIdContainsCaseInsensitive(const char* titleId, const std::string& qLower) {
    char low[10]{};
    for (int i = 0; i < 9 && titleId[i]; ++i) {
        low[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(titleId[i])));
    }
    return std::string(low).find(qLower) != std::string::npos;
}

} // namespace

std::string FoldAccentLower(const std::string& input) {
    std::string out;
    out.reserve(input.size());
    for (size_t i = 0; i < input.size();) {
        const unsigned char c = static_cast<unsigned char>(input[i]);
        if (c < 0x80u) {
            out.push_back(static_cast<char>(std::tolower(c)));
            ++i;
            continue;
        }
        uint32_t cp = 0;
        size_t len = 1;
        if ((c & 0xE0u) == 0xC0u && i + 1 < input.size()) {
            cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(input[i + 1]) & 0x3Fu);
            len = 2;
        } else if ((c & 0xF0u) == 0xE0u && i + 2 < input.size()) {
            cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(input[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(input[i + 2]) & 0x3Fu);
            len = 3;
        } else if ((c & 0xF8u) == 0xF0u && i + 3 < input.size()) {
            len = 4;
        }
        i += len;

        if ((cp >= 0xC0u && cp <= 0xC5u) || (cp >= 0xE0u && cp <= 0xE5u)) out.push_back('a');
        else if (cp == 0xC7u || cp == 0xE7u) out.push_back('c');
        else if ((cp >= 0xC8u && cp <= 0xCBu) || (cp >= 0xE8u && cp <= 0xEBu)) out.push_back('e');
        else if ((cp >= 0xCCu && cp <= 0xCFu) || (cp >= 0xECu && cp <= 0xEFu)) out.push_back('i');
        else if (cp == 0xD1u || cp == 0xF1u) out.push_back('n');
        else if ((cp >= 0xD2u && cp <= 0xD6u) || cp == 0xD8u || (cp >= 0xF2u && cp <= 0xF6u) || cp == 0xF8u) out.push_back('o');
        else if ((cp >= 0xD9u && cp <= 0xDCu) || (cp >= 0xF9u && cp <= 0xFCu)) out.push_back('u');
        else if (cp == 0xDDu || cp == 0xFDu || cp == 0xFFu) out.push_back('y');
        else if (cp == 0xDFu) { out.push_back('s'); out.push_back('s'); }
    }
    return out;
}

const char* OnlineBadgeText(OnlineState s) {
    switch (s) {
        case OnlineState::Offline: return "OFFLINE";
        case OnlineState::Risky: return "ONLINE RISKY";
        case OnlineState::Unknown: return "ONLINE ?";
    }
    return "ONLINE ?";
}

bool LoadTitleSidecar(const std::string& sidecarDir, const std::string& titleId, TitleSidecar& out) {
    out = TitleSidecar{};
    if (sidecarDir.empty() || titleId.empty()) return false;
    std::string raw;
    if (!ReadWholeFile(sidecarDir + "/" + titleId + ".json", raw)) return false;
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_ParseWithLength(raw.c_str(), raw.size()), cJSON_Delete);
    if (!root || !cJSON_IsObject(root.get())) return false;
    if (const cJSON* d = cJSON_GetObjectItemCaseSensitive(root.get(), "description"); cJSON_IsString(d) && d->valuestring) {
        out.description = d->valuestring;
    }
    if (const cJSON* arr = cJSON_GetObjectItemCaseSensitive(root.get(), "screenshots"); cJSON_IsArray(arr)) {
        for (const cJSON* it = arr->child; it && out.screenshots.size() < 4; it = it->next) {
            if (cJSON_IsString(it) && it->valuestring) {
                out.screenshots.emplace_back(it->valuestring);
            }
        }
    }
    return true;
}

ParseResult ParseSourceJson(const std::string& jsonText,
                            const CatalogSource& source,
                            StringInterner& interner,
                            size_t arenaCeiling,
                            const std::string& sidecarDir) {
    ParseResult res;
    if (jsonText.empty()) {
        res.error = "Empty JSON document";
        return res;
    }

    if (!sidecarDir.empty()) {
        EnsureDirectoryTree(sidecarDir);
    }

    const char* js = jsonText.data();
    size_t len = jsonText.size();
    if (len >= 3 && static_cast<unsigned char>(js[0]) == 0xEF &&
        static_cast<unsigned char>(js[1]) == 0xBB && static_cast<unsigned char>(js[2]) == 0xBF) {
        js += 3;
        len -= 3;
    }
    if (len == 0) {
        res.error = "Empty JSON after BOM";
        return res;
    }

    jsmn_parser counter;
    jsmn_init(&counter);
    const int neededTokens = jsmn_parse(&counter, js, len, nullptr, 0);
    if (neededTokens == JSMN_ERROR_INVAL) {
        res.error = "Malformed JSON syntax";
        return res;
    }
    if (neededTokens == JSMN_ERROR_PART) {
        res.error = "Truncated JSON document";
        return res;
    }
    if (neededTokens <= 0) {
        res.error = "No JSON tokens";
        return res;
    }

    const size_t bytesNeeded = static_cast<size_t>(neededTokens) * sizeof(jsmntok_t);
    if (bytesNeeded > arenaCeiling) {
        res.error = "Parse exceeded 64 MB ceiling";
        return res;
    }

    BumpArena arena(bytesNeeded, arenaCeiling);
    if (!arena.Valid()) {
        res.error = "Arena allocation failed";
        return res;
    }
    auto* toks = static_cast<jsmntok_t*>(arena.Alloc(bytesNeeded, alignof(jsmntok_t)));
    if (!toks) {
        res.error = "Arena out of space";
        return res;
    }

    jsmn_parser parser;
    jsmn_init(&parser);
    const int tokCount = jsmn_parse(&parser, js, len, toks, static_cast<unsigned int>(neededTokens));
    if (tokCount <= 0 || toks[0].type != JSMN_OBJECT) {
        res.error = "Root JSON value is not an object";
        return res;
    }

    const uint16_t catId = interner.Intern(source.category);
    const uint16_t srcId = interner.Intern(source.id);

    int cur = 1;
    bool foundContainer = false;
    for (int k = 0; k < toks[0].size && cur < tokCount; ++k) {
        const jsmntok_t& keyTok = toks[cur];
        const int valIdx = cur + 1;
        if (valIdx >= tokCount) break;
        const jsmntok_t& valTok = toks[valIdx];
        const int nextCur = SkipTokenSubtree(toks, tokCount, valIdx);

        if (TokenEquals(js, keyTok, "DATA") && valTok.type == JSMN_OBJECT) {
            foundContainer = true;
            res.entries.reserve(static_cast<size_t>(valTok.size));
            int eCur = valIdx + 1;
            for (int e = 0; e < valTok.size && eCur < nextCur; ++e) {
                const jsmntok_t& urlTok = toks[eCur];
                const int objIdx = eCur + 1;
                if (objIdx >= nextCur) break;
                std::string pkgUrl = (urlTok.type == JSMN_STRING) ? UnescapeJsonString(js, urlTok.start, urlTok.end) : "";
                CatalogEntry entry;
                int afterObj = objIdx;
                if (ParseEntryObject(js, toks, tokCount, objIdx, pkgUrl, source, catId, srcId, interner, sidecarDir, entry, afterObj)) {
                    res.entries.push_back(std::move(entry));
                } else {
                    ++res.skippedCount;
                }
                eCur = afterObj;
            }
            break;
        }

        if (TokenEquals(js, keyTok, "packages") && valTok.type == JSMN_ARRAY) {
            foundContainer = true;
            res.entries.reserve(static_cast<size_t>(valTok.size));
            int eCur = valIdx + 1;
            for (int e = 0; e < valTok.size && eCur < nextCur; ++e) {
                CatalogEntry entry;
                int afterObj = eCur;
                if (ParseEntryObject(js, toks, tokCount, eCur, "", source, catId, srcId, interner, sidecarDir, entry, afterObj)) {
                    res.entries.push_back(std::move(entry));
                } else {
                    ++res.skippedCount;
                }
                eCur = afterObj;
            }
            break;
        }

        cur = nextCur;
    }

    if (!foundContainer) {
        res.error = "Missing DATA object";
        return res;
    }

    res.ok = true;
    res.parsedCount = res.entries.size();
    return res;
}

std::shared_ptr<CatalogSnapshot> MergeAndIndexCatalog(std::vector<std::vector<CatalogEntry>>& perSourceEntries,
                                                      const std::vector<CatalogSource>& sources,
                                                      StringInterner& interner,
                                                      double consoleFw,
                                                      const std::vector<std::string>& favorites,
                                                      uint64_t versionSeq) {
    (void)consoleFw;
    auto snap = std::make_shared<CatalogSnapshot>();
    snap->interner = interner;
    snap->sources = sources;
    snap->versionSeq = versionSeq;

    std::unordered_map<std::string, size_t> mergedIndex;
    for (auto& list : perSourceEntries) {
        for (auto& e : list) {
            const std::string key = MakeMergeKey(e, snap->interner);
            auto found = mergedIndex.find(key);
            if (found == mergedIndex.end()) {
                const size_t newIdx = snap->entries.size();
                mergedIndex.emplace(key, newIdx);
                snap->entries.push_back(std::move(e));
            } else {
                CatalogEntry& cur = snap->entries[found->second];
                const uint16_t incomingSrc = e.sourceIds.empty() ? 0 : e.sourceIds[0];
                if (incomingSrc != 0 &&
                    std::find(cur.sourceIds.begin(), cur.sourceIds.end(), incomingSrc) == cur.sourceIds.end()) {
                    cur.sourceIds.push_back(incomingSrc);
                }
                const bool preferNew =
                    (e.sizeBytes > cur.sizeBytes) ||
                    (e.sizeBytes == cur.sizeBytes && e.versionKey > cur.versionKey) ||
                    (e.sizeBytes == cur.sizeBytes && e.versionKey == cur.versionKey && e.topPriority > cur.topPriority);
                if (preferNew) {
                    auto keptSources = std::move(cur.sourceIds);
                    cur = std::move(e);
                    cur.sourceIds = std::move(keptSources);
                }
            }
        }
    }

    for (size_t i = 0; i < snap->entries.size(); ++i) {
        CatalogEntry& e = snap->entries[i];
        e.installed = IsTitleInstalledOnDisk(e.titleId.CStr());
        e.favorite = std::find(favorites.begin(), favorites.end(), e.titleId.CStr()) != favorites.end();
        snap->byTitleId[e.titleId.CStr()].push_back(i);
        snap->byCategory[snap->interner.Get(e.categoryId)].push_back(i);
    }
    return snap;
}

QueryResult QueryCatalog(const CatalogSnapshot& snap,
                         const std::string& category,
                         const TabFilterConfig& filter,
                         const std::string& searchQuery,
                         double consoleFw) {
    QueryResult out;
    auto catIt = snap.byCategory.find(category);
    if (catIt == snap.byCategory.end()) {
        return out;
    }

    const std::string qFolded = FoldAccentLower(searchQuery);
    struct RankedIdx {
        size_t idx;
        int rank;
    };
    std::vector<RankedIdx> matches;
    matches.reserve(catIt->second.size());

    for (size_t idx : catIt->second) {
        const CatalogEntry& e = snap.entries[idx];

        if (!filter.showBlockedFw && consoleFw > 0.0 && e.minFw > consoleFw + 0.001 && !e.backport) {
            continue;
        }
        if (filter.backportOnly && !e.backport) {
            continue;
        }
        if (filter.hideInstalled && e.installed) {
            continue;
        }
        if (filter.region != "ALL" && snap.interner.Get(e.regionId) != filter.region) {
            continue;
        }
        if (filter.onlineMode == OnlineFilterMode::OfflineOnly && e.online != OnlineState::Offline) {
            continue;
        }
        if (filter.onlineMode == OnlineFilterMode::OnlineRisky && e.online != OnlineState::Risky) {
            continue;
        }
        if (filter.onlineMode == OnlineFilterMode::UnknownOnly && e.online != OnlineState::Unknown) {
            continue;
        }
        constexpr uint64_t k5GB = 5ull * 1024ull * 1024ull * 1024ull;
        constexpr uint64_t k25GB = 25ull * 1024ull * 1024ull * 1024ull;
        if (filter.sizeMode == SizeFilterMode::Under5GB && e.sizeBytes >= k5GB) continue;
        if (filter.sizeMode == SizeFilterMode::From5To25GB && (e.sizeBytes < k5GB || e.sizeBytes > k25GB)) continue;
        if (filter.sizeMode == SizeFilterMode::Over25GB && e.sizeBytes <= k25GB) continue;

        int rank = 0;
        if (!qFolded.empty()) {
            const bool namePrefix = e.foldedName.compare(0, qFolded.size(), qFolded) == 0;
            const bool idPrefix = TitleIdStartsWithCaseInsensitive(e.titleId.CStr(), qFolded);
            if (namePrefix || idPrefix) {
                rank = 0;
            } else if (e.foldedName.find(qFolded) != std::string::npos ||
                       TitleIdContainsCaseInsensitive(e.titleId.CStr(), qFolded)) {
                rank = 1;
            } else {
                continue;
            }
        }
        matches.push_back({idx, rank});
    }

    std::sort(matches.begin(), matches.end(), [&](const RankedIdx& a, const RankedIdx& b) {
        if (!qFolded.empty() && a.rank != b.rank) {
            return a.rank < b.rank;
        }
        const CatalogEntry& ea = snap.entries[a.idx];
        const CatalogEntry& eb = snap.entries[b.idx];
        int cmp = 0;
        switch (filter.sortField) {
            case SortField::Name:
                cmp = ea.foldedName.compare(eb.foldedName);
                break;
            case SortField::Release:
                cmp = (ea.releaseKey < eb.releaseKey) ? -1 : (ea.releaseKey > eb.releaseKey ? 1 : 0);
                break;
            case SortField::Size:
                cmp = (ea.sizeBytes < eb.sizeBytes) ? -1 : (ea.sizeBytes > eb.sizeBytes ? 1 : 0);
                break;
            case SortField::Version:
                cmp = (ea.versionKey < eb.versionKey) ? -1 : (ea.versionKey > eb.versionKey ? 1 : 0);
                break;
        }
        if (cmp == 0) {
            cmp = ea.foldedName.compare(eb.foldedName);
        }
        return filter.sortAscending ? (cmp < 0) : (cmp > 0);
    });

    out.totalMatches = matches.size();
    const size_t cap = std::min(matches.size(), QueryResult::kRenderCap);
    out.indices.reserve(cap);
    for (size_t i = 0; i < cap; ++i) {
        out.indices.push_back(matches[i].idx);
    }
    return out;
}

std::vector<size_t> GetLinkedIndicesByCategory(const CatalogSnapshot& snap,
                                               const std::string& titleId,
                                               const std::string& category) {
    std::vector<size_t> out;
    auto it = snap.byTitleId.find(titleId);
    if (it == snap.byTitleId.end()) {
        return out;
    }
    for (size_t idx : it->second) {
        if (snap.interner.Get(snap.entries[idx].categoryId) == category) {
            out.push_back(idx);
        }
    }
    return out;
}

CatalogEngine::~CatalogEngine() {
    cancel_.store(true);
    if (worker_.joinable()) {
        worker_.join();
    }
}

std::shared_ptr<const CatalogSnapshot> CatalogEngine::Snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshot_;
}

void CatalogEngine::SetSnapshot(std::shared_ptr<const CatalogSnapshot> snap) {
    std::lock_guard<std::mutex> lock(mutex_);
    snapshot_ = std::move(snap);
}

void CatalogEngine::StartRefresh(const std::vector<CatalogSource>& sources,
                                 const std::string& cacheDir,
                                 const std::string& caFile,
                                 double consoleFw,
                                 const std::vector<std::string>& favorites) {
    if (loading_.load()) {
        return;
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    loading_.store(true);
    cancel_.store(false);

    worker_ = std::thread([this, srcList = sources, cacheDir, caFile, consoleFw, favorites]() mutable {
        StringInterner interner;
        std::vector<std::vector<CatalogEntry>> perSource(srcList.size());
        bool anyStale = false;
        int enabledCatalogSources = 0;
        int failedCatalogSources = 0;
        std::string firstError;
        const std::string sidecarDir = cacheDir + "/meta";

        for (size_t i = 0; i < srcList.size(); ++i) {
            if (cancel_.load()) {
                break;
            }
            CatalogSource& src = srcList[i];
            if (!src.enabled || src.category == "cheats" || src.category == "patches") {
                continue;
            }
            ++enabledCatalogSources;
            const HttpFetchResult fetched = FetchSourceWithCache(src, cacheDir, caFile);
            src.diag.httpStatus = fetched.httpStatus;
            src.diag.bytes = fetched.body.size();
            src.diag.fromCache = fetched.fromCache;
            src.diag.staleCache = fetched.staleCache;
            src.diag.lastFetchEpoch = static_cast<uint64_t>(std::time(nullptr));

            if (fetched.staleCache) {
                anyStale = true;
            }
            if (!fetched.ok) {
                ++failedCatalogSources;
                src.diag.lastError = fetched.error;
                if (firstError.empty()) firstError = src.id + ": " + fetched.error;
                LogMessage(LogLevel::Warn, "Source %s failed: %s", src.id.c_str(), fetched.error.c_str());
                continue;
            }

            ParseResult pr = ParseSourceJson(fetched.body, src, interner, BumpArena::kDefaultCeiling, sidecarDir);
            src.diag.entryCount = pr.parsedCount;
            src.diag.skippedCount = pr.skippedCount;
            if (!pr.ok) {
                ++failedCatalogSources;
                src.diag.lastError = pr.error;
                if (firstError.empty()) firstError = src.id + ": " + pr.error;
                LogMessage(LogLevel::Warn, "Parse %s failed: %s", src.id.c_str(), pr.error.c_str());
                continue;
            }
            src.diag.lastError.clear();
            perSource[i] = std::move(pr.entries);
        }

        auto snap = MergeAndIndexCatalog(perSource, srcList, interner, consoleFw, favorites, seq_.fetch_add(1) + 1);
        snap->anyStaleCache = anyStale;
        snap->allFailed = (enabledCatalogSources > 0 && failedCatalogSources == enabledCatalogSources && snap->entries.empty());
        if (anyStale) {
            snap->errorBanner = "OFFLINE CACHE: serving cached catalogs";
        } else if (snap->allFailed) {
            snap->errorBanner = firstError.empty() ? "All catalog sources failed" : firstError;
        }
        SetSnapshot(snap);
        loading_.store(false);
    });
}

} // namespace smkd
