// src/queue.cpp
// C++17 / Persistent download & install queue, orphan .part cleanup, and BGFT 0x80990033 fallback / PS4 + Host / SmackdLibrary target
#include "queue.hpp"
#include "log.hpp"
#include "system.hpp"
#include "cJSON.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <dirent.h>
#include <memory>
#include <sys/stat.h>

namespace smkd {
namespace {

uint64_t FileSizeQuick(const std::string& path) {
    struct stat st{};
    return (stat(path.c_str(), &st) == 0 && st.st_size > 0) ? static_cast<uint64_t>(st.st_size) : 0;
}

bool EndsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace

const char* QueuePhaseLabel(QueuePhase p) {
    switch (p) {
        case QueuePhase::Queued: return "Queued";
        case QueuePhase::Downloading: return "Downloading";
        case QueuePhase::Verifying: return "Verifying";
        case QueuePhase::Installing: return "Installing";
        case QueuePhase::Paused: return "Paused";
        case QueuePhase::Completed: return "Completed";
        case QueuePhase::Failed: return "Failed";
        case QueuePhase::Cancelled: return "Cancelled";
    }
    return "?";
}

const char* QueueDestLabel(QueueDest d) {
    return d == QueueDest::Usb0 ? "USB0" : "Internal";
}

std::string QueueDestDir(QueueDest d, const std::string& internalRoot, const std::string& usbRoot) {
    return d == QueueDest::Usb0 ? usbRoot : internalRoot;
}

std::string SanitizePkgFilename(const std::string& titleId, const std::string& name) {
    std::string clean;
    clean.reserve(name.size());
    for (unsigned char c : name) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.') {
            clean.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            clean.push_back('_');
        }
        if (clean.size() >= 64) break;
    }
    if (clean.empty()) clean = "package";
    const std::string tid = titleId.empty() ? "SMKD00000" : titleId;
    return "[" + tid + "]_" + clean + ".pkg";
}

QueueManager::~QueueManager() {
    Shutdown();
}

void QueueManager::Init(const std::string& dataDir,
                        const std::string& caFile,
                        int maxConnections,
                        const std::string& internalDlDir,
                        const std::string& usbDlDir) {
    Shutdown();
    dataDir_ = dataDir;
    queueJsonPath_ = dataDir_ + "/queue.json";
    caFile_ = caFile;
    maxConnections_ = std::clamp(maxConnections, 1, 16);
    internalDlDir_ = internalDlDir;
    usbDlDir_ = usbDlDir;

    EnsureDirectoryTree(dataDir_);
    EnsureDirectoryTree(internalDlDir_);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        LoadQueueLocked();
        SaveQueueLocked();
    }
    CleanOrphanedPartFiles();

    stop_.store(false);
    started_ = true;
    worker_ = std::thread(&QueueManager::WorkerLoop, this);
}

void QueueManager::Shutdown() {
    if (!started_) return;
    stop_.store(true);
    activePause_.store(true);
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    SaveQueueLocked();
    started_ = false;
}

void QueueManager::SetHooks(QueueHooks hooks) {
    std::lock_guard<std::mutex> lock(mutex_);
    hooks_ = std::move(hooks);
}

void QueueManager::SetMaxConnections(int maxConns) {
    std::lock_guard<std::mutex> lock(mutex_);
    maxConnections_ = std::clamp(maxConns, 1, 16);
}

size_t QueueManager::CleanOrphanedPartFiles() {
    std::vector<std::string> keepParts;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& it : items_) {
            if (it.phase != QueuePhase::Completed && it.phase != QueuePhase::Cancelled && !it.localPath.empty()) {
                keepParts.push_back(it.localPath + ".part");
                keepParts.push_back(it.localPath + ".part.meta");
            }
        }
    }

    size_t removed = 0;
    for (const std::string& dir : {internalDlDir_, usbDlDir_}) {
        DIR* d = opendir(dir.c_str());
        if (!d) continue;
        while (dirent* ent = readdir(d)) {
            const std::string fname = ent->d_name;
            if (EndsWith(fname, ".part") || EndsWith(fname, ".part.meta")) {
                const std::string full = dir + "/" + fname;
                if (std::find(keepParts.begin(), keepParts.end(), full) == keepParts.end()) {
                    if (std::remove(full.c_str()) == 0) {
                        ++removed;
                        LogMessage(LogLevel::Info, "Cleaned orphaned part file: %s", full.c_str());
                    }
                }
            }
        }
        closedir(d);
    }
    return removed;
}

