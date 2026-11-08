#include "audio/audio.h"
#include "mac/audio_output.h"
#include "core/log.h"
#include <SDL3/SDL.h>
#include <chrono>
#include <thread>
#include <vector>

namespace audio {
void StartOutput(std::function<void(float*, uint32_t)> render) {
    SDL_AudioSpec spec{SDL_AUDIO_F32, 2, int(kRate)};
    auto* stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (!stream) {
        LOGE("mac audio: cannot open output: %s", SDL_GetError());
        return;
    }
    std::thread([render = std::move(render), stream] {
        // Mixing must keep up even while the render thread compiles a shader.
        if (!SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_HIGH))
            LOGI("mac audio: normal thread priority: %s", SDL_GetError());
        constexpr uint32_t frames = kRate / 100;
        constexpr int bytes = frames * 2 * sizeof(float);
        std::vector<float> samples(frames * 2);
        mac::AudioBufferPolicy policy;
        bool resumed = false;
        uint32_t underruns = 0;
        for (;;) {
            int queued = SDL_GetAudioStreamQueued(stream);
            if (queued < 0) {
                LOGE("mac audio: queue query failed: %s", SDL_GetError());
                break;
            }
            bool starved = false;
            auto observe = [&](int current) {
                if (!starved && policy.Observe(current)) {
                    starved = true;
                    ++underruns;
                    if (underruns <= 4 || underruns % 100 == 0)
                        LOGI("mac audio: underrun %u, buffering %d ms", underruns, policy.depth * 10);
                }
            };
            observe(queued);
            // Refill the deficit in one pass. Recheck after mixing as a guest
            // audio lock can stall the mixer while the device drains the queue.
            for (int filled = 0; queued < policy.depth * bytes && filled < 12; ++filled) {
                render(samples.data(), frames);
                queued = SDL_GetAudioStreamQueued(stream);
                if (queued < 0) {
                    LOGE("mac audio: queue query failed: %s", SDL_GetError());
                    SDL_DestroyAudioStream(stream);
                    return;
                }
                observe(queued);
                if (!SDL_PutAudioStreamData(stream, samples.data(), bytes)) {
                    LOGE("mac audio: queue write failed: %s", SDL_GetError());
                    SDL_DestroyAudioStream(stream);
                    return;
                }
                queued += bytes;
            }
            if (!resumed) {
                // Starting an empty device creates a dropout before the first mix.
                if (!SDL_ResumeAudioStreamDevice(stream)) {
                    LOGE("mac audio: cannot resume output: %s", SDL_GetError());
                    break;
                }
                resumed = policy.primed = true;
                LOGI("mac audio: stereo %u Hz, prefilled %d ms", kRate, policy.depth * 10);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        SDL_DestroyAudioStream(stream);
    }).detach();
}
}
