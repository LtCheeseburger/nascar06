#include "mac/frontend.h"
#include "mac/metal_renderer.h"
#include "mac/gamepad.h"
#include "app/app.h"
#include "audio/audio.h"
#include "core/input.h"
#include "core/log.h"
#include "kernel/kernel.h"
#include "reference_renderer.h"
#include "image_symbols.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>
#include <string_view>

int CheckIoApc();
int CheckSuspendedWaiter();
int CheckScissors();
int CheckGameInput(const char* path);
int CheckViewport(const char* path);

namespace {
std::mutex frame_lock, pad_lock;
std::vector<uint8_t> frame;
uint32_t frame_width = 0, frame_height = 0;
uint64_t frame_number = 0;
input::Pad current_pad;
std::atomic<uint32_t> rumble{0};

void UpdatePad() {
    input::Pad pad;
    pad.connected = true;
    const bool* keys = SDL_GetKeyboardState(nullptr);
    if (keys[SDL_SCANCODE_UP] || keys[SDL_SCANCODE_T]) pad.buttons |= 1;
    if (keys[SDL_SCANCODE_DOWN] || keys[SDL_SCANCODE_G]) pad.buttons |= 2;
    if (keys[SDL_SCANCODE_LEFT] || keys[SDL_SCANCODE_F]) pad.buttons |= 4;
    if (keys[SDL_SCANCODE_RIGHT] || keys[SDL_SCANCODE_H]) pad.buttons |= 8;
    if (keys[SDL_SCANCODE_RETURN]) pad.buttons |= 16;
    if (keys[SDL_SCANCODE_BACKSPACE]) pad.buttons |= 32;
    if (keys[SDL_SCANCODE_1]) pad.buttons |= 64;
    if (keys[SDL_SCANCODE_2]) pad.buttons |= 128;
    pad.analog[0] = keys[SDL_SCANCODE_Z] ? 255 : 0;
    pad.analog[1] = keys[SDL_SCANCODE_X] ? 255 : 0;
    pad.analog[2] = keys[SDL_SCANCODE_C] ? 255 : 0;
    pad.analog[3] = keys[SDL_SCANCODE_V] ? 255 : 0;
    pad.analog[4] = keys[SDL_SCANCODE_B] ? 255 : 0;
    pad.analog[5] = keys[SDL_SCANCODE_N] ? 255 : 0;
    pad.analog[6] = keys[SDL_SCANCODE_Q] ? 255 : 0;
    pad.analog[7] = keys[SDL_SCANCODE_E] ? 255 : 0;
    pad.lx = keys[SDL_SCANCODE_A] ? -32767 : keys[SDL_SCANCODE_D] ? 32767 : 0;
    pad.ly = keys[SDL_SCANCODE_W] ? 32767 : keys[SDL_SCANCODE_S] ? -32767 : 0;
    pad.rx = keys[SDL_SCANCODE_J] ? -32767 : keys[SDL_SCANCODE_L] ? 32767 : 0;
    pad.ry = keys[SDL_SCANCODE_I] ? 32767 : keys[SDL_SCANCODE_K] ? -32767 : 0;
    const uint16_t keyboard_directions = pad.buttons & 15;
    const int16_t keyboard_y = pad.ly;
    mac::ReadGamepad(pad, rumble.load());
    std::lock_guard lock(pad_lock);
    auto direction = [](int16_t axis) { return (axis > 0) - (axis < 0); };
    if (((pad.buttons ^ current_pad.buttons) & 15) || direction(pad.ly) != direction(current_pad.ly))
        LOGI("mac input direction: buttons %04X LY %d, keyboard directions %X Y %d",
             pad.buttons, pad.ly, keyboard_directions, keyboard_y);
    if (std::getenv("NASCAR_INPUT_TRACE") &&
        (pad.buttons != current_pad.buttons || pad.analog[0] != current_pad.analog[0] ||
         pad.analog[7] != current_pad.analog[7] || pad.lx != current_pad.lx || pad.ly != current_pad.ly || pad.rx != current_pad.rx || pad.ry != current_pad.ry))
        LOGR("mac input: buttons %04X A %u RT %u LX %d LY %d RX %d RY %d", pad.buttons, pad.analog[0], pad.analog[7], pad.lx, pad.ly, pad.rx, pad.ry);
    current_pad = pad;
}
}

