// modloader/sync.hpp
// C++17 / GitHub mod catalog parser and incremental PS4 mod sync / PS4 + Host
#pragma once

#include "logic.hpp"

#include <functional>
#include <string>
#include <vector>

namespace smkd::ml {

constexpr const char* kModsCatalogUrl =
    "https://raw.githubusercontent.com/BlowGuardian/SmackdModLoader-mods/main/catalog.json";
constexpr const char* kModsHashesUrl =
    "https://raw.githubusercontent.com/BlowGuardian/SmackdModLoader-mods/main/plugin_hashes.txt";

struct RemoteModEntry {
    std::string id;
    std::string primaryTitleId;
    std::vector<std::string> titleIds;
    std::string name;
    std::string version;
    std::string mode = "both";
    std::string desc;
    std::string openKey;
    std::string author;
    std::string pluginName;
    std::string pluginUrl;
    std::string pluginSha256;
    std::string metaUrl;
    std::string metaSha256;
    std::string controlsUrl;
    std::string controlsSha256;
    std::string dataBundleUrl;
    std::string dataBundleSha256;
};

struct SyncProgress {
    int totalMatched = 0;
    int completed = 0;
    int updatedCount = 0;
    int skippedCount = 0;
    int removedCount = 0;
    int failedCount = 0;
    std::string currentMod;
    std::string lastError;
};

struct SyncTransport {
    std::function<bool(const std::string& url, std::string& outBody, std::string& outErr)> getText;
    std::function<bool(const std::string& url, const std::string& partPath, std::string& outErr)> downloadFile;
};

bool ParseModCatalogJson(const std::string& jsonText, std::vector<RemoteModEntry>& outMods, std::string& outErr);
bool ModMatchesInstalledGames(const RemoteModEntry& mod, const std::vector<GameEntry>& games);

// Syncs all GitHub mods matching `games` into `paths.modsDir`, updating plugin_hashes.txt
// and refreshing any currently enabled plugin/data in GoldHEN's folders if updated.
SyncProgress SyncModsFromGitHub(const Paths& paths,
                                const std::vector<GameEntry>& games,
                                const SyncTransport& transport,
                                const std::function<void(const SyncProgress&)>& onProgress = nullptr);

SyncTransport MakeDefaultSyncTransport();

} // namespace smkd::ml
