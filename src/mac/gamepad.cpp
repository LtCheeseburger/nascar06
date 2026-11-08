#include "mac/gamepad.h"
#include "core/log.h"
#include <algorithm>
#include <cmath>

namespace mac {
namespace {
SDL_Gamepad* controller = nullptr;
constexpr int kStickDeadzone = 7849;
// A reconnecting controller can initially report an extreme stick position.
// Each axis must report its center before it can drive the guest.
bool stick_ready[4] = {};

int16_t Stick(int value, bool invert = false) {
    // Remove drift, then preserve the full usable range outside the dead zone.
    constexpr int deadzone = kStickDeadzone;
    int magnitude = std::abs(value);
    if (magnitude <= deadzone) return 0;
    int scaled = std::min(32767, (magnitude - deadzone) * 32767 / (32767 - deadzone));
    return int16_t((value < 0 ? -scaled : scaled) * (invert ? -1 : 1));
}
}

void ConfigureGamepads() {
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_XBOX, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ENHANCED_REPORTS, "1");
}

void RefreshGamepad() {
    if (controller && SDL_GamepadConnected(controller)) return;
    if (controller) {
        SDL_CloseGamepad(controller);
        controller = nullptr;
    }
    for (bool& ready : stick_ready) ready = false;
    int count = 0;
    auto* ids = SDL_GetGamepads(&count);
    for (int i = 0; i < count && !controller; ++i) {
        controller = SDL_OpenGamepad(ids[i]);
        if (!controller) LOGE("mac input: cannot open controller: %s", SDL_GetError());
    }
    SDL_free(ids);
    if (controller) LOGI("mac input: player 1: %s (%s)", SDL_GetGamepadName(controller),
                        SDL_GetGamepadConnectionState(controller) == SDL_JOYSTICK_CONNECTION_WIRELESS ? "wireless" : "wired/unknown");
}

void HandleGamepadEvent(const SDL_Event& event) {
    if (event.type == SDL_EVENT_GAMEPAD_REMOVED && controller && SDL_GetGamepadID(controller) == event.gdevice.which) {
        SDL_CloseGamepad(controller);
        controller = nullptr;
        for (bool& ready : stick_ready) ready = false;
        LOGI("mac input: player 1 disconnected");
    }
    if (event.type == SDL_EVENT_GAMEPAD_ADDED || event.type == SDL_EVENT_GAMEPAD_REMOVED) RefreshGamepad();
}

void MergeGamepad(input::Pad& pad, SDL_Gamepad* gamepad) {
    if (!gamepad || !SDL_GamepadConnected(gamepad)) return;
    pad.connected = true;
    constexpr SDL_GamepadButton buttons[] = {SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN,
        SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_START,
        SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK};
    uint16_t physical_buttons = 0;
    for (int i = 0; i < 8; ++i)
        if (SDL_GetGamepadButton(gamepad, buttons[i])) physical_buttons |= 1u << i;
    // A deliberate controller D-pad press replaces keyboard directions on that
    // axis, including a key whose release was missed on a focus change.
    if (physical_buttons & 3) pad.buttons &= ~uint16_t(3);
    if (physical_buttons & 12) pad.buttons &= ~uint16_t(12);
    pad.buttons |= physical_buttons;
    constexpr SDL_GamepadButton analog[] = {SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST,
        SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
        SDL_GAMEPAD_BUTTON_LEFT_SHOULDER};
    for (int i = 0; i < 6; ++i) if (SDL_GetGamepadButton(gamepad, analog[i])) pad.analog[i] = 255;
    // DualSense touchpad is also a convenient Back button.
    if (SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_TOUCHPAD)) pad.buttons |= 32;
    for (int i = 0; i < 2; ++i) pad.analog[6 + i] = std::max<int>(pad.analog[6 + i],
        std::clamp<int>(SDL_GetGamepadAxis(gamepad, SDL_GamepadAxis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER + i)), 0, 32767) * 255 / 32767);
    int16_t* axes[] = {&pad.lx, &pad.ly, &pad.rx, &pad.ry};
    for (int i = 0; i < 4; ++i) {
        int raw = SDL_GetGamepadAxis(gamepad, SDL_GamepadAxis(SDL_GAMEPAD_AXIS_LEFTX + i));
        if (std::abs(raw) <= kStickDeadzone) stick_ready[i] = true;
        int16_t value = stick_ready[i] ? Stick(raw, (i & 1) != 0) : 0;
        if (value) *axes[i] = value;
    }
}

void ReadGamepad(input::Pad& pad, uint32_t motors) {
    MergeGamepad(pad, controller);
    // Menus may prefer analog Up over digital Down if both are present.
    // Digital directions take priority on their axis, for keyboard and gamepad.
    if (pad.buttons & 3) pad.ly = 0;
    if (pad.buttons & 12) pad.lx = 0;
    if (controller) SDL_RumbleGamepad(controller, uint16_t(motors), uint16_t(motors >> 16), 100);
}
}
