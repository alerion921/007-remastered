#include "app/app.h"

// PAL Xbox disc, title 4541005D. This image uses only the common Xbox runtime.
const app::GameInfo app::kGame = {
    .title = L"GoldenEye: Rogue Agent",
    .short_title = L"Rogue Agent",
    .name = L"RogueAgent",
    .log = "rogueagent",
    .settings = "settings.toml",
    .splash = L"splash",
    .missing = L"Choose your GoldenEye: Rogue Agent Xbox disc in the launcher.",
    .images = {{"default.xbe", "RogueAgent"}},
    .sharpen_2d = true,
    .languages = {1, 6},
    .pal_console = true,
    .mouse_look = true,
    .style_from_settings = true,
};
