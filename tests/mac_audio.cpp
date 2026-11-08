#include "audio/audio.h"
#include "core/log.h"
#include <SDL3/SDL.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

// Exercise the real output worker with SDL's dummy device: an intentional mixer
// stall must recover and continue feeding samples, rather than ending playback.
std::atomic<unsigned> blocks{0};
std::atomic<bool> invalid{false};
int main() {
    using namespace std::chrono_literals;
    if (!SDL_Init(SDL_INIT_AUDIO)) return 1;
    logx::Init("test-logs", "mac-audio");
    audio::StartOutput([](float* out, uint32_t frames) {
        unsigned block = ++blocks;
        if (frames != audio::kRate / 100) invalid = true;
        if (block == 12) std::this_thread::sleep_for(100ms);
        for (uint32_t i = 0; i < frames; ++i)
            out[2 * i] = out[2 * i + 1] = 0.1f * std::sin(float(i) * 0.05f);
    });
    auto deadline = std::chrono::steady_clock::now() + 2s;
    while (blocks < 40 && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(5ms);
    logx::Flush();
    std::ifstream log(logx::Path());
    std::string text((std::istreambuf_iterator<char>(log)), {});
    bool passed = blocks >= 40 && !invalid &&
        text.find("prefilled 60 ms") != std::string::npos &&
        text.find("underrun 1, buffering 80 ms") != std::string::npos;
    std::printf("Audio output after injected 100 ms stall: %u blocks, %s\n", blocks.load(), passed ? "passed" : "FAILED");
    logx::Flush();
    // Output is process-lifetime, as in the frontend. Do not destroy SDL while
    // its detached output worker is still running.
    return passed ? 0 : 1;
}
