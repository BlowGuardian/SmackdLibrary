// src/cheats.hpp
// C++17 / GoldHEN Cheat Repository (json.txt / shn.txt / mc4.txt) parser, name reader, and /data/GoldHEN/cheats/ installer / PS4 + Host / SmackdLibrary target
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace smkd {

enum class CheatFormat {
    Json = 0,
    Shn,
    Mc4
};

struct CheatEntry {
    std::string titleId;       // CUSA#####
    std::string gameName;
    std::string version;       // e.g. 01.00
    std::string fileName;      // e.g. CUSA00900_01.00.json
    CheatFormat format = CheatFormat::Json;
    std::string rawUrl;
    bool isGameInstalled = false;
    bool isCheatInstalled = false;
    std::vector<std::string> cheatNames;
};

const char* CheatFormatLabel(CheatFormat fmt);
std::string CheatInstallPath(const CheatEntry& entry, const std::string& goldhenRoot = "/data/GoldHEN");

std::vector<CheatEntry> ParseCheatIndexText(const std::string& text,
                                            CheatFormat fmt,
                                            const std::string& rawBaseUrl);

// Extracts individual cheat/mod toggle names from GoldHEN JSON or SHN/MC4 XML payload.
std::vector<std::string> ParseCheatModNames(const std::string& payload, CheatFormat fmt);

bool InstallCheatFile(const CheatEntry& entry, const std::string& payload,
                      const std::string& goldhenRoot = "/data/GoldHEN");
bool DeleteCheatFile(const CheatEntry& entry, const std::string& goldhenRoot = "/data/GoldHEN");

class CheatsManager {
public:
    CheatsManager() = default;
    ~CheatsManager();

    CheatsManager(const CheatsManager&) = delete;
    CheatsManager& operator=(const CheatsManager&) = delete;

    void StartRefresh(const std::string& cheatsIndexUrl,
                      const std::string& cacheDir,
                      const std::string& caFile,
                      const std::string& goldhenRoot = "/data/GoldHEN");

    bool IsLoading() const { return loading_.load(); }
    std::vector<CheatEntry> Snapshot(const std::string& query = "", bool installedOnly = false) const;
    bool LoadModNames(const CheatEntry& entry, const std::string& cacheDir, const std::string& caFile,
                      std::vector<std::string>& outNames);
    bool Install(const CheatEntry& entry, const std::string& cacheDir, const std::string& caFile,
                 const std::string& goldhenRoot, std::string& outErr);
    bool Delete(const CheatEntry& entry, const std::string& goldhenRoot);

private:
    std::atomic<bool> loading_{false};
    mutable std::mutex mutex_;
    std::vector<CheatEntry> entries_;
    std::thread worker_;
};

} // namespace smkd
