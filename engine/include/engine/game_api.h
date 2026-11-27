// game_api.h — the ONLY contract between the engine executable and the game dylib.
//
// Rules (see CLAUDE.md "Hot reload rules"):
//  - Plain C types only. No STL, no virtuals, no exceptions across this boundary.
//  - Bump VIBE_ENGINE_API_VERSION whenever a struct below changes layout or a function
//    signature changes. The engine refuses to load a game built against another version.
//  - The engine owns all persistent memory. The game's state lives in the block passed to
//    init/update/render and survives hot reloads byte-for-byte.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VIBE_ENGINE_API_VERSION 1u
#define VIBE_GAME_ENTRY_SYMBOL "vibe_get_game_exports"

#if defined(_WIN32)
#define VIBE_GAME_EXPORT __declspec(dllexport)
#else
#define VIBE_GAME_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VibeVec2 {
    float x, y;
} VibeVec2;

typedef struct VibeColor {
    float r, g, b, a;
} VibeColor;

// Texture handle. 0 is always a 1x1 white texture. Handles are stable for the lifetime of the
// engine process, so they are safe to store in game state across hot reloads.
typedef uint32_t VibeTexture;

// Action id = FNV-1a hash of the action name in assets/config/input.json.
// Use vibe::action_id("move_left") from <engine/game.h> to compute at compile time.
typedef uint32_t VibeActionId;

typedef enum VibeLogLevel {
    VIBE_LOG_DEBUG = 0,
    VIBE_LOG_INFO = 1,
    VIBE_LOG_WARN = 2,
    VIBE_LOG_ERROR = 3,
} VibeLogLevel;

typedef enum VibeLayer {
    VIBE_LAYER_WORLD = 0,  // world units, +y up, transformed by the active camera
    VIBE_LAYER_SCREEN = 1, // virtual-resolution pixels, (0,0) top-left, +y down
} VibeLayer;

typedef struct VibeSprite {
    VibeVec2 position; // center
    VibeVec2 size;     // full width/height
    float rotation;    // radians, counter-clockwise in world layer
    VibeColor color;   // multiplied with the texture
    VibeTexture texture;
    VibeVec2 uv_min; // uv_min == uv_max (e.g. both zero) means the full texture
    VibeVec2 uv_max;
    VibeLayer layer;
} VibeSprite;

typedef struct VibeCamera2D {
    VibeVec2 center;
    float view_height; // world units visible vertically; width follows the aspect ratio
} VibeCamera2D;

typedef struct VibeFrameInfo {
    uint64_t tick; // index of the tick being simulated (0-based)
    double dt;     // fixed timestep in seconds (always the same value)
    double time;   // tick * dt
} VibeFrameInfo;

typedef struct VibeRenderInfo {
    uint64_t tick;  // ticks simulated so far
    float alpha;    // [0,1) interpolation factor between previous and current tick
    int32_t width;  // virtual resolution in pixels
    int32_t height;
} VibeRenderInfo;

// Functions the engine provides to the game. Pointer is valid for the duration of each call;
// do not store it in game state (it is re-passed every call).
typedef struct VibeEngineAPI {
    uint32_t api_version;

    void (*log)(VibeLogLevel level, const char* message);

    bool (*action_down)(VibeActionId action);     // held this tick
    bool (*action_pressed)(VibeActionId action);  // went down this tick
    bool (*action_released)(VibeActionId action); // went up this tick

    // Path relative to the assets directory, e.g. "textures/player.png". Cached by path.
    // Returns 0 (white) and logs an error if the file cannot be loaded.
    VibeTexture (*load_texture)(const char* asset_path);

    void (*set_camera)(const VibeCamera2D* camera);
    void (*set_clear_color)(VibeColor color);
    void (*draw_sprite)(const VibeSprite* sprite);
    // Screen-space debug text. position = top-left in virtual pixels. scale 1 ~= 12px line height.
    void (*draw_text)(VibeVec2 position, float scale, VibeColor color, const char* text);
} VibeEngineAPI;

// Functions the game provides to the engine.
typedef struct VibeGameExports {
    uint32_t api_version;   // must equal VIBE_ENGINE_API_VERSION
    uint32_t state_version; // bump when the state struct layout changes -> state is re-initialized
    size_t state_size;      // sizeof(the game's state struct)

    // Called once on a zeroed state block (first launch, F6 reset, or state_version change).
    void (*init)(void* state, const VibeEngineAPI* api, uint64_t seed);
    // Called after a hot reload when the existing state was kept. Re-acquire anything derived.
    void (*on_reload)(void* state, const VibeEngineAPI* api);
    // Advance the simulation by one fixed tick. Must be deterministic given state + input.
    void (*update)(void* state, const VibeEngineAPI* api, const VibeFrameInfo* frame);
    // Emit draw calls. Must not mutate simulation state.
    void (*render)(const void* state, const VibeEngineAPI* api, const VibeRenderInfo* info);
    // Serialize observable state as JSON into out (capacity cap). Return the full length needed
    // (excluding NUL). The engine retries with a bigger buffer if the return value >= cap.
    size_t (*dump_state)(const void* state, char* out, size_t cap);
} VibeGameExports;

typedef const VibeGameExports* (*VibeGetGameExportsFn)(void);

#ifdef __cplusplus
}
#endif
