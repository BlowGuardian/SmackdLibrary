// src/updates_eval.cpp
// C++17 / Installed title version detection and per-update state evaluation / PS4 + Host / SmackdLibrary target
#include "updates_eval.hpp"
#include "system.hpp"
#include "cJSON.h"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <sys/stat.h>

namespace smkd {
namespace {

bool DirExists(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool ReadSfoString(const std::string& path, const char* keyWanted, std::string& out) {
    std::string data;
    if (!ReadWholeFile(path, data) || data.size() < 20 || std::memcmp(data.data(), "\0PSF", 4) != 0) {
        return false;
    }
    auto u32 = [&](size_t off) -> uint32_t {
        if (off + 4 > data.size()) return 0;
        const auto* p = reinterpret_cast<const unsigned char*>(data.data() + off);
        return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
    };
    auto u16 = [&](size_t off) -> uint32_t {
        if (off + 2 > data.size()) return 0;
        const auto* p = reinterpret_cast<const unsigned char*>(data.data() + off);
        return p[0] | (p[1] << 8);
    };

    const uint32_t keyTable = u32(8);
    const uint32_t dataTable = u32(12);
    const uint32_t count = u32(16);
    for (uint32_t i = 0; i < count && i < 256; ++i) {
        const size_t ent = 20 + static_cast<size_t>(i) * 16;
        if (ent + 16 > data.size()) break;
        const size_t kOff = keyTable + u16(ent);
        const uint32_t len = u32(ent + 4);
        const size_t vOff = dataTable + u32(ent + 12);
        if (kOff >= data.size() || vOff + len > data.size()) continue;
        if (std::strcmp(data.c_str() + kOff, keyWanted) == 0) {
            out.assign(data.data() + vOff, len);
            while (!out.empty() && out.back() == '\0') out.pop_back();
            return true;
        }
    }
    return false;
}

} // namespace

long ParseVersionKey(const std::string& version) {
    const char* p = version.c_str();
    while (*p && !std::isdigit(static_cast<unsigned char>(*p))) {
        ++p;
    }
    if (!*p) {
        return -1;
    }
    char* end = nullptr;
    const long major = std::strtol(p, &end, 10);
    if (major < 0 || major > 999) {
        return -1;
    }
    long minor = 0;
    if (end && *end == '.' && std::isdigit(static_cast<unsigned char>(end[1]))) {
        const int d1 = end[1] - '0';
        const int d2 = std::isdigit(static_cast<unsigned char>(end[2])) ? (end[2] - '0') : 0;
        minor = d1 * 10 + d2;
    }
    return major * 100 + minor;
}

double ParseFwValue(const std::string& fwText) {
    const char* p = fwText.c_str();
    while (*p && !std::isdigit(static_cast<unsigned char>(*p))) {
        ++p;
    }
    if (!*p) {
        return 0.0;
    }
    const double v = std::strtod(p, nullptr);
    return (v > 0.0 && v < 100.0) ? v : 0.0;
}

const char* UpdateVerdictLabel(UpdateVerdict v) {
    switch (v) {
        case UpdateVerdict::Needed: return "Needed";
        case UpdateVerdict::Installed: return "Installed";
        case UpdateVerdict::NotNeeded: return "Not Needed";
        case UpdateVerdict::Backport: return "Backport";
        case UpdateVerdict::Blocked: return "Blocked";
    }
    return "?";
}

std::string ReadInstalledTitleVersion(const std::string& titleId,
                                      const std::string& userAppmetaRoot,
                                      const std::string& privAppmetaRoot) {
    if (titleId.size() < 9) {
        return "";
    }
    // 1. /user/appmeta/<TITLEID>/param.json
    std::string rawJson;
    if (ReadWholeFile(userAppmetaRoot + "/" + titleId + "/param.json", rawJson)) {
        std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_ParseWithLength(rawJson.c_str(), rawJson.size()), cJSON_Delete);
        if (root && cJSON_IsObject(root.get())) {
            for (const char* k : {"appVersion", "APP_VER", "version", "contentVersion"}) {
                const cJSON* it = cJSON_GetObjectItemCaseSensitive(root.get(), k);
                if (cJSON_IsString(it) && it->valuestring && it->valuestring[0] != '\0') {
                    return it->valuestring;
                }
            }
        }
    }
    // 2. Fallback to binary param.sfo in /system_data/priv/appmeta or /user/appmeta
    std::string ver;
    if (ReadSfoString(privAppmetaRoot + "/" + titleId + "/param.sfo", "APP_VER", ver)) {
        return ver;
    }
    if (ReadSfoString(userAppmetaRoot + "/" + titleId + "/param.sfo", "APP_VER", ver)) {
        return ver;
    }
    return "";
}

bool IsTitleInstalledOnDisk(const std::string& titleId,
                            const std::string& userAppRoot,
                            const std::string& extAppRoot) {
    if (titleId.size() < 9) {
        return false;
    }
    return DirExists(userAppRoot + "/" + titleId) || DirExists(extAppRoot + "/" + titleId);
}

bool IsDlcInstalledOnDisk(const std::string& titleId,
                          const std::string& label,
                          const std::string& addcontRoot,
                          const std::string& extAddcontRoot) {
    if (titleId.size() < 9 || label.empty()) {
        return false;
    }
    return DirExists(addcontRoot + "/" + titleId + "/" + label) ||
           DirExists(extAddcontRoot + "/" + titleId + "/" + label);
}

std::vector<UpdateEvaluation> EvaluateUpdatesForTitle(const std::vector<UpdateCandidate>& candidates,
                                                      double consoleFw,
                                                      const std::string& baseCatalogVersion,
                                                      const std::string& installedVersion) {
    const size_t n = candidates.size();
    std::vector<UpdateEvaluation> out(n);
    const long installedKey = installedVersion.empty() ? -1 : ParseVersionKey(installedVersion);
    const long baseKey = baseCatalogVersion.empty() ? -1 : ParseVersionKey(baseCatalogVersion);

    long highestUsableVer = -1;
    std::vector<bool> usable(n, false);

    for (size_t i = 0; i < n; ++i) {
        out[i].entryIndex = candidates[i].entryIndex;
        out[i].versionKey = ParseVersionKey(candidates[i].version);

        const bool fwBlocked = (consoleFw > 0.0 && candidates[i].minFw > consoleFw + 0.001 && !candidates[i].backport);
        if (fwBlocked) {
            out[i].verdict = UpdateVerdict::Blocked;
            continue;
        }
        if (installedKey >= 0 && out[i].versionKey >= 0 && out[i].versionKey <= installedKey) {
            out[i].verdict = UpdateVerdict::Installed;
            continue;
        }
        if (baseKey >= 0 && out[i].versionKey >= 0 && out[i].versionKey <= baseKey) {
            out[i].verdict = UpdateVerdict::NotNeeded;
            continue;
        }
        usable[i] = true;
        if (out[i].versionKey > highestUsableVer) {
            highestUsableVer = out[i].versionKey;
        }
    }

    // PS4 updates are cumulative: only the highest usable version is Needed / Backport.
    bool pickedNonBackport = false;
    for (size_t i = 0; i < n; ++i) {
        if (!usable[i]) {
            continue;
        }
        if (highestUsableVer >= 0 && out[i].versionKey >= 0 && out[i].versionKey < highestUsableVer) {
            out[i].verdict = UpdateVerdict::NotNeeded;
            continue;
        }
        if (!candidates[i].backport && !pickedNonBackport) {
            out[i].verdict = UpdateVerdict::Needed;
            pickedNonBackport = true;
        } else if (candidates[i].backport) {
            out[i].verdict = UpdateVerdict::Backport;
        } else {
            out[i].verdict = UpdateVerdict::NotNeeded;
        }
    }
    return out;
}

} // namespace smkd
