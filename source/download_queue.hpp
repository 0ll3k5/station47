#pragma once

#include "types.hpp"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace xmb {

class DownloadQueue {
public:
    DownloadQueue();
    ~DownloadQueue();

    void Start(const AppConfig& cfg);
    void Stop();
    void UpdateConfig(const AppConfig& cfg);

    bool Enqueue(const GameEntry& game);
    void TogglePause(const std::string& jobId);
    void Cancel(const std::string& jobId);
    void ClearFinished();

    std::vector<DownloadJob> Snapshot() const;
    bool HasActiveOrQueued() const;
    bool ConsumeNroDownloadedFlag();

private:
    void WorkerLoop();

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<DownloadJob> jobs_;
    AppConfig config_;

    std::thread worker_;
    std::atomic<bool> running_{false};
    std::atomic<bool> cancelCurrent_{false};
    std::atomic<bool> pauseCurrent_{false};
    std::atomic<bool> nroDownloaded_{false};
    std::string activeJobId_;
    uint64_t nextId_ = 1;
};

} // namespace xmb
