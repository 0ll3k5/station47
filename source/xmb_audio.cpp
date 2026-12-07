#include "xmb_audio.hpp"

#include <SDL2/SDL.h>
#include <algorithm>
#include <cmath>

namespace xmb {

static constexpr int kSampleRate = 48000;

Mix_Chunk* XmbAudio::BuildToneChunk(float freqStart, float freqEnd, float durationMs, float gain, std::vector<uint8_t>& outBuf) {
    uint32_t samples = static_cast<uint32_t>((durationMs / 1000.0f) * kSampleRate);
    if (samples < 64) samples = 64;

    outBuf.resize(samples * 2 * sizeof(int16_t));
    auto* dst = reinterpret_cast<int16_t*>(outBuf.data());

    float phase = 0.0f;
    for (uint32_t i = 0; i < samples; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(samples);
        float freq = freqStart + (freqEnd - freqStart) * t;
        phase += (2.0f * 3.14159265f * freq) / static_cast<float>(kSampleRate);
        float env = (1.0f - t) * (1.0f - t);
        if (i < 48) env *= (static_cast<float>(i) / 48.0f);
        int16_t s = static_cast<int16_t>(std::sin(phase) * env * gain * 32767.0f);
        dst[i * 2]     = s;
        dst[i * 2 + 1] = s;
    }
    return Mix_QuickLoad_RAW(outBuf.data(), static_cast<Uint32>(outBuf.size()));
}

bool XmbAudio::Init(bool bgmEnabled, int bgmVolume) {
    bgmEnabled_ = bgmEnabled;
    bgmVolume_ = std::max(0, std::min(100, bgmVolume));

    if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
        return false;
    }
    if (Mix_OpenAudio(kSampleRate, AUDIO_S16SYS, 2, 2048) < 0) {
        return false;
    }
    Mix_AllocateChannels(8);

    tickChunk_    = BuildToneChunk(1850.0f, 1180.0f, 18.0f, 0.14f, tickPcm_);
    confirmChunk_ = BuildToneChunk(1120.0f, 1760.0f, 48.0f, 0.20f, confirmPcm_);
    cancelChunk_  = BuildToneChunk(760.0f,  440.0f,  40.0f, 0.18f, cancelPcm_);

    bgm_ = Mix_LoadMUS("romfs:/ambient.ogg");
    SetBgmVolume(bgmVolume_);
    if (bgm_ && bgmEnabled_ && bgmVolume_ > 0) {
        Mix_PlayMusic(bgm_, -1);
    }

    initialized_ = true;
    return true;
}

void XmbAudio::Shutdown() {
    if (!initialized_) return;
    if (Mix_PlayingMusic()) {
        Mix_HaltMusic();
    }
    if (bgm_) {
        Mix_FreeMusic(bgm_);
        bgm_ = nullptr;
    }
    if (tickChunk_)    { Mix_FreeChunk(tickChunk_);    tickChunk_ = nullptr; }
    if (confirmChunk_) { Mix_FreeChunk(confirmChunk_); confirmChunk_ = nullptr; }
    if (cancelChunk_)  { Mix_FreeChunk(cancelChunk_);  cancelChunk_ = nullptr; }
    Mix_CloseAudio();
    initialized_ = false;
}

void XmbAudio::FadeOutAndShutdown(int fadeMs) {
    if (!initialized_) return;
    if (Mix_PlayingMusic()) {
        Mix_FadeOutMusic(fadeMs);
        SDL_Delay(static_cast<Uint32>(fadeMs + 20));
    }
    Shutdown();
}

void XmbAudio::SetBgmEnabled(bool enabled) {
    bgmEnabled_ = enabled;
    if (!initialized_ || !bgm_) return;
    if (bgmEnabled_ && bgmVolume_ > 0) {
        if (!Mix_PlayingMusic()) {
            Mix_PlayMusic(bgm_, -1);
        } else if (Mix_PausedMusic()) {
            Mix_ResumeMusic();
        }
    } else if (Mix_PlayingMusic()) {
        Mix_PauseMusic();
    }
}

void XmbAudio::SetBgmVolume(int volumePercent) {
    bgmVolume_ = std::max(0, std::min(100, volumePercent));
    if (!initialized_) return;
    int sdlVol = (bgmVolume_ * MIX_MAX_VOLUME) / 100;
    Mix_VolumeMusic(sdlVol);
    if (bgm_) {
        if (bgmEnabled_ && bgmVolume_ > 0 && !Mix_PlayingMusic()) {
            Mix_PlayMusic(bgm_, -1);
        } else if (bgmEnabled_ && bgmVolume_ > 0 && Mix_PausedMusic()) {
            Mix_ResumeMusic();
        } else if (bgmVolume_ == 0 && Mix_PlayingMusic()) {
            Mix_PauseMusic();
        }
    }
}

void XmbAudio::PlayTick(bool enabled) {
    if (initialized_ && enabled && tickChunk_) {
        Mix_PlayChannel(-1, tickChunk_, 0);
    }
}

void XmbAudio::PlayConfirm(bool enabled) {
    if (initialized_ && enabled && confirmChunk_) {
        Mix_PlayChannel(-1, confirmChunk_, 0);
    }
}

void XmbAudio::PlayCancel(bool enabled) {
    if (initialized_ && enabled && cancelChunk_) {
        Mix_PlayChannel(-1, cancelChunk_, 0);
    }
}

} // namespace xmb
