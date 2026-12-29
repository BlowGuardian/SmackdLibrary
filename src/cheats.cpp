// src/cheats.cpp
// C++17 / GoldHEN Cheat Repository (json.txt / shn.txt / mc4.txt) parser, name reader, and /data/GoldHEN/cheats/ installer / PS4 + Host / SmackdLibrary target
#include "cheats.hpp"
#include "arena.hpp"
#include "catalog.hpp"
#include "http.hpp"
#include "log.hpp"
#include "system.hpp"
#include "updates_eval.hpp"
#include "cJSON.h"

#include <algorithm>
#include <cstdio>
#include <memory>

namespace smkd {
namespace {

std::string DeriveRepoBaseUrl(const std::string& indexUrl) {
    if (indexUrl.empty()) {
        return "https://raw.githubusercontent.com/GoldHEN/GoldHEN_Cheat_Repository/main/";
    }
    const size_t slash = indexUrl.rfind('/');
    return (slash != std::string::npos) ? indexUrl.substr(0, slash + 1)
                                        : "https://raw.githubusercontent.com/GoldHEN/GoldHEN_Cheat_Repository/main/";
}

const char* FormatDirName(CheatFormat fmt) {
    switch (fmt) {
        case CheatFormat::Json: return "json";
        case CheatFormat::Shn:  return "shn";
        case CheatFormat::Mc4:  return "mc4";
    }
    return "json";
}

} // namespace

const char* CheatFormatLabel(CheatFormat fmt) {
    switch (fmt) {
        case CheatFormat::Json: return "JSON";
        case CheatFormat::Shn:  return "SHN";
        case CheatFormat::Mc4:  return "MC4";
    }
    return "JSON";
}

std::string CheatInstallPath(const CheatEntry& entry, const std::string& goldhenRoot) {
    return goldhenRoot + "/cheats/" + FormatDirName(entry.format) + "/" + entry.fileName;
}

std::vector<CheatEntry> ParseCheatIndexText(const std::string& text,
                                            CheatFormat fmt,
                                            const std::string& rawBaseUrl) {
    std::vector<CheatEntry> out;
    const std::string subDir = FormatDirName(fmt);
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        const size_t eq = line.find('=');
        if (eq == std::string::npos || eq == 0) continue;

        const std::string fname = line.substr(0, eq);
        const std::string gname = line.substr(eq + 1);
        PackedTitleId tid;
        if (!TryPackTitleId(fname.data(), fname.size(), tid)) continue;

        CheatEntry e;
        e.titleId = tid.CStr();
        e.gameName = gname.empty() ? e.titleId : gname;
        e.fileName = fname;
        e.format = fmt;
        e.rawUrl = rawBaseUrl + subDir + "/" + fname;

        const size_t us = fname.find('_');
        const size_t dot = fname.rfind('.');
        if (us != std::string::npos && dot != std::string::npos && dot > us + 1) {
            e.version = fname.substr(us + 1, dot - us - 1);
        } else {
            e.version = "01.00";
        }
        out.push_back(std::move(e));
    }
    return out;
}

std::vector<std::string> ParseCheatModNames(const std::string& payload, CheatFormat fmt) {
    std::vector<std::string> names;
    if (fmt == CheatFormat::Json) {
        std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(
            cJSON_ParseWithLength(payload.c_str(), payload.size()), cJSON_Delete);
        if (root && cJSON_IsObject(root.get())) {
            const cJSON* mods = cJSON_GetObjectItemCaseSensitive(root.get(), "mods");
            if (cJSON_IsArray(mods)) {
                for (const cJSON* m = mods->child; m; m = m->next) {
                    const cJSON* n = cJSON_GetObjectItemCaseSensitive(m, "name");
                    if (cJSON_IsString(n) && n->valuestring && n->valuestring[0]) {
                        names.emplace_back(n->valuestring);
                    }
                }
            }
        }
        return names;
    }

    // SHN / MC4 XML <Cheat ... Text="...">
    size_t pos = 0;
    while ((pos = payload.find("<Cheat", pos)) != std::string::npos) {
        const size_t end = payload.find('>', pos);
        if (end == std::string::npos) break;
        const std::string tag = payload.substr(pos, end - pos + 1);
        const size_t tPos = tag.find("Text=\"");
        if (tPos != std::string::npos) {
            const size_t vStart = tPos + 6;
            const size_t vEnd = tag.find('"', vStart);
            if (vEnd != std::string::npos && vEnd > vStart) {
                names.push_back(tag.substr(vStart, vEnd - vStart));
            }
        }
        pos = end + 1;
    }
    return names;
}

bool InstallCheatFile(const CheatEntry& entry, const std::string& payload, const std::string& goldhenRoot) {
    if (entry.fileName.empty() || payload.empty()) return false;
    const std::string path = CheatInstallPath(entry, goldhenRoot);
    const size_t sl = path.rfind('/');
    if (sl != std::string::npos) {
        EnsureDirectoryTree(path.substr(0, sl));
    }
    return WriteWholeFile(path, payload);
}

