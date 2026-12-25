// modloader/sync.cpp
// C++17 / GitHub mod catalog parser and incremental PS4 mod sync / PS4 + Host
#include "sync.hpp"
#include "log.hpp"
#include "sha256.hpp"
#include "system.hpp"
#include "update.hpp"
#include "cJSON.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <memory>
#include <set>
#include <sys/stat.h>

namespace smkd::ml {
namespace {

std::string LowerCopy(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

bool IsSafeSingleSegment(const std::string& s) {
    return !s.empty() && s != "." && s != ".." &&
           s.find('/') == std::string::npos &&
           s.find('\\') == std::string::npos &&
           s.find("..") == std::string::npos;
}

std::string JsonStr(const cJSON* obj, const char* key) {
    const cJSON* it = cJSON_GetObjectItemCaseSensitive(obj, key);
    return (cJSON_IsString(it) && it->valuestring) ? std::string(it->valuestring) : std::string();
}

bool FileMatchesSha256(const std::string& path, const std::string& wantShaLower) {
    if (!FileExists(path)) return false;
    if (wantShaLower.empty()) return true;
    std::string got;
    return Sha256FileHex(path, got) && LowerCopy(got) == wantShaLower;
}

bool DownloadVerifiedFile(const SyncTransport& tr,
                          const std::string& url,
                          const std::string& dstPath,
                          const std::string& wantShaLower,
                          int chmodMode,
                          std::string& outErr,
                          bool& outChanged) {
    outChanged = false;
    if (url.empty()) return true;
    if (FileMatchesSha256(dstPath, wantShaLower)) return true;

    const std::string partPath = dstPath + ".part";
    std::remove(partPath.c_str());
    if (!tr.downloadFile || !tr.downloadFile(url, partPath, outErr)) {
        std::remove(partPath.c_str());
        return false;
    }

    if (!wantShaLower.empty()) {
        std::string got;
        if (!Sha256FileHex(partPath, got) || LowerCopy(got) != wantShaLower) {
            std::remove(partPath.c_str());
            outErr = "SHA-256 mismatch for " + dstPath;
            return false;
        }
    }

    std::remove(dstPath.c_str());
    if (std::rename(partPath.c_str(), dstPath.c_str()) != 0) {
        std::string raw;
        if (!ReadWholeFile(partPath, raw) || !WriteWholeFile(dstPath, raw)) {
            std::remove(partPath.c_str());
            outErr = "Failed to save " + dstPath;
            return false;
        }
        std::remove(partPath.c_str());
    }
    ::chmod(dstPath.c_str(), static_cast<mode_t>(chmodMode));
    outChanged = true;
    return true;
}

bool TitleMatchesGroup(const std::string& a, const std::string& b) {
    if (a == b) return true;
    if (IsGtaTitleId(a) && IsGtaTitleId(b)) return true;
    if (IsFortniteTitleId(a) && IsFortniteTitleId(b)) return true;
    return false;
}

} // namespace

bool ParseModCatalogJson(const std::string& jsonText, std::vector<RemoteModEntry>& outMods, std::string& outErr) {
    outMods.clear();
    outErr.clear();
    if (jsonText.empty()) {
        outErr = "Empty catalog JSON";
        return false;
    }
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(
        cJSON_ParseWithLength(jsonText.c_str(), jsonText.size()), cJSON_Delete);
    if (!root || !cJSON_IsObject(root.get())) {
        outErr = "Invalid catalog JSON";
        return false;
    }
    const cJSON* mods = cJSON_GetObjectItemCaseSensitive(root.get(), "mods");
    if (!cJSON_IsArray(mods)) {
        outErr = "Missing mods array in catalog JSON";
        return false;
    }

    for (const cJSON* node = mods->child; node; node = node->next) {
        if (!cJSON_IsObject(node)) continue;
        RemoteModEntry m;
        m.id = JsonStr(node, "id");
        m.primaryTitleId = JsonStr(node, "primaryTitleId");
        m.name = JsonStr(node, "name");
        m.version = JsonStr(node, "version");
        m.mode = JsonStr(node, "mode");
        if (m.mode.empty()) m.mode = "both";
        m.desc = JsonStr(node, "desc");
        m.openKey = JsonStr(node, "open");
        m.author = JsonStr(node, "author");
        m.pluginName = JsonStr(node, "pluginName");
        m.pluginUrl = JsonStr(node, "pluginUrl");
        m.pluginSha256 = LowerCopy(JsonStr(node, "pluginSha256"));
        m.metaUrl = JsonStr(node, "metaUrl");
        m.metaSha256 = LowerCopy(JsonStr(node, "metaSha256"));
        m.controlsUrl = JsonStr(node, "controlsUrl");
        m.controlsSha256 = LowerCopy(JsonStr(node, "controlsSha256"));
        m.dataBundleUrl = JsonStr(node, "dataBundleUrl");
        m.dataBundleSha256 = LowerCopy(JsonStr(node, "dataBundleSha256"));

        const cJSON* tids = cJSON_GetObjectItemCaseSensitive(node, "titleIds");
        if (cJSON_IsArray(tids)) {
            for (const cJSON* t = tids->child; t; t = t->next) {
                if (cJSON_IsString(t) && t->valuestring && IsValidTitleId(t->valuestring)) {
                    m.titleIds.emplace_back(t->valuestring);
                }
            }
        }
        if (m.primaryTitleId.empty() && !m.titleIds.empty()) m.primaryTitleId = m.titleIds.front();
        if (m.titleIds.empty() && IsValidTitleId(m.primaryTitleId)) m.titleIds.push_back(m.primaryTitleId);

        if (!IsSafeSingleSegment(m.id) || !IsValidTitleId(m.primaryTitleId) ||
            !IsSafeSingleSegment(m.pluginName) || !IsPluginFileName(m.pluginName) || m.pluginUrl.empty()) {
            continue;
        }
        outMods.push_back(std::move(m));
    }
    return true;
}

bool ModMatchesInstalledGames(const RemoteModEntry& mod, const std::vector<GameEntry>& games) {
    for (const auto& g : games) {
        for (const auto& tid : mod.titleIds) {
            if (TitleMatchesGroup(g.titleId, tid)) return true;
        }
        if (TitleMatchesGroup(g.titleId, mod.primaryTitleId)) return true;
    }
    return false;
}

SyncProgress SyncModsFromGitHub(const Paths& paths,
                                const std::vector<GameEntry>& games,
                                const SyncTransport& transport,
                                const std::function<void(const SyncProgress&)>& onProgress) {
    SyncProgress prog;
    auto notify = [&]() {
        if (onProgress) onProgress(prog);
    };

    if (!transport.getText || !transport.downloadFile) {
        prog.lastError = "Sync transport unavailable";
        notify();
        return prog;
    }

    // 1. Update plugin_hashes.txt so new/updated GitHub menus pass hash validation.
    std::string hashesTxt, err;
    if (transport.getText(kModsHashesUrl, hashesTxt, err) && !hashesTxt.empty()) {
        EnsureDirectoryTree(paths.homeDir);
        WriteWholeFile(paths.hashManifest(), hashesTxt);
        LogMessage(LogLevel::Info, "Sync: updated plugin_hashes.txt (%zu bytes)", hashesTxt.size());
    }

    // 2. Fetch and parse catalog.json.
    std::string catalogJson;
    if (!transport.getText(kModsCatalogUrl, catalogJson, err)) {
        prog.lastError = err.empty() ? "Could not fetch GitHub mod catalog" : err;
        LogMessage(LogLevel::Warn, "Sync: %s", prog.lastError.c_str());
        notify();
        return prog;
    }

    std::vector<RemoteModEntry> allMods;
    if (!ParseModCatalogJson(catalogJson, allMods, err)) {
        prog.lastError = err;
        LogMessage(LogLevel::Warn, "Sync: catalog parse error: %s", err.c_str());
        notify();
        return prog;
    }

    std::vector<RemoteModEntry> matched;
    for (const auto& m : allMods) {
        if (ModMatchesInstalledGames(m, games)) matched.push_back(m);
    }
    prog.totalMatched = static_cast<int>(matched.size());
    notify();

    // Build set of currently active plugin filenames so updated active mods get refreshed in GoldHEN too.
    std::set<std::string> activePluginPaths;
    for (const auto& g : games) {
        const auto curMods = ScanMods(paths, g.titleId);
        for (const auto& cm : curMods) {
            if (cm.enabled) activePluginPaths.insert(cm.pluginName);
        }
    }

    for (const auto& m : matched) {
        prog.currentMod = m.name.empty() ? m.id : m.name;
        notify();

        const std::string modDir = paths.modsDir + "/" + m.primaryTitleId + "/" + m.id;
        if (!EnsureDirectoryTree(modDir)) {
            ++prog.failedCount;
            prog.lastError = "Cannot create " + modDir;
            ++prog.completed;
            notify();
            continue;
        }
        ::chmod(modDir.c_str(), 0777);

        bool anyUpdated = false;
        bool modOk = true;
        std::string itemErr;

        // Plugin binary (.prx / .sprx)
        bool pluginChanged = false;
        const std::string pluginPath = modDir + "/" + m.pluginName;
        if (!DownloadVerifiedFile(transport, m.pluginUrl, pluginPath, m.pluginSha256, 0777, itemErr, pluginChanged)) {
            modOk = false;
            LogMessage(LogLevel::Warn, "Sync failed for %s plugin: %s", m.id.c_str(), itemErr.c_str());
        }
        anyUpdated |= pluginChanged;

        // meta.ini + controls.txt
        bool metaChanged = false, ctrlChanged = false;
        if (modOk && !m.metaUrl.empty()) {
            if (!DownloadVerifiedFile(transport, m.metaUrl, modDir + "/meta.ini", m.metaSha256, 0666, itemErr, metaChanged)) {
                LogMessage(LogLevel::Warn, "Sync meta.ini failed for %s: %s", m.id.c_str(), itemErr.c_str());
            }
            anyUpdated |= metaChanged;
        }
        if (modOk && !m.controlsUrl.empty()) {
            if (!DownloadVerifiedFile(transport, m.controlsUrl, modDir + "/controls.txt", m.controlsSha256, 0666, itemErr, ctrlChanged)) {
                LogMessage(LogLevel::Warn, "Sync controls.txt failed for %s: %s", m.id.c_str(), itemErr.c_str());
            }
            anyUpdated |= ctrlChanged;
        }

        // Optional data.tar.gz bundle -> extract to <modDir>/data/
        bool dataChanged = false;
        if (modOk && !m.dataBundleUrl.empty()) {
            const std::string stampPath = modDir + "/.data_sha256";
            std::string curStamp;
            const bool haveStamp = ReadWholeFile(stampPath, curStamp) &&
                                   LowerCopy(Trim(curStamp)) == m.dataBundleSha256 &&
                                   !m.dataBundleSha256.empty();
            if (!haveStamp) {
                const std::string gzPath = modDir + "/data.tar.gz";
                bool dlOk = false;
                if (!DownloadVerifiedFile(transport, m.dataBundleUrl, gzPath, m.dataBundleSha256, 0666, itemErr, dlOk)) {
                    modOk = false;
                    LogMessage(LogLevel::Warn, "Sync data.tar.gz failed for %s: %s", m.id.c_str(), itemErr.c_str());
                } else {
                    std::string gzBytes;
                    if (!ReadWholeFile(gzPath, gzBytes) || !ExtractTarGz(gzBytes, modDir + "/data", itemErr)) {
                        modOk = false;
                        LogMessage(LogLevel::Warn, "Extract data.tar.gz failed for %s: %s", m.id.c_str(), itemErr.c_str());
                    } else {
                        WriteWholeFile(stampPath, m.dataBundleSha256 + "\n");
                        dataChanged = true;
                        anyUpdated = true;
                    }
                    std::remove(gzPath.c_str());
                }
            }
        }

        // If this mod is currently enabled in plugins.ini and got updated on GitHub, refresh GoldHEN copy too.
        if (modOk && (pluginChanged || dataChanged) && activePluginPaths.count(m.pluginName) != 0) {
            EnsureDirectoryTree(paths.pluginsDir());
            std::string liveData;
            if (ReadWholeFile(pluginPath, liveData)) {
                const std::string dstPlugin = paths.pluginsDir() + "/" + m.pluginName;
                if (WriteWholeFile(dstPlugin, liveData)) ::chmod(dstPlugin.c_str(), 0777);
            }
            if (dataChanged) {
                CopyDirectoryTree(modDir + "/data", paths.dataRoot);
            }
            LogMessage(LogLevel::Info, "Sync: refreshed active GoldHEN plugin %s", m.pluginName.c_str());
        }

        if (modOk) {
            if (anyUpdated) ++prog.updatedCount;
            else ++prog.skippedCount;
        } else {
            ++prog.failedCount;
            prog.lastError = itemErr;
        }
        ++prog.completed;
        notify();
    }

    prog.currentMod.clear();
    notify();
    return prog;
}

SyncTransport MakeDefaultSyncTransport() {
    SyncTransport tr;
    tr.getText = [](const std::string& url, std::string& outBody, std::string& outErr) {
        return FetchUrlText(url, 4ull * 1024ull * 1024ull, outBody, outErr, 25L);
    };
    tr.downloadFile = [](const std::string& url, const std::string& partPath, std::string& outErr) {
        return DownloadUrlToFile(url, partPath, outErr, 300L);
    };
    return tr;
}

} // namespace smkd::ml
