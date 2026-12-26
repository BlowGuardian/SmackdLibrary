// modloader/sync.cpp
// C++17 / GitHub mod catalog parser and incremental PS4 mod sync / PS4 + Host
#include "sync.hpp"
#include "log.hpp"
#include "sha256.hpp"
#include "system.hpp"
#include "cJSON.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <memory>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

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

void CollectPluginNames(const std::string& path, std::set<std::string>& outNames) {
    struct stat st {};
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISREG(st.st_mode)) {
        const size_t slash = path.find_last_of('/');
        const std::string base = (slash == std::string::npos) ? path : path.substr(slash + 1);
        if (IsPluginFileName(base)) outNames.insert(base);
        return;
    }
    if (!S_ISDIR(st.st_mode)) return;
    DIR* d = opendir(path.c_str());
    if (!d) return;
    while (struct dirent* ent = readdir(d)) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        CollectPluginNames(path + "/" + ent->d_name, outNames);
    }
    closedir(d);
}

bool RemovePathTree(const std::string& path) {
    struct stat st {};
    if (lstat(path.c_str(), &st) != 0) return false;
    if (S_ISDIR(st.st_mode)) {
        DIR* d = opendir(path.c_str());
        if (d) {
            while (struct dirent* ent = readdir(d)) {
                if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
                RemovePathTree(path + "/" + ent->d_name);
            }
            closedir(d);
        }
        return ::rmdir(path.c_str()) == 0;
    }
    return std::remove(path.c_str()) == 0;
}

void PrunePluginsIniPaths(const Paths& paths, const std::set<std::string>& deadPaths) {
    if (deadPaths.empty()) return;
    std::string ini;
    if (!ReadWholeFile(paths.pluginsIni(), ini) || ini.empty()) return;

    struct Block {
        std::string header;
        std::vector<std::string> lines;
        bool hasSection = false;
    };
    std::vector<Block> blocks;
    blocks.push_back(Block{});

    size_t pos = 0;
    while (pos <= ini.size()) {
        const size_t nl = ini.find('\n', pos);
        std::string line = (nl == std::string::npos) ? ini.substr(pos) : ini.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? ini.size() + 1 : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string t = Trim(line);
        if (t.size() >= 3 && t.front() == '[' && t.back() == ']') {
            Block nb;
            nb.header = t;
            nb.hasSection = true;
            blocks.push_back(std::move(nb));
        } else {
            blocks.back().lines.push_back(line);
        }
    }

    bool changed = false;
    std::string rebuilt;
    for (const auto& b : blocks) {
        std::vector<std::string> kept;
        for (const auto& line : b.lines) {
            const std::string t = Trim(line);
            if (!t.empty() && t[0] != ';') {
                const size_t eq = t.find('=');
                const std::string key = Trim(eq == std::string::npos ? t : t.substr(0, eq));
                if (deadPaths.count(key) != 0) {
                    changed = true;
                    continue;
                }
            }
            if (!t.empty() || !b.hasSection) kept.push_back(line);
        }
        bool hasNonEmpty = false;
        for (const auto& l : kept) {
            if (!Trim(l).empty()) {
                hasNonEmpty = true;
                break;
            }
        }
        if (b.hasSection) {
            if (!hasNonEmpty && LowerCopy(b.header) != "[settings]") {
                changed = true;
                continue;
            }
            if (!rebuilt.empty() && rebuilt.back() != '\n') rebuilt += "\n";
            if (!rebuilt.empty()) rebuilt += "\n";
            rebuilt += b.header + "\n";
        }
        for (const auto& l : kept) {
            if (!b.hasSection && Trim(l).empty()) continue;
            rebuilt += l + "\n";
        }
    }

    if (changed && WriteWholeFile(paths.pluginsIni(), rebuilt)) {
        ::chmod(paths.pluginsIni().c_str(), 0666);
        LogMessage(LogLevel::Info, "Sync: removed deleted plugin entries from plugins.ini");
    }
}

