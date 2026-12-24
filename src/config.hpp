// src/config.hpp
// C++17 / Persistent app preferences and per-tab filter/sort state / PS4 + Host / SmackdLibrary target
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace smkd {

enum class OnlineFilterMode {
    All = 0,
    OfflineOnly,
    OnlineRisky,
    UnknownOnly
};

enum class SizeFilterMode {
    All = 0,
    Under5GB,
    From5To25GB,
    Over25GB
};

enum class SortField {
    Name = 0,
    Release,
    Size,
    Version
};

struct TabFilterConfig {
    std::string region = "ALL"; // ALL, USA, EUR, JPN, ASIA
    double minFwMax = 0.0;      // 0 = console FW; > 0 = explicit cap; < 0 = show blocked
    bool showBlockedFw = false;
    bool backportOnly = false;
    OnlineFilterMode onlineMode = OnlineFilterMode::All;
    bool hideInstalled = false;
    SizeFilterMode sizeMode = SizeFilterMode::All;
    SortField sortField = SortField::Name;
    bool sortAscending = true;
};

struct AppConfig {
    std::string downloadPath = "/user/data/SmackdLibrary/";
    int maxConnections = 16;
    bool directFallback = true;
    bool psStoreMetadata = true;
    bool animateFocus = true;
    bool showWatermark = true;
    int safeAreaPercent = 94; // 90, 94, or 100 — preserves 16:9 inside TV overscan
    std::vector<std::string> favorites;
    std::unordered_map<std::string, TabFilterConfig> tabFilters;
};

bool LoadAppConfig(const std::string& path, AppConfig& out);
bool SaveAppConfig(const std::string& path, const AppConfig& cfg);
TabFilterConfig& GetTabFilter(AppConfig& cfg, const std::string& tabName);

} // namespace smkd
