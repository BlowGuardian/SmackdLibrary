// src/mods.cpp
// C++17 / GoldHEN Game Patch (illusionyy/PS-Game-Patch) index parser, XML inspector, and /data/GoldHEN installer / PS4 + Host / SmackdLibrary target
#include "mods.hpp"
#include "arena.hpp"
#include "catalog.hpp"
#include "http.hpp"
#include "log.hpp"
#include "system.hpp"
#include "cJSON.h"

#include <algorithm>
#include <cstdio>
#include <memory>

namespace smkd {
namespace {

std::string PrettyTitleFromXmlFilename(const std::string& fname) {
    std::string s = fname;
    const size_t dot = s.rfind('.');
    if (dot != std::string::npos) {
        s.resize(dot);
    }
    const size_t orb = s.rfind("-Orbis");
    if (orb != std::string::npos) {
        s.resize(orb);
    }
    for (char& ch : s) {
        if (ch == '-' || ch == '_') ch = ' ';
    }
    return s;
}

std::string ExtractAttr(const std::string& tag, const char* attr) {
    const std::string key = std::string(attr) + "=\"";
    const size_t pos = tag.find(key);
    if (pos == std::string::npos) return {};
    const size_t start = pos + key.size();
    const size_t end = tag.find('"', start);
    if (end == std::string::npos) return {};
    return tag.substr(start, end - start);
}

std::string DeriveGitHubTreeApiUrl(const std::string& patchesUrl) {
    if (patchesUrl.find("api.github.com") != std::string::npos) {
        return patchesUrl;
    }
    return "https://api.github.com/repos/illusionyy/PS-Game-Patch/git/trees/main?recursive=1";
}

std::string NormalizeRawBase(const std::string& patchesUrl) {
    if (patchesUrl.empty()) {
        return "https://raw.githubusercontent.com/illusionyy/PS-Game-Patch/main/patches/xml/";
    }
    std::string b = patchesUrl;
    if (b.back() != '/') b.push_back('/');
    if (b.find("/patches/") != std::string::npos && b.find("/patches/xml/") == std::string::npos) {
        b += "xml/";
    }
    return b;
}

} // namespace

std::vector<ModPatchEntry> ParseModsTreeJson(const std::string& treeJson, const std::string& patchesRawBaseUrl) {
    std::vector<ModPatchEntry> out;
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(
        cJSON_ParseWithLength(treeJson.c_str(), treeJson.size()), cJSON_Delete);
    if (!root || !cJSON_IsObject(root.get())) {
        return out;
    }
    const cJSON* tree = cJSON_GetObjectItemCaseSensitive(root.get(), "tree");
    if (!cJSON_IsArray(tree)) {
        return out;
    }

    const std::string base = NormalizeRawBase(patchesRawBaseUrl);
    for (const cJSON* node = tree->child; node; node = node->next) {
        const cJSON* pItem = cJSON_GetObjectItemCaseSensitive(node, "path");
        if (!cJSON_IsString(pItem) || !pItem->valuestring) continue;
        const std::string path = pItem->valuestring;
        if (path.rfind("patches/xml/", 0) != 0) continue;
        if (path.size() < 5 || path.compare(path.size() - 4, 4, ".xml") != 0) continue;

        const std::string fname = path.substr(12); // after "patches/xml/"
        ModPatchEntry e;
        e.xmlFileName = fname;
        e.rawUrl = base + fname;
        e.title = PrettyTitleFromXmlFilename(fname);
        PackedTitleId tid;
        if (TryPackTitleId(fname.data(), fname.size(), tid)) {
            e.titleId = tid.CStr();
            e.allTitleIds.push_back(e.titleId);
        }
        e.patchSummary = "Select to inspect / install XML patch";
        out.push_back(std::move(e));
    }

    std::sort(out.begin(), out.end(), [](const ModPatchEntry& a, const ModPatchEntry& b) {
        return a.title < b.title;
    });
    return out;
}

bool ParsePatchXmlMetadata(const std::string& xmlText,
                           ModPatchEntry& ioEntry,
                           std::vector<std::string>& outTitleIds,
                           std::vector<std::string>& outPatchNames) {
    outTitleIds.clear();
    outPatchNames.clear();
    if (xmlText.find("<Patch") == std::string::npos) {
        return false;
    }

    size_t pos = 0;
    while ((pos = xmlText.find("<ID>", pos)) != std::string::npos) {
        pos += 4;
        const size_t end = xmlText.find("</ID>", pos);
        if (end == std::string::npos) break;
        const std::string raw = xmlText.substr(pos, end - pos);
        PackedTitleId tid;
        if (TryPackTitleId(raw.data(), raw.size(), tid)) {
            if (std::find(outTitleIds.begin(), outTitleIds.end(), tid.CStr()) == outTitleIds.end()) {
                outTitleIds.emplace_back(tid.CStr());
            }
        }
        pos = end + 5;
    }

    pos = 0;
    while ((pos = xmlText.find("<Metadata", pos)) != std::string::npos) {
        const size_t end = xmlText.find('>', pos);
        if (end == std::string::npos) break;
        const std::string tag = xmlText.substr(pos, end - pos + 1);
        const std::string t = ExtractAttr(tag, "Title");
        const std::string n = ExtractAttr(tag, "Name");
        const std::string a = ExtractAttr(tag, "Author");
        const std::string av = ExtractAttr(tag, "AppVer");
        const std::string pv = ExtractAttr(tag, "PatchVer");
        if (!t.empty() && ioEntry.title.empty()) ioEntry.title = t;
        if (!a.empty() && ioEntry.author.empty()) ioEntry.author = a;
        if (!av.empty() && ioEntry.appVer.empty()) ioEntry.appVer = av;
        if (!pv.empty() && ioEntry.patchVer.empty()) ioEntry.patchVer = pv;
        if (!n.empty()) outPatchNames.push_back(n);
        pos = end + 1;
    }

    if (!outTitleIds.empty()) {
        ioEntry.titleId = outTitleIds[0];
        ioEntry.allTitleIds = outTitleIds;
    }
    ioEntry.patchNames = outPatchNames;
    if (!outPatchNames.empty()) {
        ioEntry.patchSummary.clear();
        for (size_t i = 0; i < outPatchNames.size() && i < 4; ++i) {
            if (i > 0) ioEntry.patchSummary += " | ";
            ioEntry.patchSummary += outPatchNames[i];
        }
        if (outPatchNames.size() > 4) {
            ioEntry.patchSummary += " (+" + std::to_string(outPatchNames.size() - 4) + ")";
        }
    }
    ioEntry.detailsLoaded = true;
    return !outTitleIds.empty() || !outPatchNames.empty();
}

bool InstallModXml(const std::string& xmlText,
                   const std::vector<std::string>& titleIds,
                   const std::string& goldhenRoot) {
    if (xmlText.empty() || titleIds.empty()) {
        return false;
    }
    const std::string jsonDir = goldhenRoot + "/patches/json";
    const std::string xmlDir = goldhenRoot + "/patches/xml";
    EnsureDirectoryTree(jsonDir);
    EnsureDirectoryTree(xmlDir);

    bool ok = true;
    for (const auto& tid : titleIds) {
        if (tid.empty()) continue;
        ok &= WriteWholeFile(jsonDir + "/" + tid + ".xml", xmlText);
        ok &= WriteWholeFile(xmlDir + "/" + tid + ".xml", xmlText);
    }
    return ok;
}

bool UninstallModXml(const std::vector<std::string>& titleIds,
                     const std::string& goldhenRoot) {
    bool removedAny = false;
    for (const auto& tid : titleIds) {
        if (tid.empty()) continue;
        const std::string p1 = goldhenRoot + "/patches/json/" + tid + ".xml";
        const std::string p2 = goldhenRoot + "/patches/xml/" + tid + ".xml";
        if (std::remove(p1.c_str()) == 0) removedAny = true;
        if (std::remove(p2.c_str()) == 0) removedAny = true;
    }
    return removedAny;
}

bool IsModInstalledOnDisk(const std::string& titleId, const std::string& goldhenRoot) {
    if (titleId.empty()) return false;
    return FileExists(goldhenRoot + "/patches/json/" + titleId + ".xml") ||
           FileExists(goldhenRoot + "/patches/xml/" + titleId + ".xml");
}

ModsManager::~ModsManager() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

void ModsManager::StartRefresh(const std::string& patchesSourceUrl,
                               const std::string& cacheDir,
                               const std::string& caFile,
                               const std::string& goldhenRoot) {
    if (loading_.load()) return;
    if (worker_.joinable()) worker_.join();
    loading_.store(true);

    worker_ = std::thread([this, patchesSourceUrl, cacheDir, caFile, goldhenRoot]() {
        CatalogSource src{"illusion-tree", DeriveGitHubTreeApiUrl(patchesSourceUrl), "patches", true, 80, true, {}};
        const HttpFetchResult res = FetchSourceWithCache(src, cacheDir + "/mods", caFile);
        if (res.ok) {
            auto parsed = ParseModsTreeJson(res.body, patchesSourceUrl);
            for (auto& e : parsed) {
                e.installed = IsModInstalledOnDisk(e.titleId, goldhenRoot);
            }
            std::lock_guard<std::mutex> lock(mutex_);
            entries_ = std::move(parsed);
            LogMessage(LogLevel::Info, "Mods index loaded: %zu XML patches", entries_.size());
        } else {
            LogMessage(LogLevel::Warn, "Mods index fetch failed: %s", res.error.c_str());
        }
        loading_.store(false);
    });
}

std::vector<ModPatchEntry> ModsManager::Snapshot(const std::string& query) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (query.empty()) {
        return entries_;
    }
    const std::string q = FoldAccentLower(query);
    std::vector<ModPatchEntry> filtered;
    for (const auto& e : entries_) {
        if (FoldAccentLower(e.title).find(q) != std::string::npos ||
            FoldAccentLower(e.titleId).find(q) != std::string::npos ||
            FoldAccentLower(e.xmlFileName).find(q) != std::string::npos) {
            filtered.push_back(e);
        }
    }
    return filtered;
}

