#include "http_client.hpp"
#include "config.hpp"

#include <arpa/inet.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace xmb {

void HttpClient::GlobalInit() {
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

void HttpClient::GlobalCleanup() {
    curl_global_cleanup();
}

static std::string ResolveUrl(const AppConfig& cfg, const std::string& urlOrPath) {
    if (urlOrPath.rfind("http://", 0) == 0 || urlOrPath.rfind("https://", 0) == 0) {
        return urlOrPath;
    }
    return cfg.BaseUrl() + urlOrPath;
}

static std::string SanitizeCacheName(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_') {
            out.push_back(c);
        } else {
            out.push_back('_');
        }
    }
    return out.empty() ? "icon" : out;
}

DiscoveredServer HttpClient::DiscoverServerUdp(int timeoutMs) {
    DiscoveredServer out;
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return out;

    int broadcastEnable = 1;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &broadcastEnable, sizeof(broadcastEnable));

    sockaddr_in bindAddr{};
    bindAddr.sin_family = AF_INET;
    bindAddr.sin_port = htons(0);
    bindAddr.sin_addr.s_addr = INADDR_ANY;
    bind(sock, reinterpret_cast<sockaddr*>(&bindAddr), sizeof(bindAddr));

    sockaddr_in dstAddr{};
    dstAddr.sin_family = AF_INET;
    dstAddr.sin_port = htons(8421);
    dstAddr.sin_addr.s_addr = htonl(INADDR_BROADCAST);

    const char* magic = "SWITCHXMB_DISCOVER";
    sendto(sock, magic, std::strlen(magic), 0, reinterpret_cast<sockaddr*>(&dstAddr), sizeof(dstAddr));

    pollfd pfd{};
    pfd.fd = sock;
    pfd.events = POLLIN;
    if (poll(&pfd, 1, timeoutMs) > 0 && (pfd.revents & POLLIN)) {
        char buf[512] = {0};
        sockaddr_in srcAddr{};
        socklen_t srcLen = sizeof(srcAddr);
        ssize_t n = recvfrom(sock, buf, sizeof(buf) - 1, 0, reinterpret_cast<sockaddr*>(&srcAddr), &srcLen);
        if (n > 0) {
            auto j = nlohmann::json::parse(buf, buf + n, nullptr, false);
            if (!j.is_discarded() && j.value("service", "") == "switchxmb") {
                char ipStr[INET_ADDRSTRLEN] = {0};
                inet_ntop(AF_INET, &srcAddr.sin_addr, ipStr, sizeof(ipStr));
                out.found = true;
                out.host = ipStr;
                out.port = static_cast<uint16_t>(j.value("port", 8420));
                out.name = j.value("server_name", "Torrent-NAS");
            }
        }
    }

    close(sock);
    return out;
}

static size_t WriteStringCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t total = size * nmemb;
    auto* str = static_cast<std::string*>(userp);
    str->append(static_cast<const char*>(contents), total);
    return total;
}

static size_t WriteFileCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    FILE* fp = static_cast<FILE*>(userp);
    return std::fwrite(contents, size, nmemb, fp);
}

static struct curl_slist* BuildAuthHeaders(const AppConfig& cfg, bool jsonBody = false) {
    struct curl_slist* headers = nullptr;
    if (!cfg.accessToken.empty()) {
        std::string h = "Authorization: Bearer " + cfg.accessToken;
        headers = curl_slist_append(headers, h.c_str());
    }
    if (jsonBody) {
        headers = curl_slist_append(headers, "Content-Type: application/json");
    }
    return headers;
}

static long PerformSimpleHttp(
    const AppConfig& cfg,
    const std::string& path,
    const std::string* postBody,
    std::string& outBody
) {
    CURL* curl = curl_easy_init();
    if (!curl) return 0;

    std::string url = cfg.BaseUrl() + path;
    struct curl_slist* headers = BuildAuthHeaders(cfg, postBody != nullptr);

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    if (headers) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    if (postBody) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, postBody->c_str());
    }
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteStringCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &outBody);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 4L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 8L);

    CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    if (res == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    }
    if (headers) curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return httpCode;
}