namespace mac {
void SetDiagnosticPad(input::Pad pad) { std::lock_guard lock(pad_lock); current_pad = pad; }
void Present(const gpu::Surface& surface) {
    // The guest's Present normally waits for the console's 60 Hz display.
    // SDL presents on another thread, so pace the guest here as well.
    using Clock = std::chrono::steady_clock;
    static thread_local auto next = Clock::now();
    std::this_thread::sleep_until(next);
    next = std::max(next + std::chrono::nanoseconds(16666667), Clock::now());
    if (std::getenv("NASCAR_METAL_PERF")) {
        static thread_local Clock::time_point previous{};
        static thread_local std::vector<double> intervals;
        auto now=Clock::now();
        if(previous!=Clock::time_point{})intervals.push_back(std::chrono::duration<double,std::milli>(now-previous).count());
        previous=now;
        if(intervals.size()==120) {
            auto sorted=intervals;std::sort(sorted.begin(),sorted.end());
            LOGI("frame intervals: median %.3f ms p95 %.3f ms max %.3f ms (120 frames)",sorted[59],sorted[113],sorted.back());
            intervals.clear();
        }
    }
    std::vector<uint8_t> pixels;
    uint32_t width = 0, height = 0;
    if (!reference::ReadRgba(surface, pixels, width, height)) return;
    macgpu::FilterPresentation(pixels,width,height);
    std::lock_guard lock(frame_lock);
    frame.swap(pixels);
    frame_width = width;
    frame_height = height;
    ++frame_number;
}
}

