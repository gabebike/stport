#pragma once

#include <SDL.h>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace smash {

class AudioEngine {
public:
    AudioEngine() = default;
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    bool init(const std::filesystem::path& wav_dir, std::string& err);
    void shutdown();

    void play_sfx(const std::string& key, float gain = 0.7f);
    size_t loaded_clip_count() const { return clips_.size(); }

private:
    struct Clip {
        std::vector<int16_t> samples; // 32000 Hz mono S16
    };

    struct ActiveVoice {
        const Clip* clip = nullptr;
        size_t pos = 0;
        float gain = 1.0f;
    };

    static void SDLCALL audio_callback(void* userdata, Uint8* stream, int len);
    bool load_wav_clip(const std::string& key, const std::filesystem::path& path);

    SDL_AudioDeviceID device_ = 0;
    std::unordered_map<std::string, Clip> clips_;
    std::vector<ActiveVoice> voices_;
    std::mutex mutex_;
};

} // namespace smash
