#include "SourceManager.hpp"
#include "SystemModules.hpp"
#include "config.hpp"
#include "download_queue.hpp"
#include "http_client.hpp"
#include "input_handler.hpp"
#include "types.hpp"
#include "xmb_audio.hpp"
#include "xmb_renderer.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <switch.h>
#include <thread>
#include <unordered_set>
#include <vector>

using namespace xmb;

static std::string OpenSwkbd(const char* header, const std::string& initialText, int maxLen = 64, bool isPassword = false) {
    SwkbdConfig kbd;
    if (R_FAILED(swkbdCreate(&kbd, 0))) {
        return initialText;
    }
    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetHeaderText(&kbd, header);
    swkbdConfigSetInitialText(&kbd, initialText.c_str());
    swkbdConfigSetStringLenMax(&kbd, maxLen);
    if (isPassword) {
        swkbdConfigSetPasswordFlag(&kbd, 1);
    }

    char outBuf[512] = {0};
    Result rc = swkbdShow(&kbd, outBuf, sizeof(outBuf));
    swkbdClose(&kbd);
    if (R_SUCCEEDED(rc) && outBuf[0] != '\0') {
        return std::string(outBuf);
    }
    return initialText;
}

static bool ContainsCaseInsensitive(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return true;
    auto it = std::search(
        haystack.begin(), haystack.end(),
        needle.begin(), needle.end(),
        [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
        }
    );
    return it != haystack.end();
}

static std::unordered_set<uint64_t> QueryInstalledApplicationIds() {
    std::unordered_set<uint64_t> ids;
    if (R_FAILED(nsInitialize())) {
        return ids;
    }

    constexpr s32 kBatch = 128;
    std::vector<NsApplicationRecord> records(kBatch);
    s32 offset = 0;
    s32 outCount = 0;
    while (R_SUCCEEDED(nsListApplicationRecord(records.data(), kBatch, offset, &outCount)) && outCount > 0) {
        for (s32 i = 0; i < outCount; ++i) {
            ids.insert(records[i].application_id);
        }
        offset += outCount;
        if (outCount < kBatch) break;
    }

    nsExit();
    return ids;
}

static uint64_t ParseBaseTitleIdHex(const std::string& tidHex) {
    if (tidHex.size() != 16) return 0;
    uint64_t val = std::strtoull(tidHex.c_str(), nullptr, 16);
    return val & ~0xFFFULL;
}

static std::vector<GameEntry> FilterHubItems(
    const std::vector<GameEntry>& all,
    HubSourceKind src,
    HubFilter flt,
    const std::string& searchQuery,
    SortMode sortMode
) {
    std::vector<GameEntry> out;
    for (const auto& g : all) {
        if (g.sourceKind != src) continue;
        if (flt == HubFilter::Games && g.kind != ContentKind::Base) continue;
        if (flt == HubFilter::Dlc && g.kind != ContentKind::Dlc) continue;
        if (flt == HubFilter::Updates && g.kind != ContentKind::Update) continue;
        if (flt == HubFilter::Homebrew && g.kind != ContentKind::Homebrew) continue;

        if (!searchQuery.empty() &&
            !ContainsCaseInsensitive(g.title, searchQuery) &&
            !ContainsCaseInsensitive(g.sourceName, searchQuery)) {
            continue;
        }
        out.push_back(g);
    }

    if (sortMode == SortMode::NewestFirst) {
        std::sort(out.begin(), out.end(), [](const GameEntry& a, const GameEntry& b) {
            if (a.addedTs != b.addedTs) return a.addedTs > b.addedTs;
            return a.title < b.title;
        });
    } else if (sortMode == SortMode::SizeDesc) {
        std::sort(out.begin(), out.end(), [](const GameEntry& a, const GameEntry& b) {
            if (a.sizeBytes != b.sizeBytes) return a.sizeBytes > b.sizeBytes;
            return a.title < b.title;
        });
    } else {
        std::sort(out.begin(), out.end(), [](const GameEntry& a, const GameEntry& b) {
            return a.title < b.title;
        });
    }
    return out;
}

static void SyncFavoritesToConfig(AppConfig& cfg, const std::unordered_set<std::string>& favs) {
    cfg.favoriteIds.assign(favs.begin(), favs.end());
    ConfigManager::Save(cfg);
}