bool DeleteCheatFile(const CheatEntry& entry, const std::string& goldhenRoot) {
    const std::string path = CheatInstallPath(entry, goldhenRoot);
    return std::remove(path.c_str()) == 0;
}

CheatsManager::~CheatsManager() {
    if (worker_.joinable()) worker_.join();
}

void CheatsManager::StartRefresh(const std::string& cheatsIndexUrl,
                                 const std::string& cacheDir,
                                 const std::string& caFile,
                                 const std::string& goldhenRoot) {
    if (loading_.load()) return;
    if (worker_.joinable()) worker_.join();
    loading_.store(true);

    worker_ = std::thread([this, cheatsIndexUrl, cacheDir, caFile, goldhenRoot]() {
        const std::string base = DeriveRepoBaseUrl(cheatsIndexUrl);
        struct IdxSpec {
            const char* id;
            std::string url;
            CheatFormat fmt;
        };
        const IdxSpec specs[3] = {
            {"cheats-json", cheatsIndexUrl.empty() ? (base + "json.txt") : cheatsIndexUrl, CheatFormat::Json},
            {"cheats-shn",  base + "shn.txt",  CheatFormat::Shn},
            {"cheats-mc4",  base + "mc4.txt",  CheatFormat::Mc4}
        };

        std::vector<CheatEntry> all;
        for (const auto& sp : specs) {
            CatalogSource src{sp.id, sp.url, "cheats", true, 80, true, {}};
            const HttpFetchResult fetched = FetchSourceWithCache(src, cacheDir + "/cheats", caFile);
            if (!fetched.ok) continue;
            auto part = ParseCheatIndexText(fetched.body, sp.fmt, base);
            all.insert(all.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
        }

        for (auto& e : all) {
            e.isGameInstalled = IsTitleInstalledOnDisk(e.titleId);
            e.isCheatInstalled = FileExists(CheatInstallPath(e, goldhenRoot));
        }

        std::sort(all.begin(), all.end(), [](const CheatEntry& a, const CheatEntry& b) {
            if (a.isGameInstalled != b.isGameInstalled) return a.isGameInstalled > b.isGameInstalled;
            if (a.gameName != b.gameName) return a.gameName < b.gameName;
            return static_cast<int>(a.format) < static_cast<int>(b.format);
        });

        {
            std::lock_guard<std::mutex> lock(mutex_);
            entries_ = std::move(all);
        }
        LogMessage(LogLevel::Info, "Cheats index loaded: %zu entries", entries_.size());
        loading_.store(false);
    });
}

std::vector<CheatEntry> CheatsManager::Snapshot(const std::string& query, bool installedOnly) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string q = FoldAccentLower(query);
    std::vector<CheatEntry> out;
    out.reserve(std::min<size_t>(entries_.size(), 300));
    for (const auto& e : entries_) {
        if (installedOnly && !e.isGameInstalled) continue;
        if (!q.empty()) {
            if (FoldAccentLower(e.gameName).find(q) == std::string::npos &&
                FoldAccentLower(e.titleId).find(q) == std::string::npos) {
                continue;
            }
        }
        out.push_back(e);
        if (out.size() >= 300) break;
    }
    return out;
}

bool CheatsManager::LoadModNames(const CheatEntry& entry, const std::string& cacheDir, const std::string& caFile,
                                 std::vector<std::string>& outNames) {
    outNames.clear();
    CatalogSource src{"cheat-" + entry.fileName, entry.rawUrl, "cheats", true, 50, false, {}};
    const HttpFetchResult res = FetchSourceWithCache(src, cacheDir + "/cheats", caFile);
    if (!res.ok) return false;
    outNames = ParseCheatModNames(res.body, entry.format);
    return true;
}

bool CheatsManager::Install(const CheatEntry& entry, const std::string& cacheDir, const std::string& caFile,
                            const std::string& goldhenRoot, std::string& outErr) {
    CatalogSource src{"cheat-" + entry.fileName, entry.rawUrl, "cheats", true, 50, false, {}};
    const HttpFetchResult res = FetchSourceWithCache(src, cacheDir + "/cheats", caFile);
    if (!res.ok) {
        outErr = res.error.empty() ? "Cheat download failed" : res.error;
        return false;
    }
    if (!InstallCheatFile(entry, res.body, goldhenRoot)) {
        outErr = "Failed writing cheat file to " + goldhenRoot + "/cheats/";
        return false;
    }
    const auto modNames = ParseCheatModNames(res.body, entry.format);
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& e : entries_) {
        if (e.fileName == entry.fileName && e.format == entry.format) {
            e.isCheatInstalled = true;
            e.cheatNames = modNames;
            break;
        }
    }
    return true;
}

bool CheatsManager::Delete(const CheatEntry& entry, const std::string& goldhenRoot) {
    const bool ok = DeleteCheatFile(entry, goldhenRoot);
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& e : entries_) {
        if (e.fileName == entry.fileName && e.format == entry.format) {
            e.isCheatInstalled = false;
            break;
        }
    }
    return ok;
}

} // namespace smkd
