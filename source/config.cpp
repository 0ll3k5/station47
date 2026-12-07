#include "config.hpp"

#include <cstdio>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sys/stat.h>

namespace xmb {

static void MakeDirSingle(const char* path) {
    mkdir(path, 0777);
}

static void EnsureDefaultProfiles(AppConfig& cfg) {
    if (cfg.profiles.empty()) {
        cfg.profiles.push_back({"Дом LAN", cfg.serverHost, cfg.serverPort, cfg.username, cfg.userRole, cfg.accessToken});
        cfg.profiles.push_back({"VPN / Удалённо", "100.64.0.12", 8420, "", "guest", ""});
    }
    if (cfg.activeProfileIdx < 0 || cfg.activeProfileIdx >= static_cast<int>(cfg.profiles.size())) {
        cfg.activeProfileIdx = 0;
    }
}

void ConfigManager::EnsureDirectories() {
    MakeDirSingle("sdmc:/switch");
    MakeDirSingle(kRootDir);
    MakeDirSingle(kCacheDir);
    MakeDirSingle(kDlDir);
    MakeDirSingle("sdmc:/JKSV");
    MakeDirSingle(kJksvDir);
}

AppConfig ConfigManager::Load() {
    EnsureDirectories();
    AppConfig cfg;

    std::ifstream in(kConfigPath);
    if (!in.is_open()) {
        EnsureDefaultProfiles(cfg);
        Save(cfg);
        return cfg;
    }

    nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        EnsureDefaultProfiles(cfg);
        return cfg;
    }

    if (j.contains("serverHost") && j["serverHost"].is_string()) {
        cfg.serverHost = j["serverHost"].get<std::string>();
    }
    if (j.contains("serverPort") && j["serverPort"].is_number_unsigned()) {
        cfg.serverPort = static_cast<uint16_t>(j["serverPort"].get<unsigned int>());
    }
    if (j.contains("accessToken") && j["accessToken"].is_string()) {
        cfg.accessToken = j["accessToken"].get<std::string>();
    }
    if (j.contains("username") && j["username"].is_string()) {
        cfg.username = j["username"].get<std::string>();
    }
    if (j.contains("userRole") && j["userRole"].is_string()) {
        cfg.userRole = j["userRole"].get<std::string>();
    }
    if (j.contains("activeProfileIdx") && j["activeProfileIdx"].is_number_integer()) {
        cfg.activeProfileIdx = j["activeProfileIdx"].get<int>();
    }
    if (j.contains("profiles") && j["profiles"].is_array()) {
        for (const auto& p : j["profiles"]) {
            ServerProfile sp;
            sp.label       = p.value("label", "NAS");
            sp.host        = p.value("host", "192.168.1.50");
            sp.port        = static_cast<uint16_t>(p.value("port", 8420));
            sp.username    = p.value("username", "");
            sp.role        = p.value("role", "guest");
            sp.accessToken = p.value("accessToken", "");
            cfg.profiles.push_back(std::move(sp));
        }
    }
    if (j.contains("directNcmInstall") && j["directNcmInstall"].is_boolean()) {
        cfg.directNcmInstall = j["directNcmInstall"].get<bool>();
    }
    if (j.contains("autoStartQueue") && j["autoStartQueue"].is_boolean()) {
        cfg.autoStartQueue = j["autoStartQueue"].get<bool>();
    }
    if (j.contains("ftpEnabled") && j["ftpEnabled"].is_boolean()) {
        cfg.ftpEnabled = j["ftpEnabled"].get<bool>();
    }
    if (j.contains("ftpPort") && j["ftpPort"].is_number_unsigned()) {
        cfg.ftpPort = static_cast<uint16_t>(j["ftpPort"].get<unsigned int>());
    }
    if (j.contains("soundEnabled") && j["soundEnabled"].is_boolean()) {
        cfg.soundEnabled = j["soundEnabled"].get<bool>();
    }
    if (j.contains("bgmEnabled") && j["bgmEnabled"].is_boolean()) {
        cfg.bgmEnabled = j["bgmEnabled"].get<bool>();
    }
    if (j.contains("bgmVolume") && j["bgmVolume"].is_number_integer()) {
        int v = j["bgmVolume"].get<int>();
        cfg.bgmVolume = v < 0 ? 0 : (v > 100 ? 100 : v);
    }
    if (j.contains("waveIntensity") && j["waveIntensity"].is_number_integer()) {
        int val = j["waveIntensity"].get<int>();
        cfg.waveIntensity = val < 0 ? 0 : (val > 100 ? 100 : val);
    }
    if (j.contains("waveTheme") && j["waveTheme"].is_number_integer()) {
        int t = j["waveTheme"].get<int>();
        if (t >= 0 && t < static_cast<int>(WaveTheme::Count)) {
            cfg.waveTheme = static_cast<WaveTheme>(t);
        }
    }
    if (j.contains("sortMode") && j["sortMode"].is_number_integer()) {
        int s = j["sortMode"].get<int>();
        if (s >= 0 && s < static_cast<int>(SortMode::Count)) {
            cfg.sortMode = static_cast<SortMode>(s);
        }
    }
    if (j.contains("clkProfile") && j["clkProfile"].is_number_integer()) {
        int c = j["clkProfile"].get<int>();
        if (c >= 0 && c < static_cast<int>(ClkProfileId::Count)) {
            cfg.clkProfile = static_cast<ClkProfileId>(c);
        }
    }
    if (j.contains("geminiApiKey") && j["geminiApiKey"].is_string()) {
        cfg.geminiApiKey = j["geminiApiKey"].get<std::string>();
    }
    if (j.contains("favoriteIds") && j["favoriteIds"].is_array()) {
        for (const auto& fid : j["favoriteIds"]) {
            if (fid.is_string()) {
                cfg.favoriteIds.push_back(fid.get<std::string>());
            }
        }
    }

    EnsureDefaultProfiles(cfg);
    return cfg;
}

bool ConfigManager::Save(const AppConfig& cfg) {
    EnsureDirectories();
    nlohmann::json profArr = nlohmann::json::array();
    for (const auto& p : cfg.profiles) {
        profArr.push_back({
            {"label", p.label},
            {"host", p.host},
            {"port", p.port},
            {"username", p.username},
            {"role", p.role},
            {"accessToken", p.accessToken}
        });
    }

    nlohmann::json j = {
        {"serverHost", cfg.serverHost},
        {"serverPort", cfg.serverPort},
        {"accessToken", cfg.accessToken},
        {"username", cfg.username},
        {"userRole", cfg.userRole},
        {"activeProfileIdx", cfg.activeProfileIdx},
        {"profiles", profArr},
        {"directNcmInstall", cfg.directNcmInstall},
        {"autoStartQueue", cfg.autoStartQueue},
        {"ftpEnabled", cfg.ftpEnabled},
        {"ftpPort", cfg.ftpPort},
        {"soundEnabled", cfg.soundEnabled},
        {"bgmEnabled", cfg.bgmEnabled},
        {"bgmVolume", cfg.bgmVolume},
        {"waveIntensity", cfg.waveIntensity},
        {"waveTheme", static_cast<int>(cfg.waveTheme)},
        {"sortMode", static_cast<int>(cfg.sortMode)},
        {"clkProfile", static_cast<int>(cfg.clkProfile)},
        {"geminiApiKey", cfg.geminiApiKey},
        {"favoriteIds", cfg.favoriteIds}
    };

    std::ofstream out(kConfigPath, std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }
    out << j.dump(2);
    return out.good();
}

} // namespace xmb
