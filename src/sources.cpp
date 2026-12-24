// src/sources.cpp
// C++17 / Bundled default sources and /data/SmackdLibrary/sources.json management / PS4 + Host / SmackdLibrary target
#include "sources.hpp"
#include "system.hpp"
#include "cJSON.h"

#include <algorithm>
#include <cstdio>
#include <memory>

namespace smkd {
namespace {

using JsonPtr = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

std::string JsonStr(const cJSON* obj, const char* key, const char* fallback = "") {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return (cJSON_IsString(item) && item->valuestring) ? item->valuestring : fallback;
}

bool JsonBool(const cJSON* obj, const char* key, bool fallback) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsBool(item) ? cJSON_IsTrue(item) : fallback;
}

int JsonInt(const cJSON* obj, const char* key, int fallback) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(item) ? item->valueint : fallback;
}

} // namespace

std::vector<CatalogSource> DefaultSources() {
    return {
        {"dinos-games",    "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/main/ps4/games.json",    "games",    true, 100, true, {}},
        {"dinos-updates",  "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/main/ps4/updates.json",  "updates",  true,  99, true, {}},
        {"dinos-dlc",      "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/main/ps4/dlc.json",      "dlc",      true,  98, true, {}},
        {"dinos-ps1",      "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/main/ps4/ps1.json",      "ps1",      true,  97, true, {}},
        {"dinos-ps2",      "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/main/ps4/ps2.json",      "ps2",      true,  96, true, {}},
        {"dinos-psp",      "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/main/ps4/psp.json",      "psp",      true,  95, true, {}},
        {"dinos-apps",     "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/main/ps4/apps.json",     "apps",     true,  94, true, {}},
        {"dinos-themes",   "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/main/ps4/themes.json",   "themes",   true,  93, true, {}},
        {"dinos-demos",    "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/main/ps4/demos.json",    "demos",    true,  92, true, {}},
        {"dinos-homebrew", "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/main/ps4/homebrew.json", "homebrew", true,  91, true, {}},

        // Alternate game coverage sources (user-toggleable in Settings -> Sources)
        {"alt-pegasus",    "https://raw.githubusercontent.com/M3hmetSa1t/pegasus-ps4-collection-catalog/main/pegasus-ps4-catalog.json", "games", false, 60, true, {}},
        {"alt-hf-db",      "https://raw.githubusercontent.com/huggingfacer04/ps4-games-database/main/ps4_games_with_downloads.json",     "games", false, 40, true, {}},
        {"alt-custom",     "http://192.168.1.10:3000/games.json",                                                                        "games", false, 50, true, {}},

        // GoldHEN Cheats & Patches indexes
        {"goldhen-cheats", "https://raw.githubusercontent.com/GoldHEN/GoldHEN_Cheat_Repository/main/json.txt", "cheats",  true, 80, true, {}},
        {"illusion-patch", "https://raw.githubusercontent.com/illusionyy/PS-Game-Patch/main/patches/",         "patches", true, 80, true, {}}
    };
}

bool LoadOrCreateSources(const std::string& sourcesJsonPath, std::vector<CatalogSource>& outSources) {
    std::string raw;
    if (!ReadWholeFile(sourcesJsonPath, raw)) {
        outSources = DefaultSources();
        SaveSources(sourcesJsonPath, outSources);
        return true;
    }

    JsonPtr root(cJSON_ParseWithLength(raw.c_str(), raw.size()), cJSON_Delete);
    if (!root || !cJSON_IsObject(root.get())) {
        outSources = DefaultSources();
        return false;
    }

    const cJSON* arr = cJSON_GetObjectItemCaseSensitive(root.get(), "sources");
    if (!cJSON_IsArray(arr)) {
        outSources = DefaultSources();
        return false;
    }

    std::vector<CatalogSource> loaded;
    for (const cJSON* item = arr->child; item; item = item->next) {
        if (!cJSON_IsObject(item)) {
            continue;
        }
        CatalogSource s;
        s.id = JsonStr(item, "id");
        s.url = JsonStr(item, "url");
        s.category = JsonStr(item, "category", "games");
        s.enabled = JsonBool(item, "enabled", true);
        s.priority = JsonInt(item, "priority", 50);
        s.isDefault = JsonBool(item, "isDefault", false);
        if (!s.url.empty() && !s.category.empty()) {
            if (s.id.empty()) {
                s.id = "custom-" + std::to_string(loaded.size() + 1);
            }
            loaded.push_back(std::move(s));
        }
    }

    if (loaded.empty()) {
        outSources = DefaultSources();
        return false;
    }
    std::sort(loaded.begin(), loaded.end(), [](const CatalogSource& a, const CatalogSource& b) {
        return a.priority > b.priority;
    });
    outSources = std::move(loaded);
    return true;
}

bool SaveSources(const std::string& sourcesJsonPath, const std::vector<CatalogSource>& sources) {
    JsonPtr root(cJSON_CreateObject(), cJSON_Delete);
    if (!root) {
        return false;
    }
    cJSON_AddNumberToObject(root.get(), "schema", 1);
    cJSON* arr = cJSON_AddArrayToObject(root.get(), "sources");
    for (const auto& s : sources) {
        cJSON* item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "id", s.id.c_str());
        cJSON_AddStringToObject(item, "url", s.url.c_str());
        cJSON_AddStringToObject(item, "category", s.category.c_str());
        cJSON_AddBoolToObject(item, "enabled", s.enabled);
        cJSON_AddNumberToObject(item, "priority", s.priority);
        cJSON_AddBoolToObject(item, "isDefault", s.isDefault);
        cJSON_AddItemToArray(arr, item);
    }

    char* text = cJSON_Print(root.get());
    if (!text) {
        return false;
    }
    const bool ok = WriteWholeFile(sourcesJsonPath, std::string(text) + "\n");
    cJSON_free(text);
    return ok;
}

void RestoreDefaultSources(const std::string& sourcesJsonPath, std::vector<CatalogSource>& outSources) {
    outSources = DefaultSources();
    SaveSources(sourcesJsonPath, outSources);
}

std::string SourceCacheHash(const CatalogSource& src) {
    // 64-bit FNV-1a over category + '|' + url
    uint64_t h = 14695981039346656037ull;
    auto feed = [&](const std::string& s) {
        for (unsigned char c : s) {
            h ^= c;
            h *= 1099511628211ull;
        }
    };
    feed(src.category);
    feed("|");
    feed(src.url);
    char hex[24];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(h));
    return hex;
}

} // namespace smkd
