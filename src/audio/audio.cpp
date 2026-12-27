#include "audio/audio.hpp"

#include <algorithm>
#include <cstring>

namespace smash {

AudioEngine::~AudioEngine() {
    shutdown();
}

bool AudioEngine::load_wav_clip(const std::string& key, const std::filesystem::path& path) {
    if (!std::filesystem::exists(path)) {
        return false;
    }
    SDL_AudioSpec spec{};
    Uint8* buf = nullptr;
    Uint32 len = 0;
    if (!SDL_LoadWAV(path.string().c_str(), &spec, &buf, &len)) {
        return false;
    }

    SDL_AudioCVT cvt;
    if (SDL_BuildAudioCVT(&cvt, spec.format, spec.channels, spec.freq, AUDIO_S16LSB, 1, 32000) < 0) {
        SDL_FreeWAV(buf);
        return false;
    }

    std::vector<uint8_t> conv(static_cast<size_t>(len) * static_cast<size_t>(std::max(1, cvt.len_mult)));
    std::memcpy(conv.data(), buf, len);
    SDL_FreeWAV(buf);

    cvt.buf = conv.data();
    cvt.len = static_cast<int>(len);
    if (cvt.needed && SDL_ConvertAudio(&cvt) < 0) {
        return false;
    }

    const size_t sample_count = static_cast<size_t>(cvt.len_cvt) / sizeof(int16_t);
    Clip clip;
    clip.samples.resize(sample_count);
    std::memcpy(clip.samples.data(), cvt.buf, sample_count * sizeof(int16_t));
    clips_.emplace(key, std::move(clip));
    return true;
}

bool AudioEngine::init(const std::filesystem::path& wav_dir, std::string& err) {
    // Load key match & menu SFX directly from extracted BRR->WAV files
    load_wav_clip("hit", wav_dir / "01_match_base_sfx_slot00_0x2000.wav");
    load_wav_clip("bounce", wav_dir / "01_match_base_sfx_slot01_0x26B7.wav");
    load_wav_clip("net", wav_dir / "01_match_base_sfx_slot02_0x2B1C.wav");
    load_wav_clip("out", wav_dir / "01_match_base_sfx_slot06_0x3827.wav");
    load_wav_clip("fault", wav_dir / "01_match_base_sfx_slot08_0x439D.wav");
    load_wav_clip("cursor", wav_dir / "02_menu_base_sfx_slot00_0x2000.wav");
    load_wav_clip("confirm", wav_dir / "02_menu_base_sfx_slot01_0x357B.wav");
    load_wav_clip("win", wav_dir / "02_menu_base_sfx_slot13_0x6D10.wav");

    SDL_AudioSpec desired{};
    desired.freq = 32000;
    desired.format = AUDIO_S16LSB;
    desired.channels = 2;
    desired.samples = 512;
    desired.callback = &AudioEngine::audio_callback;
    desired.userdata = this;

    device_ = SDL_OpenAudioDevice(nullptr, 0, &desired, nullptr, 0);
    if (device_ == 0) {
        err = std::string("SDL_OpenAudioDevice failed: ") + SDL_GetError();
        return false;
    }
    SDL_PauseAudioDevice(device_, 0);
    return true;
}

void AudioEngine::shutdown() {
    if (device_ != 0) {
        SDL_CloseAudioDevice(device_);
        device_ = 0;
    }
    clips_.clear();
    voices_.clear();
}

void AudioEngine::play_sfx(const std::string& key, float gain) {
    if (device_ == 0) {
        return;
    }
    auto it = clips_.find(key);
    if (it == clips_.end() || it->second.samples.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (voices_.size() < 16) {
        voices_.push_back(ActiveVoice{&it->second, 0, gain});
    }
}

void SDLCALL AudioEngine::audio_callback(void* userdata, Uint8* stream, int len) {
    auto* self = static_cast<AudioEngine*>(userdata);
    const int frames = len / static_cast<int>(sizeof(int16_t) * 2);
    auto* out = reinterpret_cast<int16_t*>(stream);
    std::fill(out, out + frames * 2, int16_t{0});

    std::lock_guard<std::mutex> lock(self->mutex_);
    for (auto it = self->voices_.begin(); it != self->voices_.end();) {
        const auto& samples = it->clip->samples;
        for (int f = 0; f < frames && it->pos < samples.size(); ++f, ++it->pos) {
            const float v = static_cast<float>(samples[it->pos]) * it->gain;
            const int32_t mixed_l = static_cast<int32_t>(out[f * 2]) + static_cast<int32_t>(v);
            const int32_t mixed_r = static_cast<int32_t>(out[f * 2 + 1]) + static_cast<int32_t>(v);
            out[f * 2] = static_cast<int16_t>(std::clamp(mixed_l, -32768, 32767));
            out[f * 2 + 1] = static_cast<int16_t>(std::clamp(mixed_r, -32768, 32767));
        }
        if (it->pos >= samples.size()) {
            it = self->voices_.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace smash
