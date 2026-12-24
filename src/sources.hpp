// src/sources.hpp
// C++17 / Catalog, cheat, and patch source definitions, persistence, and diagnostics / PS4 + Host / SmackdLibrary target
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace smkd {

struct SourceDiagnostics {
    uint64_t lastFetchEpoch = 0;
    long httpStatus = 0;
    size_t entryCount = 0;
    size_t skippedCount = 0;
    size_t bytes = 0;
    bool fromCache = false;
    bool staleCache = false;
    std::string lastError;
};

struct CatalogSource {
    std::string id;
    std::string url;
    std::string category; // games, updates, dlc, ps1, ps2, psp, apps, themes, demos, homebrew, cheats, patches
    bool enabled = true;
    int priority = 50;
    bool isDefault = false;
    SourceDiagnostics diag;
};

std::vector<CatalogSource> DefaultSources();
bool LoadOrCreateSources(const std::string& sourcesJsonPath, std::vector<CatalogSource>& outSources);
bool SaveSources(const std::string& sourcesJsonPath, const std::vector<CatalogSource>& sources);
void RestoreDefaultSources(const std::string& sourcesJsonPath, std::vector<CatalogSource>& outSources);
std::string SourceCacheHash(const CatalogSource& src);

} // namespace smkd
