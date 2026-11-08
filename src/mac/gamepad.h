#pragma once
#include "core/input.h"
#include <SDL3/SDL.h>

namespace mac {
void ConfigureGamepads();
void RefreshGamepad();
void HandleGamepadEvent(const SDL_Event& event);
void ReadGamepad(input::Pad& pad, uint32_t motors);
}
