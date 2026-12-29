// src/installed.hpp
// C++17 / Installed PS4 title enumeration (/user/appmeta + param.json + param.sfo + AppInstUtil) / PS4 + Host / SmackdLibrary target
#pragma once

#include "catalog.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace smkd {

struct InstalledTitle {
    std::string titleId;
    std::string name;
    std::string version;
    std::string folderPath;
    uint64_t sizeBytes = 0;
    bool updateNeeded = false;
    bool hasCatalogMatch = false;
    bool hasModInstalled = false;
    bool hasCheatInstalled = false;
};

// Reads TITLE and APP_VER/VERSION from a Sony PSF/param.sfo binary file cleanly.
bool ParseParamSfoBasic(const std::string& sfoBytes, std::string& outTitle, std::string& outVersion);

// Enumerates installed titles from userAppmeta/privAppmeta + catalog enrichment + GoldHEN mod/cheat flags.
std::vector<InstalledTitle> ScanInstalledTitles(const CatalogSnapshot* catalog,
                                                const std::string& userAppmeta = "/user/appmeta",
                                                const std::string& privAppmeta = "/system_data/priv/appmeta",
                                                const std::string& goldhenRoot = "/data/GoldHEN");

} // namespace smkd
