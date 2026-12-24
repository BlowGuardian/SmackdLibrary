// src/errors.hpp
// C++17 / Unified error taxonomy for UI and smackd.log / PS4 + Host / SmackdLibrary target
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

namespace smkd {

enum class ErrorCategory {
    None = 0,
    Network,
    Disk,
    Hash,
    BgftCode,
    Permission
};

inline const char* ErrorCategoryLabel(ErrorCategory cat) {
    switch (cat) {
        case ErrorCategory::None: return "OK";
        case ErrorCategory::Network: return "NETWORK";
        case ErrorCategory::Disk: return "DISK";
        case ErrorCategory::Hash: return "HASH";
        case ErrorCategory::BgftCode: return "BGFT";
        case ErrorCategory::Permission: return "PERMISSION";
    }
    return "ERROR";
}

inline std::string FormatHexCode(int rc) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(rc));
    return buf;
}

} // namespace smkd
