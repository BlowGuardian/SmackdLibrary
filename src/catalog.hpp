// src/catalog.hpp
// C++17 / Lean jsmn arena catalog parser, lazy sidecars, merge/dedupe, search, and worker / PS4 + Host / SmackdLibrary target
#pragma once

#include "arena.hpp"
#include "config.hpp"
#include "sources.hpp"
#include "updates_eval.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace smkd {

enum class OnlineState : uint8_t {
    Unknown = 0,
    Offline,
    Risky
};

struct CatalogEntry {
    PackedTitleId titleId;
    uint16_t categoryId = 0;
    uint16_t regionId = 0;
    std::vector<uint16_t> genreIds;
    std::vector<uint16_t> sourceIds;

    std::string url;
    std::string name;
    std::string foldedName; // pre-folded lowercase + accent-stripped at index time
    std::string version;
    std::string release;
    std::string coverUrl;
    std::string contentId;
    std::string sha256;     // optional package sha256 when provided by catalog
    char sizeText[16]{};

    uint64_t sizeBytes = 0;
    double minFw = 0.0;
    long versionKey = -1;
    uint64_t releaseKey = 0;
    int topPriority = 0;

    bool backport = false;
    bool installed = false;
    bool favorite = false;
    bool hasSidecar = false; // description & up to 4 screenshots stored lazily on disk
    OnlineState online = OnlineState::Unknown;
};

struct TitleSidecar {
    std::string description;
    std::vector<std::string> screenshots; // capped at 4 URLs
};

struct ParseResult {
    bool ok = false;
    size_t parsedCount = 0;
    size_t skippedCount = 0;
    std::string error;
    std::vector<CatalogEntry> entries;
};

struct CatalogSnapshot {
    std::vector<CatalogEntry> entries;
    StringInterner interner;
    std::vector<CatalogSource> sources;
    std::unordered_map<std::string, std::vector<size_t>> byTitleId;
    std::unordered_map<std::string, std::vector<size_t>> byCategory;
    bool anyStaleCache = false;
    bool allFailed = false;
    std::string errorBanner;
    uint64_t versionSeq = 0;
};

struct QueryResult {
    static constexpr size_t kRenderCap = 200;
    std::vector<size_t> indices; // capped at kRenderCap (200)
    size_t totalMatches = 0;
};

std::string FoldAccentLower(const std::string& input);
const char* OnlineBadgeText(OnlineState s);

// Parses one source JSON document using jsmn + a single BumpArena (64 MB hard ceiling).
// Optional sidecarDir writes descriptions + <=4 screenshots to disk lazily instead of keeping them in RAM.
ParseResult ParseSourceJson(const std::string& jsonText,
                            const CatalogSource& source,
                            StringInterner& interner,
                            size_t arenaCeiling = BumpArena::kDefaultCeiling,
                            const std::string& sidecarDir = "");

bool LoadTitleSidecar(const std::string& sidecarDir, const std::string& titleId, TitleSidecar& out);

std::shared_ptr<CatalogSnapshot> MergeAndIndexCatalog(std::vector<std::vector<CatalogEntry>>& perSourceEntries,
                                                      const std::vector<CatalogSource>& sources,
                                                      StringInterner& interner,
                                                      double consoleFw,
                                                      const std::vector<std::string>& favorites,
                                                      uint64_t versionSeq);

QueryResult QueryCatalog(const CatalogSnapshot& snap,
                         const std::string& category,
                         const TabFilterConfig& filter,
                         const std::string& searchQuery,
                         double consoleFw);

std::vector<size_t> GetLinkedIndicesByCategory(const CatalogSnapshot& snap,
                                               const std::string& titleId,
                                               const std::string& category);

class CatalogEngine {
public:
    CatalogEngine() = default;
    ~CatalogEngine();

    CatalogEngine(const CatalogEngine&) = delete;
    CatalogEngine& operator=(const CatalogEngine&) = delete;

    void StartRefresh(const std::vector<CatalogSource>& sources,
                      const std::string& cacheDir,
                      const std::string& caFile,
                      double consoleFw,
                      const std::vector<std::string>& favorites);

    bool IsLoading() const { return loading_.load(); }
    std::shared_ptr<const CatalogSnapshot> Snapshot() const;
    void SetSnapshot(std::shared_ptr<const CatalogSnapshot> snap);

private:
    std::atomic<bool> loading_{false};
    std::atomic<bool> cancel_{false};
    std::atomic<uint64_t> seq_{0};
    mutable std::mutex mutex_;
    std::shared_ptr<const CatalogSnapshot> snapshot_;
    std::thread worker_;
};

} // namespace smkd