HealthInfo HttpClient::FetchHealth(const AppConfig& cfg) {
    HealthInfo info;
    std::string body;
    long code = PerformSimpleHttp(cfg, "/api/health", nullptr, body);
    if (code != 200) return info;
    auto j = nlohmann::json::parse(body, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return info;
    info.ok = true;
    info.authRequired = j.value("auth_required", false);
    info.serverName = j.value("server_name", cfg.serverHost);
    info.diskFreeBytes = j.value("disk_free_bytes", static_cast<uint64_t>(0));
    info.diskTotalBytes = j.value("disk_total_bytes", static_cast<uint64_t>(0));
    return info;
}

bool HttpClient::ClearServerCache(const AppConfig& cfg) {
    std::string empty = "{}";
    std::string body;
    long code = PerformSimpleHttp(cfg, "/api/cache/clear", &empty, body);
    return (code >= 200 && code < 300);
}

AuthResult HttpClient::Login(const AppConfig& cfg, const std::string& username, const std::string& password) {
    AuthResult res;
    nlohmann::json req = {{"username", username}, {"password", password}};
    std::string payload = req.dump();
    std::string body;
    long code = PerformSimpleHttp(cfg, "/api/auth/login", &payload, body);
    if (code != 200) {
        res.error = (code == 401) ? "Неверный логин или пароль" : ("Ошибка входа: HTTP " + std::to_string(code));
        return res;
    }
    auto j = nlohmann::json::parse(body, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        res.error = "Некорректный ответ сервера";
        return res;
    }
    res.ok = true;
    res.token = j.value("token", "");
    res.username = j.value("username", username);
    res.role = j.value("role", "guest");
    return res;
}

AuthResult HttpClient::RequestPairCode(const AppConfig& cfg) {
    AuthResult res;
    std::string empty = "{}";
    std::string body;
    long code = PerformSimpleHttp(cfg, "/api/auth/pair/request", &empty, body);
    if (code != 200) {
        res.error = "Не удалось запросить PIN-код";
        return res;
    }
    auto j = nlohmann::json::parse(body, nullptr, false);
    if (j.is_discarded() || !j.contains("code")) {
        res.error = "Ошибка генерации PIN";
        return res;
    }
    res.ok = true;
    res.pending = true;
    res.pairCode = j.value("code", "");
    return res;
}

AuthResult HttpClient::PollPairStatus(const AppConfig& cfg, const std::string& codeStr) {
    AuthResult res;
    std::string body;
    long code = PerformSimpleHttp(cfg, "/api/auth/pair/status/" + codeStr, nullptr, body);
    if (code != 200) {
        res.error = "Код истёк";
        return res;
    }
    auto j = nlohmann::json::parse(body, nullptr, false);
    if (j.is_discarded()) return res;

    std::string st = j.value("status", "pending");
    if (st == "approved") {
        res.ok = true;
        res.token = j.value("token", "");
        res.username = j.value("username", "switch");
        res.role = j.value("role", "guest");
    } else {
        res.pending = true;
    }
    return res;
}

std::vector<TorrentEntry> HttpClient::FetchTorrents(const AppConfig& cfg) {
    std::vector<TorrentEntry> out;
    std::string body;
    long code = PerformSimpleHttp(cfg, "/api/torrents", nullptr, body);
    if (code != 200) return out;
    auto j = nlohmann::json::parse(body, nullptr, false);
    if (j.is_discarded() || !j.contains("items") || !j["items"].is_array()) return out;

    for (const auto& t : j["items"]) {
        TorrentEntry e;
        e.name = t.value("name", "Torrent");
        e.progress = t.value("progress", 0.0f);
        e.speedBytes = t.value("speed_bytes", static_cast<uint64_t>(0));
        e.sizeBytes = t.value("size_bytes", static_cast<uint64_t>(0));
        e.state = t.value("state", "downloading");
        out.push_back(std::move(e));
    }
    return out;
}

LibraryResponse HttpClient::FetchLibrary(const AppConfig& cfg) {
    LibraryResponse resp;
    CURL* curl = curl_easy_init();
    if (!curl) {
        resp.error = "curl_easy_init failed";
        return resp;
    }

    std::string url = cfg.BaseUrl() + "/api/library";
    std::string body;
    struct curl_slist* headers = BuildAuthHeaders(cfg);

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    if (headers) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteStringCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 4L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);

    CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    if (headers) curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (httpCode == 401) {
        resp.authRequired = true;
        resp.error = "Требуется вход в сервер";
        return resp;
    }

    if (res != CURLE_OK || httpCode < 200 || httpCode >= 300) {
        resp.error = (res != CURLE_OK) ? curl_easy_strerror(res) : ("HTTP " + std::to_string(httpCode));
        return resp;
    }

    nlohmann::json j = nlohmann::json::parse(body, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        resp.error = "Некорректный JSON от сервера";
        return resp;
    }

    resp.serverName = j.value("server_name", cfg.serverHost);
    if (j.contains("items") && j["items"].is_array()) {
        for (const auto& item : j["items"]) {
            GameEntry g;
            g.id            = item.value("id", "");
            g.title         = item.value("title", "Unknown");
            g.titleId       = item.value("title_id", "0100000000000000");
            g.version       = item.value("version", "v1.0.0");
            g.versionNum    = item.value("version_num", static_cast<uint32_t>(0));
            g.platform      = item.value("platform", "switch");
            g.platformLabel = item.value("platform_label", "Nintendo Switch");
            g.targetSdDir   = item.value("target_sd_dir", ConfigManager::kDlDir);
            g.format        = item.value("format", "NSP");
            g.sizeBytes     = item.value("size_bytes", static_cast<uint64_t>(0));
            g.addedTs       = item.value("added_ts", static_cast<int64_t>(0));
            g.filename      = item.value("filename", "game.nsp");
            g.publisher     = item.value("publisher", "Torrent NAS");
            g.description   = item.value("description", "");
            g.iconUrl       = item.value("icon_url", "");
            g.downloadUrl   = item.value("download_url", "");
            g.sourceKind    = HubSourceKind::NasServer;
            g.sourceName    = "NAS SERVER";

            std::string cat = item.value("category", "base");
            if (cat == "update") {
                g.kind = ContentKind::Update;
            } else if (cat == "dlc") {
                g.kind = ContentKind::Dlc;
            } else if (cat == "rom") {
                g.kind = ContentKind::Rom;
            } else if (cat == "homebrew") {
                g.kind = ContentKind::Homebrew;
            } else {
                g.kind = ContentKind::Base;
            }
            resp.items.push_back(std::move(g));
        }
    }

    resp.ok = true;
    return resp;
}

