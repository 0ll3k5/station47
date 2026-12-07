#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace xmb {

enum class MainTab : int {
    Modules   = 0,
    Hub       = 1,
    Favorites = 2,
    Queue     = 3,
    System    = 4,
    Count     = 5
};

enum class HubSourceKind : int {
    NasServer     = 0,
    HomebrewStore = 1,
    GithubUpdates = 2,
    Count         = 3
};

enum class HubFilter : int {
    All      = 0,
    Games    = 1,
    Dlc      = 2,
    Updates  = 3,
    Homebrew = 4,
    Count    = 5
};

enum class ContentKind {
    Base,
    Update,
    Dlc,
    Rom,
    Homebrew
};

enum class JobState {
    Queued,
    Downloading,
    Installing,
    Paused,
    Completed,
    Failed,
    Cancelled
};

enum class WaveTheme : int {
    RigCyan       = 0,
    IshimuraAmber = 1,
    Obsidian      = 2,
    CrimsonAlert  = 3,
    Count         = 4
};

enum class SortMode : int {
    NewestFirst = 0,
    TitleAsc    = 1,
    SizeDesc    = 2,
    Count       = 3
};

enum class ClkProfileId : int {
    Eco      = 0,
    Stock    = 1,
    Portable = 2,
    Max      = 3,
    Count    = 4
};

struct ClkProfileInfo {
    ClkProfileId id;
    const char* code;
    const char* label;
    uint32_t cpuHz;
    uint32_t gpuHz;
    uint32_t ramHz;
    int cpuMhz;
    int gpuMhz;
    int ramMhz;
    const char* desc;
};

struct ServerProfile {
    std::string label = "Дом LAN";
    std::string host = "192.168.1.50";
    uint16_t port = 8420;
    std::string username;
    std::string role = "guest";
    std::string accessToken;
};

struct TorrentEntry {
    std::string name;
    float progress = 0.0f;
    uint64_t speedBytes = 0;
    uint64_t sizeBytes = 0;
    std::string state;
};

struct NroAppEntry {
    std::string id;
    std::string title;
    std::string author;
    std::string version;
    std::string nroPath;
    uint64_t sizeBytes = 0;
    std::string emblem = "NRO";
    bool isClkCard = false;
    bool isJksvCard = false;
};

struct GameEntry {
    std::string id;
    std::string title;
    std::string titleId;
    std::string version;
    uint32_t versionNum = 0;
    ContentKind kind = ContentKind::Base;
    HubSourceKind sourceKind = HubSourceKind::NasServer;
    std::string sourceName = "NAS SERVER";
    std::string platform = "switch";
    std::string platformLabel = "Nintendo Switch";
    std::string targetSdDir = "sdmc:/switch/Station47/downloads";
    std::string format = "NSP";
    uint64_t sizeBytes = 0;
    int64_t addedTs = 0;
    bool installedOnConsole = false;
    bool updateAvailable = false;
    std::string filename;
    std::string publisher;
    std::string description;
    std::string iconUrl;
    std::string downloadUrl;
};

struct DownloadJob {
    std::string jobId;
    GameEntry game;
    JobState state = JobState::Queued;
    uint64_t downloadedBytes = 0;
    uint64_t totalBytes = 0;
    double speedMBps = 0.0;
    bool directNcmMode = true;
    std::string errorText;

    float Progress() const {
        if (totalBytes == 0) return 0.0f;
        float p = static_cast<float>(downloadedBytes) / static_cast<float>(totalBytes);
        return p > 1.0f ? 1.0f : (p < 0.0f ? 0.0f : p);
    }
};

struct SaveSnapshot {
    std::string folderName;
    std::string timestamp;
    std::string path;
    uint64_t sizeBytes = 0;
};

struct SaveGameEntry {
    uint64_t titleId = 0;
    std::string titleIdHex;
    std::string title;
    std::vector<SaveSnapshot> snapshots;
};

struct AiChatMessage {
    std::string role;
    std::string text;
};

struct CatalogSourceConfig {
    std::string name;
    std::string type;
    std::string url;
};

struct AppConfig {
    std::string serverHost = "192.168.1.50";
    uint16_t serverPort = 8420;
    std::string accessToken;
    std::string username;
    std::string userRole = "guest";
    int activeProfileIdx = 0;
    std::vector<ServerProfile> profiles;

    bool directNcmInstall = true;
    bool autoStartQueue = true;
    bool ftpEnabled = true;
    uint16_t ftpPort = 5000;
    bool soundEnabled = true;
    bool bgmEnabled = true;
    int bgmVolume = 45;
    int waveIntensity = 100;
    WaveTheme waveTheme = WaveTheme::RigCyan;
    SortMode sortMode = SortMode::NewestFirst;
    ClkProfileId clkProfile = ClkProfileId::Stock;
    std::string geminiApiKey;
    std::vector<std::string> favoriteIds;