void QueueManager::LoadQueueLocked() {
    items_.clear();
    nextId_ = 1;
    std::string raw;
    if (!ReadWholeFile(queueJsonPath_, raw)) {
        return;
    }
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_ParseWithLength(raw.c_str(), raw.size()), cJSON_Delete);
    if (!root || !cJSON_IsObject(root.get())) {
        return;
    }
    const cJSON* arr = cJSON_GetObjectItemCaseSensitive(root.get(), "items");
    if (!cJSON_IsArray(arr)) return;

    auto str = [](const cJSON* o, const char* k) -> std::string {
        const cJSON* it = cJSON_GetObjectItemCaseSensitive(o, k);
        return (cJSON_IsString(it) && it->valuestring) ? it->valuestring : "";
    };

    for (const cJSON* o = arr->child; o; o = o->next) {
        if (!cJSON_IsObject(o)) continue;
        QueueItem qi;
        if (const cJSON* id = cJSON_GetObjectItemCaseSensitive(o, "id"); cJSON_IsNumber(id))
            qi.id = static_cast<uint64_t>(id->valuedouble);
        if (qi.id == 0) qi.id = nextId_;
        nextId_ = std::max(nextId_, qi.id + 1);

        qi.titleId = str(o, "titleId");
        qi.name = str(o, "name");
        qi.url = str(o, "url");
        qi.coverUrl = str(o, "coverUrl");
        qi.sha256 = str(o, "sha256");
        qi.category = str(o, "category");
        qi.localPath = str(o, "localPath");
        qi.statusText = str(o, "statusText");

        if (const cJSON* es = cJSON_GetObjectItemCaseSensitive(o, "expectedSize"); cJSON_IsNumber(es))
            qi.expectedSize = static_cast<uint64_t>(es->valuedouble);
        if (const cJSON* dst = cJSON_GetObjectItemCaseSensitive(o, "dest"); cJSON_IsNumber(dst))
            qi.dest = (dst->valueint == 1) ? QueueDest::Usb0 : QueueDest::Internal;
        if (const cJSON* ia = cJSON_GetObjectItemCaseSensitive(o, "installAfter"); cJSON_IsBool(ia))
            qi.installAfter = cJSON_IsTrue(ia);
        if (const cJSON* nl = cJSON_GetObjectItemCaseSensitive(o, "needsLocalDownload"); cJSON_IsBool(nl))
            qi.needsLocalDownload = cJSON_IsTrue(nl);
        if (const cJSON* ph = cJSON_GetObjectItemCaseSensitive(o, "phase"); cJSON_IsNumber(ph)) {
            int p = ph->valueint;
            if (p >= 0 && p <= static_cast<int>(QueuePhase::Cancelled)) {
                qi.phase = static_cast<QueuePhase>(p);
            }
        }
        // Resume interrupted in-progress tasks after reboot
        if (qi.phase == QueuePhase::Downloading || qi.phase == QueuePhase::Verifying || qi.phase == QueuePhase::Installing) {
            qi.phase = QueuePhase::Queued;
            qi.statusText = "Resuming after restart";
        }
        if (!qi.localPath.empty()) {
            const uint64_t partSz = FileSizeQuick(qi.localPath + ".part");
            if (partSz > 0) qi.dlBytes = partSz;
        }
        qi.dlTotal = qi.expectedSize;
        if (!qi.url.empty() && !qi.name.empty()) {
            items_.push_back(std::move(qi));
        }
    }
}

