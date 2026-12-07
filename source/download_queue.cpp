#include "download_queue.hpp"
#include "http_client.hpp"
#include "installer.hpp"

namespace xmb {

DownloadQueue::DownloadQueue() = default;

DownloadQueue::~DownloadQueue() {
    Stop();
}

void DownloadQueue::Start(const AppConfig& cfg) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        config_ = cfg;
    }
    if (running_.exchange(true)) {
        return;
    }
    worker_ = std::thread(&DownloadQueue::WorkerLoop, this);
}

void DownloadQueue::Stop() {
    if (!running_.exchange(false)) {
        return;
    }
    cancelCurrent_.store(true);
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void DownloadQueue::UpdateConfig(const AppConfig& cfg) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_ = cfg;
}

bool DownloadQueue::Enqueue(const GameEntry& game) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& j : jobs_) {
        if (j.game.id == game.id &&
            (j.state == JobState::Queued || j.state == JobState::Downloading ||
             j.state == JobState::Installing || j.state == JobState::Paused)) {
            if (j.state == JobState::Paused) {
                j.state = JobState::Queued;
                cv_.notify_all();
                return true;
            }
            return false;
        }
    }

    DownloadJob job;
    job.jobId = "job-" + std::to_string(nextId_++);
    job.game = game;
    job.state = JobState::Queued;
    job.totalBytes = game.sizeBytes;
    job.directNcmMode = config_.directNcmInstall;
    jobs_.push_back(std::move(job));
    cv_.notify_all();
    return true;
}

void DownloadQueue::TogglePause(const std::string& jobId) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& j : jobs_) {
        if (j.jobId != jobId) continue;
        if (j.state == JobState::Downloading && activeJobId_ == jobId) {
            pauseCurrent_.store(true);
        } else if (j.state == JobState::Queued) {
            j.state = JobState::Paused;
        } else if (j.state == JobState::Paused) {
            j.state = JobState::Queued;
            cv_.notify_all();
        }
        break;
    }
}

void DownloadQueue::Cancel(const std::string& jobId) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& j : jobs_) {
        if (j.jobId != jobId) continue;
        if (j.state == JobState::Downloading && activeJobId_ == jobId) {
            cancelCurrent_.store(true);
        } else if (j.state == JobState::Queued || j.state == JobState::Paused) {
            j.state = JobState::Cancelled;
        }
        break;
    }
}

void DownloadQueue::ClearFinished() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<DownloadJob> kept;
    for (auto& j : jobs_) {
        if (j.state != JobState::Completed && j.state != JobState::Cancelled && j.state != JobState::Failed) {
            kept.push_back(std::move(j));
        }
    }
    jobs_ = std::move(kept);
}

std::vector<DownloadJob> DownloadQueue::Snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return jobs_;
}

bool DownloadQueue::HasActiveOrQueued() const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& j : jobs_) {
        if (j.state == JobState::Queued || j.state == JobState::Downloading || j.state == JobState::Installing) {
            return true;
        }
    }
    return false;
}

bool DownloadQueue::ConsumeNroDownloadedFlag() {
    return nroDownloaded_.exchange(false);
}

void DownloadQueue::WorkerLoop() {
    while (running_.load()) {
        DownloadJob current;
        AppConfig cfgSnapshot;
        bool found = false;

        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this]() {
                if (!running_.load()) return true;
                for (const auto& j : jobs_) {
                    if (j.state == JobState::Queued) return true;
                }
                return false;
            });

            if (!running_.load()) break;

            for (auto& j : jobs_) {
                if (j.state == JobState::Queued) {
                    j.state = JobState::Downloading;
                    activeJobId_ = j.jobId;
                    current = j;
                    cfgSnapshot = config_;
                    found = true;
                    break;
                }
            }
        }

        if (!found) continue;

        cancelCurrent_.store(false);
        pauseCurrent_.store(false);

        auto installer = CreateInstaller(current.game, cfgSnapshot.directNcmInstall);
        std::string err;

        bool ok = false;
        constexpr int kMaxRetries = 4;
        for (int attempt = 0; attempt <= kMaxRetries; ++attempt) {
            if (!running_.load() || cancelCurrent_.load() || pauseCurrent_.load()) {
                break;
            }
            err.clear();
            ok = HttpClient::StreamDownload(
                cfgSnapshot,
                current.game,
                *installer,
                cancelCurrent_,
                pauseCurrent_,
                [this, &current](uint64_t dl, uint64_t total, double mbps) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    for (auto& j : jobs_) {
                        if (j.jobId == current.jobId) {
                            j.downloadedBytes = dl;
                            j.totalBytes = total > 0 ? total : j.totalBytes;
                            j.speedMBps = mbps;
                            break;
                        }
                    }
                },
                err
            );
            if (ok || cancelCurrent_.load() || pauseCurrent_.load()) {
                break;
            }
            if (err.find("SD") != std::string::npos) {
                break;
            }
            if (attempt < kMaxRetries) {
                std::this_thread::sleep_for(std::chrono::seconds(2));
            }
        }

        if (ok && current.game.kind == ContentKind::Homebrew) {
            nroDownloaded_.store(true);
        }

        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& j : jobs_) {
            if (j.jobId == current.jobId) {
                j.speedMBps = 0.0;
                if (ok) {
                    if (j.totalBytes > 0) {
                        j.downloadedBytes = j.totalBytes;
                    }
                    j.state = JobState::Completed;
                } else if (cancelCurrent_.load()) {
                    j.state = JobState::Cancelled;
                    j.errorText = err;
                } else if (pauseCurrent_.load()) {
                    j.state = JobState::Paused;
                } else {
                    j.state = JobState::Failed;
                    j.errorText = err;
                }
                break;
            }
        }
        activeJobId_.clear();
    }
}

} // namespace xmb
