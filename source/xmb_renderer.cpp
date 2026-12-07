#include "xmb_renderer.hpp"

#include <SDL2/SDL_image.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <switch.h>

namespace xmb {

static TTF_Font* OpenSwitchSharedFont(int ptSize) {
    PlFontData fontData{};
    if (R_SUCCEEDED(plGetSharedFontByType(&fontData, PlSharedFontType_Standard))) {
        SDL_RWops* rw = SDL_RWFromConstMem(fontData.address, static_cast<int>(fontData.size));
        if (rw) {
            TTF_Font* f = TTF_OpenFontRW(rw, 1, ptSize);
            if (f) return f;
        }
    }
    return TTF_OpenFont("romfs:/font.ttf", ptSize);
}

bool XmbRenderer::Init(bool fullRamMode) {
    maxCacheTextures_ = fullRamMode ? 35 : 15;

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) < 0) return false;
    if ((IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG) & IMG_INIT_PNG) == 0) return false;
    if (TTF_Init() < 0) return false;

    window_ = SDL_CreateWindow(
        "STATION 47 // RIG",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        kScreenW,
        kScreenH,
        0
    );
    if (!window_) return false;

    renderer_ = SDL_CreateRenderer(
        window_,
        -1,
        SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC
    );
    if (!renderer_) return false;

    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);

    fontTitle_  = OpenSwitchSharedFont(26);
    fontMedium_ = OpenSwitchSharedFont(19);
    fontSmall_  = OpenSwitchSharedFont(15);
    fontTiny_   = OpenSwitchSharedFont(12);

    return true;
}

void XmbRenderer::Shutdown() {
    ClearIconCacheTextures();
    if (bootFrameTex_) {
        SDL_DestroyTexture(bootFrameTex_);
        bootFrameTex_ = nullptr;
    }
    if (fontTitle_)  { TTF_CloseFont(fontTitle_);  fontTitle_ = nullptr; }
    if (fontMedium_) { TTF_CloseFont(fontMedium_); fontMedium_ = nullptr; }
    if (fontSmall_)  { TTF_CloseFont(fontSmall_);  fontSmall_ = nullptr; }
    if (fontTiny_)   { TTF_CloseFont(fontTiny_);   fontTiny_ = nullptr; }
    if (renderer_)   { SDL_DestroyRenderer(renderer_); renderer_ = nullptr; }
    if (window_)     { SDL_DestroyWindow(window_);     window_ = nullptr; }
    TTF_Quit();
    IMG_Quit();
    SDL_Quit();
}

void XmbRenderer::NotifyIconCached(const std::string& gameId, const std::string& localPath) {
    iconPaths_[gameId] = localPath;
}

void XmbRenderer::ClearIconCacheTextures() {
    for (auto& kv : iconCache_) {
        if (kv.second.first) {
            SDL_DestroyTexture(kv.second.first);
        }
    }
    iconCache_.clear();
    lruOrder_.clear();
}

SDL_Texture* XmbRenderer::GetOrLoadIconLru(const std::string& id) {
    auto it = iconCache_.find(id);
    if (it != iconCache_.end()) {
        lruOrder_.splice(lruOrder_.begin(), lruOrder_, it->second.second);
        return it->second.first;
    }

    auto pit = iconPaths_.find(id);
    if (pit == iconPaths_.end()) {
        return nullptr;
    }

    SDL_Surface* surf = IMG_Load(pit->second.c_str());
    if (!surf) {
        return nullptr;
    }
    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer_, surf);
    SDL_FreeSurface(surf);
    if (!tex) {
        return nullptr;
    }

    while (iconCache_.size() >= maxCacheTextures_ && !lruOrder_.empty()) {
        const std::string& oldest = lruOrder_.back();
        auto oldIt = iconCache_.find(oldest);
        if (oldIt != iconCache_.end()) {
            if (oldIt->second.first) {
                SDL_DestroyTexture(oldIt->second.first);
            }
            iconCache_.erase(oldIt);
        }
        lruOrder_.pop_back();
    }

    lruOrder_.push_front(id);
    iconCache_[id] = {tex, lruOrder_.begin()};
    return tex;
}

void XmbRenderer::LoadBootFrameIfAny(int frameIdx) {
    if (frameIdx == loadedBootFrameIdx_) return;
    loadedBootFrameIdx_ = frameIdx;

    char path[96];
    std::snprintf(path, sizeof(path), "romfs:/boot/frame_%03d.jpg", frameIdx);
    SDL_Surface* surf = IMG_Load(path);
    if (!surf) return;

    if (bootFrameTex_) {
        SDL_DestroyTexture(bootFrameTex_);
        bootFrameTex_ = nullptr;
    }
    bootFrameTex_ = SDL_CreateTextureFromSurface(renderer_, surf);
    SDL_FreeSurface(surf);
}

void XmbRenderer::DrawRadialGlow(int cx, int cy, float radius, SDL_Color coreColor) {
    constexpr int kSteps = 18;
    SDL_Vertex verts[kSteps + 1];
    verts[0] = {{static_cast<float>(cx), static_cast<float>(cy)}, coreColor, {0, 0}};
    SDL_Color edge{coreColor.r, coreColor.g, coreColor.b, 0};
    for (int i = 0; i < kSteps; ++i) {
        float ang = (2.0f * 3.14159265f * static_cast<float>(i)) / static_cast<float>(kSteps);
        verts[i + 1] = {
            {cx + std::cos(ang) * radius, cy + std::sin(ang) * radius},
            edge,
            {0, 0}
        };
    }
    int indices[kSteps * 3];
    for (int i = 0; i < kSteps; ++i) {
        indices[i * 3]     = 0;
        indices[i * 3 + 1] = 1 + i;
        indices[i * 3 + 2] = 1 + ((i + 1) % kSteps);
    }
    SDL_RenderGeometry(renderer_, nullptr, verts, kSteps + 1, indices, kSteps * 3);
}

void XmbRenderer::DrawCornerBrackets(int x, int y, int w, int h, int len, int thick, SDL_Color col) {
    SDL_SetRenderDrawColor(renderer_, col.r, col.g, col.b, col.a);
    SDL_Rect rects[8] = {
        {x, y, len, thick},
        {x, y, thick, len},
        {x + w - len, y, len, thick},
        {x + w - thick, y, thick, len},
        {x, y + h - thick, len, thick},
        {x, y + h - len, thick, len},
        {x + w - len, y + h - thick, len, thick},
        {x + w - thick, y + h - len, thick, len}
    };
    SDL_RenderFillRects(renderer_, rects, 8);
}

void XmbRenderer::DrawTacticalBox(int x, int y, int w, int h, SDL_Color fill, SDL_Color border, SDL_Color cornerCol, int cLen, int cThick) {
    if (fill.a > 0) {
        SDL_SetRenderDrawColor(renderer_, fill.r, fill.g, fill.b, fill.a);
        SDL_Rect r{x, y, w, h};
        SDL_RenderFillRect(renderer_, &r);
    }
    if (border.a > 0) {
        SDL_SetRenderDrawColor(renderer_, border.r, border.g, border.b, border.a);
        SDL_Rect r{x, y, w, h};
        SDL_RenderDrawRect(renderer_, &r);
    }
    if (cornerCol.a > 0) {
        DrawCornerBrackets(x, y, w, h, cLen, cThick, cornerCol);
    }
}

void XmbRenderer::DrawSegmentedBar(int x, int y, int w, int h, int segments, float progress, SDL_Color activeCol, SDL_Color dimCol) {
    float p = std::max(0.0f, std::min(1.0f, progress));
    int gap = 3;
    int segW = std::max(2, (w - gap * (segments - 1)) / segments);
    int lit = static_cast<int>(std::round(p * segments));
    for (int i = 0; i < segments; ++i) {
        SDL_Color c = (i < lit) ? activeCol : dimCol;
        SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
        SDL_Rect r{x + i * (segW + gap), y, segW, h};
        SDL_RenderFillRect(renderer_, &r);
    }
}

std::string XmbRenderer::FitText(TTF_Font* font, const std::string& text, int maxW) {
    if (!font || maxW <= 0) return text;
    int w = 0, h = 0;
    if (TTF_SizeUTF8(font, text.c_str(), &w, &h) == 0 && w <= maxW) {
        return text;
    }
    std::string cur = text;
    while (!cur.empty()) {
        cur.pop_back();
        while (!cur.empty() && (static_cast<unsigned char>(cur.back()) & 0xC0) == 0x80) {
            cur.pop_back();
        }
        std::string test = cur + "...";
        if (TTF_SizeUTF8(font, test.c_str(), &w, &h) == 0 && w <= maxW) {
            return test;
        }
    }
    return "...";
}

