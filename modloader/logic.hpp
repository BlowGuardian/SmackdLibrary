// modloader/logic.hpp
// C++17 / Mod loader core: installed game scan, mod scan, meta.ini tags, GoldHEN plugins.ini / PS4 + Host
#pragma once

#include <string>
#include <vector>

namespace smkd::ml {

struct Paths {
    std::string dataRoot = "/data";
    std::string homeDir = "/data/SmackdModLoader";
    std::string modsDir = "/data/SmackdModLoader/mods";
    std::string goldhenDir = "/data/GoldHEN";
    std::string userDownload = "/user/download";
    std::string userAppmeta = "/user/appmeta";
    std::string privAppmeta = "/system_data/priv/appmeta";

    std::string pluginsDir() const { return goldhenDir + "/plugins"; }
    std::string pluginsIni() const { return goldhenDir + "/plugins.ini"; }
    // Correct SHA-256 per plugin file name (pack manifest copied from the PKG).
    std::string hashManifest() const { return homeDir + "/plugin_hashes.txt"; }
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
    std::string name;        // display name (meta.ini name > folder/file name)
    std::string version;     // meta.ini version > version.txt
    std::string pluginSrc;   // source .sprx/.prx path
    std::string pluginName;  // file name copied into /data/GoldHEN/plugins/
    bool hasData = false;    // optional data/ folder copied into /data/
    std::string dataSrc;
    bool enabled = false;    // listed (and not disabled) under [TITLEID] in plugins.ini
    std::string mode = "both"; // "story", "online", "both", "tool"
    std::string desc;        // meta.ini description
    std::string openKey;     // meta.ini open combo (for example "L1 + Circle")
    std::string controls;    // controls.txt + meta.ini controls (shown in the app controls panel)
    std::string author;      // meta.ini author
    bool hasMeta = false;    // meta.ini was read
};

// Filter tabs in the app: ALL, STORY ONLY, ONLINE, TOOLS.
enum class ModFilter { All = 0, StoryOnly, Online, Tools };
constexpr int kModFilterCount = 4;

const char* ModeLabel(const std::string& mode);   // STORY MODE ONLY / ONLINE SUPPORTED / STORY + ONLINE / TOOL
bool ModMatchesFilter(const ModEntry& mod, ModFilter filter);

std::string Trim(const std::string& s);
bool IsValidTitleId(const std::string& s);
bool IsGameTitleId(const std::string& s);
bool IsGlobalTitleId(const std::string& s);
bool IsGtaTitleId(const std::string& s);
bool IsFortniteTitleId(const std::string& s);
bool IsPluginFileName(const std::string& s);

// Sony PSF/param.sfo string fields. Any output pointer may be null.
bool ParseSfoFields(const std::string& bytes, std::string* outTitle, std::string* outAppVer, std::string* outCategory);

std::vector<GameEntry> ScanGames(const Paths& paths);
// Scans mods/<titleId>/. For GTA V title IDs (US/EU/JP) it also looks in the other GTA
// folders under mods/ so one shared mod pack works for every region.
std::vector<ModEntry> ScanMods(const Paths& paths, const std::string& titleId);

// Copies the plugin (and data/ if present) and rewrites only the [titleId] section of plugins.ini.
// Before copying, the mod file is checked against the pack manifest (hashManifest()) when the
// file name is listed there. Old or broken mod files are refused with a clear error.
// exclusive=true turns every other mod OFF. helperPluginPath (optional) is always owned by
// this app: its old line is removed. It is written back only when enableHelper=true and at
// least one mod is enabled (for example SmackdNotify.prx).
bool SetModEnabled(const Paths& paths, const std::string& titleId,
                   const std::vector<ModEntry>& mods, const std::string& modId,
                   bool enable, std::string& outErr,
                   bool exclusive = false,
                   const std::string& helperPluginPath = std::string(),
                   bool enableHelper = true);

// Recursively copies a folder (files only, symlinks skipped). Used for the bundled #Get Smackd menu.
bool CopyDirectoryTree(const std::string& src, const std::string& dst);

// Deletes Fortnite HWID tracking download0*.dat files under /user/download/<TID>/
// across all Fortnite regions (US/EU/JP + activeTitleId).
bool UnbanFortniteHwid(const Paths& paths, const std::string& activeTitleId,
                       std::string& outDetails, std::string& outErr);

// Decompresses and extracts a .tar.gz archive into dstDir (blocks path traversal and symlinks).
bool ExtractTarGz(const std::string& targzBytes, const std::string& dstDir, std::string& outErr);
bool ExtractTarGzFile(const std::string& gzPath, const std::string& dstDir, std::string& outErr);

} // namespace smkd::ml
