// modloader/logic.hpp
// C++17 / Mod loader core: installed game scan, mod scan, GoldHEN plugins.ini + file install / PS4 + Host
#pragma once

#include <string>
#include <vector>

namespace smkd::ml {

struct Paths {
    std::string dataRoot = "/data";
    std::string homeDir = "/data/SmackdModLoader";
    std::string modsDir = "/data/SmackdModLoader/mods";
    std::string goldhenDir = "/data/GoldHEN";
    std::string userAppmeta = "/user/appmeta";
    std::string privAppmeta = "/system_data/priv/appmeta";

    std::string pluginsDir() const { return goldhenDir + "/plugins"; }
    std::string pluginsIni() const { return goldhenDir + "/plugins.ini"; }
};

struct GameEntry {
    std::string titleId;
    std::string name;
    std::string version;
    int modCount = 0;
    int enabledCount = 0;
};

struct ModEntry {
    std::string id;          // folder name or file name inside mods/<TITLEID>/
    std::string name;        // display name
    std::string version;     // optional version.txt
    std::string pluginSrc;   // source .sprx/.prx path
    std::string pluginName;  // file name copied into /data/GoldHEN/plugins/
    bool hasData = false;    // optional data/ folder copied into /data/
    std::string dataSrc;
    bool enabled = false;    // listed (and not disabled) under [TITLEID] in plugins.ini
};

std::string Trim(const std::string& s);
bool IsValidTitleId(const std::string& s);
bool IsGameTitleId(const std::string& s);
bool IsPluginFileName(const std::string& s);

// Sony PSF/param.sfo string fields. Any output pointer may be null.
bool ParseSfoFields(const std::string& bytes, std::string* outTitle, std::string* outAppVer, std::string* outCategory);

std::vector<GameEntry> ScanGames(const Paths& paths);
std::vector<ModEntry> ScanMods(const Paths& paths, const std::string& titleId);

// Copies the plugin (and data/ if present) and rewrites only the [titleId] section of plugins.ini.
bool SetModEnabled(const Paths& paths, const std::string& titleId,
                   const std::vector<ModEntry>& mods, const std::string& modId,
                   bool enable, std::string& outErr);

} // namespace smkd::ml
