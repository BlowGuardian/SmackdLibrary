// src/queue.hpp
// C++17 / Persistent download & install queue, orphan .part cleanup, and BGFT 0x80990033 fallback / PS4 + Host / SmackdLibrary target
#pragma once

#include "catalog.hpp"
#include "downloader.hpp"
#include "errors.hpp"
#include "installer.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace smkd {

enum class QueuePhase {
    Queued = 0,
    Downloading,
    Verifying,
    Installing,
    Paused,
    Completed,
    Failed,
    Cancelled
};

enum class QueueDest {
    Internal = 0,
    Usb0
};

struct QueueItem {
    uint64_t id = 0;
    std::string titleId;
    std::string name;
    std::string url;
    std::string coverUrl;
    std::string sha256;
    std::string category;
    uint64_t expectedSize = 0;

    QueueDest dest = QueueDest::Internal;
    std::string localPath;
    bool installAfter = true;
    bool needsLocalDownload = false; // set ONLY on BGFT 0x80990033 or explicit download-first

    QueuePhase phase = QueuePhase::Queued;
    uint64_t dlBytes = 0;
    uint64_t dlTotal = 0;
    uint64_t dlSpeedBps = 0;
    uint32_t dlEtaSec = 0;

    int installTaskId = -1;
    int installPercent = 0;
    uint64_t installTransferred = 0;
    uint64_t installTotal = 0;

    ErrorCategory errorCat = ErrorCategory::None;
    int rawErrorCode = 0;
    std::string statusText;
};

struct QueueHooks {
    std::function<InstallRegisterResult(const QueueItem&)> registerRemote;
    std::function<InstallRegisterResult(const QueueItem&, const std::string&)> registerLocal;
    std::function<InstallPollInfo(int)> pollTask;
    std::function<uint64_t(const std::string&)> freeSpace;
    std::function<bool(const std::string&)> isValidPkg;
};

const char* QueuePhaseLabel(QueuePhase p);
const char* QueueDestLabel(QueueDest d);
std::string QueueDestDir(QueueDest d, const std::string& internalRoot = "/user/data/SmackdLibrary/dl",
                         const std::string& usbRoot = "/mnt/usb0/SmackdLibrary/dl");
std::string SanitizePkgFilename(const std::string& titleId, const std::string& name);

class QueueManager {
public:
    QueueManager() = default;
    ~QueueManager();

    QueueManager(const QueueManager&) = delete;
    QueueManager& operator=(const QueueManager&) = delete;

    void Init(const std::string& dataDir,
              const std::string& caFile,
              int maxConnections,
              const std::string& internalDlDir = "/user/data/SmackdLibrary/dl",
              const std::string& usbDlDir = "/mnt/usb0/SmackdLibrary/dl");
    void Shutdown();
    void SetHooks(QueueHooks hooks);
    void SetMaxConnections(int maxConns);

    uint64_t Enqueue(const CatalogSnapshot& snap, const CatalogEntry& entry, const std::string& categoryName,
                     QueueDest dest, bool installAfter, bool forceLocalDownload);
    uint64_t EnqueueDirect(const std::string& titleId, const std::string& name, const std::string& url,
                           const std::string& coverUrl, const std::string& sha256, uint64_t sizeBytes,
                           const std::string& categoryName, QueueDest dest, bool installAfter, bool forceLocalDownload);
    bool PauseItem(uint64_t id);
    bool ResumeItem(uint64_t id);
    bool CancelItem(uint64_t id);
    bool RetryItem(uint64_t id);
    bool MoveItem(uint64_t id, int delta);
    bool ToggleItemDest(uint64_t id);

    std::vector<QueueItem> Snapshot() const;
    uint64_t AggregateThroughputBps() const;
    size_t ActiveCount() const;

    // Removes .part/.part.meta files in dl dirs not belonging to any non-terminal queue item.
    size_t CleanOrphanedPartFiles();

private:
    void LoadQueueLocked();
    void SaveQueueLocked() const;
    void WorkerLoop();
    void ProcessOneItem(uint64_t id);
    bool CheckDiskSpace(const QueueItem& item, const std::string& dir, std::string& errOut) const;

    std::string dataDir_;
    std::string queueJsonPath_;
    std::string caFile_;
    std::string internalDlDir_;
    std::string usbDlDir_;
    int maxConnections_ = 16;

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<QueueItem> items_;
    uint64_t nextId_ = 1;
    uint64_t activeItemId_ = 0;

    std::atomic<bool> stop_{false};
    std::atomic<bool> activePause_{false};
    std::atomic<bool> activeCancel_{false};
    bool started_ = false;
    std::thread worker_;
    QueueHooks hooks_;
};

} // namespace smkd