bool HttpClient::EnsureIconCached(const AppConfig& cfg, const GameEntry& game, std::string& outLocalPath) {
    ConfigManager::EnsureDirectories();
    outLocalPath = std::string(ConfigManager::kCacheDir) + "/" + SanitizeCacheName(game.id) + ".png";

    struct stat st {};
    if (stat(outLocalPath.c_str(), &st) == 0 && st.st_size > 128) {
        return true;
    }

    if (game.iconUrl.empty()) {
        return false;
    }

    std::string tmpPath = outLocalPath + ".tmp";
    FILE* fp = std::fopen(tmpPath.c_str(), "wb");
    if (!fp) {
        return false;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        std::fclose(fp);
        std::remove(tmpPath.c_str());
        return false;
    }

    std::string url = ResolveUrl(cfg, game.iconUrl);
    bool isAbsolute = (game.iconUrl.rfind("http://", 0) == 0 || game.iconUrl.rfind("https://", 0) == 0);
    struct curl_slist* headers = isAbsolute ? nullptr : BuildAuthHeaders(cfg);

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    if (headers) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "STATION47-RIG/2.0");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteFileCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, fp);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 8L);

    CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    if (headers) curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    std::fclose(fp);

    if (res == CURLE_OK && httpCode == 200) {
        std::remove(outLocalPath.c_str());
        std::rename(tmpPath.c_str(), outLocalPath.c_str());
        return true;
    }

    std::remove(tmpPath.c_str());
    return false;
}

struct StreamContext {
    IContentInstaller* installer = nullptr;
    std::atomic<bool>* cancelFlag = nullptr;
    std::atomic<bool>* pauseFlag = nullptr;
    uint64_t resumeOffset = 0;
    uint64_t bytesWritten = 0;
    uint64_t totalBytes = 0;
    std::chrono::steady_clock::time_point lastTick;
    uint64_t lastTickBytes = 0;
    double ewmaSpeedMBps = 0.0;
    std::string error;
    const ProgressCallback* callback = nullptr;
};

