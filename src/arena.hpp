// src/arena.hpp
// C++17 / Single bump-region arena allocator, string interner, contiguous string slab, and packed Title ID / PS4 + Host / SmackdLibrary target
#pragma once

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace smkd {

// Fixed-size packed Title ID (e.g. CUSA12345), zero heap allocation per entry.
struct PackedTitleId {
    char chars[10]{}; // 9 chars + NUL

    bool Empty() const { return chars[0] == '\0'; }
    const char* CStr() const { return chars; }

    bool operator==(const PackedTitleId& o) const { return std::memcmp(chars, o.chars, 10) == 0; }
    bool operator!=(const PackedTitleId& o) const { return !(*this == o); }
    bool operator<(const PackedTitleId& o) const { return std::memcmp(chars, o.chars, 10) < 0; }
};

inline bool TryPackTitleId(const char* raw, size_t len, PackedTitleId& out) {
    out = PackedTitleId{};
    if (!raw || len == 0) {
        return false;
    }
    char cleaned[64];
    size_t n = 0;
    for (size_t i = 0; i < len && n < sizeof(cleaned); ++i) {
        unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c >= 'a' && c <= 'z') {
            cleaned[n++] = static_cast<char>(c - 'a' + 'A');
        } else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            cleaned[n++] = static_cast<char>(c);
        }
    }
    for (size_t i = 0; i + 9 <= n; ++i) {
        bool ok = true;
        for (size_t k = 0; k < 9 && ok; ++k) {
            const char ch = cleaned[i + k];
            ok = (k < 4) ? (ch >= 'A' && ch <= 'Z') : (ch >= '0' && ch <= '9');
        }
        if (ok) {
            std::memcpy(out.chars, cleaned + i, 9);
            out.chars[9] = '\0';
            return true;
        }
    }
    return false;
}

// Single contiguous bump region with a strict hard ceiling; freed wholesale.
class BumpArena {
public:
    static constexpr size_t kDefaultCeiling = 64ull * 1024ull * 1024ull; // 64 MB hard ceiling

    explicit BumpArena(size_t capacityBytes, size_t ceilingBytes = kDefaultCeiling)
        : ceiling_(ceilingBytes) {
        const size_t clamped = capacityBytes > ceiling_ ? ceiling_ : capacityBytes;
        if (clamped > 0) {
            buffer_ = static_cast<uint8_t*>(std::malloc(clamped));
            if (buffer_) {
                capacity_ = clamped;
            }
        }
    }

    ~BumpArena() {
        std::free(buffer_);
        buffer_ = nullptr;
        capacity_ = 0;
        offset_ = 0;
    }

    BumpArena(const BumpArena&) = delete;
    BumpArena& operator=(const BumpArena&) = delete;

    bool Valid() const { return buffer_ != nullptr; }
    size_t Used() const { return offset_; }
    size_t Capacity() const { return capacity_; }
    size_t Ceiling() const { return ceiling_; }

    void* Alloc(size_t bytes, size_t align = 8) {
        if (!buffer_ || bytes == 0) {
            return nullptr;
        }
        const size_t mask = align - 1;
        const size_t aligned = (offset_ + mask) & ~mask;
        if (aligned > capacity_ || bytes > capacity_ - aligned) {
            return nullptr;
        }
        void* ptr = buffer_ + aligned;
        offset_ = aligned + bytes;
        return ptr;
    }

    void Reset() { offset_ = 0; }

private:
    uint8_t* buffer_ = nullptr;
    size_t capacity_ = 0;
    size_t offset_ = 0;
    size_t ceiling_ = kDefaultCeiling;
};

// Interns repeated strings (region, category, genres, source ids, URL host prefixes) into uint16_t handles.
class StringInterner {
public:
    StringInterner() {
        Intern(""); // ID 0 is always empty string
    }

