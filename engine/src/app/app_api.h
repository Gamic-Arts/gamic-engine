// Internal to app_api.cpp and app_api_platform.cpp, which fill the GamicEngineAPI table together.
#pragma once

#include <gamic/game_api.h>

namespace gamic {
class App;

// Fills the platform entries of the API table (app_api_platform.cpp); their calls go to app.
void fill_platform_api(GamicEngineAPI& api, App* app);

} // namespace gamic
