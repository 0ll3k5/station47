#pragma once

#include "types.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <list>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace xmb {

struct UiState {
    MainTab activeTab = MainTab::Modules;
    HubSourceKind hubSource = HubSourceKind::NasServer;
    HubFilter hubFilter = HubFilter::All;

    int selectedCard = 0;
    float animCardX = 0.0f;
    int queueRow = 0;
    int systemRow = 0;
    float waveTime = 0.0f;

    std::string searchQuery;
    std::unordered_set<std::string> favorites;
    std::unordered_set<std::string> batchSelectedIds;
    std::string activePairCode;
    std::string toastMessage;
    float toastTimer = 0.0f;

    bool clkModalOpen = false;
    int clkHoverIdx = 1;

    bool jksvModalOpen = false;
    int jksvGameIdx = 0;
    int jksvSnapIdx = 0;

    bool aiModalOpen = false;
    bool aiBusy = false;
    int aiPresetIdx = 0;
    std::vector<AiChatMessage> aiMessages;

    bool payloadConfirmOpen = false;

    bool splashActive = true;
    bool splashExiting = false;
    float splashTime = 0.0f;
    float splashAlpha = 0.0f;
    float splashProgress = 0.12f;
    std::string splashStatus = "ИНИЦИАЛИЗАЦИЯ STATION 47 RIG...";
    float xmbEnterProgress = 0.0f;
};

class XmbRenderer {
public:
    static constexpr int kScreenW = 1280;
    static constexpr int kScreenH = 720;

    bool Init(bool fullRamMode);
    void Shutdown();

    void NotifyIconCached(const std::string& gameId, const std::string& localPath);
    void ClearIconCacheTextures();

    void Render(
        const UiState& ui,
        const AppConfig& cfg,
        const SystemStatus& status,
        const std::vector<NroAppEntry>& nroApps,
        const std::vector<GameEntry>& hubItems,
        const std::vector<DownloadJob>& jobs,
        const std::vector<TorrentEntry>& torrents,
        const std::vector<SaveGameEntry>& saves
    );

private:
    void DrawIshimuraBackground(float timeSec, WaveTheme theme, int intensity);
    void DrawTopTabs(const UiState& ui, const SystemStatus& status, float enterEase);
    void DrawRigSpine3D(float timeSec, uint32_t batteryPct, bool isCharging, bool transferActive, float alphaScale);
    void DrawTelemetryColumn(const UiState& ui, const AppConfig& cfg, const SystemStatus& status, const std::vector<DownloadJob>& jobs, float enterEase);
    void DrawHoloVisorFrame(float enterEase);

    void DrawModulesCarousel(const UiState& ui, const std::vector<NroAppEntry>& apps, float enterEase);
    void DrawHubCarousel(const UiState& ui, const AppConfig& cfg, const std::vector<GameEntry>& items, float enterEase);
    void DrawFavoritesCarousel(const UiState& ui, const std::vector<NroAppEntry>& apps, const std::vector<GameEntry>& items, float enterEase);
    void DrawQueuePanel(const UiState& ui, const std::vector<DownloadJob>& jobs, const std::vector<TorrentEntry>& torrents);
    void DrawSystemPanel(const UiState& ui, const AppConfig& cfg, const SystemStatus& status);
    void DrawFooterBar(const UiState& ui, const AppConfig& cfg);

    void DrawClkModal(const UiState& ui, const SystemStatus& status);
    void DrawAiModal(const UiState& ui, const AppConfig& cfg);
    void DrawJksvModal(const UiState& ui, const std::vector<SaveGameEntry>& saves);
    void DrawPayloadConfirmModal();
    void DrawSplashScreen(const UiState& ui);

    void DrawPerspectiveCard(
        const std::string& title,
        const std::string& ver,
        const std::string& sizeText,
        const std::string& statusText,
        const std::string& emblem,
        SDL_Texture* coverTex,
        bool isFav,
        bool isBatch,
        int cx,
        int cy,
        int baseW,
        int baseH,
        float slotSigned,
        bool active,
        float timeSec,
        float enterEase
    );

    void DrawTacticalBox(int x, int y, int w, int h, SDL_Color fill, SDL_Color border, SDL_Color cornerCol, int cLen = 8, int cThick = 2);
    void DrawCornerBrackets(int x, int y, int w, int h, int len, int thick, SDL_Color col);
    void DrawSegmentedBar(int x, int y, int w, int h, int segments, float progress, SDL_Color activeCol, SDL_Color dimCol);
    void DrawRadialGlow(int cx, int cy, float radius, SDL_Color coreColor);
    void DrawText(TTF_Font* font, const std::string& text, int x, int y, SDL_Color color, int maxWidth = 0);
    void DrawTextAligned(TTF_Font* font, const std::string& text, int x, int y, SDL_Color color, int align);
    std::string FitText(TTF_Font* font, const std::string& text, int maxW);

    SDL_Texture* GetOrLoadIconLru(const std::string& id);
    void LoadBootFrameIfAny(int frameIdx);

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    TTF_Font* fontTitle_ = nullptr;
    TTF_Font* fontMedium_ = nullptr;
    TTF_Font* fontSmall_ = nullptr;
    TTF_Font* fontTiny_ = nullptr;

    size_t maxCacheTextures_ = 35;
    std::unordered_map<std::string, std::string> iconPaths_;
    std::list<std::string> lruOrder_;
    std::unordered_map<std::string, std::pair<SDL_Texture*, std::list<std::string>::iterator>> iconCache_;

    SDL_Texture* bootFrameTex_ = nullptr;
    int loadedBootFrameIdx_ = -1;
};

} // namespace xmb
