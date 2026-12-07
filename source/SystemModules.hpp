#pragma once

#include "types.hpp"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace xmb {

struct FtpRuntimeStatus {
    bool running = false;
    bool active = false;
    std::string clientIp;
    double speedMBps = 0.0;
};

class BackgroundFtpServer {
public:
    BackgroundFtpServer() = default;
    ~BackgroundFtpServer();

    void Start(uint16_t port = 5000);
    void Stop();

    FtpRuntimeStatus GetStatus() const;
    bool ConsumeNroUploadedFlag();

private:
    void ServerLoop();
    void HandleClient(int ctrlSock, const std::string& clientIp);

    std::thread worker_;
    std::atomic<bool> running_{false};
    std::atomic<int> listenSock_{-1};
    uint16_t port_ = 5000;

    mutable std::mutex statusMutex_;
    bool clientActive_ = false;
    std::string activeClientIp_;
    double currentSpeedMBps_ = 0.0;
    std::atomic<bool> nroUploaded_{false};
};

class TelemetrySampler {
public:
    static void Sample(SystemStatus& status);
};

class ClkBoostController {
public:
    static bool ApplyProfile(ClkProfileId profile, SystemStatus& outStatus);
};

class JksvSaveManager {
public:
    static std::vector<SaveGameEntry> EnumerateSaves();
    static bool BackupSave(const SaveGameEntry& game, std::string& outMsg);
    static bool RestoreSave(const SaveGameEntry& game, const SaveSnapshot& snap, std::string& outMsg);
};

class GeminiTerminalClient {
public:
    static std::string AskGemini(
        const std::string& apiKey,
        const std::string& prompt,
        const std::string& telemetrySummary,
        bool& outOk
    );
};

void TriggerRebootToPayload();

} // namespace xmb
