#pragma once

#include "types.hpp"
#include <string>
#include <vector>

namespace xmb {

class SourceManager {
public:
    static void EnsureDefaultSourcesFile();
    static std::vector<CatalogSourceConfig> LoadSourcesConfig();

    static std::vector<NroAppEntry> ScanLocalNroApps();
    static std::vector<GameEntry> FetchExternalSources(const AppConfig& cfg);

private:
    static std::vector<GameEntry> ParseJsonCatalog(const std::string& body, const std::string& srcName, const AppConfig& cfg);
    static std::vector<GameEntry> ParseHomebrewStore(const std::string& body, const std::string& srcName);
    static std::vector<GameEntry> ParseGithubRelease(const std::string& body, const std::string& srcName);
};

} // namespace xmb