void XmbRenderer::DrawText(TTF_Font* font, const std::string& text, int x, int y, SDL_Color color, int maxWidth) {
    if (!font || text.empty()) return;
    std::string finalStr = (maxWidth > 0) ? FitText(font, text, maxWidth) : text;
    SDL_Surface* surf = TTF_RenderUTF8_Blended(font, finalStr.c_str(), color);
    if (!surf) return;
    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer_, surf);
    if (tex) {
        SDL_Rect dst{x, y, surf->w, surf->h};
        SDL_RenderCopy(renderer_, tex, nullptr, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

void XmbRenderer::DrawTextAligned(TTF_Font* font, const std::string& text, int x, int y, SDL_Color color, int align) {
    if (!font || text.empty()) return;
    int w = 0, h = 0;
    TTF_SizeUTF8(font, text.c_str(), &w, &h);
    int drawX = x;
    if (align == 1) drawX -= w / 2;
    else if (align == 2) drawX -= w;
    DrawText(font, text, drawX, y, color);
}

void XmbRenderer::DrawIshimuraBackground(float timeSec, WaveTheme theme, int intensity) {
    SDL_Color topCol{4, 15, 20, 255};
    SDL_Color botCol{2, 6, 9, 255};
    if (theme == WaveTheme::IshimuraAmber) {
        topCol = {20, 14, 7, 255};
    } else if (theme == WaveTheme::CrimsonAlert) {
        topCol = {24, 8, 9, 255};
    } else if (theme == WaveTheme::Obsidian) {
        topCol = {5, 8, 12, 255};
    }

    SDL_Vertex bgVerts[4] = {
        {{0.0f, 0.0f}, topCol, {0, 0}},
        {{static_cast<float>(kScreenW), 0.0f}, topCol, {0, 0}},
        {{0.0f, static_cast<float>(kScreenH)}, botCol, {0, 0}},
        {{static_cast<float>(kScreenW), static_cast<float>(kScreenH)}, botCol, {0, 0}}
    };
    int bgIdx[6] = {0, 1, 2, 1, 3, 2};
    SDL_RenderGeometry(renderer_, nullptr, bgVerts, 4, bgIdx, 6);

    int vx = 670, vy = 310;
    float glowScale = static_cast<float>(intensity) / 100.0f;
    DrawRadialGlow(vx, vy, 340.0f, {52, 182, 206, static_cast<Uint8>(46 * glowScale)});

    // Перспективные коридорные арки Ishimura
    const float depths[5] = {1.0f, 1.45f, 2.05f, 2.95f, 4.2f};
    for (int i = 0; i < 5; ++i) {
        int rw = static_cast<int>(172.0f * depths[i]);
        int rh = static_cast<int>(116.0f * depths[i]);
        SDL_Rect r{vx - rw / 2, vy - rh / 2, rw, rh};
        SDL_SetRenderDrawColor(renderer_, 64, 160, 186, static_cast<Uint8>(52 - i * 8));
        SDL_RenderDrawRect(renderer_, &r);
    }

    SDL_SetRenderDrawColor(renderer_, 68, 178, 204, 42);
    SDL_RenderDrawLine(renderer_, 0, 0, vx - 86, vy - 58);
    SDL_RenderDrawLine(renderer_, kScreenW, 0, vx + 86, vy - 58);
    SDL_RenderDrawLine(renderer_, 0, kScreenH, vx - 86, vy + 58);
    SDL_RenderDrawLine(renderer_, kScreenW, kScreenH, vx + 86, vy + 58);

    // Сканлайны
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 44);
    for (int y = 0; y < kScreenH; y += 4) {
        SDL_RenderDrawLine(renderer_, 0, y, kScreenW, y);
    }

    // Внешняя тактическая рамка экрана
    DrawTacticalBox(16, 14, kScreenW - 32, kScreenH - 28, {0, 0, 0, 0}, {52, 118, 138, 130}, {72, 229, 245, 210}, 26, 2);

    float pulse = 0.65f + 0.35f * std::sin(timeSec * 2.0f);
    DrawText(fontTiny_, "USG ISHIMURA // STATION 47", 42, 688, {98, 198, 218, static_cast<Uint8>(155 * pulse)});
}

void XmbRenderer::DrawTopTabs(const UiState& ui, const SystemStatus& status, float enterEase) {
    const char* labels[5] = {"MODULES (.NRO)", "DOWNLOAD HUB", "FAVORITES", "QUEUE", "SYSTEM"};
    const int tabW = 166;
    const int tabH = 40;
    const int gap = 12;
    const int totalW = 5 * tabW + 4 * gap;
    const int startX = (kScreenW - totalW) / 2 + 64;

    for (int i = 0; i < 5; ++i) {
        int rx = startX + i * (tabW + gap);
        int ry = 24 - static_cast<int>((1.0f - enterEase) * 14.0f);
        bool active = (static_cast<int>(ui.activeTab) == i);

        if (active) {
            DrawRadialGlow(rx + tabW / 2, ry + tabH / 2, 86.0f, {86, 224, 245, static_cast<Uint8>(105 * enterEase)});
            DrawTacticalBox(rx, ry, tabW, tabH, {86, 224, 245, static_cast<Uint8>(242 * enterEase)}, {210, 252, 255, 255}, {230, 255, 255, 255}, 9, 2);
            DrawTextAligned(fontTiny_, labels[i], rx + tabW / 2, ry + 12, {4, 18, 24, 255}, 1);
        } else {
            DrawTacticalBox(rx, ry, tabW, tabH, {9, 25, 33, 200}, {46, 108, 128, 200}, {72, 229, 245, 190}, 8, 2);
            std::string lbl = labels[i];
            if (i == 2) lbl = "FAVORITES (" + std::to_string(ui.favorites.size()) + ")";
            DrawTextAligned(fontTiny_, lbl, rx + tabW / 2, ry + 12, {175, 222, 236, 230}, 1);
        }
    }

    DrawTextAligned(fontMedium_, status.clockText, kScreenW - 34, 30, {182, 232, 245, 235}, 2);
}

void XmbRenderer::DrawRigSpine3D(float timeSec, uint32_t batteryPct, bool isCharging, bool transferActive, float alphaScale) {
    if (alphaScale <= 0.01f) return;

    int litCount = (batteryPct == 0) ? 0 : std::min(10, static_cast<int>((batteryPct + 9) / 10));
    bool lowBat = (batteryPct <= 20);
    float lowPulse = lowBat ? (0.68f + 0.32f * std::sin(timeSec * 6.0f)) : 1.0f;

    DrawTextAligned(fontTiny_, "RIG INTEGRITY", 85, 100, {139, 188, 206, static_cast<Uint8>(235 * alphaScale)}, 1);
    DrawCornerBrackets(42, 118, 86, 478, 14, 2, {72, 229, 245, static_cast<Uint8>(210 * alphaScale)});

    SDL_SetRenderDrawColor(renderer_, 88, 198, 218, static_cast<Uint8>(135 * alphaScale));
    SDL_RenderDrawLine(renderer_, 120, 140, 130, 152);
    SDL_RenderDrawLine(renderer_, 130, 152, 130, 405);
    SDL_RenderDrawLine(renderer_, 130, 405, 120, 417);

    SDL_SetRenderDrawColor(renderer_, 230, 156, 58, static_cast<Uint8>(230 * alphaScale));
    SDL_Rect dot{118, 272, 8, 8};
    SDL_RenderFillRect(renderer_, &dot);

    float wavePhase = std::fmod(timeSec * 7.5f, 13.0f) - 1.5f;

    for (int seg = 0; seg < 10; ++seg) {
        int rowFromTop = 9 - seg;
        int curveX = static_cast<int>(std::round(std::sin(rowFromTop * 0.30f) * 4.0f));
        int sx = 54 + curveX;
        int sy = 132 + rowFromTop * 30;
        int sw = 56;
        int sh = 25;

        bool isLit = (seg < litCount);
        float waveBoost = 0.0f;
        if (transferActive) {
            float dist = static_cast<float>(seg) - wavePhase;
            waveBoost = std::exp(-(dist * dist) * 0.48f);
        } else if (isCharging) {
            float dist = static_cast<float>(seg) - std::fmod(timeSec * 3.8f, 12.0f);
            waveBoost = 0.45f * std::exp(-(dist * dist) * 0.55f);
        }

        SDL_SetRenderDrawColor(renderer_, 5, 14, 19, static_cast<Uint8>(242 * alphaScale));
        SDL_Rect outer{sx - 2, sy - 2, sw + 4, sh + 4};
        SDL_RenderFillRect(renderer_, &outer);

        if (isLit) {
            SDL_Color glowC = lowBat
                ? SDL_Color{240, 86, 52, static_cast<Uint8>(115 * lowPulse * alphaScale)}
                : SDL_Color{72, 229, 245, static_cast<Uint8>(std::min(255.0f, (105.0f + waveBoost * 115.0f) * alphaScale))};
            DrawRadialGlow(sx + sw / 2, sy + sh / 2, 38.0f + waveBoost * 14.0f, glowC);

            SDL_Color topC = lowBat
                ? SDL_Color{255, 192, 125, static_cast<Uint8>(255 * lowPulse * alphaScale)}
                : SDL_Color{static_cast<Uint8>(std::min(255.0f, 190.0f + waveBoost * 65.0f)), 253, 255, static_cast<Uint8>(255 * alphaScale)};
            SDL_Color botC = lowBat
                ? SDL_Color{150, 40, 20, static_cast<Uint8>(255 * lowPulse * alphaScale)}
                : SDL_Color{20, 130, 155, static_cast<Uint8>(255 * alphaScale)};

            SDL_Vertex v[4] = {
                {{static_cast<float>(sx), static_cast<float>(sy)}, topC, {0, 0}},
                {{static_cast<float>(sx + sw), static_cast<float>(sy)}, topC, {0, 0}},
                {{static_cast<float>(sx), static_cast<float>(sy + sh)}, botC, {0, 0}},
                {{static_cast<float>(sx + sw), static_cast<float>(sy + sh)}, botC, {0, 0}}
            };
            int idx[6] = {0, 1, 2, 1, 3, 2};
            SDL_RenderGeometry(renderer_, nullptr, v, 4, idx, 6);

            SDL_SetRenderDrawColor(renderer_, 255, 255, 255, static_cast<Uint8>((120 + waveBoost * 100) * alphaScale));
            SDL_Rect hi{sx + 8, sy + 3, sw - 16, 3};
            SDL_RenderFillRect(renderer_, &hi);
        } else {
            SDL_SetRenderDrawColor(renderer_, 14, 34, 44, static_cast<Uint8>(220 * alphaScale));
            SDL_Rect dimR{sx, sy, sw, sh};
            SDL_RenderFillRect(renderer_, &dimR);
            SDL_SetRenderDrawColor(renderer_, 34, 78, 92, static_cast<Uint8>(190 * alphaScale));
            SDL_RenderDrawRect(renderer_, &dimR);
            if (transferActive && waveBoost > 0.12f) {
                SDL_SetRenderDrawColor(renderer_, 72, 229, 245, static_cast<Uint8>(145 * waveBoost * alphaScale));
                SDL_Rect wR{sx + 5, sy + 5, sw - 10, sh - 10};
                SDL_RenderFillRect(renderer_, &wR);
            }
        }
    }

    // Нижняя капсула с тремя скошенными трапециевидными блоками
    DrawTacticalBox(46, 434, 78, 158, {10, 26, 34, static_cast<Uint8>(242 * alphaScale)}, {72, 229, 245, static_cast<Uint8>(210 * alphaScale)}, {185, 252, 255, static_cast<Uint8>(240 * alphaScale)}, 10, 2);

    for (int b = 0; b < 3; ++b) {
        int bx = 54;
        int by = 446 + b * 45;
        int bw = 44;
        int bh = 36;
        float slant = 6.0f - b * 1.5f;
        float bWave = transferActive ? (0.65f + 0.35f * std::sin(timeSec * 7.5f - (2 - b) * 0.9f)) : 0.88f;

        SDL_Color tc = lowBat
            ? SDL_Color{255, 178, 110, static_cast<Uint8>(255 * lowPulse * alphaScale)}
            : SDL_Color{188, 250, 255, static_cast<Uint8>(255 * bWave * alphaScale)};
        SDL_Color bc = lowBat
            ? SDL_Color{185, 55, 25, static_cast<Uint8>(255 * lowPulse * alphaScale)}
            : SDL_Color{22, 130, 152, static_cast<Uint8>(255 * bWave * alphaScale)};

        SDL_Vertex tv[4] = {
            {{static_cast<float>(bx), static_cast<float>(by)}, tc, {0, 0}},
            {{static_cast<float>(bx + bw), static_cast<float>(by) + slant}, tc, {0, 0}},
            {{static_cast<float>(bx), static_cast<float>(by + bh)}, bc, {0, 0}},
            {{static_cast<float>(bx + bw), static_cast<float>(by + bh) + slant * 0.4f}, bc, {0, 0}}
        };
        int idx[6] = {0, 1, 2, 1, 3, 2};
        SDL_RenderGeometry(renderer_, nullptr, tv, 4, idx, 6);
    }

    SDL_SetRenderDrawColor(renderer_, 72, 229, 245, static_cast<Uint8>(200 * alphaScale));
    SDL_Rect rail{108, 466, 8, 110};
    SDL_RenderFillRect(renderer_, &rail);

    std::string batStr = std::to_string(batteryPct) + "%" + (isCharging ? " +" : "");
    DrawTextAligned(fontSmall_, batStr, 84, 602, lowBat ? SDL_Color{240, 86, 52, 255} : SDL_Color{72, 229, 245, 255}, 1);
}

void XmbRenderer::DrawTelemetryColumn(const UiState&, const AppConfig& cfg, const SystemStatus& status, const std::vector<DownloadJob>& jobs, float enterEase) {
    int colX = 142 - static_cast<int>((1.0f - enterEase) * 20.0f);
    int boxW = 184;
    SDL_Color bgFill{6, 19, 25, 224};
    SDL_Color borderCol{44, 102, 120, 210};
    SDL_Color cornerCyan{72, 229, 245, 230};
    SDL_Color cornerAmber{230, 156, 58, 245};
    SDL_Color dimSeg{18, 44, 56, 200};

    // 1. SoC TEMP
    {
        int y = 124;
        bool hot = (status.socTempC >= 55);
        SDL_Color tCol = (status.socTempC >= 66) ? SDL_Color{240, 86, 52, 255} : (hot ? SDL_Color{230, 156, 58, 255} : SDL_Color{237, 250, 255, 255});
        DrawTacticalBox(colX, y, boxW, 104, bgFill, borderCol, hot ? cornerAmber : cornerCyan, 9, 2);
        DrawText(fontTiny_, "SoC TEMP", colX + 14, y + 10, {139, 188, 206, 255});
        DrawText(fontTitle_, std::to_string(status.socTempC) + "°C", colX + 14, y + 32, tCol);
        DrawSegmentedBar(colX + 14, y + 76, boxW - 28, 12, 10, static_cast<float>(status.socTempC) / 85.0f, hot ? tCol : SDL_Color{72, 229, 245, 255}, dimSeg);
    }

    // 2. CLK // BOOST + FULL RAM / APPLET
    {
        int y = 242;
        bool isOc = (static_cast<int>(cfg.clkProfile) >= 2);
        const auto& clk = GetClkProfileInfo(cfg.clkProfile);
        DrawTacticalBox(colX, y, boxW, 104, bgFill, borderCol, isOc ? cornerAmber : cornerCyan, 9, 2);
        DrawText(fontTiny_, "CLK // BOOST [L]", colX + 12, y + 10, {139, 188, 206, 255});
        std::string ramTag = status.fullRamMode ? "FULL 3.2G" : "APPLET";
        DrawText(fontSmall_, std::string(clk.code) + " // " + ramTag, colX + 12, y + 30, isOc ? SDL_Color{230, 156, 58, 255} : SDL_Color{86, 224, 245, 255});
        DrawText(fontTiny_, "C:" + std::to_string(status.cpuMhz) + " G:" + std::to_string(status.gpuMhz), colX + 12, y + 58, {212, 243, 250, 255});
        DrawText(fontTiny_, "RAM " + std::to_string(status.ramMhz) + " MHz", colX + 12, y + 78, {139, 188, 206, 255});
    }

    // 3. NET / FTP :5000
    {
        int y = 360;
        bool ftpAct = status.ftpRunning && status.ftpActive;
        DrawTacticalBox(colX, y, boxW, 104, bgFill, borderCol, ftpAct ? cornerAmber : cornerCyan, 9, 2);
        DrawText(fontTiny_, "NET / FTP :5000", colX + 12, y + 10, {139, 188, 206, 255});
        for (int b = 0; b < 3; ++b) {
            int bh = 5 + b * 4;
            bool lit = (static_cast<u32>(b + 1) <= status.wifiStrength);
            SDL_SetRenderDrawColor(renderer_, 86, 224, 245, lit ? 245 : 55);
            SDL_Rect wr{colX + boxW - 30 + b * 6, y + 22 - bh, 4, bh};
            SDL_RenderFillRect(renderer_, &wr);
        }
        DrawText(fontSmall_, status.serverOnline ? "NAS: ONLINE" : "NAS: OFFLINE", colX + 12, y + 36, status.serverOnline ? SDL_Color{102, 232, 176, 255} : SDL_Color{240, 120, 120, 255});
        std::string ftpLine = !status.ftpRunning ? "FTP: DISABLED" : (ftpAct ? ("FTP " + FormatSpeed(status.ftpSpeedMBps)) : (status.localIp + ":5000"));
        DrawText(fontTiny_, ftpLine, colX + 12, y + 66, ftpAct ? cornerAmber : SDL_Color{86, 224, 245, 255}, boxW - 24);
    }

    // 4. TRANSFER / SD
    {
        int y = 478;
        const DownloadJob* act = nullptr;
        for (const auto& j : jobs) {
            if (j.state == JobState::Downloading || j.state == JobState::Installing) {
                act = &j;
                break;
            }
        }
        DrawTacticalBox(colX, y, boxW, 118, bgFill, borderCol, act ? cornerAmber : cornerCyan, 9, 2);
        DrawText(fontTiny_, "TRANSFER", colX + 14, y + 10, {139, 188, 206, 255});
        if (act) {
            float p = act->Progress();
            DrawText(fontSmall_, act->game.title, colX + 14, y + 34, {255, 240, 208, 255}, boxW - 28);
            DrawText(fontTiny_, std::to_string(static_cast<int>(p * 100)) + "% • " + FormatSpeed(act->speedMBps), colX + 14, y + 62, cornerAmber);
            DrawSegmentedBar(colX + 14, y + 88, boxW - 28, 12, 10, p, cornerAmber, dimSeg);
        } else {
            DrawText(fontMedium_, "STANDBY", colX + 14, y + 34, {214, 244, 250, 255});
            DrawText(fontTiny_, "SD " + FormatBytes(status.sdFreeBytes), colX + 14, y + 64, {86, 224, 245, 255});
            float used = (status.sdTotalBytes > 0) ? (1.0f - static_cast<float>(status.sdFreeBytes) / static_cast<float>(status.sdTotalBytes)) : 0.0f;
            DrawSegmentedBar(colX + 14, y + 88, boxW - 28, 12, 10, used, {72, 229, 245, 255}, dimSeg);
        }
    }
}

void XmbRenderer::DrawHoloVisorFrame(float enterEase) {
    const int vx = 344, vy = 108, vw = 896, vh = 496;
    constexpr int kSlices = 28;
    const float sagTop = 22.0f;
    const float sagBot = 18.0f;

    SDL_Color topFill{22, 86, 108, static_cast<Uint8>(86 * enterEase)};
    SDL_Color botFill{14, 62, 80, static_cast<Uint8>(104 * enterEase)};

    for (int i = 0; i < kSlices; ++i) {
        float t0 = static_cast<float>(i) / kSlices;
        float t1 = static_cast<float>(i + 1) / kSlices;
        float x0 = vx + t0 * vw;
        float x1 = vx + t1 * vw;
        float yt0 = vy + std::sin(t0 * 3.14159265f) * sagTop;
        float yt1 = vy + std::sin(t1 * 3.14159265f) * sagTop;
        float yb0 = vy + vh + std::sin(t0 * 3.14159265f) * sagBot;
        float yb1 = vy + vh + std::sin(t1 * 3.14159265f) * sagBot;

        SDL_Vertex q[4] = {
            {{x0, yt0}, topFill, {0, 0}},
            {{x1, yt1}, topFill, {0, 0}},
            {{x0, yb0}, botFill, {0, 0}},
            {{x1, yb1}, botFill, {0, 0}}
        };
        int idx[6] = {0, 1, 2, 1, 3, 2};
        SDL_RenderGeometry(renderer_, nullptr, q, 4, idx, 6);

        SDL_SetRenderDrawColor(renderer_, 86, 224, 245, static_cast<Uint8>(235 * enterEase));
        SDL_RenderDrawLine(renderer_, static_cast<int>(x0), static_cast<int>(yt0), static_cast<int>(x1), static_cast<int>(yt1));
        SDL_RenderDrawLine(renderer_, static_cast<int>(x0), static_cast<int>(yt0) + 1, static_cast<int>(x1), static_cast<int>(yt1) + 1);
        SDL_RenderDrawLine(renderer_, static_cast<int>(x0), static_cast<int>(yb0), static_cast<int>(x1), static_cast<int>(yb1));
        SDL_RenderDrawLine(renderer_, static_cast<int>(x0), static_cast<int>(yb0) + 1, static_cast<int>(x1), static_cast<int>(yb1) + 1);
    }

    SDL_SetRenderDrawColor(renderer_, 86, 224, 245, static_cast<Uint8>(190 * enterEase));
    SDL_RenderDrawLine(renderer_, vx, vy, vx, vy + vh);
    SDL_RenderDrawLine(renderer_, vx + vw, vy, vx + vw, vy + vh);

    SDL_SetRenderDrawColor(renderer_, 196, 252, 255, static_cast<Uint8>(240 * enterEase));
    SDL_Rect nodes[4] = {{vx - 4, vy - 4, 8, 8}, {vx + vw - 4, vy - 4, 8, 8}, {vx - 4, vy + vh - 4, 8, 8}, {vx + vw - 4, vy + vh - 4, 8, 8}};
    SDL_RenderFillRects(renderer_, nodes, 4);
}

void XmbRenderer::DrawPerspectiveCard(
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
) {
    float absDist = std::abs(slotSigned) / 1.5f;
    float horizScale = active ? 1.05f : (0.94f + (1.0f - absDist) * 0.05f);
    float w = baseW * horizScale;
    float xL = cx - w / 2.0f;
    float xR = cx + w / 2.0f;
    float flare = slotSigned * 9.0f;
    float cardH = active ? (baseH + 14.0f) : (baseH - absDist * 14.0f);
    float cardCy = cy + (active ? -6.0f : absDist * 10.0f);

    float halfHL = cardH / 2.0f - flare;
    float halfHR = cardH / 2.0f + flare;

    if (active) {
        float pulse = 0.78f + 0.22f * std::sin(timeSec * 3.5f);
        DrawRadialGlow(cx, static_cast<int>(cardCy), 185.0f, {230, 156, 58, static_cast<Uint8>(88 * pulse * enterEase)});
    }

    SDL_Color cTop = active ? SDL_Color{42, 34, 20, static_cast<Uint8>(235 * enterEase)} : SDL_Color{12, 34, 44, static_cast<Uint8>(214 * enterEase)};
    SDL_Color cBot = active ? SDL_Color{36, 28, 16, static_cast<Uint8>(240 * enterEase)} : SDL_Color{7, 20, 28, static_cast<Uint8>(224 * enterEase)};

    SDL_Vertex v[4] = {
        {{xL, cardCy - halfHL}, cTop, {0, 0}},
        {{xR, cardCy - halfHR}, cTop, {0, 0}},
        {{xL, cardCy + halfHL}, cBot, {0, 0}},
        {{xR, cardCy + halfHR}, cBot, {0, 0}}
    };
    int idx[6] = {0, 1, 2, 1, 3, 2};
    SDL_RenderGeometry(renderer_, nullptr, v, 4, idx, 6);

    SDL_Color edgeC = active ? SDL_Color{255, 198, 98, 250} : SDL_Color{68, 148, 174, 200};
    SDL_SetRenderDrawColor(renderer_, edgeC.r, edgeC.g, edgeC.b, edgeC.a);
    SDL_RenderDrawLine(renderer_, static_cast<int>(xL), static_cast<int>(cardCy - halfHL), static_cast<int>(xR), static_cast<int>(cardCy - halfHR));
    SDL_RenderDrawLine(renderer_, static_cast<int>(xR), static_cast<int>(cardCy - halfHR), static_cast<int>(xR), static_cast<int>(cardCy + halfHR));
    SDL_RenderDrawLine(renderer_, static_cast<int>(xR), static_cast<int>(cardCy + halfHR), static_cast<int>(xL), static_cast<int>(cardCy + halfHL));
    SDL_RenderDrawLine(renderer_, static_cast<int>(xL), static_cast<int>(cardCy + halfHL), static_cast<int>(xL), static_cast<int>(cardCy - halfHL));

    if (active) {
        float beamY = (cardCy - cardH / 2.0f) + std::fmod(timeSec * 96.0f, cardH);
        SDL_SetRenderDrawColor(renderer_, 255, 218, 142, 72);
        SDL_Rect beam{static_cast<int>(xL + 4), static_cast<int>(beamY), static_cast<int>(w - 8), 4};
        SDL_RenderFillRect(renderer_, &beam);
    }

    int iconY = static_cast<int>(cardCy) - 66;
    int iconSz = active ? 92 : 80;
    if (coverTex) {
        SDL_Rect dst{cx - iconSz / 2, iconY - iconSz / 2, iconSz, iconSz};
        SDL_RenderCopy(renderer_, coverTex, nullptr, &dst);
        SDL_SetRenderDrawColor(renderer_, edgeC.r, edgeC.g, edgeC.b, 180);
        SDL_RenderDrawRect(renderer_, &dst);
    } else {
        DrawRadialGlow(cx, iconY, active ? 62.0f : 52.0f, active ? SDL_Color{230, 156, 58, 120} : SDL_Color{72, 229, 245, 96});
        DrawTacticalBox(cx - iconSz / 2, iconY - iconSz / 2, iconSz, iconSz, {10, 28, 36, 220}, edgeC, active ? SDL_Color{255, 228, 165, 255} : SDL_Color{180, 246, 255, 255}, 10, 2);
        DrawTextAligned(fontTitle_, emblem.substr(0, 4), cx, iconY - 14, active ? SDL_Color{255, 232, 184, 255} : SDL_Color{200, 248, 255, 255}, 1);
    }

    if (isFav) {
        DrawText(fontMedium_, "*", static_cast<int>(xR) - 24, static_cast<int>(std::max(cardCy - halfHL, cardCy - halfHR)) + 10, {255, 210, 90, 255});
    }
    if (isBatch) {
        DrawText(fontSmall_, "[+]", static_cast<int>(xL) + 12, static_cast<int>(std::max(cardCy - halfHL, cardCy - halfHR)) + 12, {102, 232, 176, 255});
    }

    DrawTextAligned(active ? fontMedium_ : fontSmall_, FitText(active ? fontMedium_ : fontSmall_, title, static_cast<int>(w) - 24), cx, static_cast<int>(cardCy) + 8, active ? SDL_Color{255, 232, 184, 255} : SDL_Color{228, 247, 252, 255}, 1);

    int mx = static_cast<int>(xL) + 14;
    int my = static_cast<int>(cardCy) + 42;
    int mw = static_cast<int>(w) - 28;
    int mh = 114;
    DrawTacticalBox(mx, my, mw, mh, {5, 14, 19, 214}, active ? SDL_Color{196, 132, 48, 200} : SDL_Color{42, 96, 114, 185}, active ? SDL_Color{230, 156, 58, 255} : SDL_Color{72, 229, 245, 255}, 7, 1);

    SDL_Color metaC = active ? SDL_Color{245, 208, 149, 255} : SDL_Color{166, 214, 228, 255};
    DrawText(fontTiny_, "Ver:  " + ver, mx + 10, my + 12, metaC, mw - 20);
    DrawText(fontTiny_, "Size: " + sizeText, mx + 10, my + 38, metaC, mw - 20);
    DrawText(fontTiny_, statusText, mx + 10, my + 72, active ? SDL_Color{255, 212, 133, 255} : SDL_Color{102, 232, 176, 255}, mw - 20);
}

void XmbRenderer::DrawModulesCarousel(const UiState& ui, const std::vector<NroAppEntry>& apps, float enterEase) {
    DrawText(fontTiny_, "MODULES (.NRO)  //  PRESS [A] TO LAUNCH", 374, 128, {155, 228, 242, 240});
    DrawTextAligned(fontTiny_, std::to_string(apps.size()) + " ITEMS", 1210, 128, {155, 228, 242, 240}, 2);

    if (apps.empty()) {
        DrawTextAligned(fontMedium_, "НЕТ .NRO ПРИЛОЖЕНИЙ В SDMC:/SWITCH/", 792, 350, {182, 228, 240, 235}, 1);
        return;
    }

    int total = static_cast<int>(apps.size());
    float maxStart = static_cast<float>(std::max(0, total - 4));
    float camTarget = std::max(0.0f, std::min(maxStart, ui.animCardX - 1.5f));
    const int startX = 378, cardW = 196, cardH = 382, step = 214, cardCy = 355;

    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < total; ++i) {
            bool isSel = (i == ui.selectedCard);
            if ((pass == 0 && isSel) || (pass == 1 && !isSel)) continue;
            float slotFloat = static_cast<float>(i) - camTarget;
            if (slotFloat < -0.65f || slotFloat > 3.65f) continue;

            const auto& a = apps[i];
            int cx = startX + static_cast<int>(slotFloat * step) + cardW / 2;
            std::string st = a.isClkCard ? "OVERCLOCK" : (a.isJksvCard ? "SAVE VAULT" : "READY");
            std::string sz = (a.sizeBytes > 0) ? FormatBytes(a.sizeBytes) : "RIG MODULE";
            DrawPerspectiveCard(a.title, a.version, sz, st, a.emblem, nullptr, ui.favorites.count(a.id) > 0, false, cx, cardCy, cardW, cardH, slotFloat - 1.5f, isSel, ui.waveTime, enterEase);
        }
    }
}