bool ModsManager::EnsureDetailLoaded(size_t index, const std::string& cacheDir, const std::string& caFile, ModPatchEntry& out) {
    ModPatchEntry target;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (index >= entries_.size()) return false;
        target = entries_[index];
    }
    if (target.detailsLoaded) {
        out = target;
        return true;
    }

    CatalogSource xmlSrc{"mod-" + target.xmlFileName, target.rawUrl, "patches", true, 50, false, {}};
    const HttpFetchResult fetched = FetchSourceWithCache(xmlSrc, cacheDir + "/mods", caFile);
    if (!fetched.ok) return false;

    std::vector<std::string> tids, names;
    if (!ParsePatchXmlMetadata(fetched.body, target, tids, names)) return false;

    std::lock_guard<std::mutex> lock(mutex_);
    if (index < entries_.size() && entries_[index].xmlFileName == target.xmlFileName) {
        entries_[index] = target;
        out = target;
    }
    return true;
}

bool ModsManager::InstallByFile(const ModPatchEntry& entry, const std::string& cacheDir, const std::string& caFile,
                                const std::string& goldhenRoot, std::string& outErr) {
    CatalogSource xmlSrc{"mod-" + entry.xmlFileName, entry.rawUrl, "patches", true, 50, false, {}};
    const HttpFetchResult fetched = FetchSourceWithCache(xmlSrc, cacheDir + "/mods", caFile);
    if (!fetched.ok) {
        outErr = fetched.error.empty() ? "Patch XML download failed" : fetched.error;
        return false;
    }

    ModPatchEntry meta = entry;
    std::vector<std::string> tids, names;
    ParsePatchXmlMetadata(fetched.body, meta, tids, names);
    if (tids.empty() && !meta.titleId.empty()) {
        tids.push_back(meta.titleId);
    }
    if (tids.empty()) {
        outErr = "No CUSA TitleID found inside patch XML";
        return false;
    }
    if (!InstallModXml(fetched.body, tids, goldhenRoot)) {
        outErr = "Failed to write XML to /data/GoldHEN/patches/";
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& e : entries_) {
        if (e.xmlFileName == entry.xmlFileName) {
            e = meta;
            e.installed = true;
            break;
        }
    }
    return true;
}

bool ModsManager::UninstallEntry(const ModPatchEntry& entry, const std::string& goldhenRoot) {
    std::vector<std::string> tids = entry.allTitleIds;
    if (tids.empty() && !entry.titleId.empty()) {
        tids.push_back(entry.titleId);
    }
    const bool ok = UninstallModXml(tids, goldhenRoot);
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& e : entries_) {
        if (e.xmlFileName == entry.xmlFileName) {
            e.installed = false;
            break;
        }
    }
    return ok;
}

void ModsManager::RefreshInstallFlags(const std::string& goldhenRoot) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& e : entries_) {
        bool inst = IsModInstalledOnDisk(e.titleId, goldhenRoot);
        for (const auto& tid : e.allTitleIds) {
            inst |= IsModInstalledOnDisk(tid, goldhenRoot);
        }
        e.installed = inst;
    }
}

} // namespace smkd
