// Entry point of a shipping build (GAMIC_SHIPPING): the game is linked into this executable, so
// there is no dylib, hot reload, debug server or inspector. Assets and engine shaders are bundled
// next to the executable (see gamic_add_game in cmake/Gamic.cmake).
#include "app/app.h"
#include "core/args.h"

#include <SDL3/SDL_main.h> // iOS/Android: SDL provides the platform entry point and calls main

#include <cstdio>

extern "C" const GamicGameExports* gamic_get_game_exports(void);

int main(int argc, char** argv)
{
    gamic::Args args;
    std::string error;
    // Desktop builds still accept a few flags (--width/--height, --seed, --scene) for testing.
    if (!gamic::parse_args(argc, argv, args, &error))
    {
        // Launchers (Xcode, iOS) pass flags of their own: run with defaults instead of failing.
        std::fprintf(stderr, "warning: ignoring command line (%s)\n", error.c_str());
        args = gamic::Args{};
    }
    // Static: in the browser the App keeps running (requestAnimationFrame) after main returns.
    static gamic::App app;
    app.set_static_game(gamic_get_game_exports);
    return app.run(args);
}