void XmbRenderer::DrawHubCarousel(const UiState& ui, const AppConfig& cfg, const std::vector<GameEntry>& items, float enterEase) {
    const char* srcNames[3] = {"NAS SERVER", "HOMEBREW STORE", "GITHUB UPDATES"};
    for (int i = 0; i < 3; ++i) {
        int rx = 370 + i * 160;
        bool act = (static_cast<int>(ui.hubSource) == i);
        DrawTacticalBox(rx, 124, 152, 28, act ? SDL_Color{72, 229, 245, 62} : SDL_Color{7, 20, 26, 210}, act ? SDL_Color{86, 224, 245, 255} : SDL_Color{42, 96, 114, 185}, act ? SDL_Color{228, 253, 255, 255} : SDL_Color{72, 229, 245, 220}, 5, act ? 2 : 1);
        DrawTextAligned(fontTiny_, srcNames[i], rx + 76, 130, act ? SDL_Color{232, 249, 255, 255} : SDL_Color{151, 201, 216, 255}, 1);
    }

    bool sOn = cfg.directNcmInstall;
    DrawTacticalBox(934, 124, 280, 28, sOn ? SDL_Color{56, 36, 12, 230} : SDL_Color{8, 22, 29, 214}, sOn ? SDL_Color{230, 156, 58, 255} : SDL_Color{42, 96, 114, 185}, sOn ? SDL_Color{255, 224, 155, 255} : SDL_Color{72, 229, 245, 220}, 5, sOn ? 2 : 1);
    DrawTextAligned(fontTiny_, sOn ? "STREAM .NSP -> NAND: ON" : "SD STAGING (SPLIT >4GB)", 1074, 130, sOn ? SDL_Color{255, 217, 142, 255} : SDL_Color{154, 203, 217, 255}, 1);

    const char* fltNames[5] = {"ALL", "GAMES", "DLC", "UPDATES", "HOMEBREW"};
    for (int i = 0; i < 5; ++i) {
        int rx = 370 + i * 74;
        bool act = (static_cast<int>(ui.hubFilter) == i);
        DrawTacticalBox(rx, 158, 68, 24, act ? SDL_Color{230, 156, 58, 62} : SDL_Color{7, 20, 26, 195}, act ? SDL_Color{230, 156, 58, 255} : SDL_Color{40, 88, 106, 175}, act ? SDL_Color{255, 212, 133, 255} : SDL_Color{72, 229, 245, 200}, 4, 1);
        DrawTextAligned(fontTiny_, fltNames[i], rx + 34, 162, act ? SDL_Color{255, 230, 176, 255} : SDL_Color{150, 199, 214, 255}, 1);
    }
    DrawTextAligned(fontTiny_, std::to_string(items.size()) + " ITEMS", 1210, 162, {155, 228, 242, 240}, 2);

    if (items.empty()) {
        DrawTextAligned(fontMedium_, "НЕТ ЭЛЕМЕНТОВ В ИСТОЧНИКЕ / ПРОВЕРЬТЕ СЕТЬ", 792, 360, {182, 228, 240, 235}, 1);
        return;
    }

    int total = static_cast<int>(items.size());
    float maxStart = static_cast<float>(std::max(0, total - 4));
    float camTarget = std::max(0.0f, std::min(maxStart, ui.animCardX - 1.5f));
    const int startX = 378, cardW = 196, cardH = 374, step = 214, cardCy = 372;

    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < total; ++i) {
            bool isSel = (i == ui.selectedCard);
            if ((pass == 0 && isSel) || (pass == 1 && !isSel)) continue;
            float slotFloat = static_cast<float>(i) - camTarget;
            if (slotFloat < -0.65f || slotFloat > 3.65f) continue;

            const auto& g = items[i];
            int cx = startX + static_cast<int>(slotFloat * step) + cardW / 2;
            std::string st = g.installedOnConsole ? (g.updateAvailable ? "UPDATE AVAIL" : "INSTALLED") : g.format;
            SDL_Texture* tex = GetOrLoadIconLru(g.id);
            DrawPerspectiveCard(g.title, g.version, FormatBytes(g.sizeBytes), st, g.format, tex, ui.favorites.count(g.id) > 0, ui.batchSelectedIds.count(g.id) > 0, cx, cardCy, cardW, cardH, slotFloat - 1.5f, isSel, ui.waveTime, enterEase);
        }
    }
}

