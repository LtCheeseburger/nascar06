#include "app/app.h"

const app::GameInfo app::kGame = {
    .title = L"NASCAR 06: Total Team Control",
    .short_title = L"NASCAR 06",
    .name = L"Nascar06",
    .log = "nascar06",
    .settings = "settings.toml",
    .splash = L"splash",
    .missing = L"Place DEFAULT.XBE and DATA in the game folder.",
    .images = {{"DEFAULT.XBE", "nascar06_headless"}},
    .options = {},
};
