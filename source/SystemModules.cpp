#include "SystemModules.hpp"
#include "config.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <curl/curl.h>
#include <dirent.h>
#include <memory>
#include <netinet/in.h>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <switch.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace xmb {

BackgroundFtpServer::~BackgroundFtpServer() {
    Stop();
}

void BackgroundFtpServer::Start(uint16_t port) {
    if (running_.exchange(true)) {
        return;
    }
    port_ = port;
    worker_ = std::thread(&BackgroundFtpServer::ServerLoop, this);
}

void BackgroundFtpServer::Stop() {
    if (!running_.exchange(false)) {
        return;
    }
    int ls = listenSock_.exchange(-1);
    if (ls >= 0) {
        shutdown(ls, SHUT_RDWR);
        close(ls);
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    std::lock_guard<std::mutex> lock(statusMutex_);
    clientActive_ = false;
    activeClientIp_.clear();
    currentSpeedMBps_ = 0.0;
}

FtpRuntimeStatus BackgroundFtpServer::GetStatus() const {
    FtpRuntimeStatus st;
    st.running = running_.load();
    std::lock_guard<std::mutex> lock(statusMutex_);
    st.active = clientActive_;
    st.clientIp = activeClientIp_;
    st.speedMBps = currentSpeedMBps_;
    return st;
}

bool BackgroundFtpServer::ConsumeNroUploadedFlag() {
    return nroUploaded_.exchange(false);
}

static bool SendAll(int sock, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        ssize_t n = send(sock, data.data() + sent, data.size() - sent, 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

static std::string NormalizeFtpPath(const std::string& cwd, const std::string& arg) {
    std::string combined;
    if (!arg.empty() && arg[0] == '/') {
        combined = arg;
    } else if (cwd == "/") {
        combined = "/" + arg;
    } else {
        combined = cwd + "/" + arg;
    }

    std::vector<std::string> parts;
    size_t i = 0;
    while (i < combined.size()) {
        while (i < combined.size() && combined[i] == '/') ++i;
        size_t start = i;
        while (i < combined.size() && combined[i] != '/') ++i;
        std::string seg = combined.substr(start, i - start);
        if (seg.empty() || seg == ".") continue;
        if (seg == "..") {
            if (!parts.empty()) parts.pop_back();
        } else {
            parts.push_back(std::move(seg));
        }
    }

    std::string res = "/";
    for (size_t idx = 0; idx < parts.size(); ++idx) {
        res += parts[idx];
        if (idx + 1 < parts.size()) res += "/";
    }
    return res;
}

static std::string ToSdmcPath(const std::string& vpath) {
    if (vpath == "/" || vpath.empty()) return "sdmc:/";
    if (vpath[0] == '/') return "sdmc:" + vpath;
    return "sdmc:/" + vpath;
}

static bool HasNroExt(const std::string& path) {
    if (path.size() < 4) return false;
    std::string tail = path.substr(path.size() - 4);
    for (char& c : tail) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return tail == ".nro";
}

void BackgroundFtpServer::HandleClient(int ctrlSock, const std::string& clientIp) {
    {
        std::lock_guard<std::mutex> lock(statusMutex_);
        clientActive_ = true;
        activeClientIp_ = clientIp;
        currentSpeedMBps_ = 0.0;
    }

    SendAll(ctrlSock, "220 STATION 47 RIG FTP Ready\r\n");

    std::string cwd = "/";
    int pasvListen = -1;
    std::string cmdBuf;
    char rxBuf[1024];

    auto closePasv = [&]() {
        if (pasvListen >= 0) {
            close(pasvListen);
            pasvListen = -1;
        }
    };

    auto acceptData = [&]() -> int {
        if (pasvListen < 0) return -1;
        pollfd pfd{pasvListen, POLLIN, 0};
        if (poll(&pfd, 1, 8000) <= 0) {
            closePasv();
            return -1;
        }
        int dataSock = accept(pasvListen, nullptr, nullptr);
        closePasv();
        return dataSock;
    };

    while (running_.load()) {
        pollfd pfd{ctrlSock, POLLIN, 0};
        int pr = poll(&pfd, 1, 250);
        if (pr < 0) break;
        if (pr == 0) continue;

        ssize_t n = recv(ctrlSock, rxBuf, sizeof(rxBuf), 0);
        if (n <= 0) break;
        cmdBuf.append(rxBuf, static_cast<size_t>(n));

        size_t pos;
        while ((pos = cmdBuf.find('\n')) != std::string::npos) {
            std::string line = cmdBuf.substr(0, pos);
            cmdBuf.erase(0, pos + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;

            size_t sp = line.find(' ');
            std::string cmd = (sp == std::string::npos) ? line : line.substr(0, sp);
            std::string arg = (sp == std::string::npos) ? "" : line.substr(sp + 1);
            for (char& c : cmd) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

            if (cmd == "USER") {
                SendAll(ctrlSock, "331 Anonymous OK, send PASS\r\n");
            } else if (cmd == "PASS") {
                SendAll(ctrlSock, "230 Logged in to STATION 47\r\n");
            } else if (cmd == "SYST") {
                SendAll(ctrlSock, "215 UNIX Type: L8\r\n");
            } else if (cmd == "FEAT") {
                SendAll(ctrlSock, "211-Features:\r\n SIZE\r\n UTF8\r\n PASV\r\n211 End\r\n");
            } else if (cmd == "OPTS" || cmd == "NOOP" || cmd == "TYPE") {
                SendAll(ctrlSock, "200 OK\r\n");
            } else if (cmd == "PWD" || cmd == "XPWD") {
                SendAll(ctrlSock, "257 \"" + cwd + "\" is current directory\r\n");
            } else if (cmd == "CWD") {
                std::string next = NormalizeFtpPath(cwd, arg);
                std::string phys = ToSdmcPath(next);
                struct stat st {};
                if (next == "/" || (stat(phys.c_str(), &st) == 0 && S_ISDIR(st.st_mode))) {
                    cwd = next;
                    SendAll(ctrlSock, "250 Directory changed\r\n");
                } else {
                    SendAll(ctrlSock, "550 Directory not found\r\n");
                }
            } else if (cmd == "CDUP") {
                cwd = NormalizeFtpPath(cwd, "..");
                SendAll(ctrlSock, "250 Directory changed\r\n");
            } else if (cmd == "SIZE") {
                std::string vpath = NormalizeFtpPath(cwd, arg);
                struct stat st {};
                if (stat(ToSdmcPath(vpath).c_str(), &st) == 0 && !S_ISDIR(st.st_mode)) {
                    SendAll(ctrlSock, "213 " + std::to_string(static_cast<unsigned long long>(st.st_size)) + "\r\n");
                } else {
                    SendAll(ctrlSock, "550 File not found\r\n");
                }
            } else if (cmd == "PASV") {
                closePasv();
                pasvListen = socket(AF_INET, SOCK_STREAM, 0);
                sockaddr_in localAddr{};
                socklen_t addrLen = sizeof(localAddr);
                getsockname(ctrlSock, reinterpret_cast<sockaddr*>(&localAddr), &addrLen);

                sockaddr_in dataAddr{};
                dataAddr.sin_family = AF_INET;
                dataAddr.sin_addr = localAddr.sin_addr;
                dataAddr.sin_port = 0;
                if (pasvListen >= 0 &&
                    bind(pasvListen, reinterpret_cast<sockaddr*>(&dataAddr), sizeof(dataAddr)) == 0 &&
                    listen(pasvListen, 1) == 0) {
                    sockaddr_in bound{};
                    socklen_t bLen = sizeof(bound);
                    getsockname(pasvListen, reinterpret_cast<sockaddr*>(&bound), &bLen);
                    uint32_t ip = ntohl(bound.sin_addr.s_addr);
                    uint16_t dp = ntohs(bound.sin_port);
                    char msg[128];
                    std::snprintf(
                        msg,
                        sizeof(msg),
                        "227 Entering Passive Mode (%u,%u,%u,%u,%u,%u)\r\n",
                        (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF,
                        (dp >> 8) & 0xFF, dp & 0xFF
                    );
                    SendAll(ctrlSock, msg);
                } else {
                    closePasv();
                    SendAll(ctrlSock, "425 Cannot open passive socket\r\n");
                }
            } else if (cmd == "LIST" || cmd == "NLST") {
                int ds = acceptData();
                if (ds < 0) {
                    SendAll(ctrlSock, "425 Can't open data connection\r\n");
                    continue;
                }
                SendAll(ctrlSock, "150 Opening ASCII mode data connection\r\n");
                std::string physDir = ToSdmcPath(cwd);
                DIR* d = opendir(physDir.c_str());
                std::string listing;
                if (d) {
                    struct dirent* ent;
                    while ((ent = readdir(d)) != nullptr) {
                        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
                        if (cmd == "NLST") {
                            listing += std::string(ent->d_name) + "\r\n";
                        } else {
                            std::string full = physDir + "/" + ent->d_name;
                            struct stat st {};
                            stat(full.c_str(), &st);
                            bool isDir = S_ISDIR(st.st_mode);
                            char row[512];
                            std::snprintf(
                                row,
                                sizeof(row),
                                "%s 1 switch switch %llu Jan 01 12:00 %s\r\n",
                                isDir ? "drwxr-xr-x" : "-rw-r--r--",
                                static_cast<unsigned long long>(isDir ? 0 : st.st_size),
                                ent->d_name
                            );
                            listing += row;
                        }
                    }
                    closedir(d);
                }
                SendAll(ds, listing);
                close(ds);
                SendAll(ctrlSock, "226 Transfer complete\r\n");
            } else if (cmd == "RETR") {
                std::string vpath = NormalizeFtpPath(cwd, arg);
                std::string phys = ToSdmcPath(vpath);
                FILE* fp = std::fopen(phys.c_str(), "rb");
                int ds = acceptData();
                if (!fp || ds < 0) {
                    if (fp) std::fclose(fp);
                    if (ds >= 0) close(ds);
                    SendAll(ctrlSock, "550 Failed to open file\r\n");
                    continue;
                }
                SendAll(ctrlSock, "150 Opening binary mode data connection\r\n");
                char buf[32768];
                auto t0 = std::chrono::steady_clock::now();
                uint64_t totalSent = 0;
                size_t rd;
                while (running_.load() && (rd = std::fread(buf, 1, sizeof(buf), fp)) > 0) {
                    ssize_t wr = send(ds, buf, rd, 0);
                    if (wr <= 0) break;
                    totalSent += static_cast<uint64_t>(wr);
                    double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    if (dt >= 0.25) {
                        std::lock_guard<std::mutex> lock(statusMutex_);
                        currentSpeedMBps_ = (static_cast<double>(totalSent) / (1024.0 * 1024.0)) / dt;
                    }
                }
                std::fclose(fp);
                close(ds);
                {
                    std::lock_guard<std::mutex> lock(statusMutex_);
                    currentSpeedMBps_ = 0.0;
                }
                SendAll(ctrlSock, "226 Transfer complete\r\n");
            } else if (cmd == "STOR") {
                std::string vpath = NormalizeFtpPath(cwd, arg);
                std::string phys = ToSdmcPath(vpath);
                FILE* fp = std::fopen(phys.c_str(), "wb");
                int ds = acceptData();
                if (!fp || ds < 0) {
                    if (fp) std::fclose(fp);
                    if (ds >= 0) close(ds);
                    SendAll(ctrlSock, "550 Failed to create file\r\n");
                    continue;
                }
                SendAll(ctrlSock, "150 Opening binary mode data connection\r\n");
                char buf[32768];
                auto t0 = std::chrono::steady_clock::now();
                uint64_t totalRecv = 0;
                ssize_t rd;
                while (running_.load() && (rd = recv(ds, buf, sizeof(buf), 0)) > 0) {
                    std::fwrite(buf, 1, static_cast<size_t>(rd), fp);
                    totalRecv += static_cast<uint64_t>(rd);
                    double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    if (dt >= 0.25) {
                        std::lock_guard<std::mutex> lock(statusMutex_);
                        currentSpeedMBps_ = (static_cast<double>(totalRecv) / (1024.0 * 1024.0)) / dt;
                    }
                }
                std::fclose(fp);
                close(ds);
                {
                    std::lock_guard<std::mutex> lock(statusMutex_);
                    currentSpeedMBps_ = 0.0;
                }
                if (HasNroExt(vpath) && vpath.rfind("/switch", 0) == 0) {
                    nroUploaded_.store(true);
                }
                SendAll(ctrlSock, "226 Transfer complete\r\n");
            } else if (cmd == "DELE") {
                std::string phys = ToSdmcPath(NormalizeFtpPath(cwd, arg));
                SendAll(ctrlSock, (std::remove(phys.c_str()) == 0) ? "250 Deleted\r\n" : "550 Delete failed\r\n");
            } else if (cmd == "MKD") {
                std::string phys = ToSdmcPath(NormalizeFtpPath(cwd, arg));
                SendAll(ctrlSock, (mkdir(phys.c_str(), 0777) == 0) ? "257 Directory created\r\n" : "550 Create failed\r\n");
            } else if (cmd == "RMD") {
                std::string phys = ToSdmcPath(NormalizeFtpPath(cwd, arg));
                SendAll(ctrlSock, (rmdir(phys.c_str()) == 0) ? "250 Removed\r\n" : "550 Remove failed\r\n");
            } else if (cmd == "QUIT") {
                SendAll(ctrlSock, "221 Goodbye\r\n");
                break;
            } else {
                SendAll(ctrlSock, "502 Command not implemented\r\n");
            }
        }
    }

    closePasv();
    close(ctrlSock);

    std::lock_guard<std::mutex> lock(statusMutex_);
    clientActive_ = false;
    activeClientIp_.clear();
    currentSpeedMBps_ = 0.0;
}

void BackgroundFtpServer::ServerLoop() {
    int ls = socket(AF_INET, SOCK_STREAM, 0);
    if (ls < 0) {
        running_.store(false);
        return;
    }

    int opt = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port_);

    if (bind(ls, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(ls, 2) != 0) {
        close(ls);
        running_.store(false);
        return;
    }

    listenSock_.store(ls);

    while (running_.load()) {
        pollfd pfd{ls, POLLIN, 0};
        int pr = poll(&pfd, 1, 250);
        if (pr <= 0) continue;

        sockaddr_in cliAddr{};
        socklen_t cliLen = sizeof(cliAddr);
        int cliSock = accept(ls, reinterpret_cast<sockaddr*>(&cliAddr), &cliLen);
        if (cliSock >= 0) {
            char ipBuf[INET_ADDRSTRLEN] = {0};
            inet_ntop(AF_INET, &cliAddr.sin_addr, ipBuf, sizeof(ipBuf));
            HandleClient(cliSock, std::string(ipBuf));
        }
    }

    int cur = listenSock_.exchange(-1);
    if (cur >= 0) close(cur);
}

void TelemetrySampler::Sample(SystemStatus& status) {
    status.fullRamMode = (appletGetAppletType() == AppletType_Application);

    u32 bat = 100;
    if (R_SUCCEEDED(psmGetBatteryChargePercentage(&bat))) {
        status.batteryPercent = bat;
    }
    PsmChargerType chg = PsmChargerType_Unconnected;
    if (R_SUCCEEDED(psmGetChargerType(&chg))) {
        status.isCharging = (chg != PsmChargerType_Unconnected);
    }

    TsSession tsSess{};
    if (R_SUCCEEDED(tsOpenSession(&tsSess, TsDeviceCode_LocationInternal))) {
        float tempF = 0.0f;
        if (R_SUCCEEDED(tsSessionGetTemperature(&tsSess, &tempF))) {
            status.socTempC = static_cast<int>(tempF);
        }
        tsSessionClose(&tsSess);
    }

    NifmInternetConnectionType connType;
    u32 wifiStr = 0;
    NifmInternetConnectionStatus connStat;
    if (R_SUCCEEDED(nifmGetInternetConnectionStatus(&connType, &wifiStr, &connStat))) {
        status.wifiStrength = (connStat == NifmInternetConnectionStatus_Connected) ? wifiStr : 0;
    }
    u32 ipAddr = 0;
    if (R_SUCCEEDED(nifmGetCurrentIpAddress(&ipAddr)) && ipAddr != 0) {
        in_addr ina{};
        ina.s_addr = ipAddr;
        char ipStr[INET_ADDRSTRLEN] = {0};
        if (inet_ntop(AF_INET, &ina, ipStr, sizeof(ipStr))) {
            status.localIp = ipStr;
        }
    }

    struct statvfs sdmcStat {};
    if (statvfs("sdmc:/", &sdmcStat) == 0) {
        status.sdFreeBytes  = static_cast<uint64_t>(sdmcStat.f_bavail) * static_cast<uint64_t>(sdmcStat.f_frsize);
        status.sdTotalBytes = static_cast<uint64_t>(sdmcStat.f_blocks) * static_cast<uint64_t>(sdmcStat.f_frsize);
    }

    std::time_t tt = std::time(nullptr);
    if (std::tm* lt = std::localtime(&tt)) {
        char tbuf[16];
        std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d", lt->tm_hour, lt->tm_min);
        status.clockText = tbuf;
    }
}

bool ClkBoostController::ApplyProfile(ClkProfileId profile, SystemStatus& outStatus) {
    const ClkProfileInfo& info = GetClkProfileInfo(profile);
    outStatus.cpuMhz = info.cpuMhz;
    outStatus.gpuMhz = info.gpuMhz;
    outStatus.ramMhz = info.ramMhz;

    ClkrstSession cpuSess{}, gpuSess{}, emcSess{};
    bool okAny = false;

    if (R_SUCCEEDED(clkrstOpenSession(&cpuSess, PcvModuleId_CpuBus, 3))) {
        if (R_SUCCEEDED(clkrstSetClockRate(&cpuSess, info.cpuHz))) okAny = true;
        clkrstCloseSession(&cpuSess);
    }
    if (R_SUCCEEDED(clkrstOpenSession(&gpuSess, PcvModuleId_GPU, 3))) {
        if (R_SUCCEEDED(clkrstSetClockRate(&gpuSess, info.gpuHz))) okAny = true;
        clkrstCloseSession(&gpuSess);
    }
    if (R_SUCCEEDED(clkrstOpenSession(&emcSess, PcvModuleId_EMC, 3))) {
        if (R_SUCCEEDED(clkrstSetClockRate(&emcSess, info.ramHz))) okAny = true;
        clkrstCloseSession(&emcSess);
    }
    return okAny;
}

static uint64_t CalcDirBytes(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return 0;
    uint64_t sum = 0;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        std::string child = dir + "/" + ent->d_name;
        struct stat st {};
        if (stat(child.c_str(), &st) == 0) {
            if (S_ISDIR(st.st_mode)) sum += CalcDirBytes(child);
            else sum += static_cast<uint64_t>(st.st_size);
        }
    }
    closedir(d);
    return sum;
}

static bool CopyDirectoryRecursive(const std::string& src, const std::string& dst) {
    mkdir(dst.c_str(), 0777);
    DIR* d = opendir(src.c_str());
    if (!d) return false;
    struct dirent* ent;
    bool ok = true;
    char buf[65536];
    while ((ent = readdir(d)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        std::string sPath = src + "/" + ent->d_name;
        std::string dPath = dst + "/" + ent->d_name;
        struct stat st {};
        if (stat(sPath.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (!CopyDirectoryRecursive(sPath, dPath)) ok = false;
        } else {
            FILE* fin = std::fopen(sPath.c_str(), "rb");
            FILE* fout = std::fopen(dPath.c_str(), "wb");
            if (!fin || !fout) {
                if (fin) std::fclose(fin);
                if (fout) std::fclose(fout);
                ok = false;
                continue;
            }
            size_t n;
            while ((n = std::fread(buf, 1, sizeof(buf), fin)) > 0) {
                std::fwrite(buf, 1, n, fout);
            }
            std::fclose(fin);
            std::fclose(fout);
        }
    }
    closedir(d);
    return ok;
}

static void ClearDirectoryContents(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        std::string child = dir + "/" + ent->d_name;
        struct stat st {};
        if (stat(child.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            ClearDirectoryContents(child);
            rmdir(child.c_str());
        } else {
            std::remove(child.c_str());
        }
    }
    closedir(d);
}

static bool ResolveActiveUserUid(AccountUid& outUid) {
    if (R_FAILED(accountInitialize(AccountServiceType_Application))) {
        return false;
    }
    bool ok = R_SUCCEEDED(accountGetPreselectedUser(&outUid));
    if (!ok) {
        s32 actual = 0;
        AccountUid uids[4]{};
        if (R_SUCCEEDED(accountListAllUsers(uids, 4, &actual)) && actual > 0) {
            outUid = uids[0];
            ok = true;
        }
    }
    accountExit();
    return ok;
}

std::vector<SaveGameEntry> JksvSaveManager::EnumerateSaves() {
    ConfigManager::EnsureDirectories();
    std::vector<SaveGameEntry> out;

    if (R_SUCCEEDED(nsInitialize())) {
        constexpr s32 kBatch = 64;
        std::vector<NsApplicationRecord> recs(kBatch);
        s32 off = 0, cnt = 0;
        auto ctrl = std::make_unique<NsApplicationControlData>();

        if (R_SUCCEEDED(nsListApplicationRecord(recs.data(), kBatch, off, &cnt))) {
            for (s32 i = 0; i < cnt && out.size() < 24; ++i) {
                SaveGameEntry sg;
                sg.titleId = recs[i].application_id;
                char hexBuf[24];
                std::snprintf(hexBuf, sizeof(hexBuf), "%016llX", static_cast<unsigned long long>(sg.titleId));
                sg.titleIdHex = hexBuf;
                sg.title = sg.titleIdHex;

                u64 actualSize = 0;
                if (R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage, sg.titleId, ctrl.get(), sizeof(NsApplicationControlData), &actualSize))) {
                    NacpLanguageEntry* lang = nullptr;
                    if (R_SUCCEEDED(nacpGetLanguageEntry(&ctrl->nacp, &lang)) && lang && lang->name[0] != '\0') {
                        sg.title = lang->name;
                    }
                }

                std::string backupRoot = std::string(ConfigManager::kJksvDir) + "/" + sg.titleIdHex;
                DIR* bd = opendir(backupRoot.c_str());
                if (bd) {
                    struct dirent* bent;
                    while ((bent = readdir(bd)) != nullptr) {
                        if (std::strcmp(bent->d_name, ".") == 0 || std::strcmp(bent->d_name, "..") == 0) continue;
                        std::string sp = backupRoot + "/" + bent->d_name;
                        struct stat st {};
                        if (stat(sp.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                            SaveSnapshot snap;
                            snap.folderName = bent->d_name;
                            snap.timestamp = bent->d_name;
                            snap.path = sp;
                            snap.sizeBytes = CalcDirBytes(sp);
                            sg.snapshots.push_back(std::move(snap));
                        }
                    }
                    closedir(bd);
                    std::sort(sg.snapshots.begin(), sg.snapshots.end(), [](const SaveSnapshot& a, const SaveSnapshot& b) {
                        return a.folderName > b.folderName;
                    });
                }
                out.push_back(std::move(sg));
            }
        }
        nsExit();
    }
    return out;
}

bool JksvSaveManager::BackupSave(const SaveGameEntry& game, std::string& outMsg) {
    AccountUid uid{};
    if (!ResolveActiveUserUid(uid)) {
        outMsg = "Не найден профиль пользователя Switch";
        return false;
    }

    if (R_FAILED(fsdevMountSaveData("s47save", game.titleId, uid))) {
        outMsg = "Не удалось смонтировать SaveData для " + game.titleIdHex;
        return false;
    }

    std::string gameDir = std::string(ConfigManager::kJksvDir) + "/" + game.titleIdHex;
    mkdir(gameDir.c_str(), 0777);

    std::time_t tt = std::time(nullptr);
    char stamp[32] = "backup";
    if (std::tm* lt = std::localtime(&tt)) {
        std::snprintf(stamp, sizeof(stamp), "%04d-%02d-%02d_%02d-%02d-%02d",
                      lt->tm_year + 1900, lt->tm_mon + 1, lt->tm_mday,
                      lt->tm_hour, lt->tm_min, lt->tm_sec);
    }

    std::string dstDir = gameDir + "/" + stamp;
    bool ok = CopyDirectoryRecursive("s47save:/", dstDir);
    fsdevUnmountDevice("s47save");

    outMsg = ok ? ("Бэкап сохранён: " + std::string(stamp)) : "Ошибка копирования SaveData";
    return ok;
}

bool JksvSaveManager::RestoreSave(const SaveGameEntry& game, const SaveSnapshot& snap, std::string& outMsg) {
    AccountUid uid{};
    if (!ResolveActiveUserUid(uid)) {
        outMsg = "Не найден профиль пользователя Switch";
        return false;
    }

    if (R_FAILED(fsdevMountSaveData("s47save", game.titleId, uid))) {
        outMsg = "Не удалось смонтировать SaveData";
        return false;
    }

    ClearDirectoryContents("s47save:/");
    bool ok = CopyDirectoryRecursive(snap.path, "s47save:/");
    bool committed = ok && R_SUCCEEDED(fsdevCommitDevice("s47save"));
    fsdevUnmountDevice("s47save");

    outMsg = committed ? ("Сохранение восстановлено: " + snap.timestamp) : "Ошибка восстановления SaveData";
    return committed;
}

static size_t GeminiWriteCb(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t total = size * nmemb;
    static_cast<std::string*>(userp)->append(static_cast<const char*>(contents), total);
    return total;
}

std::string GeminiTerminalClient::AskGemini(
    const std::string& apiKey,
    const std::string& prompt,
    const std::string& telemetrySummary,
    bool& outOk
) {
    outOk = false;
    if (apiKey.empty()) {
        return "GEMINI API KEY не задан. Введите ключ в разделе SYSTEM или config.json.";
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        return "Ошибка инициализации libcurl.";
    }

    std::string url = "https://generativelanguage.googleapis.com/v1beta/models/gemini-2.5-flash:generateContent?key=" + apiKey;
    std::string sysPrompt =
        "Ты — тактический ИИ-терминал AI // GEMINI LINK внутри лаунчера STATION 47 для Nintendo Switch (стиль Dead Space RIG). "
        "Отвечай кратко и по делу на русском языке (3-5 предложений). Контекст телеметрии: " + telemetrySummary;

    nlohmann::json payload = {
        {"system_instruction", {{"parts", {{{"text", sysPrompt}}}}}},
        {"contents", {{{"parts", {{{"text", prompt}}}}}}}
    };
    std::string bodyStr = payload.dump();
    std::string respBody;

    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, bodyStr.c_str());
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 18L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, GeminiWriteCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &respBody);

    CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK || httpCode < 200 || httpCode >= 300) {
        return "Сбой связи Gemini (" + std::to_string(httpCode) + "): " +
               (res != CURLE_OK ? std::string(curl_easy_strerror(res)) : respBody.substr(0, 120));
    }

    auto j = nlohmann::json::parse(respBody, nullptr, false);
    if (!j.is_discarded() && j.contains("candidates") && j["candidates"].is_array() && !j["candidates"].empty()) {
        const auto& c0 = j["candidates"][0];
        if (c0.contains("content") && c0["content"].contains("parts") && !c0["content"]["parts"].empty()) {
            outOk = true;
            return c0["content"]["parts"][0].value("text", "");
        }
    }
    return "Некорректный формат ответа Gemini API.";
}

void TriggerRebootToPayload() {
    if (R_SUCCEEDED(spsmInitialize())) {
        spsmShutdown(true);
        spsmExit();
    }
}

} // namespace xmb
