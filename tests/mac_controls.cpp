#include "mac/gamepad.h"
#include "mac/audio_output.h"
#include <cstdio>
#include <cstdlib>

#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "line %d: %s (%s)\n", __LINE__, #condition, SDL_GetError()); std::exit(1); } } while (0)

SDL_JoystickID Attach(const char* name, Uint16 vendor, Uint16 product) {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.name = name;
    desc.vendor_id = vendor;
    desc.product_id = product;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.axis_mask = (1u << desc.naxes) - 1;
    desc.button_mask = (1u << desc.nbuttons) - 1;
    auto id = SDL_AttachVirtualJoystick(&desc);
    CHECK(id);
    return id;
}

void Events() {
    SDL_UpdateGamepads();
    SDL_Event event;
    while (SDL_PollEvent(&event)) mac::HandleGamepadEvent(event);
}

int main() {
    mac::AudioBufferPolicy policy;
    CHECK(!policy.Observe(0)); // startup isn't an underrun
    policy.primed = true;
    CHECK(!policy.Observe(1920));
    CHECK(policy.Observe(0) && policy.depth == 8);
    for (int i = 0; i < 10; ++i) policy.Observe(0);
    CHECK(policy.depth == 12); // repeated stalls cannot grow latency unboundedly

    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    mac::ConfigureGamepads();
    CHECK(SDL_Init(SDL_INIT_GAMEPAD));
    auto ps5 = Attach("Test DualSense", 0x054c, 0x0ce6);
    auto xbox = Attach("Test Xbox", 0x045e, 0x0b13);
    auto* joystick = SDL_OpenJoystick(ps5);
    CHECK(joystick);
    Events();
    input::Pad pad;
    mac::ReadGamepad(pad, 0);
    CHECK(pad.connected);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 3000);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTY, -32768);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_START, true);
    Events();
    pad = {};
    pad.lx = -32767; // keyboard steering survives an idle/drifting controller
    mac::ReadGamepad(pad, 0);
    CHECK(pad.lx == -32767 && pad.ly == 32767);
    CHECK(pad.analog[0] == 255 && pad.analog[4] == 255 && pad.analog[7] == 255);
    CHECK(pad.buttons & 16);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, -32768);
    Events();
    pad = {};
    mac::ReadGamepad(pad, 0);
    CHECK(pad.lx == -32767);
    // Reproduce Down being defeated by an upward stick (or stale keyboard Up).
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
    Events();
    pad = {};
    pad.buttons = 1;
    mac::ReadGamepad(pad, 0);
    CHECK((pad.buttons & 3) == 2 && pad.ly == 0);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_DPAD_DOWN, false);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_DPAD_UP, true);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTY, 32767);
    Events();
    pad = {};
    mac::ReadGamepad(pad, 0);
    CHECK((pad.buttons & 3) == 1 && pad.ly == 0);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_DPAD_UP, false);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTY, 0);
    Events();
    pad = {};
    mac::ReadGamepad(pad, 0);
    CHECK((pad.buttons & 3) == 0 && pad.ly == 0);
    CHECK(SDL_DetachVirtualJoystick(ps5));
    Events();
    SDL_CloseJoystick(joystick);
    // The already-connected second controller must take over without replugging.
    joystick = SDL_OpenJoystick(xbox);
    CHECK(joystick);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_EAST, true);
    Events();
    pad = {};
    mac::ReadGamepad(pad, 0);
    CHECK(pad.connected && pad.analog[1] == 255 && !pad.analog[0] && !pad.analog[7]);
    CHECK(SDL_DetachVirtualJoystick(xbox));
    Events();
    SDL_CloseJoystick(joystick);
    pad = {};
    mac::ReadGamepad(pad, 0);
    CHECK(!pad.connected);
    ps5 = Attach("Reconnected DualSense", 0x054c, 0x0ce6);
    Events();
    joystick = SDL_OpenJoystick(ps5);
    CHECK(joystick);
    // A held/stuck Up at connection must not scroll before centering.
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTY, -32768);
    Events();
    pad = {};
    mac::ReadGamepad(pad, 0);
    CHECK(pad.connected && pad.ly == 0);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
    Events();
    pad = {};
    mac::ReadGamepad(pad, 0);
    CHECK((pad.buttons & 3) == 2 && pad.ly == 0);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_DPAD_DOWN, false);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTY, 0);
    Events();
    pad = {};
    mac::ReadGamepad(pad, 0);
    CHECK(pad.ly == 0);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTY, 32767);
    Events();
    pad = {};
    mac::ReadGamepad(pad, 0);
    CHECK(pad.ly == -32767);
    SDL_CloseJoystick(joystick);
    SDL_DetachVirtualJoystick(ps5);
    Events();
    SDL_Quit();
    std::puts("Audio queue recovery and virtual PS5/Xbox mapping/reconnect checks passed");
}
