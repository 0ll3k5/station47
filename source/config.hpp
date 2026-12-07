#pragma once

#include "types.hpp"
#include <string>

namespace xmb {

class ConfigManager {
public:
    static constexpr const char* kRootDir     = "sdmc:/switch/Station47";
    static constexpr const char* kCacheDir    = "sdmc:/switch/Station47/cache";
    static constexpr const char* kDlDir       = "sdmc:/switch/Station47/downloads";
    static constexpr const char* kConfigPath  = "sdmc:/switch/Station47/config.json";
    static constexpr const char* kSourcesPath = "sdmc:/switch/station47_sources.json";
    static constexpr const char* kJksvDir     = "sdmc:/JKSV/BACKUPS";

    static void EnsureDirectories();
    static AppConfig Load();
    static bool Save(const AppConfig& cfg);
};

} // namespace xmb