int main(int argc, char* argv[]) {
    socketInitializeDefault();
    romfsInit();
    plInitialize(PlServiceType_User);
    psmInitialize();
    nifmInitialize(NifmServiceType_User);
    tsInitialize();
    clkrstInitialize();
    HttpClient::GlobalInit();

    AppConfig config = ConfigManager::Load();
    SystemStatus sysStatus{};
    TelemetrySampler::Sample(sysStatus);
    ClkBoostController::ApplyProfile(config.clkProfile, sysStatus);

    XmbRenderer renderer;
    if (!renderer.Init(sysStatus.fullRamMode)) {
        HttpClient::GlobalCleanup();
        clkrstExit();
        tsExit();
        nifmExit();
        psmExit();
        plExit();
        romfsExit();
        socketExit();
        return -1;
    }

    XmbAudio audio;
    audio.Init(config.bgmEnabled, config.bgmVolume);

    InputHandler input;
    input.Init();

    DownloadQueue queue;
    queue.Start(config);

    BackgroundFtpServer ftpServer;
    if (config.ftpEnabled) {
        ftpServer.Start(config.ftpPort);
    }

    std::mutex dataMutex;
    std::vector<NroAppEntry> nroApps = SourceManager::ScanLocalNroApps();
    std::vector<GameEntry> fullHubCatalog;
    std::vector<TorrentEntry> activeTorrents;
    std::vector<SaveGameEntry> cachedSaves;

    std::atomic<bool> refreshCatalogRequested{true};
    std::atomic<bool> refreshNroRequested{false};
    std::atomic<bool> torrentsRequested{true};
    std::atomic<bool> firstSyncDone{false};
    std::atomic<bool> appRunning{true};

    std::thread netThread([&]() {
        int torrentTick = 0;
        while (appRunning.load()) {
            if (refreshNroRequested.exchange(false)) {
                auto scanned = SourceManager::ScanLocalNroApps();
                std::lock_guard<std::mutex> lock(dataMutex);
                nroApps = std::move(scanned);
            }

            if (refreshCatalogRequested.exchange(false)) {
                AppConfig cfgSnap = config;
                HealthInfo healthInfo = HttpClient::FetchHealth(cfgSnap);
                LibraryResponse nasResp = HttpClient::FetchLibrary(cfgSnap);
                std::vector<GameEntry> extItems = SourceManager::FetchExternalSources(cfgSnap);
                auto installedAppIds = QueryInstalledApplicationIds();

                std::vector<GameEntry> merged;
                if (nasResp.ok) {
                    std::unordered_set<uint64_t> updateBaseIds;
                    for (const auto& item : nasResp.items) {
                        if (item.kind == ContentKind::Update) {
                            updateBaseIds.insert(ParseBaseTitleIdHex(item.titleId));
                        }
                    }
                    for (auto& g : nasResp.items) {
                        uint64_t baseId = ParseBaseTitleIdHex(g.titleId);
                        g.installedOnConsole = (baseId != 0 && installedAppIds.count(baseId) > 0);
                        if (g.kind == ContentKind::Base && g.installedOnConsole && updateBaseIds.count(baseId) > 0) {
                            g.updateAvailable = true;
                        }
                        merged.push_back(std::move(g));
                    }
                }
                for (auto& e : extItems) {
                    merged.push_back(std::move(e));
                }

                {
                    std::lock_guard<std::mutex> lock(dataMutex);
                    sysStatus.serverOnline = nasResp.ok || healthInfo.ok;
                    sysStatus.authRequired = nasResp.authRequired;
                    if (healthInfo.ok) {
                        sysStatus.serverFreeBytes = healthInfo.diskFreeBytes;
                        sysStatus.serverTotalBytes = healthInfo.diskTotalBytes;
                        if (!healthInfo.serverName.empty()) sysStatus.serverName = healthInfo.serverName;
                    }
                    if (nasResp.ok && !nasResp.serverName.empty()) {
                        sysStatus.serverName = nasResp.serverName;
                    }
                    fullHubCatalog = std::move(merged);
                }
                firstSyncDone.store(true);

                std::vector<GameEntry> iconCopy;
                {
                    std::lock_guard<std::mutex> lock(dataMutex);
                    iconCopy = fullHubCatalog;
                }
                for (const auto& g : iconCopy) {
                    if (!appRunning.load()) break;
                    std::string localPath;
                    if (HttpClient::EnsureIconCached(cfgSnap, g, localPath)) {
                        renderer.NotifyIconCached(g.id, localPath);
                    }
                }
            }

            if (torrentsRequested.exchange(false) || (++torrentTick >= 75)) {
                torrentTick = 0;
                auto tList = HttpClient::FetchTorrents(config);
                std::lock_guard<std::mutex> lock(dataMutex);
                activeTorrents = std::move(tList);
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(80));
        }
    });

    std::mutex aiMutex;
    std::thread aiThread;
    std::atomic<bool> aiPendingReply{false};
    std::string aiLatestReply;
    bool aiLatestOk = false;

    UiState ui;
    for (const auto& fid : config.favoriteIds) {
        ui.favorites.insert(fid);
    }
    ui.aiMessages.push_back({"assistant", "КАНАЛ AI // GEMINI LINK ГОТОВ (gemini-2.5-flash). Нажмите [A] для ввода вопроса."});

    auto prevTime = std::chrono::steady_clock::now();
    float statusPollTimer = 0.0f;
    float pairPollTimer = 0.0f;
    std::string pendingLaunchNroPath;
    bool rebootRequested = false;

    while (appletMainLoop() && appRunning.load()) {
        auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - prevTime).count();
        prevTime = now;
        if (dt > 0.05f) dt = 0.05f;

        ui.waveTime += dt;
        if (ui.toastTimer > 0.0f) ui.toastTimer -= dt;

        if (ftpServer.ConsumeNroUploadedFlag() || queue.ConsumeNroDownloadedFlag()) {
            refreshNroRequested.store(true);
            ui.toastMessage = "ОБНАРУЖЕН НОВЫЙ .NRO — СПИСОК ОБНОВЛЁН";
            ui.toastTimer = 2.5f;
        }

        if (aiPendingReply.exchange(false)) {
            std::lock_guard<std::mutex> lock(aiMutex);
            ui.aiMessages.push_back({aiLatestOk ? "assistant" : "error", aiLatestReply});
            ui.aiBusy = false;
            audio.PlayConfirm(config.soundEnabled);
        }

        if (!ui.activePairCode.empty()) {
            pairPollTimer -= dt;
            if (pairPollTimer <= 0.0f) {
                pairPollTimer = 2.0f;
                AuthResult pr = HttpClient::PollPairStatus(config, ui.activePairCode);
                if (pr.ok) {
                    config.accessToken = pr.token;
                    config.username = pr.username;
                    config.userRole = pr.role;
                    ConfigManager::Save(config);
                    queue.UpdateConfig(config);
                    ui.activePairCode.clear();
                    refreshCatalogRequested.store(true);
                    ui.toastMessage = "Вход выполнен: " + pr.username;
                    ui.toastTimer = 2.5f;
                    audio.PlayConfirm(config.soundEnabled);
                } else if (!pr.pending && !pr.error.empty()) {
                    ui.activePairCode.clear();
                    ui.toastMessage = pr.error;
                    ui.toastTimer = 2.0f;
                }
            }
        }

        statusPollTimer -= dt;
        if (statusPollTimer <= 0.0f) {
            statusPollTimer = 1.5f;
            TelemetrySampler::Sample(sysStatus);
            FtpRuntimeStatus fst = ftpServer.GetStatus();
            sysStatus.ftpRunning = fst.running;
            sysStatus.ftpActive = fst.active;
            sysStatus.ftpClientIp = fst.clientIp;
            sysStatus.ftpSpeedMBps = fst.speedMBps;
        }

        bool needAwake = queue.HasActiveOrQueued() || sysStatus.ftpActive;
        if (needAwake != sysStatus.mediaLockActive) {
            appletSetMediaPlaybackState(needAwake);
            sysStatus.mediaLockActive = needAwake;
        }

        std::vector<NroAppEntry> nroCopy;
        std::vector<GameEntry> hubAllCopy;
        std::vector<TorrentEntry> torrentsCopy;
        {
            std::lock_guard<std::mutex> lock(dataMutex);
            nroCopy = nroApps;
            hubAllCopy = fullHubCatalog;
            torrentsCopy = activeTorrents;
        }

        auto visibleHub = FilterHubItems(hubAllCopy, ui.hubSource, ui.hubFilter, ui.searchQuery, config.sortMode);
        auto jobsSnapshot = queue.Snapshot();

        int maxItems = 0;
        if (ui.activeTab == MainTab::Modules) maxItems = static_cast<int>(nroCopy.size());
        else if (ui.activeTab == MainTab::Hub) maxItems = static_cast<int>(visibleHub.size());
        else if (ui.activeTab == MainTab::Favorites) {
            int fc = 0;
            for (const auto& a : nroCopy) if (ui.favorites.count(a.id)) ++fc;
            for (const auto& g : hubAllCopy) if (ui.favorites.count(g.id)) ++fc;
            maxItems = fc;
        }

        if (maxItems == 0) ui.selectedCard = 0;
        else if (ui.selectedCard >= maxItems) ui.selectedCard = maxItems - 1;

        if (jobsSnapshot.empty()) ui.queueRow = 0;
        else if (ui.queueRow >= static_cast<int>(jobsSnapshot.size())) ui.queueRow = static_cast<int>(jobsSnapshot.size()) - 1;

        InputState in = input.Poll(dt);

        if (ui.splashActive) {
            ui.splashTime += dt;
            if (!ui.splashExiting) {
                ui.splashAlpha = std::min(1.0f, ui.splashTime / 0.5f);
                ui.splashProgress = firstSyncDone.load() ? 0.96f : std::min(0.88f, 0.14f + ui.splashTime * 0.35f);
                ui.splashStatus = firstSyncDone.load() ? "СИСТЕМЫ RIG ГОТОВЫ" : "СИНХРОНИЗАЦИЯ ИСТОЧНИКОВ...";
                if (in.confirm || in.back || in.touchTap || (ui.splashTime >= 2.1f && firstSyncDone.load()) || ui.splashTime >= 4.5f) {
                    ui.splashExiting = true;
                    ui.splashProgress = 1.0f;
                    ui.xmbEnterProgress = 0.0f;
                }
            } else {
                ui.splashAlpha = std::max(0.0f, ui.splashAlpha - dt / 0.55f);
                ui.xmbEnterProgress = std::min(1.0f, ui.xmbEnterProgress + dt / 0.55f);
                if (ui.splashAlpha <= 0.0f) {
                    ui.splashActive = false;
                    ui.splashExiting = false;
                    ui.xmbEnterProgress = 1.0f;
                }
            }
        }

        bool blockNav = (ui.splashActive && !ui.splashExiting);

        if (!blockNav) {
            if (ui.payloadConfirmOpen) {
                if (in.confirm) {
                    rebootRequested = true;
                    appRunning.store(false);
                    break;
                } else if (in.back) {
                    ui.payloadConfirmOpen = false;
                    audio.PlayCancel(config.soundEnabled);
                }
            } else if (ui.clkModalOpen) {
                if (in.up) { ui.clkHoverIdx = (ui.clkHoverIdx + 3) % 4; audio.PlayTick(config.soundEnabled); }
                if (in.down) { ui.clkHoverIdx = (ui.clkHoverIdx + 1) % 4; audio.PlayTick(config.soundEnabled); }
                if (in.confirm) {
                    config.clkProfile = static_cast<ClkProfileId>(ui.clkHoverIdx);
                    ClkBoostController::ApplyProfile(config.clkProfile, sysStatus);
                    ConfigManager::Save(config);
                    ui.clkModalOpen = false;
                    ui.toastMessage = std::string("CLK // BOOST: ") + GetClkProfileInfo(config.clkProfile).label;
                    ui.toastTimer = 2.2f;
                    audio.PlayConfirm(config.soundEnabled);
                } else if (in.back || in.clkModal) {
                    ui.clkModalOpen = false;
                    audio.PlayCancel(config.soundEnabled);
                }
            } else if (ui.aiModalOpen) {
                if (in.confirm && !ui.aiBusy) {
                    std::string q = OpenSwkbd("AI // GEMINI LINK — Задайте вопрос", "", 220);
                    if (!q.empty()) {
                        ui.aiMessages.push_back({"user", q});
                        ui.aiBusy = true;
                        audio.PlayConfirm(config.soundEnabled);
                        if (aiThread.joinable()) aiThread.join();
                        std::string ctxSum = "SoC " + std::to_string(sysStatus.socTempC) + "C, CPU " + std::to_string(sysStatus.cpuMhz) + " MHz, BAT " + std::to_string(sysStatus.batteryPercent) + "%";
                        std::string keyCopy = config.geminiApiKey;
                        aiThread = std::thread([&, keyCopy, q, ctxSum]() {
                            bool ok = false;
                            std::string ans = GeminiTerminalClient::AskGemini(keyCopy, q, ctxSum, ok);
                            {
                                std::lock_guard<std::mutex> lock(aiMutex);
                                aiLatestReply = std::move(ans);
                                aiLatestOk = ok;
                            }
                            aiPendingReply.store(true);
                        });
                    }
                } else if (in.back || in.aiModal) {
                    ui.aiModalOpen = false;
                    audio.PlayCancel(config.soundEnabled);
                }
            } else if (ui.jksvModalOpen) {
                int gCnt = static_cast<int>(cachedSaves.size());
                if (in.up && gCnt > 0) { ui.jksvGameIdx = (ui.jksvGameIdx + gCnt - 1) % gCnt; ui.jksvSnapIdx = 0; audio.PlayTick(config.soundEnabled); }
                if (in.down && gCnt > 0) { ui.jksvGameIdx = (ui.jksvGameIdx + 1) % gCnt; ui.jksvSnapIdx = 0; audio.PlayTick(config.soundEnabled); }
                if (gCnt > 0 && !cachedSaves[ui.jksvGameIdx].snapshots.empty()) {
                    int sCnt = static_cast<int>(cachedSaves[ui.jksvGameIdx].snapshots.size());
                    if (in.left) { ui.jksvSnapIdx = (ui.jksvSnapIdx + sCnt - 1) % sCnt; audio.PlayTick(config.soundEnabled); }
                    if (in.right) { ui.jksvSnapIdx = (ui.jksvSnapIdx + 1) % sCnt; audio.PlayTick(config.soundEnabled); }
                }
                if (in.confirm && gCnt > 0) {
                    std::string msg;
                    JksvSaveManager::BackupSave(cachedSaves[ui.jksvGameIdx], msg);
                    cachedSaves = JksvSaveManager::EnumerateSaves();
                    ui.toastMessage = msg;
                    ui.toastTimer = 2.6f;
                    audio.PlayConfirm(config.soundEnabled);
                } else if (in.search && gCnt > 0 && !cachedSaves[ui.jksvGameIdx].snapshots.empty()) {
                    std::string msg;
                    JksvSaveManager::RestoreSave(cachedSaves[ui.jksvGameIdx], cachedSaves[ui.jksvGameIdx].snapshots[ui.jksvSnapIdx], msg);
                    ui.toastMessage = msg;
                    ui.toastTimer = 2.6f;
                    audio.PlayConfirm(config.soundEnabled);
                } else if (in.back || in.jksvModal) {
                    ui.jksvModalOpen = false;
                    audio.PlayCancel(config.soundEnabled);
                }
            } else {
                // Глобальные триггеры RIG-модулей
                if (in.clkModal) {
                    ui.clkHoverIdx = static_cast<int>(config.clkProfile);
                    ui.clkModalOpen = true;
                    audio.PlayConfirm(config.soundEnabled);
                } else if (in.aiModal) {
                    ui.aiModalOpen = true;
                    audio.PlayConfirm(config.soundEnabled);
                } else if (in.jksvModal) {
                    cachedSaves = JksvSaveManager::EnumerateSaves();
                    ui.jksvGameIdx = 0;
                    ui.jksvSnapIdx = 0;
                    ui.jksvModalOpen = true;
                    audio.PlayConfirm(config.soundEnabled);
                } else if (in.tabNext) {
                    ui.activeTab = static_cast<MainTab>((static_cast<int>(ui.activeTab) + 1) % static_cast<int>(MainTab::Count));
                    ui.selectedCard = 0;
                    audio.PlayTick(config.soundEnabled);
                } else if (in.systemTab) {
                    ui.activeTab = (ui.activeTab == MainTab::System) ? MainTab::Modules : MainTab::System;
                    audio.PlayTick(config.soundEnabled);
                } else if (ui.activeTab == MainTab::Modules || ui.activeTab == MainTab::Hub || ui.activeTab == MainTab::Favorites) {
                    if (in.left && maxItems > 0) { ui.selectedCard = (ui.selectedCard + maxItems - 1) % maxItems; audio.PlayTick(config.soundEnabled); }
                    if (in.right && maxItems > 0) { ui.selectedCard = (ui.selectedCard + 1) % maxItems; audio.PlayTick(config.soundEnabled); }

                    if (ui.activeTab == MainTab::Hub) {
                        if (in.up) {
                            ui.hubSource = static_cast<HubSourceKind>((static_cast<int>(ui.hubSource) + 1) % 3);
                            ui.selectedCard = 0;
                            audio.PlayTick(config.soundEnabled);
                        }
                        if (in.down) {
                            ui.hubFilter = static_cast<HubFilter>((static_cast<int>(ui.hubFilter) + 1) % 5);
                            ui.selectedCard = 0;
                            audio.PlayTick(config.soundEnabled);
                        }
                        if (in.cycleSort) {
                            config.directNcmInstall = !config.directNcmInstall;
                            ConfigManager::Save(config);
                            queue.UpdateConfig(config);
                            ui.toastMessage = config.directNcmInstall ? "STREAM .NSP -> NAND: ON" : "SD STAGING (SPLIT >4GB)";
                            ui.toastTimer = 2.0f;
                            audio.PlayTick(config.soundEnabled);
                        }
                    }

                    if (in.search) {
                        if (!ui.searchQuery.empty()) {
                            ui.searchQuery.clear();
                            ui.toastMessage = "Фильтр поиска сброшен";
                        } else {
                            ui.searchQuery = OpenSwkbd("Поиск в STATION 47", "", 40);
                            ui.selectedCard = 0;
                        }
                        ui.toastTimer = 1.8f;
                        audio.PlayConfirm(config.soundEnabled);
                    }

                    if (in.favorite && maxItems > 0) {
                        std::string tid;
                        if (ui.activeTab == MainTab::Modules) tid = nroCopy[ui.selectedCard].id;
                        else if (ui.activeTab == MainTab::Hub) tid = visibleHub[ui.selectedCard].id;
                        if (!tid.empty()) {
                            if (ui.favorites.count(tid)) ui.favorites.erase(tid);
                            else ui.favorites.insert(tid);
                            SyncFavoritesToConfig(config, ui.favorites);
                            audio.PlayTick(config.soundEnabled);
                        }
                    }

                    if (in.toggleSelect && ui.activeTab == MainTab::Hub && !visibleHub.empty()) {
                        const std::string& gid = visibleHub[ui.selectedCard].id;
                        if (ui.batchSelectedIds.count(gid)) ui.batchSelectedIds.erase(gid);
                        else ui.batchSelectedIds.insert(gid);
                        audio.PlayTick(config.soundEnabled);
                    }

                    if (in.confirm && maxItems > 0) {
                        if (ui.activeTab == MainTab::Modules) {
                            const auto& app = nroCopy[ui.selectedCard];
                            if (app.isClkCard) {
                                ui.clkHoverIdx = static_cast<int>(config.clkProfile);
                                ui.clkModalOpen = true;
                                audio.PlayConfirm(config.soundEnabled);
                            } else if (app.isJksvCard) {
                                cachedSaves = JksvSaveManager::EnumerateSaves();
                                ui.jksvGameIdx = 0;
                                ui.jksvSnapIdx = 0;
                                ui.jksvModalOpen = true;
                                audio.PlayConfirm(config.soundEnabled);
                            } else if (!app.nroPath.empty()) {
                                pendingLaunchNroPath = app.nroPath;
                                audio.PlayConfirm(config.soundEnabled);
                                appRunning.store(false);
                                break;
                            }
                        } else if (ui.activeTab == MainTab::Hub) {
                            if (!ui.batchSelectedIds.empty()) {
                                int cnt = 0;
                                for (const auto& g : visibleHub) {
                                    if (ui.batchSelectedIds.count(g.id) && queue.Enqueue(g)) ++cnt;
                                }
                                ui.batchSelectedIds.clear();
                                ui.toastMessage = "Добавлено в очередь: " + std::to_string(cnt);
                            } else {
                                const auto& g = visibleHub[ui.selectedCard];
                                ui.toastMessage = queue.Enqueue(g) ? ("В очереди: " + g.title) : ("Уже в очереди: " + g.title);
                            }
                            ui.toastTimer = 2.4f;
                            audio.PlayConfirm(config.soundEnabled);
                        }
                    }
                } else if (ui.activeTab == MainTab::Queue) {
                    int jc = static_cast<int>(jobsSnapshot.size());
                    if (in.up && jc > 0) { ui.queueRow = (ui.queueRow + jc - 1) % jc; audio.PlayTick(config.soundEnabled); }
                    if (in.down && jc > 0) { ui.queueRow = (ui.queueRow + 1) % jc; audio.PlayTick(config.soundEnabled); }
                    if (in.confirm && jc > 0) { queue.TogglePause(jobsSnapshot[ui.queueRow].jobId); audio.PlayConfirm(config.soundEnabled); }
                    if (in.back && jc > 0) { queue.Cancel(jobsSnapshot[ui.queueRow].jobId); audio.PlayCancel(config.soundEnabled); }
                } else if (ui.activeTab == MainTab::System) {
                    if (in.up) { ui.systemRow = (ui.systemRow + 7) % 8; audio.PlayTick(config.soundEnabled); }
                    if (in.down) { ui.systemRow = (ui.systemRow + 1) % 8; audio.PlayTick(config.soundEnabled); }
                    if (ui.systemRow == 4 && (in.left || in.right)) {
                        config.bgmVolume = std::max(0, std::min(100, config.bgmVolume + (in.right ? 5 : -5)));
                        audio.SetBgmVolume(config.bgmVolume);
                        ConfigManager::Save(config);
                        audio.PlayTick(config.soundEnabled);
                    }
                    if (in.confirm) {
                        audio.PlayConfirm(config.soundEnabled);
                        if (ui.systemRow == 0) {
                            config.serverHost = OpenSwkbd("IP-адрес NAS сервера", config.serverHost, 48);
                            std::string pStr = OpenSwkbd("Порт NAS сервера", std::to_string(config.serverPort), 6);
                            int p = std::atoi(pStr.c_str());
                            if (p > 0 && p <= 65535) config.serverPort = static_cast<uint16_t>(p);
                            ConfigManager::Save(config);
                            queue.UpdateConfig(config);
                            refreshCatalogRequested.store(true);
                        } else if (ui.systemRow == 1) {
                            AuthResult pr = HttpClient::RequestPairCode(config);
                            if (pr.ok) {
                                ui.activePairCode = pr.pairCode;
                                pairPollTimer = 1.5f;
                                ui.toastMessage = "PIN: " + pr.pairCode;
                            } else {
                                ui.toastMessage = pr.error;
                            }
                            ui.toastTimer = 3.0f;
                        } else if (ui.systemRow == 2) {
                            config.ftpEnabled = !config.ftpEnabled;
                            if (config.ftpEnabled) ftpServer.Start(config.ftpPort);
                            else ftpServer.Stop();
                            ConfigManager::Save(config);
                        } else if (ui.systemRow == 3) {
                            config.bgmEnabled = !config.bgmEnabled;
                            audio.SetBgmEnabled(config.bgmEnabled);
                            ConfigManager::Save(config);
                        } else if (ui.systemRow == 4) {
                            config.bgmVolume = (config.bgmVolume + 15) % 105;
                            audio.SetBgmVolume(config.bgmVolume);
                            ConfigManager::Save(config);
                        } else if (ui.systemRow == 5) {
                            config.soundEnabled = !config.soundEnabled;
                            ConfigManager::Save(config);
                        } else if (ui.systemRow == 6) {
                            config.geminiApiKey = OpenSwkbd("Gemini API Key (AIza...)", config.geminiApiKey, 128);
                            ConfigManager::Save(config);
                        } else if (ui.systemRow == 7) {
                            ui.payloadConfirmOpen = true;
                        }
                    }
                }
            }
        }

        ui.animCardX += (static_cast<float>(ui.selectedCard) - ui.animCardX) * std::min(1.0f, dt * 13.0f);
        renderer.Render(ui, config, sysStatus, nroCopy, visibleHub, jobsSnapshot, torrentsCopy, cachedSaves);
    }

    if (sysStatus.mediaLockActive) {
        appletSetMediaPlaybackState(false);
    }
    ClkBoostController::ApplyProfile(ClkProfileId::Stock, sysStatus);
    appRunning.store(false);

    if (netThread.joinable()) netThread.join();
    if (aiThread.joinable()) aiThread.join();
    ftpServer.Stop();
    queue.Stop();
    audio.FadeOutAndShutdown(300);
    renderer.Shutdown();

    if (!pendingLaunchNroPath.empty()) {
        std::string argvQuoted = "\"" + pendingLaunchNroPath + "\"";
        envSetNextLoad(pendingLaunchNroPath.c_str(), argvQuoted.c_str());
    }

    HttpClient::GlobalCleanup();
    clkrstExit();
    tsExit();
    nifmExit();
    psmExit();
    plExit();
    romfsExit();
    socketExit();

    if (rebootRequested) {
        TriggerRebootToPayload();
    }
    return 0;
}