void QueueManager::SaveQueueLocked() const {
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_CreateObject(), cJSON_Delete);
    if (!root) return;
    cJSON_AddNumberToObject(root.get(), "schema", 1);
    cJSON* arr = cJSON_AddArrayToObject(root.get(), "items");
    for (const auto& qi : items_) {
        cJSON* o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", static_cast<double>(qi.id));
        cJSON_AddStringToObject(o, "titleId", qi.titleId.c_str());
        cJSON_AddStringToObject(o, "name", qi.name.c_str());
        cJSON_AddStringToObject(o, "url", qi.url.c_str());
        cJSON_AddStringToObject(o, "coverUrl", qi.coverUrl.c_str());
        cJSON_AddStringToObject(o, "sha256", qi.sha256.c_str());
        cJSON_AddStringToObject(o, "category", qi.category.c_str());
        cJSON_AddStringToObject(o, "localPath", qi.localPath.c_str());
        cJSON_AddStringToObject(o, "statusText", qi.statusText.c_str());
        cJSON_AddNumberToObject(o, "expectedSize", static_cast<double>(qi.expectedSize));
        cJSON_AddNumberToObject(o, "dest", qi.dest == QueueDest::Usb0 ? 1 : 0);
        cJSON_AddBoolToObject(o, "installAfter", qi.installAfter);
        cJSON_AddBoolToObject(o, "needsLocalDownload", qi.needsLocalDownload);
        cJSON_AddNumberToObject(o, "phase", static_cast<int>(qi.phase));
        cJSON_AddItemToArray(arr, o);
    }
    char* txt = cJSON_Print(root.get());
    if (txt) {
        WriteWholeFile(queueJsonPath_, std::string(txt) + "\n");
        cJSON_free(txt);
    }
}

uint64_t QueueManager::Enqueue(const CatalogSnapshot& snap, const CatalogEntry& entry, const std::string& categoryName,
                               QueueDest dest, bool installAfter, bool forceLocalDownload) {
    return EnqueueDirect(entry.titleId.CStr(),
                         snap.EntryName(entry),
                         snap.EntryUrl(entry),
                         snap.EntryCoverUrl(entry),
                         snap.EntrySha256(entry),
                         entry.sizeBytes,
                         categoryName,
                         dest,
                         installAfter,
                         forceLocalDownload);
}

uint64_t QueueManager::EnqueueDirect(const std::string& titleId, const std::string& name, const std::string& url,
                                     const std::string& coverUrl, const std::string& sha256, uint64_t sizeBytes,
                                     const std::string& categoryName, QueueDest dest, bool installAfter, bool forceLocalDownload) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& ex : items_) {
        if (ex.url == url && ex.phase != QueuePhase::Completed &&
            ex.phase != QueuePhase::Cancelled && ex.phase != QueuePhase::Failed) {
            return ex.id;
        }
    }

    QueueItem qi;
    qi.id = nextId_++;
    qi.titleId = titleId;
    qi.name = name;
    qi.url = url;
    qi.coverUrl = coverUrl;
    qi.sha256 = sha256;
    qi.category = categoryName;
    qi.expectedSize = sizeBytes;
    qi.dlTotal = sizeBytes;
    qi.dest = dest;
    const std::string dir = QueueDestDir(dest, internalDlDir_, usbDlDir_);
    qi.localPath = dir + "/" + SanitizePkgFilename(qi.titleId, qi.name);
    qi.installAfter = installAfter;
    qi.needsLocalDownload = forceLocalDownload;
    qi.phase = QueuePhase::Queued;
    qi.statusText = "Queued";

    const uint64_t newId = qi.id;
    items_.push_back(std::move(qi));
    SaveQueueLocked();
    cv_.notify_all();
    return newId;
}

bool QueueManager::PauseItem(uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& it : items_) {
        if (it.id == id) {
            if (activeItemId_ == id) {
                activePause_.store(true);
            } else if (it.phase == QueuePhase::Queued) {
                it.phase = QueuePhase::Paused;
                it.statusText = "Paused (.part kept)";
                SaveQueueLocked();
            }
            return true;
        }
    }
    return false;
}

bool QueueManager::ResumeItem(uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& it : items_) {
        if (it.id == id && (it.phase == QueuePhase::Paused || it.phase == QueuePhase::Failed)) {
            it.phase = QueuePhase::Queued;
            it.errorCat = ErrorCategory::None;
            it.rawErrorCode = 0;
            it.statusText = "Queued (resuming)";
            SaveQueueLocked();
            cv_.notify_all();
            return true;
        }
    }
    return false;
}