void XmbRenderer::DrawFavoritesCarousel(const UiState& ui, const std::vector<NroAppEntry>& apps, const std::vector<GameEntry>& items, float enterEase) {
    DrawText(fontTiny_, "PINNED FAVORITES  //  [X] UNPIN", 374, 128, {155, 228, 242, 240});
    struct FavCard { std::string id, title, ver, sz, st, emb; SDL_Texture* tex; };
    std::vector<FavCard> favs;
    for (const auto& a : apps) {
        if (ui.favorites.count(a.id)) favs.push_back({a.id, a.title, a.version, a.sizeBytes ? FormatBytes(a.sizeBytes) : "RIG MODULE", "READY", a.emblem, nullptr});
    }
    for (const auto& g : items) {
        if (ui.favorites.count(g.id)) favs.push_back({g.id, g.title, g.version, FormatBytes(g.sizeBytes), g.format, g.format, GetOrLoadIconLru(g.id)});
    }

    DrawTextAligned(fontTiny_, std::to_string(favs.size()) + " ITEMS", 1210, 128, {155, 228, 242, 240}, 2);
    if (favs.empty()) {
        DrawTextAligned(fontMedium_, "НЕТ ИЗБРАННОГО. НАЖМИТЕ [X] НА КАРТОЧКЕ.", 792, 350, {182, 228, 240, 235}, 1);
        return;
    }

    int total = static_cast<int>(favs.size());
    float maxStart = static_cast<float>(std::max(0, total - 4));
    float camTarget = std::max(0.0f, std::min(maxStart, ui.animCardX - 1.5f));
    const int startX = 378, cardW = 196, cardH = 382, step = 214, cardCy = 355;

    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < total; ++i) {
            bool isSel = (i == ui.selectedCard);
            if ((pass == 0 && isSel) || (pass == 1 && !isSel)) continue;
            float slotFloat = static_cast<float>(i) - camTarget;
            if (slotFloat < -0.65f || slotFloat > 3.65f) continue;
            const auto& f = favs[i];
            int cx = startX + static_cast<int>(slotFloat * step) + cardW / 2;
            DrawPerspectiveCard(f.title, f.ver, f.sz, f.st, f.emb, f.tex, true, false, cx, cardCy, cardW, cardH, slotFloat - 1.5f, isSel, ui.waveTime, enterEase);
        }
    }
}

