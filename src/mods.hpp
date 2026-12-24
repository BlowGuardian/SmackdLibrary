// src/mods.hpp
// C++17 / GoldHEN Game Patch (illusionyy/PS-Game-Patch) index parser, XML inspector, and /data/GoldHEN installer / PS4 + Host / SmackdLibrary target
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace smkd {

struct ModPatchEntry {
    std::string titleId;       // e.g. CUSA00900 (if matched/parsed)
    std::string xmlFileName;   // e.g. Bloodborne-Orbis.xml
    std::string rawUrl;        // raw GitHub XML URL
    std::string title;         // game display title
    std::string patchSummary;  // e.g. "60 FPS, 1080p Resolution"
    std::string author;
    std::string appVer;
    std::string patchVer;
    bool detailsLoaded = false;
    bool installed = false;
    std::vector<std::string> allTitleIds;
    std::vector<std::string> patchNames;
};

// Parses GitHub /git/trees/main?recursive=1 JSON to extract patches/xml/*.xml entries.
std::vector<ModPatchEntry> ParseModsTreeJson(const std::string& treeJson, const std::string& patchesRawBaseUrl);

// Parses GoldHEN patch XML (<Patch><TitleID><ID>...</ID></TitleID><Metadata ...>) cleanly.
bool ParsePatchXmlMetadata(const std::string& xmlText,
                           ModPatchEntry& ioEntry,
                           std::vector<std::string>& outTitleIds,
                           std::vector<std::string>& outPatchNames);

// Installs XML to both <goldhenRoot>/patches/json/<TID>.xml and <goldhenRoot>/patches/xml/<TID>.xml.
bool InstallModXml(const std::string& xmlText,
                   const std::vector<std::string>& titleIds,
                   const std::string& goldhenRoot = "/data/GoldHEN");

bool UninstallModXml(const std::vector<std::string>& titleIds,
                     const std::string& goldhenRoot = "/data/GoldHEN");

bool IsModInstalledOnDisk(const std::string& titleId,
                          const std::string& goldhenRoot = "/data/GoldHEN");

class ModsManager {
public:
    ModsManager() = default;
    ~ModsManager();

    ModsManager(const ModsManager&) = delete;
    ModsManager& operator=(const ModsManager&) = delete;

    void StartRefresh(const std::string& patchesSourceUrl,
                      const std::string& cacheDir,
                      const std::string& caFile,
                      const std::string& goldhenRoot = "/data/GoldHEN");

    bool IsLoading() const { return loading_.load(); }
    std::vector<ModPatchEntry> Snapshot(const std::string& query = "") const;
    bool EnsureDetailLoaded(size_t index, const std::string& cacheDir, const std::string& caFile, ModPatchEntry& out);
    bool InstallByFile(const ModPatchEntry& entry, const std::string& cacheDir, const std::string& caFile,
                       const std::string& goldhenRoot, std::string& outErr);
    bool UninstallEntry(const ModPatchEntry& entry, const std::string& goldhenRoot);
    void RefreshInstallFlags(const std::string& goldhenRoot = "/data/GoldHEN");

private:
    std::atomic<bool> loading_{false};
    mutable std::mutex mutex_;
    std::vector<ModPatchEntry> entries_;
    std::thread worker_;
};

} // namespace smkd
