// src/updates_eval.hpp
// C++17 / Installed title version detection and per-update state evaluation / PS4 + Host / SmackdLibrary target
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace smkd {

enum class UpdateVerdict {
    Needed = 0,
    Installed,
    NotNeeded,
    Backport,
    Blocked
};

struct UpdateCandidate {
    size_t entryIndex = 0;
    std::string version;
    double minFw = 0.0;
    bool backport = false;
};

struct UpdateEvaluation {
    size_t entryIndex = 0;
    UpdateVerdict verdict = UpdateVerdict::NotNeeded;
    long versionKey = -1;
};

long ParseVersionKey(const std::string& version);
double ParseFwValue(const std::string& fwText);
const char* UpdateVerdictLabel(UpdateVerdict v);

// Reads installed APP_VER from /user/appmeta/<TID>/param.json, then param.sfo fallback.
std::string ReadInstalledTitleVersion(const std::string& titleId,
                                      const std::string& userAppmetaRoot = "/user/appmeta",
                                      const std::string& privAppmetaRoot = "/system_data/priv/appmeta");

bool IsTitleInstalledOnDisk(const std::string& titleId,
                            const std::string& userAppRoot = "/user/app",
                            const std::string& extAppRoot = "/mnt/ext0/user/app");

bool IsDlcInstalledOnDisk(const std::string& titleId,
                          const std::string& label,
                          const std::string& addcontRoot = "/user/addcont",
                          const std::string& extAddcontRoot = "/mnt/ext0/user/addcont");

std::vector<UpdateEvaluation> EvaluateUpdatesForTitle(const std::vector<UpdateCandidate>& candidates,
                                                      double consoleFw,
                                                      const std::string& baseCatalogVersion,
                                                      const std::string& installedVersion);

} // namespace smkd