void XmbRenderer::DrawQueuePanel(const UiState& ui, const std::vector<DownloadJob>& jobs, const std::vector<TorrentEntry>& torrents) {
    DrawText(fontTiny_, "DOWNLOAD QUEUE  //  [A] PAUSE/RESUME   [B] CANCEL", 372, 128, {155, 228, 242, 240});
    int qx = 368, qy = 166, qw = 532, qh = 412;
    DrawTacticalBox(qx, qy, qw, qh, {6, 17, 22, 205}, {42, 96, 114, 195}, {72, 229, 245, 230});

    if (jobs.empty()) {
        DrawTextAligned(fontMedium_, "ОЧЕРЕДЬ ЗАГРУЗОК ПУСТА", qx + qw / 2, qy + qh / 2 - 12, {182, 226, 238, 255}, 1);
    } else {
        int show = std::min(5, static_cast<int>(jobs.size()));
        for (int i = 0; i < show; ++i) {
            const auto& j = jobs[i];
            int ry = qy + 14 + i * 76;
            bool sel = (i == ui.queueRow);
            DrawTacticalBox(qx + 12, ry, qw - 24, 68, sel ? SDL_Color{34, 27, 16, 230} : SDL_Color{10, 24, 30, 205}, sel ? SDL_Color{230, 156, 58, 255} : SDL_Color{40, 88, 106, 185}, sel ? SDL_Color{255, 210, 118, 255} : SDL_Color{72, 229, 245, 220}, 6, sel ? 2 : 1);
            DrawText(fontSmall_, j.game.title, qx + 24, ry + 8, sel ? SDL_Color{255, 232, 184, 255} : SDL_Color{228, 247, 252, 255}, qw - 210);
            DrawTextAligned(fontTiny_, JobStateLabel(j.state), qx + qw - 24, ry + 10, sel ? SDL_Color{230, 156, 58, 255} : SDL_Color{86, 224, 245, 255}, 2);
            std::string sub = FormatBytes(j.downloadedBytes) + " / " + FormatBytes(j.totalBytes);
            if (j.speedMBps > 0.05) sub += " • " + FormatSpeed(j.speedMBps);
            DrawText(fontTiny_, sub, qx + 24, ry + 32, {178, 220, 232, 255});
            DrawSegmentedBar(qx + 24, ry + 52, qw - 48, 8, 22, j.Progress(), sel ? SDL_Color{230, 156, 58, 255} : SDL_Color{72, 229, 245, 255}, {18, 42, 52, 185});
        }
    }

    int tx = qx + qw + 16, tw = 896 - qw - 64;
    DrawTacticalBox(tx, qy, tw, qh, {6, 17, 22, 205}, {42, 96, 114, 195}, {72, 229, 245, 230});
    DrawText(fontSmall_, "NAS TORRENTS", tx + 14, qy + 14, {86, 224, 245, 255});
    int tShow = std::min(5, static_cast<int>(torrents.size()));
    for (int i = 0; i < tShow; ++i) {
        const auto& t = torrents[i];
        int ty = qy + 52 + i * 64;
        DrawText(fontTiny_, t.name, tx + 14, ty, {228, 247, 252, 255}, tw - 28);
        std::string sp = std::to_string(static_cast<int>(t.progress * 100.0f)) + "% • " + FormatSpeed(static_cast<double>(t.speedBytes) / (1024.0 * 1024.0));
        DrawText(fontTiny_, sp, tx + 14, ty + 18, {230, 156, 58, 255});
        DrawSegmentedBar(tx + 14, ty + 36, tw - 28, 8, 12, t.progress, {72, 229, 245, 255}, {18, 42, 52, 185});
    }
}

