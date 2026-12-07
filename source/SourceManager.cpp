#include "SourceManager.hpp"
#include "config.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <curl/curl.h>
#include <dirent.h>
#include <fstream>
#include <nlohmann/json.hpp>
#include <switch.h>
#include <sys/stat.h>

namespace xmb {

static size_t SrcWriteCb(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t total = size * nmemb;
    auto* str = static_cast<std::string*>(userp);
    str->append(static_cast<const char*>(contents), total);
    return total;
}

static std::string HttpGetRaw(const std::string& url, long timeoutSec = 8L) {
    CURL* curl = curl_easy_init();
    if (!curl) return "";

    std::string body;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "STATION47-RIG/2.0 (Nintendo Switch)");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 4L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeoutSec);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, SrcWriteCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);

    CURLcode res = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK || code < 200 || code >= 300) {
        return "";
    }
    return body;
}

static bool EndsWithCaseInsensitive(const std::string& str, const std::string& suffix) {
    if (str.size() < suffix.size()) return false;
    size_t off = str.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(str[off + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

static bool ReadNroNacpMetadata(const std::string& path, std::string& outTitle, std::string& outAuthor, std::string& outVersion) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;

    uint8_t header[0x80] = {0};
    if (std::fread(header, 1, sizeof(header), fp) != sizeof(header)) {
        std::fclose(fp);
        return false;
    }

    // Проверка сигнатуры NRO0 по смещению 0x10 и общего размера NRO по 0x18
    if (std::memcmp(header + 0x10, "NRO0", 4) != 0) {
        std::fclose(fp);
        return false;
    }

    uint32_t nroSize = 0;
    std::memcpy(&nroSize, header + 0x18, sizeof(nroSize));
    if (nroSize < 0x80) {
        std::fclose(fp);
        return false;
    }

    if (std::fseek(fp, static_cast<long>(nroSize), SEEK_SET) != 0) {
        std::fclose(fp);
        return false;
    }

    // Секция ASET в конце .nro: magic(4) + ver(4) + icon(offset:u64,size:u64) + nacp(offset:u64,size:u64)
    uint8_t asetHdr[0x38] = {0};
    if (std::fread(asetHdr, 1, sizeof(asetHdr), fp) != sizeof(asetHdr)) {
        std::fclose(fp);
        return false;
    }
    if (std::memcmp(asetHdr, "ASET", 4) != 0) {
        std::fclose(fp);
        return false;
    }

    uint64_t nacpOffset = 0;
    uint64_t nacpSize = 0;
    std::memcpy(&nacpOffset, asetHdr + 0x18, sizeof(nacpOffset));
    std::memcpy(&nacpSize, asetHdr + 0x20, sizeof(nacpSize));

    if (nacpSize < sizeof(NacpStruct)) {
        std::fclose(fp);
        return false;
    }

    if (std::fseek(fp, static_cast<long>(nroSize + nacpOffset), SEEK_SET) != 0) {
        std::fclose(fp);
        return false;
    }

    auto nacp = std::make_unique<NacpStruct>();
    if (std::fread(nacp.get(), 1, sizeof(NacpStruct), fp) != sizeof(NacpStruct)) {
        std::fclose(fp);
        return false;
    }
    std::fclose(fp);

    NacpLanguageEntry* langEntry = nullptr;
    if (R_SUCCEEDED(nacpGetLanguageEntry(nacp.get(), &langEntry)) && langEntry != nullptr) {
        if (langEntry->name[0] != '\0') outTitle = langEntry->name;
        if (langEntry->author[0] != '\0') outAuthor = langEntry->author;
    } else {
        for (int i = 0; i < 16; ++i) {
            if (nacp->lang[i].name[0] != '\0') {
                outTitle = nacp->lang[i].name;
                outAuthor = nacp->lang[i].author;
                break;
            }
        }
    }
    if (nacp->display_version[0] != '\0') {
        outVersion = nacp->display_version;
    }
    return !outTitle.empty();
}

static void ScanNroDirectory(const std::string& dirPath, int depth, std::vector<NroAppEntry>& out) {
    if (depth > 2) return;
    DIR* d = opendir(dirPath.c_str());
    if (!d) return;

    struct dirent* ent = nullptr;
    while ((ent = readdir(d)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        std::string full = dirPath + "/" + ent->d_name;
        struct stat st {};
        if (stat(full.c_str(), &st) != 0) continue;

        if (S_ISDIR(st.st_mode)) {
            if (std::strcmp(ent->d_name, "Station47") == 0) continue;
            ScanNroDirectory(full, depth + 1, out);
        } else if (EndsWithCaseInsensitive(ent->d_name, ".nro")) {
            std::string fileName = ent->d_name;
            if (fileName == "Station47.nro") continue;

            NroAppEntry app;
            app.nroPath = full;
            app.sizeBytes = static_cast<uint64_t>(st.st_size);
            app.id = "nro:" + full;

            std::string title, author, ver;
            ReadNroNacpMetadata(full, title, author, ver);
            if (title.empty()) {
                size_t dot = fileName.find_last_of('.');
                title = (dot != std::string::npos) ? fileName.substr(0, dot) : fileName;
            }
            app.title = title;
            app.author = author.empty() ? "Homebrew" : author;
            app.version = ver.empty() ? "NRO" : ver;

            std::string low = app.title;
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (low.find("sphaira") != std::string::npos) app.emblem = "sphaira";
            else if (low.find("dbi") != std::string::npos) app.emblem = "DBI";
            else if (low.find("jksv") != std::string::npos) app.emblem = "cube";
            else if (low.find("retro") != std::string::npos) app.emblem = "RET";
            else if (low.find("tinfoil") != std::string::npos) app.emblem = "TIN";
            else app.emblem = app.title.substr(0, std::min<size_t>(3, app.title.size()));

            out.push_back(std::move(app));
        }
    }
    closedir(d);
}

std::vector<NroAppEntry> SourceManager::ScanLocalNroApps() {
    std::vector<NroAppEntry> list;

    // Встроенные модули STATION 47 (RIG Edition)
    {
        NroAppEntry clk;
        clk.id = "builtin:clk_boost";
        clk.title = "CLK // BOOST";
        clk.author = "STATION 47 RIG";
        clk.version = "2.0.1";
        clk.sizeBytes = 0;
        clk.emblem = "power";
        clk.isClkCard = true;
        list.push_back(std::move(clk));

        NroAppEntry jksv;
        jksv.id = "builtin:jksv_vault";
        jksv.title = "JKSV // VAULT";
        jksv.author = "STATION 47 RIG";
        jksv.version = "11.08";
        jksv.sizeBytes = 0;
        jksv.emblem = "cube";
        jksv.isJksvCard = true;
        list.push_back(std::move(jksv));
    }

    ScanNroDirectory("sdmc:/switch", 0, list);

    std::sort(list.begin() + 2, list.end(), [](const NroAppEntry& a, const NroAppEntry& b) {
        return a.title < b.title;
    });
    return list;
}

void SourceManager::EnsureDefaultSourcesFile() {
    ConfigManager::EnsureDirectories();
    struct stat st {};
    if (stat(ConfigManager::kSourcesPath, &st) == 0 && st.st_size > 10) {
        return;
    }

    nlohmann::json def = {
        {"sources", {
            {
                {"name", "Homebrew App Store"},
                {"type", "hb_appstore"},
                {"url", "https://www.hb-app.store/store.json"}
            },
            {
                {"name", "Atmosphere CFW"},
                {"type", "github_release"},
                {"url", "https://api.github.com/repos/Atmosphere-NX/Atmosphere/releases/latest"}
            },
            {
                {"name", "Hekate Bootloader"},
                {"type", "github_release"},
                {"url", "https://api.github.com/repos/CTCaer/hekate/releases/latest"}
            },
            {
                {"name", "STATION 47 Releases"},
                {"type", "github_release"},
                {"url", "https://api.github.com/repos/switchxmb/Station47/releases/latest"}
            }
        }}
    };

    std::ofstream out(ConfigManager::kSourcesPath, std::ios::trunc);
    if (out.is_open()) {
        out << def.dump(2);
    }
}

std::vector<CatalogSourceConfig> SourceManager::LoadSourcesConfig() {
    EnsureDefaultSourcesFile();
    std::vector<CatalogSourceConfig> out;

    std::ifstream in(ConfigManager::kSourcesPath);
    if (!in.is_open()) return out;

    auto j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_discarded()) return out;

    nlohmann::json arr = j.contains("sources") && j["sources"].is_array() ? j["sources"] : j;
    if (!arr.is_array()) return out;

    for (const auto& item : arr) {
        if (!item.is_object()) continue;
        CatalogSourceConfig s;
        s.name = item.value("name", "Catalog");
        s.type = item.value("type", "json_catalog");
        s.url  = item.value("url", "");
        if (!s.url.empty()) {
            out.push_back(std::move(s));
        }
    }
    return out;
}

std::vector<GameEntry> SourceManager::ParseJsonCatalog(const std::string& body, const std::string& srcName, const AppConfig&) {
    std::vector<GameEntry> out;
    auto j = nlohmann::json::parse(body, nullptr, false);
    if (j.is_discarded()) return out;

    nlohmann::json arr = j.is_array() ? j : (j.contains("items") && j["items"].is_array() ? j["items"] : nlohmann::json::array());
    for (const auto& item : arr) {
        if (!item.is_object()) continue;
        GameEntry g;
        g.title       = item.value("name", item.value("title", "Unknown"));
        g.id          = "ext:" + srcName + ":" + g.title;
        g.downloadUrl = item.value("url", item.value("download_url", ""));
        if (g.downloadUrl.empty()) continue;

        g.iconUrl     = item.value("icon_url", "");
        g.sizeBytes   = item.value("size", item.value("size_bytes", static_cast<uint64_t>(0)));
        g.version     = item.value("version", "1.0.0");
        g.titleId     = item.value("title_id", "0100000000000000");
        g.sourceName  = srcName;
        g.sourceKind  = HubSourceKind::NasServer;
        g.publisher   = srcName;

        std::string tp = item.value("type", "game");
        for (char& c : tp) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (tp == "dlc") {
            g.kind = ContentKind::Dlc;
            g.format = "DLC";
        } else if (tp == "update") {
            g.kind = ContentKind::Update;
            g.format = "UPD";
        } else if (tp == "homebrew" || tp == "nro") {
            g.kind = ContentKind::Homebrew;
            g.format = "NRO";
            g.targetSdDir = "sdmc:/switch";
        } else {
            g.kind = ContentKind::Base;
            g.format = "NSP";
        }

        size_t slash = g.downloadUrl.find_last_of('/');
        g.filename = (slash != std::string::npos) ? g.downloadUrl.substr(slash + 1) : (g.title + ".nsp");
        out.push_back(std::move(g));
    }
    return out;
}

std::vector<GameEntry> SourceManager::ParseHomebrewStore(const std::string& body, const std::string& srcName) {
    std::vector<GameEntry> out;
    auto j = nlohmann::json::parse(body, nullptr, false);
    if (j.is_discarded() || !j.contains("packages") || !j["packages"].is_array()) return out;

    int limit = 0;
    for (const auto& pkg : j["packages"]) {
        if (!pkg.is_object()) continue;
        std::string name = pkg.value("name", "");
        std::string title = pkg.value("title", name);
        if (name.empty()) continue;

        GameEntry g;
        g.id          = "hb:" + name;
        g.title       = title;
        g.version     = pkg.value("version", "1.0");
        g.publisher   = pkg.value("author", "HB AppStore");
        g.description = pkg.value("description", "");
        g.sizeBytes   = static_cast<uint64_t>(pkg.value("filesize", 0)) * 1024ULL;
        g.kind        = ContentKind::Homebrew;
        g.sourceKind  = HubSourceKind::HomebrewStore;
        g.sourceName  = srcName;
        g.format      = "ZIP";
        g.platform    = "switch";
        g.platformLabel = "Homebrew AppStore";
        g.targetSdDir = ConfigManager::kDlDir;
        g.filename    = name + ".zip";
        g.downloadUrl = "https://switch.cdn.fortheusers.org/zips/" + name + ".zip";
        g.iconUrl     = "https://switch.cdn.fortheusers.org/packages/" + name + "/icon.png";
        out.push_back(std::move(g));

        if (++limit >= 80) break;
    }
    return out;
}

std::vector<GameEntry> SourceManager::ParseGithubRelease(const std::string& body, const std::string& srcName) {
    std::vector<GameEntry> out;
    auto j = nlohmann::json::parse(body, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return out;

    std::string tag = j.value("tag_name", "latest");
    if (!j.contains("assets") || !j["assets"].is_array()) return out;

    for (const auto& asset : j["assets"]) {
        if (!asset.is_object()) continue;
        std::string assetName = asset.value("name", "");
        std::string dlUrl = asset.value("browser_download_url", "");
        if (assetName.empty() || dlUrl.empty()) continue;

        GameEntry g;
        g.id          = "gh:" + srcName + ":" + assetName;
        g.title       = srcName + " (" + assetName + ")";
        g.version     = tag;
        g.sizeBytes   = asset.value("size", static_cast<uint64_t>(0));
        g.kind        = EndsWithCaseInsensitive(assetName, ".nro") ? ContentKind::Homebrew : ContentKind::Update;
        g.sourceKind  = HubSourceKind::GithubUpdates;
        g.sourceName  = "GITHUB";
        g.format      = EndsWithCaseInsensitive(assetName, ".nro") ? "NRO" : "ZIP";
        g.publisher   = "GitHub Releases";
        g.targetSdDir = EndsWithCaseInsensitive(assetName, ".nro") ? "sdmc:/switch" : ConfigManager::kDlDir;
        g.filename    = assetName;
        g.downloadUrl = dlUrl;
        out.push_back(std::move(g));
    }
    return out;
}

std::vector<GameEntry> SourceManager::FetchExternalSources(const AppConfig& cfg) {
    std::vector<GameEntry> combined;
    auto sources = LoadSourcesConfig();

    for (const auto& src : sources) {
        std::string body;
        if (src.url.rfind("sdmc:/", 0) == 0) {
            std::ifstream in(src.url);
            if (in.is_open()) {
                body.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            }
        } else {
            body = HttpGetRaw(src.url, 10L);
        }
        if (body.empty()) continue;

        std::vector<GameEntry> parsed;
        if (src.type == "hb_appstore") {
            parsed = ParseHomebrewStore(body, src.name);
        } else if (src.type == "github_release") {
            parsed = ParseGithubRelease(body, src.name);
        } else {
            parsed = ParseJsonCatalog(body, src.name, cfg);
        }
        combined.insert(combined.end(), std::make_move_iterator(parsed.begin()), std::make_move_iterator(parsed.end()));
    }
    return combined;
}

} // namespace xmb
