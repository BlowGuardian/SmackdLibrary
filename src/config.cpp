// src/config.cpp
// C++17 / Persistent app preferences and per-tab filter/sort state in config.json / PS4 + Host / SmackdLibrary target
#include "config.hpp"
#include "system.hpp"
#include "cJSON.h"

#include <memory>

namespace smkd {
namespace {

using JsonPtr = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

std::string GetStr(const cJSON* obj, const char* key, const char* fallback) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return (cJSON_IsString(item) && item->valuestring) ? item->valuestring : fallback;
}

bool GetBool(const cJSON* obj, const char* key, bool fallback) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsBool(item) ? cJSON_IsTrue(item) : fallback;
}

int GetInt(const cJSON* obj, const char* key, int fallback) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(item) ? item->valueint : fallback;
}

double GetDouble(const cJSON* obj, const char* key, double fallback) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(item) ? item->valuedouble : fallback;
}

} // namespace

bool LoadAppConfig(const std::string& path, AppConfig& out) {
    out = AppConfig{};
    std::string raw;
    if (!ReadWholeFile(path, raw)) {
        SaveAppConfig(path, out);
        return true;
    }

    JsonPtr root(cJSON_ParseWithLength(raw.c_str(), raw.size()), cJSON_Delete);
    if (!root || !cJSON_IsObject(root.get())) {
        return false;
    }

    out.downloadPath = GetStr(root.get(), "downloadPath", out.downloadPath.c_str());
    out.maxConnections = GetInt(root.get(), "maxConnections", 16);
    if (out.maxConnections < 1) out.maxConnections = 1;
    if (out.maxConnections > 16) out.maxConnections = 16;
    out.directFallback = GetBool(root.get(), "directFallback", true);
    out.psStoreMetadata = GetBool(root.get(), "psStoreMetadata", true);
    out.animateFocus = GetBool(root.get(), "animateFocus", true);
    out.showWatermark = GetBool(root.get(), "showWatermark", true);
    out.safeAreaPercent = GetInt(root.get(), "safeAreaPercent", 94);
    if (out.safeAreaPercent != 90 && out.safeAreaPercent != 94 && out.safeAreaPercent != 100) {
        out.safeAreaPercent = 94;
    }

    const cJSON* favs = cJSON_GetObjectItemCaseSensitive(root.get(), "favorites");
    if (cJSON_IsArray(favs)) {
        for (const cJSON* it = favs->child; it; it = it->next) {
            if (cJSON_IsString(it) && it->valuestring) {
                out.favorites.emplace_back(it->valuestring);
            }
        }
    }

    const cJSON* tabs = cJSON_GetObjectItemCaseSensitive(root.get(), "tabFilters");
    if (cJSON_IsObject(tabs)) {
        for (const cJSON* it = tabs->child; it; it = it->next) {
            if (!it->string || !cJSON_IsObject(it)) {
                continue;
            }
            TabFilterConfig tf;
            tf.region = GetStr(it, "region", "ALL");
            tf.minFwMax = GetDouble(it, "minFwMax", 0.0);
            tf.showBlockedFw = GetBool(it, "showBlockedFw", false);
            tf.backportOnly = GetBool(it, "backportOnly", false);
            const int om = GetInt(it, "onlineMode", 0);
            tf.onlineMode = (om >= 0 && om <= 3) ? static_cast<OnlineFilterMode>(om) : OnlineFilterMode::All;
            tf.hideInstalled = GetBool(it, "hideInstalled", false);
            const int sm = GetInt(it, "sizeMode", 0);
            tf.sizeMode = (sm >= 0 && sm <= 3) ? static_cast<SizeFilterMode>(sm) : SizeFilterMode::All;
            const int sf = GetInt(it, "sortField", 0);
            tf.sortField = (sf >= 0 && sf <= 3) ? static_cast<SortField>(sf) : SortField::Name;
            tf.sortAscending = GetBool(it, "sortAscending", true);
            out.tabFilters.emplace(it->string, std::move(tf));
        }
    }
    return true;
}

bool SaveAppConfig(const std::string& path, const AppConfig& cfg) {
    JsonPtr root(cJSON_CreateObject(), cJSON_Delete);
    if (!root) {
        return false;
    }
    cJSON_AddStringToObject(root.get(), "downloadPath", cfg.downloadPath.c_str());
    cJSON_AddNumberToObject(root.get(), "maxConnections", cfg.maxConnections);
    cJSON_AddBoolToObject(root.get(), "directFallback", cfg.directFallback);
    cJSON_AddBoolToObject(root.get(), "psStoreMetadata", cfg.psStoreMetadata);
    cJSON_AddBoolToObject(root.get(), "animateFocus", cfg.animateFocus);
    cJSON_AddBoolToObject(root.get(), "showWatermark", cfg.showWatermark);
    cJSON_AddNumberToObject(root.get(), "safeAreaPercent", cfg.safeAreaPercent);

    cJSON* favs = cJSON_AddArrayToObject(root.get(), "favorites");
    for (const auto& f : cfg.favorites) {
        cJSON_AddItemToArray(favs, cJSON_CreateString(f.c_str()));
    }

    cJSON* tabs = cJSON_AddObjectToObject(root.get(), "tabFilters");
    for (const auto& kv : cfg.tabFilters) {
        cJSON* obj = cJSON_CreateObject();
        cJSON_AddStringToObject(obj, "region", kv.second.region.c_str());
        cJSON_AddNumberToObject(obj, "minFwMax", kv.second.minFwMax);
        cJSON_AddBoolToObject(obj, "showBlockedFw", kv.second.showBlockedFw);
        cJSON_AddBoolToObject(obj, "backportOnly", kv.second.backportOnly);
        cJSON_AddNumberToObject(obj, "onlineMode", static_cast<int>(kv.second.onlineMode));
        cJSON_AddBoolToObject(obj, "hideInstalled", kv.second.hideInstalled);
        cJSON_AddNumberToObject(obj, "sizeMode", static_cast<int>(kv.second.sizeMode));
        cJSON_AddNumberToObject(obj, "sortField", static_cast<int>(kv.second.sortField));
        cJSON_AddBoolToObject(obj, "sortAscending", kv.second.sortAscending);
        cJSON_AddItemToObject(tabs, kv.first.c_str(), obj);
    }

    char* text = cJSON_Print(root.get());
    if (!text) {
        return false;
    }
    const bool ok = WriteWholeFile(path, std::string(text) + "\n");
    cJSON_free(text);
    return ok;
}

TabFilterConfig& GetTabFilter(AppConfig& cfg, const std::string& tabName) {
    return cfg.tabFilters[tabName];
}

} // namespace smkd