bool QueueManager::CancelItem(uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].id == id) {
            if (activeItemId_ == id) {
                activeCancel_.store(true);
            } else {
                std::remove((items_[i].localPath + ".part").c_str());
                std::remove((items_[i].localPath + ".part.meta").c_str());
                items_[i].phase = QueuePhase::Cancelled;
                items_[i].statusText = "Cancelled (.part deleted)";
                SaveQueueLocked();
            }
            return true;
        }
    }
    return false;
}

bool QueueManager::RetryItem(uint64_t id) {
    return ResumeItem(id);
}

bool QueueManager::MoveItem(uint64_t id, int delta) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].id == id) {
            if (activeItemId_ == id) return false;
            const int target = static_cast<int>(i) + delta;
            if (target < 0 || target >= static_cast<int>(items_.size())) return false;
            if (items_[static_cast<size_t>(target)].id == activeItemId_) return false;
            std::swap(items_[i], items_[static_cast<size_t>(target)]);
            SaveQueueLocked();
            return true;
        }
    }
    return false;
}

bool QueueManager::ToggleItemDest(uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& it : items_) {
        if (it.id == id && activeItemId_ != id &&
            (it.phase == QueuePhase::Queued || it.phase == QueuePhase::Paused || it.phase == QueuePhase::Failed)) {
            it.dest = (it.dest == QueueDest::Internal) ? QueueDest::Usb0 : QueueDest::Internal;
            const std::string dir = QueueDestDir(it.dest, internalDlDir_, usbDlDir_);
            it.localPath = dir + "/" + SanitizePkgFilename(it.titleId, it.name);
            SaveQueueLocked();
            return true;
        }
    }
    return false;
}

std::vector<QueueItem> QueueManager::Snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return items_;
}

uint64_t QueueManager::AggregateThroughputBps() const {
    std::lock_guard<std::mutex> lock(mutex_);
    uint64_t total = 0;
    for (const auto& it : items_) {
        if (it.phase == QueuePhase::Downloading) {
            total += it.dlSpeedBps;
        }
    }
    return total;
}

size_t QueueManager::ActiveCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t count = 0;
    for (const auto& it : items_) {
        if (it.phase == QueuePhase::Queued || it.phase == QueuePhase::Downloading ||
            it.phase == QueuePhase::Verifying || it.phase == QueuePhase::Installing) {
            ++count;
        }
    }
    return count;
}

bool QueueManager::CheckDiskSpace(const QueueItem& item, const std::string& dir, std::string& errOut) const {
    EnsureDirectoryTree(dir);
    uint64_t freeBytes = hooks_.freeSpace ? hooks_.freeSpace(dir) : InstallerGetFreeSize(dir);
    if (freeBytes == 0 || item.expectedSize == 0) {
        return true; // unknown size or host dir not queryable
    }
    const uint64_t partDone = FileSizeQuick(item.localPath + ".part");
    const uint64_t needed = (item.expectedSize > partDone) ? (item.expectedSize - partDone) : 0;
    // Require pkg remaining + 10% safety headroom when installing locally
    const uint64_t required = item.installAfter ? (needed + item.expectedSize / 10) : needed;
    if (freeBytes < required) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "Insufficient disk space in %s: needs %.2f GB, %.2f GB free",
                      QueueDestLabel(item.dest),
                      static_cast<double>(required) / (1024.0 * 1024.0 * 1024.0),
                      static_cast<double>(freeBytes) / (1024.0 * 1024.0 * 1024.0));
        errOut = buf;
        return false;
    }
    return true;
}

void QueueManager::WorkerLoop() {
    for (;;) {
        uint64_t nextId = 0;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [&]() {
                if (stop_.load()) return true;
                for (const auto& it : items_) {
                    if (it.phase == QueuePhase::Queued) return true;
                }
                return false;
            });
            if (stop_.load()) return;

            for (const auto& it : items_) {
                if (it.phase == QueuePhase::Queued) {
                    nextId = it.id;
                    break;
                }
            }
            if (nextId != 0) {
                activeItemId_ = nextId;
                activePause_.store(false);
                activeCancel_.store(false);
            }
        }
        if (nextId != 0) {
            ProcessOneItem(nextId);
            std::lock_guard<std::mutex> lock(mutex_);
            activeItemId_ = 0;
        }
    }
}