void XmbRenderer::DrawSystemPanel(const UiState& ui, const AppConfig& cfg, const SystemStatus& status) {
    DrawText(fontTiny_, "SYSTEM SETTINGS  //  [A] TOGGLE / EDIT   [<-/->] VOLUME", 372, 128, {155, 228, 242, 240});
    int lx = 368, ly = 164, lw = 556, lh = 416;
    DrawTacticalBox(lx, ly, lw, lh, {6, 17, 22, 205}, {42, 96, 114, 195}, {72, 229, 245, 230});

    const char* labels[8] = {
        "IP / Порт сервера NAS",
        "Вход по PIN-коду (/pair)",
        "Фоновый FTP-сервер (Port 5000)",
        "Фоновая музыка ambient.ogg",
        "Громкость музыки",
        "Звуки интерфейса (48 kHz)",
        "Gemini API Key (gemini-2.5-flash)",
        "Перезапуск / Reboot to Payload"
    };

    std::string vals[8] = {
        cfg.serverHost + ":" + std::to_string(cfg.serverPort),
        ui.activePairCode.empty() ? "Запросить PIN" : ("PIN: " + ui.activePairCode),
        cfg.ftpEnabled ? "ВКЛ" : "ВЫКЛ",
        cfg.bgmEnabled ? "ВКЛ" : "ВЫКЛ",
        std::to_string(cfg.bgmVolume) + "%",
        cfg.soundEnabled ? "ВКЛ" : "ВЫКЛ",
        cfg.geminiApiKey.empty() ? "НЕ ЗАДАН" : "ЗАДАН (***)",
        "ВЫПОЛНИТЬ"
    };

    for (int i = 0; i < 8; ++i) {
        int ry = ly + 12 + i * 48;
        bool sel = (i == ui.systemRow);
        DrawTacticalBox(lx + 12, ry, lw - 24, 42, sel ? SDL_Color{36, 28, 16, 230} : SDL_Color{10, 24, 30, 190}, sel ? SDL_Color{230, 156, 58, 255} : SDL_Color{38, 82, 98, 170}, sel ? SDL_Color{255, 210, 118, 255} : SDL_Color{72, 229, 245, 150}, 6, sel ? 2 : 1);
        DrawText(fontSmall_, labels[i], lx + 24, ry + 11, sel ? SDL_Color{255, 232, 184, 255} : SDL_Color{224, 244, 250, 255});
        DrawTextAligned(fontTiny_, vals[i], lx + lw - 24, ry + 13, sel ? SDL_Color{230, 156, 58, 255} : SDL_Color{86, 224, 245, 255}, 2);
    }

    int dx = lx + lw + 16, dw = 896 - lw - 64;
    DrawTacticalBox(dx, ly, dw, lh, {6, 17, 22, 205}, {42, 96, 114, 195}, {72, 229, 245, 230});
    DrawText(fontSmall_, "RIG INTEGRITY // DIAG", dx + 16, ly + 16, {86, 224, 245, 255});
    DrawText(fontTiny_, "MODE: " + std::string(status.fullRamMode ? "FULL RAM 3.2GB" : "APPLET MODE"), dx + 16, ly + 52, {255, 212, 133, 255});
    DrawText(fontTiny_, "NAS:  " + cfg.serverHost + ":" + std::to_string(cfg.serverPort), dx + 16, ly + 82, status.serverOnline ? SDL_Color{102, 232, 176, 255} : SDL_Color{230, 120, 120, 255});
    DrawText(fontTiny_, status.ftpRunning ? ("FTP:  " + status.localIp + ":5000") : "FTP:  DISABLED", dx + 16, ly + 112, {72, 229, 245, 255});
    DrawText(fontTiny_, "SD FREE: " + FormatBytes(status.sdFreeBytes), dx + 16, ly + 148, {228, 247, 252, 255});

    if (!ui.activePairCode.empty()) {
        DrawTacticalBox(dx + 16, ly + 210, dw - 32, 96, {34, 25, 14, 235}, {230, 156, 58, 255}, {255, 210, 118, 255}, 8, 2);
        DrawTextAligned(fontTiny_, "ВВЕДИТЕ PIN НА /pair:", dx + dw / 2, ly + 226, {255, 218, 148, 255}, 1);
        DrawTextAligned(fontTitle_, ui.activePairCode, dx + dw / 2, ly + 258, {230, 156, 58, 255}, 1);
    }
}