int PruneRemovedCatalogMods(const Paths& paths,
                            const std::set<std::string>& keepFolderKeys,
                            const std::set<std::string>& keepPluginNames) {
    DIR* root = opendir(paths.modsDir.c_str());
    if (!root) return 0;

    int removed = 0;
    std::set<std::string> deadPluginNames;
    while (struct dirent* tent = readdir(root)) {
        if (tent->d_name[0] == '.') continue;
        const std::string tid(tent->d_name);
        if (!IsGameTitleId(tid)) continue;

        const std::string tidDir = paths.modsDir + "/" + tid;
        struct stat tst {};
        if (lstat(tidDir.c_str(), &tst) != 0 || !S_ISDIR(tst.st_mode)) continue;

        DIR* td = opendir(tidDir.c_str());
        if (!td) continue;
        bool remaining = false;
        while (struct dirent* ment = readdir(td)) {
            if (std::strcmp(ment->d_name, ".") == 0 || std::strcmp(ment->d_name, "..") == 0) continue;
            const std::string modId(ment->d_name);
            const std::string full = tidDir + "/" + modId;
            if (ment->d_name[0] == '.') {
                remaining = true;
                continue;
            }
            const std::string key = tid + "/" + modId;
            if (keepFolderKeys.count(key) == 0) {
                CollectPluginNames(full, deadPluginNames);
                if (RemovePathTree(full)) {
                    ++removed;
                    LogMessage(LogLevel::Info, "Sync: pruned deleted GitHub mod %s", key.c_str());
                } else {
                    remaining = true;
                }
            } else {
                remaining = true;
            }
        }
        closedir(td);
        if (!remaining) ::rmdir(tidDir.c_str());
    }
    closedir(root);

    std::set<std::string> deadIniPaths;
    for (const auto& pname : deadPluginNames) {
        if (keepPluginNames.count(pname) != 0) continue;
        const std::string livePath = paths.pluginsDir() + "/" + pname;
        if (FileExists(livePath)) {
            if (std::remove(livePath.c_str()) == 0) {
                LogMessage(LogLevel::Info, "Sync: removed deleted plugin %s", livePath.c_str());
            }
        }
        deadIniPaths.insert(livePath);
    }
    PrunePluginsIniPaths(paths, deadIniPaths);
    return removed;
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
    if (transport.getText(kModsHashesUrl, hashesTxt, err) && hashesTxt.size() >= 64 &&
        hashesTxt.find('\n') != std::string::npos) {
        EnsureDirectoryTree(paths.homeDir);
        if (WriteWholeFile(paths.hashManifest(), hashesTxt)) {
            ::chmod(paths.hashManifest().c_str(), 0666);
        }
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
    LogMessage(LogLevel::Info, "Sync: fetched catalog.json (%zu bytes)", catalogJson.size());

    std::vector<RemoteModEntry> allMods;
    if (!ParseModCatalogJson(catalogJson, allMods, err)) {
        prog.lastError = err;
        LogMessage(LogLevel::Warn, "Sync: catalog parse error: %s", err.c_str());
        notify();
        return prog;
    }

    if (!allMods.empty()) {
        std::set<std::string> keepFolderKeys;
        std::set<std::string> keepPluginNames;
        for (const auto& m : allMods) {
            keepFolderKeys.insert(m.primaryTitleId + "/" + m.id);
            if (!m.pluginName.empty()) keepPluginNames.insert(m.pluginName);
        }
        prog.removedCount = PruneRemovedCatalogMods(paths, keepFolderKeys, keepPluginNames);
    }

    std::vector<RemoteModEntry> matched;
    for (const auto& m : allMods) {
        if (ModMatchesInstalledGames(m, games)) matched.push_back(m);
    }
    LogMessage(LogLevel::Info, "Sync: %zu total mods, %zu match installed games",
               allMods.size(), matched.size());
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
                    if (!ExtractTarGzFile(gzPath, modDir + "/data", itemErr)) {
                        modOk = false;
                        LogMessage(LogLevel::Warn, "Extract data.tar.gz failed for %s: %s", m.id.c_str(), itemErr.c_str());
                    } else {
                        WriteWholeFile(stampPath, m.dataBundleSha256 + "\n");
                        ::chmod(stampPath.c_str(), 0666);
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

} // namespace smkd::ml
