// src/main.cpp
// C++17 / Thin entry point: preload assets, escape sandbox, launch app loop / PS4 + Host / SmackdLibrary target
#include "app.hpp"
#include "log.hpp"
#include "system.hpp"

#include <csignal>
#include <string>

namespace {
constexpr const char* kDataDir = "/data/SmackdLibrary";
constexpr const char* kUserDataDir = "/user/data/SmackdLibrary";
} // namespace

int main() {
    std::signal(SIGPIPE, SIG_IGN);
    smkd::LogInit();
    smkd::LogMessage(smkd::LogLevel::Info, "SmackdLibrary v01.00 starting (#Get Smackd)");

    smkd::SystemAssets assets;
    smkd::PreloadAppAssets("/app0", assets);

    if (!smkd::EscapeSandbox()) {
        smkd::LogMessage(smkd::LogLevel::Warn, "Running without sandbox escape");
    }

    smkd::EnsureDirectoryTree(std::string(kDataDir) + "/cache");
    smkd::EnsureDirectoryTree(std::string(kDataDir) + "/covers");
    smkd::EnsureDirectoryTree(std::string(kUserDataDir) + "/downloads");
    smkd::LogEnableFile(std::string(kDataDir) + "/smackd.log");

    if (!assets.caBundlePem.empty()) {
        smkd::WriteWholeFile(std::string(kDataDir) + "/cacert.pem", assets.caBundlePem);
    }

    const int rc = smkd::RunApplication(assets);
    smkd::ExitApplication(rc);
}