namespace input {
void Init() {}
Pad Poll(int port) {
    Pad pad;
    if (port == 0) { std::lock_guard lock(pad_lock); pad = current_pad; }
    if (app::kGame.pad) app::kGame.pad(port, pad);
    return pad;
}
uint16_t HeldOnAnyController() {
    const Pad p = Poll(0);
    uint16_t buttons = 0;
    for (int i = 0; i < 4; ++i) if (p.analog[i]) buttons |= 0x1000u << i;
    return buttons;
}
void Rumble(int port, uint16_t left, uint16_t right) {
    if (app::kGame.rumble) app::kGame.rumble(port, left, right);
    if (port == 0) rumble.store(uint32_t(left) | uint32_t(right) << 16);
}
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string_view(argv[1]) == "--test-io-apc") return CheckIoApc();
    if (argc > 1 && std::string_view(argv[1]) == "--test-suspended-waiter") return CheckSuspendedWaiter();
    if (argc > 1 && std::string_view(argv[1]) == "--test-scissors") return CheckScissors();
    if (argc > 2 && std::string_view(argv[1]) == "--test-game-input") return CheckGameInput(argv[2]);
    if (argc > 2 && std::string_view(argv[1]) == "--test-viewport") return CheckViewport(argv[2]);
    // Prefer the native GPU path for normal launches. Test flags above keep
    // their explicitly selected renderer; either stage can be disabled for diagnosis.
    setenv("NASCAR_METAL", "1", 0);
    setenv("NASCAR_METAL_VERTEX", "1", 0);
    // Establish the Cocoa application before opening project files. Finder
    // launches otherwise can stall in a file-access prompt before any UI exists.
    SDL_SetAppMetadata("NASCAR 06", "0.1", "org.nascar06.recomp");
    mac::ConfigureGamepads();
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "SDL init failed: %s\n", SDL_GetError());
        return 1;
    }
    auto game_path = std::filesystem::absolute(argc > 1 ? argv[1] : "game");
    if (argc == 1 && !std::filesystem::exists(game_path / IMAGE_XBE)) {
        auto parent = std::filesystem::absolute(argv[0]).parent_path();
        for (int i = 0; i < 7; ++i, parent = parent.parent_path()) {
            if (std::filesystem::exists(parent / "game" / IMAGE_XBE)) {
                game_path = parent / "game";
                break;
            }
        }
    }
    struct LaunchSelection { std::string path; std::atomic<int> state{0}; } selection;
    auto* window = SDL_CreateWindow("NASCAR 06 — starting", 960, 720, SDL_WINDOW_RESIZABLE);
    auto* renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
    if (!renderer) { std::fprintf(stderr, "%s\n", SDL_GetError()); return 1; }
    SDL_SetRenderVSync(renderer, 1);
    if (argc == 1) {
        // Finder starts applications without a useful writable working folder.
        // Keep normal application data in its own standard preferences folder.
        char* pref = SDL_GetPrefPath("Nascar06", "TotalTeamControl");
        if (!pref) { std::fprintf(stderr, "%s\n", SDL_GetError()); return 1; }
        std::filesystem::current_path(pref);
        SDL_free(pref);
    }
    logx::Init("logs", "nascar06-mac");
    mac::RefreshGamepad();
    UpdatePad();
    app::Load();
    if (app::kGame.init) app::kGame.init();
    if (argc == 1) {
        // A native folder picker gives macOS an explicit user-selected game
        // location, including when the files live in the protected Documents folder.
        SDL_SetWindowTitle(window, "NASCAR 06 — select the game folder");
        SDL_ShowOpenFolderDialog([](void* userdata, const char* const* paths, int) {
            auto& result = *static_cast<LaunchSelection*>(userdata);
            if (paths && paths[0]) { result.path = paths[0]; result.state = 1; }
            else result.state = -1;
        }, &selection, window, game_path.string().c_str(), false);
    } else {
        selection.path = game_path.string();
        selection.state = 1;
    }
    bool boot_started = false;
    std::atomic<int> boot_state{0};
    SDL_Texture* texture = nullptr;
    uint32_t width = 0, height = 0;
    uint64_t seen_frame = 0;
    bool running = true;
    while (running) {
        if (selection.state == -1) running = false;
        if (!boot_started && selection.state == 1) {
            boot_started = true;
            SDL_SetWindowTitle(window, "NASCAR 06 — starting");
            std::thread([game = selection.path, &boot_state] {
                std::ifstream f(game + "/" + IMAGE_XBE, std::ios::binary);
                std::vector<uint8_t> xbe((std::istreambuf_iterator<char>(f)), {});
                boot_state = kernel::Boot(std::move(xbe), IMAGE_XBE, game,
                    (std::filesystem::current_path() / "hdd").string()) ? 1 : -1;
            }).detach();
        }
        if (boot_state == -1) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "NASCAR 06",
                "The game could not start. Select the folder containing DEFAULT.XBE and DATA. See the log for details.", window);
            running = false;
        }
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) running = false;
            if (event.type == SDL_EVENT_KEY_DOWN && event.key.scancode == SDL_SCANCODE_ESCAPE) running = false;
            if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) SDL_ResetKeyboard();
            mac::HandleGamepadEvent(event);
        }
        UpdatePad();
        {
            std::lock_guard lock(frame_lock);
            if (frame_number != seen_frame) {
                if (!texture || width != frame_width || height != frame_height) {
                    SDL_DestroyTexture(texture);
                    width = frame_width; height = frame_height;
                    texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, width, height);
                    SDL_SetRenderLogicalPresentation(renderer, width, height, SDL_LOGICAL_PRESENTATION_LETTERBOX);
                }
                if (texture) SDL_UpdateTexture(texture, nullptr, frame.data(), width * 4);
                if (seen_frame == 0) SDL_SetWindowTitle(window, "NASCAR 06: Total Team Control");
                seen_frame = frame_number;
            }
        }
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        if (texture) SDL_RenderTexture(renderer, texture, nullptr, nullptr);
        SDL_RenderPresent(renderer);
        SDL_Delay(1);
    }
    // Guest and mixer threads are process lifetime; stop them together.
    logx::Flush();
    std::_Exit(0);
}
