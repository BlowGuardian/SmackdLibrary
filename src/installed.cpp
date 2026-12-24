// src/installed.cpp
// C++17 / Installed PS4 title enumeration (/user/appmeta + param.json + param.sfo + AppInstUtil) / PS4 + Host / SmackdLibrary target
#include "installed.hpp"
#include "mods.hpp"
#include "system.hpp"
#include "updates_eval.hpp"
#include "cJSON.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <dirent.h>
#include <memory>
#include <unordered_set>

#ifdef __ORBIS__
extern "C" {
int sceAppInstUtilAppGetSize(const char* titleId, uint64_t* size);
}
#endif

namespace smkd {
namespace {

uint16_t ReadU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

std::string ReadJsonTitleName(const std::string& jsonPath) {
    std::string raw;
    if (!ReadWholeFile(jsonPath, raw)) return {};
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(
        cJSON_ParseWithLength(raw.c_str(), raw.size()), cJSON_Delete);
    if (!root || !cJSON_IsObject(root.get())) return {};

    const char* keys[4] = {"title", "titleName", "name", "TITLE"};
    for (const char* k : keys) {
        const cJSON* it = cJSON_GetObjectItemCaseSensitive(root.get(), k);
        if (cJSON_IsString(it) && it->valuestring && it->valuestring[0]) {
            return it->valuestring;
        }
    }
    return {};
}

bool HasAnyCheatForTitle(const std::string& titleId, const std::string& goldhenRoot) {
    const char* subDirs[3] = {"json", "shn", "mc4"};
    for (const char* sd : subDirs) {
        const std::string dirPath = goldhenRoot + "/cheats/" + sd;
        DIR* d = opendir(dirPath.c_str());
        if (!d) continue;
        bool found = false;
        while (struct dirent* ent = readdir(d)) {
            if (std::strncmp(ent->d_name, titleId.c_str(), titleId.size()) == 0) {
                found = true;
                break;
            }
        }
        closedir(d);
        if (found) return true;
    }
    return false;
}

void ScanOneRoot(const std::string& root,
                 const std::string& userAppmeta,
                 const std::string& privAppmeta,
                 const std::string& goldhenRoot,
                 const CatalogSnapshot* catalog,
                 std::unordered_set<std::string>& seen,
                 std::vector<InstalledTitle>& out) {
    DIR* d = opendir(root.c_str());
    if (!d) return;
    while (struct dirent* ent = readdir(d)) {
        if (ent->d_name[0] == '.') continue;
        PackedTitleId tid;
        if (!TryPackTitleId(ent->d_name, std::strlen(ent->d_name), tid)) continue;
        if (std::strlen(ent->d_name) != 9) continue; // skip external/subfolders unless exact TID
        if (!seen.insert(tid.CStr()).second) continue;

        const std::string base = root + "/" + tid.CStr();
        InstalledTitle item;
        item.titleId = tid.CStr();
        item.folderPath = "/user/app/" + item.titleId;
        item.version = ReadInstalledTitleVersion(item.titleId, userAppmeta, privAppmeta);
        if (item.version.empty()) item.version = "01.00";

        item.name = ReadJsonTitleName(base + "/param.json");
        std::string sfoRaw;
        if (ReadWholeFile(base + "/param.sfo", sfoRaw)) {
            std::string sfoTitle, sfoVer;
            if (ParseParamSfoBasic(sfoRaw, sfoTitle, sfoVer)) {
                if (item.name.empty() && !sfoTitle.empty()) item.name = sfoTitle;
                if (item.version == "01.00" && !sfoVer.empty()) item.version = sfoVer;
            }
        }

#ifdef __ORBIS__
        uint64_t appSz = 0;
        if (sceAppInstUtilAppGetSize(item.titleId.c_str(), &appSz) >= 0) {
            item.sizeBytes = appSz;
        }
#endif

        if (catalog) {
            const auto matches = GetLinkedIndicesByCategory(*catalog, item.titleId, "games");
            if (!matches.empty()) {
                const CatalogEntry& ce = catalog->entries[matches[0]];
                if (item.name.empty()) item.name = catalog->EntryName(ce);
                if (item.sizeBytes == 0) item.sizeBytes = ce.sizeBytes;
                item.hasCatalogMatch = true;
            }
            const auto upds = GetLinkedIndicesByCategory(*catalog, item.titleId, "updates");
            for (size_t uidx : upds) {
                const long vk = ParseVersionKey(item.version);
                if (catalog->entries[uidx].versionKey > vk) {
                    item.updateNeeded = true;
                    break;
                }
            }
        }
        if (item.name.empty()) {
            item.name = item.titleId;
        }
        item.hasModInstalled = IsModInstalledOnDisk(item.titleId, goldhenRoot);
        item.hasCheatInstalled = HasAnyCheatForTitle(item.titleId, goldhenRoot);
        out.push_back(std::move(item));
    }
    closedir(d);
}

} // namespace

bool ParseParamSfoBasic(const std::string& sfoBytes, std::string& outTitle, std::string& outVersion) {
    outTitle.clear();
    outVersion.clear();
    if (sfoBytes.size() < 20) return false;
    const auto* b = reinterpret_cast<const uint8_t*>(sfoBytes.data());
    if (b[0] != 0x00 || b[1] != 'P' || b[2] != 'S' || b[3] != 'F') return false;

    const uint32_t keyOff = ReadU32LE(b + 8);
    const uint32_t dataOff = ReadU32LE(b + 12);
    const uint32_t count = ReadU32LE(b + 16);
    if (20ull + count * 16ull > sfoBytes.size()) return false;

    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* ent = b + 20 + i * 16;
        const uint16_t kRel = ReadU16LE(ent);
        const uint16_t fmt = ReadU16LE(ent + 2);
        const uint32_t len = ReadU32LE(ent + 4);
        const uint32_t vRel = ReadU32LE(ent + 12);
        const size_t kAbs = static_cast<size_t>(keyOff) + kRel;
        const size_t vAbs = static_cast<size_t>(dataOff) + vRel;
        if (kAbs >= sfoBytes.size() || vAbs + len > sfoBytes.size()) continue;
        if (fmt != 0x0204 && fmt != 0x0004) continue; // UTF-8 string types

        const std::string key(reinterpret_cast<const char*>(b + kAbs));
        std::string val(reinterpret_cast<const char*>(b + vAbs), len);
        while (!val.empty() && val.back() == '\0') val.pop_back();
        if (key == "TITLE") outTitle = val;
        else if (key == "APP_VER" || key == "VERSION") {
            if (outVersion.empty() || key == "APP_VER") outVersion = val;
        }
    }
    return !outTitle.empty() || !outVersion.empty();
}

std::vector<InstalledTitle> ScanInstalledTitles(const CatalogSnapshot* catalog,
                                                const std::string& userAppmeta,
                                                const std::string& privAppmeta,
                                                const std::string& goldhenRoot) {
    std::vector<InstalledTitle> out;
    std::unordered_set<std::string> seen;
    ScanOneRoot(userAppmeta, userAppmeta, privAppmeta, goldhenRoot, catalog, seen, out);
    ScanOneRoot(userAppmeta + "/external", userAppmeta, privAppmeta, goldhenRoot, catalog, seen, out);
    ScanOneRoot(privAppmeta, userAppmeta, privAppmeta, goldhenRoot, catalog, seen, out);
    std::sort(out.begin(), out.end(), [](const InstalledTitle& a, const InstalledTitle& b) {
        return a.name < b.name;
    });
    return out;
}

} // namespace smkd