void QueueManager::ProcessOneItem(uint64_t id) {
    QueueItem item;
    QueueHooks hooksCopy;
    int maxConns = 16;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = std::find_if(items_.begin(), items_.end(), [&](const QueueItem& q) { return q.id == id; });
        if (it == items_.end() || it->phase != QueuePhase::Queued) return;
        item = *it;
        hooksCopy = hooks_;
        maxConns = maxConnections_;
    }

    auto updateItem = [&](const QueueItem& updated) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& it : items_) {
            if (it.id == id) {
                it = updated;
                SaveQueueLocked();
                break;
            }
        }
    };

    const std::string dlDir = QueueDestDir(item.dest, internalDlDir_, usbDlDir_);

    // Path 1: Remote BGFT register first when installAfter && !needsLocalDownload && local file absent
    bool haveLocalPkg = (FileSizeQuick(item.localPath) > 0) &&
                        (hooksCopy.isValidPkg ? hooksCopy.isValidPkg(item.localPath) : IsValidPkgMagic(item.localPath));

    if (item.installAfter && !item.needsLocalDownload && !haveLocalPkg) {
        item.phase = QueuePhase::Installing;
        item.statusText = "Registering remote BGFT...";
        updateItem(item);

        InstallRegisterResult reg = hooksCopy.registerRemote
                                        ? hooksCopy.registerRemote(item)
                                        : InstallerRegisterRemote(item.url, item.name, item.titleId, item.coverUrl);
        if (reg.ok) {
            item.installTaskId = reg.taskId;
            item.statusText = reg.message;
            updateItem(item);
        } else if (reg.needsLocalDownload) {
            // ONLY on 0x80990033 ("Not supported extension"): mark needing local file and run downloader.
            LogMessage(LogLevel::Warn, "Queue [%s] 0x80990033 fallback triggered -> local download", item.titleId.c_str());
            item.needsLocalDownload = true;
            item.rawErrorCode = reg.rawCode;
            item.statusText = reg.message;
            updateItem(item);
        } else {
            item.phase = QueuePhase::Failed;
            item.errorCat = reg.errorCat;
            item.rawErrorCode = reg.rawCode;
            item.statusText = reg.message;
            updateItem(item);
            return;
        }
    }

    // Path 2: Local download via ranged downloader
    if ((!haveLocalPkg && item.needsLocalDownload) || (!haveLocalPkg && !item.installAfter)) {
        std::string spaceErr;
        if (!CheckDiskSpace(item, dlDir, spaceErr)) {
            item.phase = QueuePhase::Failed;
            item.errorCat = ErrorCategory::Disk;
            item.statusText = spaceErr;
            LogMessage(LogLevel::Error, "[DISK] %s", spaceErr.c_str());
            updateItem(item);
            return;
        }

        item.phase = QueuePhase::Downloading;
        item.statusText = "Downloading...";
        updateItem(item);

        DownloadProgressInfo prog{};
        prog.totalBytes = item.expectedSize;
        std::atomic<bool> dlDone{false};

        // Background progress sync thread updates UI snapshot every 200ms without blocking writer
        std::thread reporter([&]() {
            while (!dlDone.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
                std::lock_guard<std::mutex> lock(mutex_);
                for (auto& it : items_) {
                    if (it.id == id && it.phase == QueuePhase::Downloading) {
                        it.dlBytes = prog.downloadedBytes;
                        it.dlTotal = prog.totalBytes;
                        it.dlSpeedBps = prog.speedBps;
                        it.dlEtaSec = prog.etaSeconds;
                        break;
                    }
                }
            }
        });

        DownloadResult dlRes = DownloadFileWithResume(item.url, item.localPath, item.sha256, caFile_, maxConns,
                                                      activePause_, activeCancel_, prog);
        dlDone.store(true);
        if (reporter.joinable()) reporter.join();

        item.dlBytes = prog.downloadedBytes;
        item.dlTotal = prog.totalBytes;
        item.dlSpeedBps = 0;
        item.dlEtaSec = 0;

        if (dlRes.cancelled) {
            item.phase = QueuePhase::Cancelled;
            item.statusText = "Cancelled (.part deleted)";
            updateItem(item);
            return;
        }
        if (dlRes.paused) {
            item.phase = QueuePhase::Paused;
            item.statusText = "Paused (.part kept)";
            updateItem(item);
            return;
        }
        if (!dlRes.ok) {
            item.phase = QueuePhase::Failed;
            item.errorCat = dlRes.errorCat;
            item.rawErrorCode = static_cast<int>(dlRes.httpStatus);
            item.statusText = dlRes.errorMessage;
            LogMessage(LogLevel::Error, "[%s] Download failed for %s: %s",
                       ErrorCategoryLabel(dlRes.errorCat), item.titleId.c_str(), dlRes.errorMessage.c_str());
            updateItem(item);
            return;
        }
        haveLocalPkg = true;
    }

    if (!item.installAfter) {
        item.phase = QueuePhase::Completed;
        item.statusText = "Downloaded to " + item.localPath;
        updateItem(item);
        return;
    }

    // Local BGFT registration (after direct download or when .pkg already on disk)
    if (item.installTaskId < 0) {
        const bool magicOk = hooksCopy.isValidPkg ? hooksCopy.isValidPkg(item.localPath) : IsValidPkgMagic(item.localPath);
        if (!magicOk) {
            std::remove(item.localPath.c_str());
            item.phase = QueuePhase::Failed;
            item.errorCat = ErrorCategory::Hash;
            item.statusText = "Downloaded file is not a valid PKG (deleted)";
            updateItem(item);
            return;
        }

        item.phase = QueuePhase::Installing;
        item.statusText = "Registering local PKG with BGFT...";
        updateItem(item);

        InstallRegisterResult reg = hooksCopy.registerLocal
                                        ? hooksCopy.registerLocal(item, item.localPath)
                                        : InstallerRegisterLocal(item.localPath, item.name, item.coverUrl);
        if (!reg.ok) {
            item.phase = QueuePhase::Failed;
            item.errorCat = reg.errorCat;
            item.rawErrorCode = reg.rawCode;
            item.statusText = reg.message;
            updateItem(item);
            return;
        }
        item.installTaskId = reg.taskId;
        updateItem(item);
    }

    // Poll BGFT install task progress separately from download progress
    for (int poll = 0; poll < 7200 && !stop_.load(); ++poll) {
        if (activeCancel_.load()) {
            item.phase = QueuePhase::Cancelled;
            item.statusText = "Install tracking cancelled (check PS4 Notifications)";
            updateItem(item);
            return;
        }

        InstallPollInfo p = hooksCopy.pollTask ? hooksCopy.pollTask(item.installTaskId)
                                               : InstallerPollTask(item.installTaskId);
        if (!p.active) {
            if (item.installPercent >= 95) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            continue;
        }
        if (p.errorCode != 0) {
            item.phase = QueuePhase::Failed;
            item.errorCat = ErrorCategory::BgftCode;
            item.rawErrorCode = p.errorCode;
            item.statusText = "BGFT install error (" + FormatHexCode(p.errorCode) + ")";
            LogMessage(LogLevel::Error, "[BGFT] Task %d failed: %s", item.installTaskId, item.statusText.c_str());
            updateItem(item);
            return;
        }

        item.installPercent = p.percent;
        item.installTransferred = p.transferred;
        item.installTotal = p.length;
        updateItem(item);

        if (p.completed) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }

    // Clean up local staging .pkg after successful install
    if (!item.localPath.empty() && FileSizeQuick(item.localPath) > 0) {
        std::remove(item.localPath.c_str());
    }
    item.phase = QueuePhase::Completed;
    item.installPercent = 100;
    item.statusText = "Installed cleanly";
    updateItem(item);
}

} // namespace smkd