    uint16_t Intern(const std::string& s) {
        if (s.empty()) {
            return 0;
        }
        auto it = index_.find(s);
        if (it != index_.end()) {
            return it->second;
        }
        if (pool_.size() >= 65534) {
            return 0;
        }
        const uint16_t id = static_cast<uint16_t>(pool_.size());
        pool_.push_back(s);
        index_.emplace(pool_.back(), id);
        return id;
    }

    const std::string& Get(uint16_t id) const {
        if (id < pool_.size()) {
            return pool_[id];
        }
        return pool_[0];
    }

    const char* CStr(uint16_t id) const {
        return Get(id).c_str();
    }

    size_t Count() const { return pool_.size(); }

    void Clear() {
        pool_.clear();
        index_.clear();
        Intern("");
    }

private:
    std::vector<std::string> pool_;
    std::unordered_map<std::string, uint16_t> index_;
};

// Reference into a contiguous NUL-terminated StringSlab (zero per-string heap allocs).
struct StrRef {
    uint32_t off = 0;
    uint16_t len = 0;

    bool Empty() const { return off == 0 || len == 0; }
};

class StringSlab {
public:
    StringSlab() {
        data_.push_back('\0'); // offset 0 is empty C-string
    }

    StrRef Add(const char* s, size_t n) {
        if (!s || n == 0) {
            return {0, 0};
        }
        const size_t clamped = n > 65535 ? 65535 : n;
        const uint32_t off = static_cast<uint32_t>(data_.size());
        data_.insert(data_.end(), s, s + clamped);
        data_.push_back('\0');
        return {off, static_cast<uint16_t>(clamped)};
    }

    StrRef Add(const std::string& s) {
        return Add(s.data(), s.size());
    }

    StrRef Add(std::string_view sv) {
        return Add(sv.data(), sv.size());
    }

    const char* CStr(StrRef r) const {
        if (r.off == 0 || r.off >= data_.size()) {
            return "";
        }
        return data_.data() + r.off;
    }

    std::string Copy(StrRef r) const {
        if (r.off == 0 || r.len == 0 || static_cast<size_t>(r.off) + r.len > data_.size()) {
            return {};
        }
        return std::string(data_.data() + r.off, r.len);
    }

    std::string_view View(StrRef r) const {
        if (r.off == 0 || r.len == 0 || static_cast<size_t>(r.off) + r.len > data_.size()) {
            return {};
        }
        return std::string_view(data_.data() + r.off, r.len);
    }

    size_t Bytes() const { return data_.size(); }
    void Reserve(size_t bytes) { data_.reserve(bytes); }
    void ShrinkToFit() { data_.shrink_to_fit(); }
    void Clear() {
        data_.clear();
        data_.push_back('\0');
    }

private:
    std::vector<char> data_;
};

// Splits URL at directory boundary so scheme+host+path-prefix is interned once.
inline std::string InternUrlPrefix(const std::string& full, StringInterner& interner, uint16_t& outPrefixId) {
    if (full.empty()) {
        outPrefixId = 0;
        return {};
    }
    const size_t schemeEnd = full.find("://");
    if (schemeEnd == std::string::npos) {
        outPrefixId = 0;
        return full;
    }
    const size_t lastSlash = full.rfind('/');
    const size_t splitPos = (lastSlash != std::string::npos && lastSlash > schemeEnd + 2)
                                ? (lastSlash + 1)
                                : full.size();
    outPrefixId = interner.Intern(full.substr(0, splitPos));
    return full.substr(splitPos);
}

inline std::string ResolveInternedUrl(const StringInterner& interner, const StringSlab& slab,
                                      uint16_t prefixId, StrRef suffixRef) {
    const std::string& pfx = interner.Get(prefixId);
    const std::string_view sfx = slab.View(suffixRef);
    if (pfx.empty() && sfx.empty()) {
        return {};
    }
    std::string out;
    out.reserve(pfx.size() + sfx.size());
    out.append(pfx);
    out.append(sfx.data(), sfx.size());
    return out;
}

} // namespace smkd