void XmbRenderer::DrawFooterBar(const UiState& ui, const AppConfig& cfg) {
    const char* labelA = "LAUNCH";
    if (ui.activeTab == MainTab::Queue) labelA = "PAUSE/RES";
    else if (ui.activeTab == MainTab::System) labelA = "EDIT/TOGGLE";
    else if (ui.activeTab == MainTab::Hub) labelA = cfg.directNcmInstall ? "STREAM .NSP" : "DOWNLOAD";

    struct FBtn { const char* g; const char* t; SDL_Color c; };
    FBtn btns[6] = {
        {"A",  labelA,       {86, 224, 245, 255}},
        {"X",  "FAVORITE",   {86, 224, 245, 255}},
        {"L",  "CLK BOOST",  {230, 156, 58, 255}},
        {"ZL", "AI GEMINI",  {86, 224, 245, 255}},
        {"ZR", "JKSV VAULT", {230, 156, 58, 255}},
        {"+",  "SYSTEM",     {86, 224, 245, 255}}
    };

    const int btnW = 164, btnH = 42, gap = 12;
    const int startX = (kScreenW - (6 * btnW + 5 * gap)) / 2 + 66;
    for (int i = 0; i < 6; ++i) {
        int rx = startX + i * (btnW + gap);
        int ry = 652;
        DrawTacticalBox(rx, ry, btnW, btnH, {8, 21, 28, 210}, {42, 96, 114, 200}, btns[i].c, 6, 1);
        SDL_SetRenderDrawColor(renderer_, btns[i].c.r, btns[i].c.g, btns[i].c.b, 255);
        SDL_Rect badge{rx + 8, ry + 8, 28, 26};
        SDL_RenderFillRect(renderer_, &badge);
        DrawTextAligned(fontTiny_, btns[i].g, rx + 22, ry + 13, {4, 18, 24, 255}, 1);
        DrawText(fontTiny_, btns[i].t, rx + 42, ry + 13, {228, 247, 252, 255}, btnW - 48);
    }
}

void XmbRenderer::DrawClkModal(const UiState& ui, const SystemStatus& status) {
    SDL_SetRenderDrawColor(renderer_, 2, 7, 10, 210);
    SDL_Rect full{0, 0, kScreenW, kScreenH};
    SDL_RenderFillRect(renderer_, &full);

    int mx = 230, my = 122, mw = 820, mh = 476;
    DrawTacticalBox(mx, my, mw, mh, {8, 20, 27, 245}, {86, 224, 245, 255}, {230, 156, 58, 255}, 16, 2);
    DrawText(fontMedium_, "CLK // BOOST — ПЕРЕКЛЮЧЕНИЕ ЧАСТОТ CPU / GPU / RAM", mx + 28, my + 20, {230, 156, 58, 255});
    DrawText(fontTiny_, "SoC TEMP: " + std::to_string(status.socTempC) + "°C  |  CPU " + std::to_string(status.cpuMhz) + " MHz", mx + 28, my + 52, {154, 203, 217, 255});

    for (int i = 0; i < 4; ++i) {
        const auto& p = GetClkProfileInfo(static_cast<ClkProfileId>(i));
        int rx = mx + 28, ry = my + 86 + i * 78, rw = mw - 56, rh = 68;
        bool sel = (i == ui.clkHoverIdx);
        DrawTacticalBox(rx, ry, rw, rh, sel ? SDL_Color{42, 31, 16, 235} : SDL_Color{10, 26, 34, 220}, sel ? SDL_Color{230, 156, 58, 255} : SDL_Color{42, 96, 114, 185}, sel ? SDL_Color{255, 216, 138, 255} : SDL_Color{116, 136, 146, 220}, 8, sel ? 2 : 1);
        DrawText(fontSmall_, p.label, rx + 16, ry + 10, sel ? SDL_Color{255, 232, 184, 255} : SDL_Color{230, 248, 252, 255});
        std::string specs = "CPU " + std::to_string(p.cpuMhz) + " MHz  •  GPU " + std::to_string(p.gpuMhz) + " MHz  •  RAM " + std::to_string(p.ramMhz) + " MHz";
        DrawText(fontTiny_, specs, rx + 16, ry + 38, sel ? SDL_Color{255, 212, 133, 255} : SDL_Color{86, 224, 245, 255});
    }

    DrawTacticalBox(mx + 28, my + mh - 60, 240, 40, {48, 34, 14, 240}, {230, 156, 58, 255}, {255, 224, 155, 255}, 7, 2);
    DrawTextAligned(fontSmall_, "[A] ПРИМЕНИТЬ", mx + 148, my + mh - 50, {255, 224, 155, 255}, 1);
    DrawTacticalBox(mx + mw - 218, my + mh - 60, 190, 40, {12, 30, 38, 235}, {72, 229, 245, 255}, {145, 242, 255, 255}, 7, 2);
    DrawTextAligned(fontSmall_, "[B] ЗАКРЫТЬ", mx + mw - 123, my + mh - 50, {188, 238, 248, 255}, 1);
}

void XmbRenderer::DrawAiModal(const UiState& ui, const AppConfig& cfg) {
    SDL_SetRenderDrawColor(renderer_, 2, 7, 10, 215);
    SDL_Rect full{0, 0, kScreenW, kScreenH};
    SDL_RenderFillRect(renderer_, &full);

    int mx = 160, my = 86, mw = 960, mh = 548;
    DrawTacticalBox(mx, my, mw, mh, {7, 18, 24, 248}, {86, 224, 245, 255}, {168, 246, 255, 255}, 16, 2);
    DrawText(fontMedium_, "AI // GEMINI LINK — ТАКТИЧЕСКИЙ ИИ-ТЕРМИНАЛ", mx + 26, my + 20, {86, 224, 245, 255});
    DrawTextAligned(fontTiny_, cfg.geminiApiKey.empty() ? "NO API KEY" : "ONLINE // GEMINI-2.5-FLASH", mx + mw - 28, my + 24, cfg.geminiApiKey.empty() ? SDL_Color{230, 156, 58, 255} : SDL_Color{102, 232, 176, 255}, 2);

    int hx = mx + 26, hy = my + 68, hw = mw - 52, hh = 394;
    DrawTacticalBox(hx, hy, hw, hh, {4, 12, 16, 235}, {44, 102, 120, 200}, {72, 229, 245, 255}, 8, 1);

    int curY = hy + 16;
    int startMsg = std::max(0, static_cast<int>(ui.aiMessages.size()) - 5);
    for (int i = startMsg; i < static_cast<int>(ui.aiMessages.size()); ++i) {
        const auto& m = ui.aiMessages[i];
        if (curY > hy + hh - 36) break;
        bool isUser = (m.role == "user");
        DrawText(fontTiny_, isUser ? "OPERATOR >" : "GEMINI-2.5-FLASH >", hx + 16, curY, isUser ? SDL_Color{230, 156, 58, 255} : SDL_Color{86, 224, 245, 255});
        curY += 18;
        DrawText(fontSmall_, m.text, hx + 18, curY, isUser ? SDL_Color{255, 231, 184, 255} : SDL_Color{223, 245, 252, 255}, hw - 36);
        curY += 28;
    }
    if (ui.aiBusy) {
        DrawText(fontSmall_, "ОЖИДАНИЕ ОТВЕТА GEMINI-2.5-FLASH...", hx + 16, hy + hh - 30, {230, 156, 58, 255});
    }

    DrawTacticalBox(mx + 26, my + mh - 62, 310, 40, {48, 34, 14, 240}, {230, 156, 58, 255}, {255, 224, 155, 255}, 7, 2);
    DrawTextAligned(fontSmall_, "[A] ВВЕСТИ ЗАПРОС (SWKBD)", mx + 181, my + mh - 52, {255, 224, 155, 255}, 1);
    DrawTacticalBox(mx + mw - 216, my + mh - 62, 190, 40, {12, 30, 38, 235}, {72, 229, 245, 255}, {145, 242, 255, 255}, 7, 2);
    DrawTextAligned(fontSmall_, "[B] ЗАКРЫТЬ", mx + mw - 121, my + mh - 52, {188, 238, 248, 255}, 1);
}

