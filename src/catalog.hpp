// src/catalog.hpp
// C++17 / Lean jsmn arena catalog parser, packed disk sidecars, slab-backed entries, merge/dedupe, search / PS4 + Host / SmackdLibrary target
#pragma once

#include "arena.hpp"
#include "config.hpp"
#include "sources.hpp"
#include "updates_eval.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace smkd {

enum class OnlineState : uint8_t {
    Unknown = 0,
    Offline,
    Risky
};

// Fixed-size, zero-heap-allocation resident entry (~144 bytes); variable strings live in StringSlab.
struct CatalogEntry {
    static constexpr uint8_t kMaxGenres = 4;
    static constexpr uint8_t kMaxSources = 4;

    PackedTitleId titleId;
    char version[12]{};
    char sizeText[12]{};

    uint16_t categoryId = 0;
    uint16_t regionId = 0;
    uint16_t urlPrefixId = 0;
    uint16_t coverPrefixId = 0;
    uint16_t sidecarFileId = 0;
    uint16_t genreIds[kMaxGenres]{};
    uint16_t sourceIds[kMaxSources]{};

    uint8_t genreCount = 0;
    uint8_t sourceCount = 0;
    OnlineState online = OnlineState::Unknown;
    uint8_t flags = 0; // bit0=backport, bit1=installed, bit2=favorite, bit3=hasSidecar

    uint32_t sidecarOffset = 0;
    uint32_t minFwX100 = 0;
    int32_t versionKey = -1;
    int16_t topPriority = 0;
    uint16_t reserved = 0;

    uint64_t sizeBytes = 0;
    uint64_t releaseKey = 0;

    StrRef urlSuffix;
    StrRef nameRef;
    StrRef foldedNameRef;
    StrRef coverSuffix;
    StrRef contentIdRef;
    StrRef sha256Ref;

    bool Backport() const { return (flags & 0x01u) != 0; }
    bool Installed() const { return (flags & 0x02u) != 0; }
    bool Favorite() const { return (flags & 0x04u) != 0; }
    bool HasSidecar() const { return (flags & 0x08u) != 0; }

    void SetBackport(bool v) { flags = v ? (flags | 0x01u) : (flags & ~0x01u); }
    void SetInstalled(bool v) { flags = v ? (flags | 0x02u) : (flags & ~0x02u); }
    void SetFavorite(bool v) { flags = v ? (flags | 0x04u) : (flags & ~0x04u); }
    void SetHasSidecar(bool v) { flags = v ? (flags | 0x08u) : (flags & ~0x08u); }

    double MinFw() const { return static_cast<double>(minFwX100) / 100.0; }
    void SetMinFw(double fw) {
        minFwX100 = (fw > 0.0 && fw < 100.0) ? static_cast<uint32_t>(fw * 100.0 + 0.5) : 0u;
    }

    void SetVersion(const char* v) {
        std::snprintf(version, sizeof(version), "%s", (v && v[0]) ? v : "00.00");
    }

    void AddGenreId(uint16_t gid) {
        if (gid != 0 && genreCount < kMaxGenres) {
            genreIds[genreCount++] = gid;
        }
    }

    void AddSourceId(uint16_t sid) {
        if (sid == 0) return;
        for (uint8_t i = 0; i < sourceCount; ++i) {
            if (sourceIds[i] == sid) return;
        }
        if (sourceCount < kMaxSources) {
            sourceIds[sourceCount++] = sid;
        }
    }
};

struct TitleSidecar {
    std::string description;
    std::vector<std::string> screenshots; // capped at 4 URLs
};

struct TitleIndexRow {
    PackedTitleId titleId;
    uint32_t entryIdx = 0;
};

struct ParseResult {
    bool ok = false;
    size_t parsedCount = 0;
    size_t skippedCount = 0;
    std::string error;
    std::vector<CatalogEntry> entries;
    StringSlab slab;
};

struct CatalogSnapshot {
    std::vector<CatalogEntry> entries;
    StringSlab slab;
    StringInterner interner;
    std::vector<CatalogSource> sources;
    std::vector<TitleIndexRow> byTitleId; // sorted by titleId for O(log N) binary lookup
    std::unordered_map<std::string, std::vector<uint32_t>> byCategory;
    bool anyStaleCache = false;
    bool allFailed = false;
    std::string errorBanner;
    uint64_t versionSeq = 0;

    const char* EntryNameCStr(const CatalogEntry& e) const { return slab.CStr(e.nameRef); }
    std::string EntryName(const CatalogEntry& e) const { return slab.Copy(e.nameRef); }
    std::string_view EntryFoldedName(const CatalogEntry& e) const { return slab.View(e.foldedNameRef); }
    std::string EntryUrl(const CatalogEntry& e) const {
        return ResolveInternedUrl(interner, slab, e.urlPrefixId, e.urlSuffix);
    }
    std::string EntryCoverUrl(const CatalogEntry& e) const {
        return ResolveInternedUrl(interner, slab, e.coverPrefixId, e.coverSuffix);
    }
    std::string EntryContentId(const CatalogEntry& e) const { return slab.Copy(e.contentIdRef); }
    std::string EntrySha256(const CatalogEntry& e) const { return slab.Copy(e.sha256Ref); }
};

struct QueryResult {
    static constexpr size_t kRenderCap = 200;
    std::vector<size_t> indices; // capped at kRenderCap (200)
    size_t totalMatches = 0;
};

std::string FoldAccentLower(const std::string& input);
const char* OnlineBadgeText(OnlineState s);

// Parses one source JSON document using jsmn + a single BumpArena (64 MB hard ceiling).
// Descriptions and <=4 screenshot URLs are packed sequentially to disk sidecarDir/sc_<hash>.bin (zero resident RAM).
ParseResult ParseSourceJson(const std::string& jsonText,
                            const CatalogSource& source,
                            StringInterner& interner,
                            size_t arenaCeiling = BumpArena::kDefaultCeiling,
                            const std::string& sidecarDir = "");

// Lazy sidecar loader called only on Detail open. Supports packed .bin offset records or legacy <TID>.json.
bool LoadTitleSidecar(const std::string& sidecarDir,
                      const StringInterner& interner,
                      const CatalogEntry& entry,
                      TitleSidecar& out);

std::shared_ptr<CatalogSnapshot> MergeAndIndexCatalog(std::vector<ParseResult>& perSourceResults,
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