static size_t StreamWriteCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    auto* ctx = static_cast<StreamContext*>(userp);
    if (ctx->cancelFlag->load() || ctx->pauseFlag->load()) {
        return 0;
    }

    size_t total = size * nmemb;
    if (!ctx->installer->WriteChunk(contents, total, ctx->error)) {
        return 0;
    }

    ctx->bytesWritten += total;

    auto now = std::chrono::steady_clock::now();
    double elapsed = std::chrono::duration<double>(now - ctx->lastTick).count();
    if (elapsed >= 0.20) {
        uint64_t delta = ctx->bytesWritten - ctx->lastTickBytes;
        double instantMBps = (static_cast<double>(delta) / (1024.0 * 1024.0)) / elapsed;
        ctx->ewmaSpeedMBps = (ctx->ewmaSpeedMBps <= 0.01)
            ? instantMBps
            : (0.35 * instantMBps + 0.65 * ctx->ewmaSpeedMBps);

        ctx->lastTick = now;
        ctx->lastTickBytes = ctx->bytesWritten;
        if (ctx->callback && *ctx->callback) {
            (*ctx->callback)(ctx->resumeOffset + ctx->bytesWritten, ctx->totalBytes, ctx->ewmaSpeedMBps);
        }
    }

    return total;
}

static int StreamProgressCallback(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto* ctx = static_cast<StreamContext*>(clientp);
    if (ctx->cancelFlag->load() || ctx->pauseFlag->load()) {
        return 1;
    }
    return 0;
}

bool HttpClient::StreamDownload(
    const AppConfig& cfg,
    const GameEntry& game,
    IContentInstaller& installer,
    std::atomic<bool>& cancelFlag,
    std::atomic<bool>& pauseFlag,
    const ProgressCallback& onProgress,
    std::string& outError
) {
    uint64_t resumeOffset = 0;
    if (!installer.BeginPackage(game, resumeOffset, outError)) {
        return false;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        outError = "Не удалось инициализировать libcurl";
        installer.Abort(false);
        return false;
    }

    StreamContext ctx;
    ctx.installer    = &installer;
    ctx.cancelFlag   = &cancelFlag;
    ctx.pauseFlag    = &pauseFlag;
    ctx.resumeOffset = resumeOffset;
    ctx.totalBytes   = game.sizeBytes;
    ctx.lastTick     = std::chrono::steady_clock::now();
    ctx.callback     = &onProgress;

    if (onProgress) {
        onProgress(resumeOffset, game.sizeBytes, 0.0);
    }

    std::string url = ResolveUrl(cfg, game.downloadUrl);
    bool isAbsolute = (game.downloadUrl.rfind("http://", 0) == 0 || game.downloadUrl.rfind("https://", 0) == 0);
    struct curl_slist* headers = isAbsolute ? nullptr : BuildAuthHeaders(cfg);

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    if (headers) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "STATION47-RIG/2.0");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, StreamWriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, StreamProgressCallback);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 512L * 1024L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 15L);

    if (resumeOffset > 0) {
        curl_easy_setopt(curl, CURLOPT_RESUME_FROM_LARGE, static_cast<curl_off_t>(resumeOffset));
    }

    CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    if (headers) curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (cancelFlag.load()) {
        installer.Abort(true);
        outError = "Загрузка отменена";
        return false;
    }

    if (pauseFlag.load()) {
        installer.Abort(false);
        outError = "Пауза";
        return false;
    }

    if (res != CURLE_OK || (httpCode != 200 && httpCode != 206)) {
        outError = !ctx.error.empty()
            ? ctx.error
            : (res != CURLE_OK ? curl_easy_strerror(res) : ("HTTP " + std::to_string(httpCode)));
        installer.Abort(false);
        return false;
    }

    if (!installer.Finalize(outError)) {
        installer.Abort(false);
        return false;
    }

    if (onProgress) {
        uint64_t finalSz = game.sizeBytes > 0 ? game.sizeBytes : (resumeOffset + ctx.bytesWritten);
        onProgress(finalSz, finalSz, 0.0);
    }
    return true;
}

} // namespace xmb
