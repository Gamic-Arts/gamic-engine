// App setup and teardown: SDL and the window, the renderer (or the null renderer headless), the subsystems,
// input bindings, the game module, and the debug tools.
#include "app/app.h"

#include "core/log.h"

#include <gamic/game.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <filesystem>

#ifndef GAMIC_DEFAULT_ASSET_DIR
#define GAMIC_DEFAULT_ASSET_DIR "assets"
#endif
#ifndef GAMIC_DEFAULT_GAME
#define GAMIC_DEFAULT_GAME "testbed"
#endif
#ifndef GAMIC_SHADER_DIR
#define GAMIC_SHADER_DIR "engine/shaders"
#endif

namespace gamic {
namespace fs = std::filesystem;

namespace {

constexpr int kDefaultDebugPort = 7777;

const GamicTypeDesc* const kBuiltinTypes[] = {
    &type_desc<GamicTransform>(),       &type_desc<GamicSprite>(),
    &type_desc<GamicSpriteAnimator>(),  &type_desc<GamicMeshRenderer>(),
    &type_desc<GamicCamera>(),          &type_desc<GamicDirectionalLight>(),
    &type_desc<GamicRigidBody>(),       &type_desc<GamicCharacterController>(),
    &type_desc<GamicAnimator>(),        &type_desc<GamicAttachment>(),
    &type_desc<GamicLimbIK>(),          &type_desc<GamicPostProcess>(),
    &type_desc<GamicParticleEmitter>(), &type_desc<GamicTrail>(),
};

#ifdef GAMIC_SHIPPING
// Shipping builds bundle assets/ and the engine's shaders (as gamic_shaders/) next to the executable
// (app bundle resources on Apple platforms, the preloaded file system on the web, unpacked files on Android).
std::string bundled(const char* name)
{
#ifdef __ANDROID__
    // Android: GamicActivity unpacks the APK's bundle/ into internal storage (the engine reads plain files)
    const char* base = SDL_GetAndroidInternalStoragePath();
    return (fs::path(base ? base : "") / "bundle" / name).string();
#else
    const char* base = SDL_GetBasePath();
    return (fs::path(base ? base : "") / name).string();
#endif
}
#endif

// The simulated platform services for a headless run, from the scenario's "services".
ServicesSim services_sim(const nlohmann::json& services)
{
    ServicesSim sim;
    if (!services.is_object())
    {
        return sim;
    }
    sim.ads = services.value("ads", true);
    sim.tracking_prompt = services.value("tracking_prompt", false);
    sim.fill = services.value("fill", true);
    sim.reward = services.value("reward", true);
    sim.signed_in = services.value("signed_in", true);
    sim.notify = services.value("notify", std::string("granted"));
    auto read_files = [&](const char* key, std::map<std::string, std::string>& into)
    {
        if (!services.contains(key) || !services[key].is_object())
        {
            return;
        }
        for (const auto& [name, value] : services[key].items())
        {
            into[name] = value.is_string() ? value.get<std::string>() : value.dump();
        }
    };
    read_files("cloud", sim.cloud);
    read_files("app_files", sim.app_files);
    return sim;
}

} // namespace

// ---- Setup ------------------------------------------------------------------------------------
std::string App::resolve_game_path() const
{
    std::string game = args_.game;
    if (game.empty())
    {
        game = scenario_.game.empty() ? GAMIC_DEFAULT_GAME : scenario_.game;
    }
    if (game.find('/') != std::string::npos || (game.size() > 6 && game.substr(game.size() - 6) == ".dylib"))
    {
        return game;
    }
    const char* base = SDL_GetBasePath();
    return (fs::path(base ? base : "") / ("libgame_" + game + ".dylib")).string();
}

bool App::setup(std::string* error)
{
#ifdef GAMIC_SHIPPING
    assets_dir_ = args_.assets_dir.empty() ? bundled("assets") : args_.assets_dir;
    args_.hot_reload = false;
    args_.port = 0;
#else
    assets_dir_ = args_.assets_dir.empty() ? GAMIC_DEFAULT_ASSET_DIR : args_.assets_dir;
#endif
    physics_debug_ = args_.physics_debug;
    GAMIC_INFO("engine", "assets: %s", assets_dir_.c_str());
    if (!load_display_config(error))
    {
        return false;
    }
    // The GPU API needs the video subsystem even when no window is created (headless).
    if (!SDL_Init((args_.no_gpu ? 0 : SDL_INIT_VIDEO) | (args_.headless ? 0 : SDL_INIT_GAMEPAD)))
    {
        *error = std::string("SDL_Init failed: ") + SDL_GetError();
        return false;
    }
    sdl_initialized_ = true;
    if (!args_.headless && !create_window(error))
    {
        return false;
    }
    if (!init_renderer(error))
    {
        return false;
    }
    init_subsystems();
    for (const GamicTypeDesc* desc : kBuiltinTypes)
    {
        if (!world_.register_type(type_from_desc(*desc, true), nullptr, error))
        {
            return false;
        }
    }
    return load_input(error) && load_game(error) && start_debug(error);
}

bool App::create_window(std::string* error)
{
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#if defined(__APPLE__)
    flags |= SDL_WINDOW_METAL;
#endif
#if defined(SDL_PLATFORM_IOS) || defined(SDL_PLATFORM_ANDROID)
    flags |= SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS;
#endif
    int width = args_.width;
    int height = args_.height;
    if (fit_ == Fit::Integer || fit_ == Fit::PixelFill)
    {
        // pixel art: open at the largest whole-number zoom that fits ~80% of the display
        if (const SDL_DisplayMode* mode = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
            mode && mode->w > 0)
        {
            const int zoom =
                std::max(1, std::min(mode->w * 4 / 5 / args_.width, mode->h * 4 / 5 / args_.height));
            width = args_.width * zoom;
            height = args_.height * zoom;
        }
    }
    window_ = SDL_CreateWindow("gamic", width, height, flags);
    if (!window_)
    {
        *error = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
        return false;
    }
    return true;
}

bool App::init_renderer(std::string* error)
{
    RendererDesc desc;
    desc.width = args_.width;
    desc.height = args_.height;
    desc.use_gpu = !args_.no_gpu;
    desc.debug_gpu = args_.gpu_debug;
    desc.window = window_;
#ifdef GAMIC_SHIPPING
    desc.shader_dir = bundled("gamic_shaders");
#else
    desc.shader_dir = GAMIC_SHADER_DIR;
#endif
    std::string render_error;
    if (renderer_.init(desc, &render_error))
    {
        return true;
    }
    // Only a missing GPU may degrade to the null renderer; shader/pipeline errors are real bugs.
    if (!args_.headless || renderer_.has_gpu())
    {
        *error = render_error;
        return false;
    }
    GAMIC_WARN("render", "%s — falling back to null renderer (no screenshots)", render_error.c_str());
    renderer_.shutdown();
    desc.use_gpu = false;
    renderer_.init(desc, nullptr);
    return true;
}

// Assets, the world's serializer, physics, audio, fonts and the UI.
void App::init_subsystems()
{
    assets_ = std::make_unique<Assets>(renderer_, assets_dir_);
    serializer_ = std::make_unique<Serializer>(world_, *assets_, assets_dir_);
    physics_ = std::make_unique<PhysicsWorld>();
    audio_.init(!args_.headless && args_.audio);
    music_.attach(&audio_);
    fonts_.attach(&renderer_, assets_->reserve_texture("internal:font-atlas"));
    fonts_.set_crisp(pixel_text_);
    for (const std::string& font : fallback_fonts_)
    {
        fonts_.add_fallback((fs::path(assets_dir_) / font).string());
    }
    ui_.set_fallback_fonts(fallback_fonts_);
    ui_.set_i18n(&i18n_);
    renderer_.set_ui_nearest(pixel_ui_);
    renderer_.set_pixel_perfect(fit_ == Fit::Integer || fit_ == Fit::PixelFill);
    renderer_.set_pixel_fill(fit_ == Fit::PixelFill);
    if (std::string ui_error;
        !ui_.init(&renderer_, assets_.get(), renderer_.width(), renderer_.height(), assets_dir_, &ui_error))
    {
        GAMIC_WARN("ui", "%s — UI documents disabled", ui_error.c_str());
    }
}

bool App::load_input(std::string* error)
{
    const std::string input_path = (fs::path(assets_dir_) / "config" / "input.json").string();
    if (!action_map_.load_file(input_path, error))
    {
        return false;
    }
    // Android: the back button / gesture comes to the game (its "Gesture:Back" action) instead of closing the
    // app
    if (action_map_.uses_back_gesture())
    {
        SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    }
    actions_.resize(action_map_.count());
    raw_actions_.assign(action_map_.count(), 0);
    latched_down_.assign(action_map_.count(), 0);
    injected_.assign(action_map_.count(), 0);
    return true;
}

// The game module (a dylib, or linked in), its types, and the platform services it may use.
bool App::load_game(std::string* error)
{
    build_api();
    install_crash_guard();
    const std::string game_path = static_game_ ? std::string("(linked in)") : resolve_game_path();
    if (static_game_ ? !game_.load_static(static_game_, error) : !game_.load(game_path, error))
    {
        return false;
    }
    if (!register_game_types(false, error))
    {
        return false;
    }
    platform_.init(game_.exports()->name, args_.headless);
    services_.init(args_.headless,
                   services_sim(scenario_.services)); // headless: simulated as the scenario says
    speech_.set_simulated(args_.headless); // scenarios and --serve: no microphone, injected results
    mic_.set_simulated(args_.headless);
    GAMIC_INFO("host", "loaded game \"%s\" from %s (state %u bytes, %u component types)",
               game_.exports()->name, game_path.c_str(), state_type_.size, game_.exports()->component_count);
    return true;
}

// The inspector (windowed dev builds) and the debug server.
bool App::start_debug(std::string* error)
{
#ifndef GAMIC_SHIPPING
    if (window_ && renderer_.has_gpu())
    {
        inspector_.init(window_, renderer_.device(), renderer_.swapchain_format());
    }
#endif
    if (window_)
    {
        SDL_SetWindowTitle(window_, game_.exports()->name);
    }
    renderer_.set_overlay([this](const wgpu::RenderPassEncoder& pass) { inspector_.draw(pass); });
    int port = args_.port;
    if (port < 0)
    {
        port = (!args_.headless || args_.serve) ? kDefaultDebugPort : 0;
    }
    if (port <= 0)
    {
        return true;
    }
    if (std::string server_error; !server_.start(port, &server_error))
    {
        if (args_.serve)
        {
            *error = server_error;
            return false;
        }
        GAMIC_WARN("debug", "%s — debug server disabled", server_error.c_str());
    }
    return true;
}

void App::teardown()
{
    server_.stop();
    inspector_.shutdown();
    music_.clear();
    world_.clear();
    if (physics_)
    {
        physics_->reset();
    }
    audio_.shutdown();
    ui_.shutdown();
    renderer_.shutdown();
    if (window_)
    {
        SDL_DestroyWindow(window_);
    }
    window_ = nullptr;
    if (sdl_initialized_)
    {
        SDL_Quit();
    }
    sdl_initialized_ = false;
}

} // namespace gamic
