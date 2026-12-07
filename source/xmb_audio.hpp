#pragma once

#include <SDL2/SDL_mixer.h>
#include <cstdint>
#include <vector>

namespace xmb {

class XmbAudio {
public:
    bool Init(bool bgmEnabled, int bgmVolume);
    void Shutdown();
    void FadeOutAndShutdown(int fadeMs = 300);

    void SetBgmEnabled(bool enabled);
    void SetBgmVolume(int volumePercent);

    void PlayTick(bool enabled);
    void PlayConfirm(bool enabled);
    void PlayCancel(bool enabled);

private:
    Mix_Chunk* BuildToneChunk(float freqStart, float freqEnd, float durationMs, float gain, std::vector<uint8_t>& outBuf);

    bool initialized_ = false;
    bool bgmEnabled_ = true;
    int bgmVolume_ = 45;

    Mix_Music* bgm_ = nullptr;
    Mix_Chunk* tickChunk_ = nullptr;
    Mix_Chunk* confirmChunk_ = nullptr;
    Mix_Chunk* cancelChunk_ = nullptr;

    std::vector<uint8_t> tickPcm_;
    std::vector<uint8_t> confirmPcm_;
    std::vector<uint8_t> cancelPcm_;
};

} // namespace xmb