    std::string BaseUrl() const {
        return "http://" + serverHost + ":" + std::to_string(serverPort);
    }
};

struct SystemStatus {
    bool fullRamMode = true;
    int socTempC = 44;
    int cpuMhz = 1020;
    int gpuMhz = 384;
    int ramMhz = 1331;
    uint32_t batteryPercent = 100;
    bool isCharging = false;
    uint32_t wifiStrength = 0;
    std::string localIp = "0.0.0.0";

    bool ftpRunning = false;
    bool ftpActive = false;
    std::string ftpClientIp;
    double ftpSpeedMBps = 0.0;

    bool serverOnline = false;
    bool authRequired = false;
    std::string serverName = "Torrent-NAS";
    uint64_t sdFreeBytes = 0;
    uint64_t sdTotalBytes = 0;
    uint64_t serverFreeBytes = 0;
    uint64_t serverTotalBytes = 0;
    bool mediaLockActive = false;
    std::string clockText = "12:00";
};

inline std::string FormatBytes(uint64_t bytes) {
    char buf[64];
    constexpr double KB = 1024.0;
    constexpr double MB = KB * 1024.0;
    constexpr double GB = MB * 1024.0;

    if (bytes >= static_cast<uint64_t>(GB)) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / GB);
    } else if (bytes >= static_cast<uint64_t>(MB)) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / MB);
    } else if (bytes >= static_cast<uint64_t>(KB)) {
        std::snprintf(buf, sizeof(buf), "%.0f KB", static_cast<double>(bytes) / KB);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return std::string(buf);
}

inline std::string FormatSpeed(double mbps) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.1f MB/s", mbps);
    return std::string(buf);
}

inline std::string FormatEta(uint64_t remainingBytes, double speedMBps) {
    if (speedMBps <= 0.05 || remainingBytes == 0) return "";
    double secs = static_cast<double>(remainingBytes) / (speedMBps * 1024.0 * 1024.0);
    int totalSec = static_cast<int>(secs);
    char buf[48];
    if (totalSec >= 3600) {
        std::snprintf(buf, sizeof(buf), "~ %d ч %d мин", totalSec / 3600, (totalSec % 3600) / 60);
    } else if (totalSec >= 60) {
        std::snprintf(buf, sizeof(buf), "~ %d мин %d сек", totalSec / 60, totalSec % 60);
    } else {
        std::snprintf(buf, sizeof(buf), "~ %d сек", totalSec);
    }
    return std::string(buf);
}

inline const char* WaveThemeLabel(WaveTheme t) {
    switch (t) {
        case WaveTheme::RigCyan:       return "RIG Cyan (#48E5F5)";
        case WaveTheme::IshimuraAmber: return "Ishimura Amber";
        case WaveTheme::Obsidian:      return "OLED Obsidian";
        case WaveTheme::CrimsonAlert:  return "Crimson Alert";
        default: return "RIG Cyan (#48E5F5)";
    }
}

inline const char* SortModeLabel(SortMode m) {
    switch (m) {
        case SortMode::NewestFirst: return "Сначала новые";
        case SortMode::TitleAsc:    return "По алфавиту (А-Я)";
        case SortMode::SizeDesc:    return "По размеру";
        default: return "Сначала новые";
    }
}

inline const char* JobStateLabel(JobState st) {
    switch (st) {
        case JobState::Queued:      return "В очереди";
        case JobState::Downloading: return "Загрузка";
        case JobState::Installing:  return "Установка";
        case JobState::Paused:      return "Пауза";
        case JobState::Completed:   return "Готово";
        case JobState::Failed:      return "Ошибка";
        case JobState::Cancelled:   return "Отменено";
    }
    return "";
}

inline const ClkProfileInfo& GetClkProfileInfo(ClkProfileId id) {
    static const ClkProfileInfo kProfiles[4] = {
        {ClkProfileId::Eco,      "ECO",      "ECO // BATTERY",    1020000000U, 307200000U, 1331200000U, 1020, 307, 1331, "Экономия батареи в портативном режиме."},
        {ClkProfileId::Stock,    "STOCK",    "STOCK // HORIZON",  1020000000U, 384000000U, 1331200000U, 1020, 384, 1331, "Штатные частоты Nintendo Switch."},
        {ClkProfileId::Portable, "PORTABLE", "PORTABLE BOOST",    1581000000U, 768000000U, 1600000000U, 1581, 768, 1600, "Стабильные 60 FPS (рекомендуется заряд >= 30%)."},
        {ClkProfileId::Max,      "MAX",      "MAX OVERCLOCK",     1785000000U, 921600000U, 1600000000U, 1785, 921, 1600, "Максимальный разгон CPU / GPU / RAM."}
    };
    int idx = static_cast<int>(id);
    if (idx < 0 || idx >= 4) idx = 1;
    return kProfiles[idx];
}

} // namespace xmb