void XmbRenderer::DrawJksvModal(const UiState& ui, const std::vector<SaveGameEntry>& saves) {
    SDL_SetRenderDrawColor(renderer_, 2, 7, 10, 215);
    SDL_Rect full{0, 0, kScreenW, kScreenH};
    SDL_RenderFillRect(renderer_, &full);

    int mx = 160, my = 104, mw = 960, mh = 512;
    DrawTacticalBox(mx, my, mw, mh, {8, 19, 25, 248}, {230, 156, 58, 255}, {255, 212, 133, 255}, 16, 2);
    DrawText(fontMedium_, "JKSV // VAULT — МЕНЕДЖЕР БЭКАПОВ СОХРАНЕНИЙ", mx + 28, my + 20, {230, 156, 58, 255});

    int lx = mx + 28, ly = my + 74, lw = 420, lh = 354;
    DrawTacticalBox(lx, ly, lw, lh, {5, 14, 19, 230}, {42, 96, 114, 200}, {72, 229, 245, 255});

    int rx = lx + lw + 18, ry = ly, rw = mw - lw - 74, rh = lh;
    DrawTacticalBox(rx, ry, rw, rh, {5, 14, 19, 230}, {42, 96, 114, 200}, {72, 229, 245, 255});

    int gCount = std::min(4, static_cast<int>(saves.size()));
    for (int i = 0; i < gCount; ++i) {
        const auto& g = saves[i];
        int gy = ly + 12 + i * 82;
        bool sel = (i == ui.jksvGameIdx);
        DrawTacticalBox(lx + 12, gy, lw - 24, 72, sel ? SDL_Color{42, 31, 16, 235} : SDL_Color{10, 24, 30, 205}, sel ? SDL_Color{230, 156, 58, 255} : SDL_Color{38, 82, 98, 180}, sel ? SDL_Color{255, 210, 118, 255} : SDL_Color{72, 229, 245, 220}, 6, sel ? 2 : 1);
        DrawText(fontSmall_, g.title, lx + 24, gy + 10, sel ? SDL_Color{255, 232, 184, 255} : SDL_Color{228, 247, 252, 255}, lw - 48);
        DrawText(fontTiny_, "TID: " + g.titleIdHex + " • " + std::to_string(g.snapshots.size()) + " БЭКАП(ОВ)", lx + 24, gy + 40, sel ? SDL_Color{255, 212, 133, 255} : SDL_Color{153, 201, 216, 255});
    }

    DrawText(fontSmall_, "АРХИВ СНИМКОВ (SNAPSHOTS):", rx + 16, ry + 14, {86, 224, 245, 255});
    if (!saves.empty() && ui.jksvGameIdx < static_cast<int>(saves.size())) {
        const auto& snaps = saves[ui.jksvGameIdx].snapshots;
        int sCount = std::min(4, static_cast<int>(snaps.size()));
        for (int i = 0; i < sCount; ++i) {
            int sy = ry + 48 + i * 72;
            bool sel = (i == ui.jksvSnapIdx);
            DrawTacticalBox(rx + 14, sy, rw - 28, 62, sel ? SDL_Color{16, 44, 54, 235} : SDL_Color{9, 22, 28, 205}, sel ? SDL_Color{86, 224, 245, 255} : SDL_Color{38, 82, 98, 180}, sel ? SDL_Color{200, 250, 255, 255} : SDL_Color{116, 136, 146, 200}, 5, sel ? 2 : 1);
            DrawText(fontSmall_, snaps[i].timestamp, rx + 26, sy + 10, {230, 252, 255, 255}, rw - 52);
            DrawText(fontTiny_, FormatBytes(snaps[i].sizeBytes), rx + 26, sy + 36, {139, 188, 206, 255});
        }
    }

    DrawTacticalBox(mx + 28, my + mh - 62, 260, 42, {48, 34, 14, 240}, {230, 156, 58, 255}, {255, 224, 155, 255}, 8, 2);
    DrawTextAligned(fontSmall_, "[A] BACKUP SAVE", mx + 158, my + mh - 52, {255, 224, 155, 255}, 1);
    DrawTacticalBox(mx + 304, my + mh - 62, 240, 42, {14, 42, 52, 240}, {86, 224, 245, 255}, {180, 250, 255, 255}, 8, 2);
    DrawTextAligned(fontSmall_, "[Y] RESTORE SAVE", mx + 424, my + mh - 52, {188, 238, 248, 255}, 1);
    DrawTacticalBox(mx + mw - 208, my + mh - 62, 180, 42, {12, 28, 36, 235}, {116, 136, 146, 255}, {72, 229, 245, 255}, 8, 1);
    DrawTextAligned(fontSmall_, "[B] ЗАКРЫТЬ", mx + mw - 118, my + mh - 52, {154, 198, 212, 255}, 1);
}

void XmbRenderer::DrawPayloadConfirmModal() {
    SDL_SetRenderDrawColor(renderer_, 2, 7, 10, 205);
    SDL_Rect full{0, 0, kScreenW, kScreenH};
    SDL_RenderFillRect(renderer_, &full);

    DrawTacticalBox(350, 228, 580, 254, {12, 19, 24, 250}, {230, 156, 58, 255}, {255, 212, 128, 255}, 14, 2);
    DrawTextAligned(fontTitle_, "REBOOT TO PAYLOAD", 640, 260, {230, 156, 58, 255}, 1);
    DrawTextAligned(fontMedium_, "Перезагрузить консоль?", 640, 314, {228, 247, 252, 255}, 1);

    DrawTacticalBox(418, 404, 204, 44, {48, 34, 14, 245}, {230, 156, 58, 255}, {255, 224, 155, 255}, 8, 2);
    DrawTextAligned(fontSmall_, "(A) REBOOT", 520, 416, {255, 224, 155, 255}, 1);
    DrawTacticalBox(658, 404, 204, 44, {12, 30, 38, 235}, {72, 229, 245, 255}, {145, 242, 255, 255}, 8, 2);
    DrawTextAligned(fontSmall_, "(B) CANCEL", 760, 416, {188, 238, 248, 255}, 1);
}

void XmbRenderer::DrawSplashScreen(const UiState& ui) {
    float a = std::max(0.0f, std::min(1.0f, ui.splashAlpha));
    int frameIdx = static_cast<int>(ui.splashTime * 24.0f) % 60;
    LoadBootFrameIfAny(frameIdx);

    SDL_SetRenderDrawColor(renderer_, 3, 8, 11, 255);
    SDL_Rect full{0, 0, kScreenW, kScreenH};
    SDL_RenderFillRect(renderer_, &full);

    if (bootFrameTex_) {
        SDL_SetTextureAlphaMod(bootFrameTex_, static_cast<Uint8>(255 * a));
        SDL_RenderCopy(renderer_, bootFrameTex_, nullptr, &full);
        SDL_SetTextureAlphaMod(bootFrameTex_, 255);
    } else {
        DrawIshimuraBackground(ui.waveTime, WaveTheme::RigCyan, 100);
        DrawRigSpine3D(ui.waveTime, static_cast<uint32_t>(ui.splashProgress * 100.0f), false, true, a);
    }

    DrawTextAligned(fontTitle_, "STATION 47 // RIG LAUNCHER", 680, 558, {204, 248, 255, static_cast<Uint8>(255 * a)}, 1);
    DrawTextAligned(fontSmall_, ui.splashStatus, 680, 598, {136, 214, 232, static_cast<Uint8>(255 * a)}, 1);
    DrawSegmentedBar(460, 632, 440, 14, 20, ui.splashProgress, {72, 229, 245, 255}, {18, 42, 52, 180});
}

void XmbRenderer::Render(
    const UiState& ui,
    const AppConfig& cfg,
    const SystemStatus& status,
    const std::vector<NroAppEntry>& nroApps,
    const std::vector<GameEntry>& hubItems,
    const std::vector<DownloadJob>& jobs,
    const std::vector<TorrentEntry>& torrents,
    const std::vector<SaveGameEntry>& saves
) {
    SDL_SetRenderDrawColor(renderer_, 3, 8, 11, 255);
    SDL_RenderClear(renderer_);

    if (!ui.splashActive || ui.splashExiting) {
        float enterEase = 1.0f - std::pow(1.0f - std::max(0.0f, std::min(1.0f, ui.xmbEnterProgress)), 3.0f);
        bool transferAct = status.ftpActive;
        if (!transferAct) {
            for (const auto& j : jobs) {
                if (j.state == JobState::Downloading || j.state == JobState::Installing) {
                    transferAct = true;
                    break;
                }
            }
        }

        DrawIshimuraBackground(ui.waveTime, cfg.waveTheme, cfg.waveIntensity);
        DrawTopTabs(ui, status, enterEase);
        DrawRigSpine3D(ui.waveTime, status.batteryPercent, status.isCharging, transferAct, enterEase);
        DrawTelemetryColumn(ui, cfg, status, jobs, enterEase);
        DrawHoloVisorFrame(enterEase);

        if (ui.activeTab == MainTab::Modules) {
            DrawModulesCarousel(ui, nroApps, enterEase);
        } else if (ui.activeTab == MainTab::Hub) {
            DrawHubCarousel(ui, cfg, hubItems, enterEase);
        } else if (ui.activeTab == MainTab::Favorites) {
            DrawFavoritesCarousel(ui, nroApps, hubItems, enterEase);
        } else if (ui.activeTab == MainTab::Queue) {
            DrawQueuePanel(ui, jobs, torrents);
        } else {
            DrawSystemPanel(ui, cfg, status);
        }

        DrawFooterBar(ui, cfg);

        if (ui.clkModalOpen) DrawClkModal(ui, status);
        if (ui.aiModalOpen) DrawAiModal(ui, cfg);
        if (ui.jksvModalOpen) DrawJksvModal(ui, saves);
        if (ui.payloadConfirmOpen) DrawPayloadConfirmModal();

        if (ui.toastTimer > 0.0f && !ui.toastMessage.empty()) {
            DrawTacticalBox(320, 72, 640, 40, {14, 24, 28, 242}, {230, 156, 58, 255}, {255, 212, 125, 255}, 8, 2);
            DrawTextAligned(fontSmall_, ui.toastMessage, 640, 82, {255, 232, 185, 255}, 1);
        }
    }

    if (ui.splashActive) {
        DrawSplashScreen(ui);
    }

    SDL_RenderPresent(renderer_);
}

} // namespace xmb
