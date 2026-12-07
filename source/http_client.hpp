#pragma once

#include "installer.hpp"
#include "types.hpp"

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace xmb {

struct LibraryResponse {
    bool ok = false;
    bool authRequired = false;
    std::string serverName;
    std::vector<GameEntry> items;
    std::string error;
};

struct AuthResult {
    bool ok = false;
    bool pending = false;
    std::string token;
    std::string username;
    std::string role = "guest";
    std::string pairCode;
    std::string error;
};

struct DiscoveredServer {
    bool found = false;
    std::string host;
    uint16_t port = 8420;
    std::string name;
};

struct HealthInfo {
    bool ok = false;
    bool authRequired = false;
    std::string serverName;
    uint64_t diskFreeBytes = 0;
    uint64_t diskTotalBytes = 0;
};

using ProgressCallback = std::function<void(uint64_t downloaded, uint64_t total, double speedMBps)>;

class HttpClient {
public:
    static void GlobalInit();
    static void GlobalCleanup();

    static DiscoveredServer DiscoverServerUdp(int timeoutMs = 1200);

    static HealthInfo FetchHealth(const AppConfig& cfg);
    static bool ClearServerCache(const AppConfig& cfg);
    static AuthResult Login(const AppConfig& cfg, const std::string& username, const std::string& password);
    static AuthResult RequestPairCode(const AppConfig& cfg);
    static AuthResult PollPairStatus(const AppConfig& cfg, const std::string& code);
    static std::vector<TorrentEntry> FetchTorrents(const AppConfig& cfg);

    static LibraryResponse FetchLibrary(const AppConfig& cfg);
    static bool EnsureIconCached(const AppConfig& cfg, const GameEntry& game, std::string& outLocalPath);

    static bool StreamDownload(
        const AppConfig& cfg,
        const GameEntry& game,
        IContentInstaller& installer,
        std::atomic<bool>& cancelFlag,
        std::atomic<bool>& pauseFlag,
        const ProgressCallback& onProgress,
        std::string& outError
    );
};

} // namespace xmb
