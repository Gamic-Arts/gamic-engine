// game_api.h — the ONLY contract between the engine executable and a game dylib.
//
// Rules (see CLAUDE.md "Hot reload rules"):
//  - Plain C types only. No STL, no virtuals, no exceptions across this boundary.
//  - Bump GAMIC_ENGINE_API_VERSION whenever anything below changes layout or signature.
//  - The engine owns all persistent memory: the game's state block and the ECS world. Both are
//    described by reflection (GamicTypeDesc) so the engine can dump, edit, load and *migrate* them
//    when a hot reload changes their layout.
#pragma once

#include <gamic/game_components.h>
#include <gamic/game_types.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GAMIC_ENGINE_API_VERSION 36u
#define GAMIC_QUAD_ADDITIVE 1u // draw_quad flags
#define GAMIC_QUAD_NEAREST 2u
#define GAMIC_GAME_ENTRY_SYMBOL "gamic_get_game_exports"

#if defined(_WIN32)
#define GAMIC_GAME_EXPORT __declspec(dllexport)
#else
#define GAMIC_GAME_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C"
{
#endif

    // Basic types and reflection: game_types.h. Built-in components: game_components.h.

    // ---- Gamepad ------------------------------------------------------------------------------------
    // The analog part of a gamepad (buttons and stick directions bind to actions in input.json as "Pad:A",
    // "Pad:LeftStickUp"...): sticks with a dead zone, +y up, and triggers 0..1. connected: any pad is plugged
    // in. last_used: the latest press came from a pad (a button, a stick or trigger pushed), not a key, the
    // mouse or a touch: show the pad's prompts.
    typedef struct GamicGamepad
    {
        bool connected;
        GamicVec2 left;
        GamicVec2 right;
        float left_trigger;
        float right_trigger;
        bool last_used;
    } GamicGamepad;

    // ---- Graphics quality ---------------------------------------------------------------------------
    // A settings menu's knobs. msaa: 1 (off) or 4 (4x multisample anti-aliasing of the 3D scene). resolution:
    // the share of the window's pixels the 3D scene renders at, 0.5..1 (lower is faster and softer).
    // UI, HUD drawing and text always render at the window's full pixel density, so they stay sharp.
    // shadows: 0 off, 1 low (1024 px map), 2 medium (2048, the default), 3 high (4096). Defaults: 1, 1, 2.
    typedef struct GamicGraphics
    {
        int32_t msaa;
        float resolution;
        int32_t shadows;
    } GamicGraphics;

    // ---- Speech -------------------------------------------------------------------------------------
    // One recognition result: interim (final = false) while the player speaks, then the final one.
    // Alternatives are the recogniser's transcriptions, best first (count of them filled, NUL-terminated, cut
    // at 127 bytes).
    typedef struct GamicSpeechResult
    {
        bool final;
        uint32_t count;
        char alternatives[5][128];
    } GamicSpeechResult;

    // ---- Queries / events -------------------------------------------------------------------------
    typedef struct GamicRayHit
    {
        GamicEntity entity;
        GamicVec3 point;
        GamicVec3 normal;
        float distance;
    } GamicRayHit;

    typedef struct GamicContact
    {
        GamicEntity a;
        GamicEntity b;
        GamicVec3 point;
        GamicVec3 normal; // from a to b
    } GamicContact;

    // Mouse/touch pointer in virtual-resolution pixels (same space as draw_rect/draw_text).
    // Sampled once per tick like actions; scenarios and the debug server can drive it.
    typedef struct GamicPointer
    {
        GamicVec2 position;
        bool down;     // button held this tick
        bool pressed;  // went down this tick
        bool released; // went up this tick
    } GamicPointer;

    // The mouse beyond the pointer: movement this tick (window px, even at the screen edge), wheel steps
    // this tick (+ = away from the user), and held buttons (bit 0 left, 1 right, 2 middle; a click that went
    // down and up since the last tick counts as held for this one). Buttons also press actions bound to
    // "Mouse:Left" / "Mouse:Right" / "Mouse:Middle" in input.json. For camera
    // orbit/zoom: right-drag, wheel. Scenarios: {"frame": N, "mouse": [dx, dy], "wheel": w, "right": true}.
    typedef struct GamicMouse
    {
        GamicVec2 delta;
        float wheel;
        uint32_t buttons;
    } GamicMouse;

    // Timestamped input (see input_events). Pointer = mouse or touch; action = an input.json action.
    typedef enum GamicInputEventKind
    {
        GAMIC_POINTER_DOWN = 0,
        GAMIC_POINTER_MOVE = 1, // only while down
        GAMIC_POINTER_UP = 2,
        GAMIC_ACTION_DOWN = 3,
        GAMIC_ACTION_UP = 4,
    } GamicInputEventKind;

    typedef struct GamicInputEvent
    {
        uint32_t kind;        // GamicInputEventKind
        GamicActionId action; // action events
        uint32_t pointer_id;  // pointer events: 0 = mouse, otherwise a touch finger
        GamicVec2 position;   // pointer events: virtual pixels (same space as draw_rect)
        double time;          // when it happened, in simulation seconds (sub-tick); may predate this tick
        double music_time;    // song position at that moment (see music_time)
    } GamicInputEvent;

    // A UI action: a click on an element with data-event-click="action('name', arg1, ...)" in a document.
    typedef struct GamicUiAction
    {
        char name[32];
        char element[32]; // id of the element that was clicked ("" if it has none)
        uint32_t arg_count;
        char args[3][32]; // arguments as text (numbers too, e.g. "2")
    } GamicUiAction;

    typedef struct GamicFrameInfo
    {
        uint64_t tick; // index of the tick being simulated (0-based)
        double dt;     // fixed timestep in seconds
        double time;   // tick * dt
        int32_t width; // virtual resolution (for UI hit-testing in update)
        int32_t height;
        // Insets (virtual px) the device covers: notch / Dynamic Island, home indicator, rounded corners.
        // Keep HUD and buttons inside them. 0 on desktop.
        float safe_left;
        float safe_top;
        float safe_right;
        float safe_bottom;
    } GamicFrameInfo;

    // The player's calendar date and clock (daily challenges, streaks, "next in 5h"): local time when the
    // game started plus simulated time since, so it is deterministic within a run. Scenarios set the start
    // with "clock" (default 2026-01-01T12:00:00); the clock reads as local time there too.
    typedef struct GamicLocalTime
    {
        int32_t year;               // 2026
        int32_t month;              // 1..12
        int32_t day;                // 1..31
        int32_t hour;               // 0..23
        int32_t minute;             // 0..59
        int32_t second;             // 0..59
        int32_t weekday;            // 0 Sunday .. 6 Saturday
        int32_t day_number;         // days since 1970-01-01 in local time (consecutive days differ by 1)
        double seconds_to_midnight; // until the next local day starts
        double unix_time;   // the same moment as UTC seconds since 1970 (a UTC day: gmtime / floor(/86400))
        int32_t utc_offset; // local time minus UTC, seconds (0 in scenarios)
    } GamicLocalTime;

    typedef struct GamicRenderInfo
    {
        uint64_t tick;
        float alpha;   // interpolation factor between previous and current tick
        int32_t width; // virtual resolution
        int32_t height;
        double dt;       // fixed timestep in seconds
        float safe_left; // see GamicFrameInfo
        float safe_top;
        float safe_right;
        float safe_bottom;
    } GamicRenderInfo;

    typedef struct GamicAudioInfo
    {
        uint64_t frames; // sample frames per channel
        uint32_t channels;
        uint32_t sample_rate;
        double seconds;
    } GamicAudioInfo;

    typedef struct GamicInitInfo
    {
        uint64_t seed;
        const char* scene; // scene override from a scenario/CLI, or NULL => use the game's default
    } GamicInitInfo;

    // ---- Engine -> game function table ------------------------------------------------------------
    // Component pointers returned by add/get stay valid until the next add/remove of that component
    // type or entity destruction. Re-fetch after structural changes.
    // ---- lit 2D (lit_begin / lit_end): screen space, virtual px, +x right, +y down, +z toward the viewer
    typedef struct GamicPointLight2D
    {
        GamicVec2 position;
        float height;     // above the picture plane, px (low lights graze, high ones fall straight on)
        float radius;     // px; nothing past it is lit
        GamicColor color; // rgb times a (intensity)
    } GamicPointLight2D;

    typedef struct GamicLight2D
    {
        GamicVec3 sun_toward; // toward the sun (normalised by the engine)
        GamicColor sun;       // rgb times a
        GamicColor sky;       // ambient on surfaces facing up
        GamicColor ground;    // ambient on surfaces facing down
        GamicColor haze;      // rgb: the air's colour; a: its share at plane 1
        float emissive_gain;  // glow maps' brightness (over 1 blooms)
        float bloom_strength; // 0: the frame's PostProcess bloom stands
        float bloom_threshold;
        const GamicPointLight2D* points; // up to 32 are used
        uint32_t point_count;
        const uint32_t* palette; // 0xRRGGBB; not null: the lit frame is snapped to these colours after bloom
        uint32_t palette_count;
        // Everything below is off at 0.
        GamicColor far_ambient; // rgb: the ambient's tint at plane 1 (a 0: none)
        GamicColor rim;         // rgb times a: light on the silhouette edges of a plane that face the sun
        float rim_width;        // px
        float shadow;           // 0..1: the share of the sun a nearer surface of the play plane blocks
        float shadow_reach;     // px a shadow is thrown per unit of depth between caster and receiver
        float glow_spill;       // how much glow lights what is near it (emitters as lights)
        float spill_radius;     // px
        float dapple;           // 0..1: how much the sun is broken into drifting patches (leaves overhead)
        float dapple_scale;     // px across a patch
        GamicVec2 world_origin; // the world position of the screen's top-left: the patches stay on the world
        float time;             // seconds: the patches' drift and the wind (lit_layer sway)
        float dither;           // ordered dither's amplitude per art pixel, before the palette snap
        int32_t view;           // GamicLitView: what the frame shows (a debug view is not snapped)
    } GamicLight2D;

    // What lit 2D shows (GamicLight2D.view): the lit frame, or one input of its light
    typedef enum GamicLitView
    {
        GAMIC_LIT_FINAL = 0,
        GAMIC_LIT_ALBEDO = 1,    // the colour, unlit
        GAMIC_LIT_NORMAL = 2,    // the normal's x, y as red, green
        GAMIC_LIT_LIGHT = 3,     // the light alone, on grey
        GAMIC_LIT_OCCLUSION = 4, // contact occlusion
        GAMIC_LIT_SHADOW = 5,    // the sun after shadows and patches
        GAMIC_LIT_GLOW = 6,      // glow and its spill
        GAMIC_LIT_DEPTH = 7,     // plane (blue) and depth in the play plane (red)
        GAMIC_LIT_VIEWS = 8
    } GamicLitView;

    typedef struct GamicEngineAPI
    {
        uint32_t api_version;
        void (*log)(GamicLogLevel level, const char* message);

        // input
        bool (*action_down)(GamicActionId action);
        bool (*action_pressed)(GamicActionId action);
        bool (*action_released)(GamicActionId action);

        // assets (paths relative to assets/; meshes also accept "builtin:cube|sphere|plane|capsule")
        GamicTexture (*load_texture)(const char* path);
        GamicMesh (*load_mesh)(const char* path);
        GamicSound (*load_sound)(const char* path);

        // world
        GamicEntity (*create_entity)(const char* name); // name may be NULL
        void (*destroy_entity)(GamicEntity entity);
        bool (*is_alive)(GamicEntity entity);
        GamicEntity (*find_entity)(const char* name);   // first alive entity with that name, or 0
        const char* (*entity_name)(GamicEntity entity); // "" if unnamed
        void* (*add_component)(GamicEntity entity, GamicComponentId type); // returns existing if present
        void* (*get_component)(GamicEntity entity, GamicComponentId type);
        bool (*remove_component)(GamicEntity entity, GamicComponentId type);
        // Entities having all `count` components, ascending by index. Returns the total match count
        // (may exceed cap; only cap are written).
        uint32_t (*query)(const GamicComponentId* types, uint32_t count, GamicEntity* out, uint32_t cap);
        bool (*load_scene)(const char* path); // destroys all entities, then loads (adds to world)
        GamicEntity (*spawn_prefab)(const char* path, const char* name);

        // physics
        bool (*raycast)(GamicVec3 origin, GamicVec3 direction, float max_distance, GamicRayHit* hit);
        uint32_t (*contacts)(GamicContact* out, uint32_t cap); // contacts begun during the previous tick
        void (*apply_impulse)(GamicEntity entity, GamicVec3 impulse);

        // audio
        void (*play_sound)(GamicSound sound, float volume);

        // animation
        float (*animation_duration)(GamicMesh mesh, const char* clip); // seconds, or -1 if unknown

        // pointer + text metrics (for UI)
        void (*pointer)(GamicPointer* out);
        GamicVec2 (*measure_text)(const char* text, float scale); // pixel size draw_text would cover

        // immediate-mode drawing (call from render)
        void (*set_clear_color)(GamicColor color);
        void (*draw_text)(GamicVec2 position, float scale, GamicColor color,
                          const char* text); // screen px, top-left
        void (*draw_rect)(GamicVec2 position, GamicVec2 size, GamicColor color,
                          GamicTexture texture);                        // screen px
        void (*debug_line)(GamicVec3 a, GamicVec3 b, GamicColor color); // world space, depth tested

        // blobs: engine-owned byte buffers by name, for variable-size data that doesn't fit the fixed-size
        // state (song samples, beat grids, generated levels). They survive hot reload and are cleared by
        // reset/init. Dumps list their sizes, not their contents. A pointer stays valid until that blob is
        // re-allocated or freed.
        void* (*blob_alloc)(const char* name, uint64_t bytes); // (re)creates it zero-filled; returns its data
        void* (*blob_get)(const char* name, uint64_t* bytes);  // NULL if there is no such blob
        void (*blob_free)(const char* name);
        // Decodes an audio file (WAV/MP3/FLAC; asset path or absolute path) into a blob of interleaved float
        // samples. Works headless. Returns false (and logs why) on failure.
        bool (*decode_audio)(const char* path, const char* blob, GamicAudioInfo* info);

        // music: one song whose position is the game's clock (rhythm games). The song is interleaved float
        // PCM in a blob. music_time() is the song position at the start of the current tick, derived from
        // ticks since music_play, so simulation is deterministic; with an audio device the engine keeps what
        // the player hears aligned with it (latency compensated, drift corrected).
        bool (*music_set)(const char* blob, uint32_t channels,
                          uint32_t sample_rate); // stops any current song
        void (*music_play)(double from_seconds); // start or seek
        void (*music_pause)(void);
        double (*music_time)(void);
        bool (*music_playing)(void);
        void (*music_set_volume)(float volume);

        // Input events delivered to this tick, oldest first, with sub-tick timestamps: use them when the
        // exact moment matters (rhythm judging, swipe recognition). An event can arrive a tick or more after
        // it happened (frame hitch); its `time` is still when it happened. Returns the total count.
        uint32_t (*input_events)(GamicInputEvent* out, uint32_t cap);

        // rendering resources
        GamicMaterial (*load_material)(const char* path); // materials/*.json; hot-reloads its WGSL
        // Creates (or replaces) a mesh from vertices + triangle indices. Scenes can refer to it as
        // "gen:<name>" once it exists. Returns {0} and logs on bad input.
        GamicMesh (*create_mesh)(const char* name, const GamicVertex* vertices, uint32_t vertex_count,
                                 const uint32_t* indices, uint32_t index_count);
        // Shader globals for every material this frame (up to 64 floats = 16 vec4: `globals[i]` in WGSL).
        // Call from render; e.g. time, beat, palette colors.
        void (*set_shader_globals)(const float* values, uint32_t count);
        // Screen-space quad (render only): corners clockwise from top-left in virtual px, uvs per corner;
        // flags: GAMIC_QUAD_ADDITIVE adds light (glows) instead of alpha blending, GAMIC_QUAD_NEAREST samples
        // the texture without smoothing (pixel art scaled up stays hard-edged; default is linear, for soft
        // glows and photos).
        void (*draw_quad)(const GamicVec2* corners, const GamicVec2* uvs, GamicColor color,
                          GamicTexture texture, uint32_t flags);
        // Emits `count` particles from `origin` using the emitter entity's ParticleEmitter settings (update
        // only).
        void (*particle_burst)(GamicEntity emitter, GamicVec3 origin, uint32_t count, GamicColor color);

        // TrueType text. load_font: fonts/*.ttf|otf (asset path); {0} + logged error on failure.
        // draw_text_font (render only): `px` = font size in virtual pixels, `pos` = top-left of the first
        // line.
        GamicFont (*load_font)(const char* path);
        void (*draw_text_font)(GamicFont font, GamicVec2 position, float size_px, GamicColor color,
                               const char* text);
        GamicVec2 (*measure_text_font)(GamicFont font, float size_px, const char* text);

        // UI documents (RmlUi: assets/ui/*.rml + *.rcss; see docs/UI.md). ui_load returns a document id
        // (0 + logged error on failure); documents start hidden. The game state is the data model "game".
        uint32_t (*ui_load)(const char* path);
        void (*ui_show)(uint32_t document, bool visible);
        uint32_t (*ui_actions)(GamicUiAction* out, uint32_t cap); // this tick's clicks, in order
        // Border box of a visible element with this id in virtual px {x, y, w, h}; false if none/hidden.
        // Lets code-drawn visuals (render) line up with document layout.
        bool (*ui_element_rect)(const char* id, float* xywh);

        // platform services. File picking is asynchronous: open_file_dialog shows the native picker
        // (windowed); the chosen file, or a file dropped on the window, arrives via take_picked_file.
        // `extensions` is "mp3;wav;flac". Headless: scenarios supply files ({"frame": N, "pick_file": p}).
        void (*open_file_dialog)(const char* filter_name, const char* extensions);
        bool (*take_picked_file)(char* path, uint32_t cap);
        // Small persistent data (settings, best scores) by name. Headless runs use a fresh in-memory store.
        bool (*save_data)(const char* name, const void* data, uint32_t bytes);
        uint32_t (*load_data)(const char* name, void* out,
                              uint32_t cap); // returns the stored size (0 = none)
        void (*haptic)(uint32_t kind);       // 0 light, 1 medium, 2 heavy (no-op without a haptic device)

        // WebSocket clients (text messages; multiplayer relays such as a room server). ws_open returns a
        // connection id (0 + logged error for a URL that is not ws:// or wss://); it connects in the
        // background. Status: 0 connecting, 1 open, 2 closed or failed. ws_send queues a message (false
        // unless open). ws_receive copies the oldest waiting message into out, NUL-terminated, and returns
        // its size (0 = nothing waiting; a message that does not fit in cap stays queued and its size is
        // returned: call again with a bigger buffer). Connections survive hot reload; reset closes them.
        // Timing comes from the network, so headless runs that use them are not deterministic.
        uint32_t (*ws_open)(const char* url);
        uint32_t (*ws_status)(uint32_t socket);
        bool (*ws_send)(uint32_t socket, const char* text, uint32_t bytes);
        uint32_t (*ws_receive)(uint32_t socket, char* out, uint32_t cap);
        void (*ws_close)(uint32_t socket);

        // Game commands: text lines for the game to interpret (QA and debugging: "day 3", "give yen 500"),
        // from scenarios ({"frame": N, "command": "..."}), the debug server ({"cmd": "game", "text": "..."})
        // and the inspector's console. Copies this tick's command `index` (NUL-terminated) and returns its
        // size; 0 = no command at that index.
        uint32_t (*game_command)(uint32_t index, char* out, uint32_t cap);
        void (*mouse)(GamicMouse* out); // this tick's mouse motion, wheel and buttons (see GamicMouse)
        // A file under assets/ (game data: JSON tables, text). Copies up to cap bytes into out and returns
        // the file's size (call with cap 0 to ask the size); 0 if missing (logged with the path).
        uint32_t (*read_asset)(const char* path, void* out, uint32_t cap);
        // Speech recognition (a spoken chant, a voice command): one utterance at a time. speech_start(lang)
        // starts listening (BCP 47 such as "ja-JP"; "" = the system's language; the first time asks for the
        // microphone and speech permissions) and returns false when it cannot. The utterance ends by itself
        // after a pause (a final result) or with speech_stop. speech_status: 0 idle, 1 listening, 2
        // unavailable, with the last reason
        // ("end", "stopped", "no-speech", "not-allowed ...", "unsupported ...") copied to reason.
        // speech_results: this tick's results (interim, then one final), up to max. Headless runs simulate
        // the microphone: start succeeds and results come from scenario {"speech": [...]} events and the
        // debug server's "speech" command.
        bool (*speech_start)(const char* lang);
        void (*speech_stop)(void);
        uint32_t (*speech_status)(char* reason, uint32_t cap);
        uint32_t (*speech_results)(GamicSpeechResult* out, uint32_t max);
        // Microphone loudness (karaoke, a shout): mic_open starts metering (the first time asks for the
        // microphone) and returns false without one; mic_level is the peak amplitude 0..1 of the latest
        // input, -1 while closed or refused. Headless runs simulate it (scenario {"mic_level": x}, debug
        // "mic").
        bool (*mic_open)(void);
        void (*mic_close)(void);
        float (*mic_level)(void);
        // Generated sound (procedural voices, synths): plays `frames` interleaved float samples (1 or 2
        // channels) at `sample_rate`; copied, so the buffer can go right after. pan -1 left .. 1 right.
        // Counted like play_sound in headless runs (nothing is heard).
        void (*play_samples)(const float* samples, uint32_t frames, uint32_t channels, uint32_t sample_rate,
                             float volume, float pan);
        // Where a world point appears on screen (virtual px, top-left origin): the camera of the frame being
        // drawn (in render), else the last one drawn. False when it is behind the camera (or nothing was
        // drawn yet).
        bool (*world_to_screen)(GamicVec3 world, GamicVec2* out);
        void (*gamepad)(GamicGamepad* out); // the sticks and triggers this tick (see GamicGamepad)
        // Where a joint of an entity with LimbIK was in the last drawn frame, as the clip posed it (before
        // the IK), in the entity's model space; false if unknown (not drawn yet, no such joint). Foot
        // placement reads it.
        bool (*joint_position)(GamicEntity entity, const char* joint, GamicVec3* out);
        // Graphics quality (see GamicGraphics): applied from the next frame, out-of-range values clamped.
        // Not saved by the engine: a game keeps its settings (g.save) and applies them at init.
        void (*graphics_set)(const GamicGraphics* settings);
        void (*graphics_get)(GamicGraphics* out);
        // UI text size (an accessibility setting): scales the dp unit of every UI document, 0.75..1.5 (1 = as
        // designed).
        void (*ui_set_text_scale)(float scale);
        // Menu navigation (gamepad): 0 up, 1 down, 2 left, 3 right, 4 accept (click the focused element). The
        // first move focuses the first focusable element (RCSS `tab-index: auto`) of the topmost shown
        // document; moves follow RCSS `nav: auto` (or explicit nav-up/down/left/right). The focused element
        // matches :focus.
        void (*ui_navigate)(int32_t direction);
        // Size of a loaded texture in pixels ({0, 0} for an unknown/failed one): sprite sheets and atlases.
        GamicVec2 (*texture_size)(GamicTexture texture);
        void (*local_time)(GamicLocalTime* out); // the calendar date and time now (see GamicLocalTime)
        // Background music (menus, levels; not the rhythm clock above): loops a blob of interleaved float PCM
        // and crossfades from the track playing over fade_seconds; the same blob again only sets the volume;
        // a null or
        // "" blob fades out and stops. Dumps show /bgm/{blob, volume} ("" = none); headless runs keep the
        // state, silently.
        bool (*bgm_play)(const char* blob, uint32_t channels, uint32_t sample_rate, float volume,
                         float fade_seconds);
        void (*bgm_set_volume)(float volume);
        // Languages: language() copies the device's preferred language ("de", "es-MX", "pt-BR", "ja";
        // scenarios: "locale", default "en") and returns its length. set_language(lang) loads
        // assets/i18n/<lang>.json (English text -> translation; "" or "en" = none) and re-translates open UI
        // documents (their static text goes through the table); false if there's no table. tr(text) is the
        // translation, or text itself.
        uint32_t (*language)(char* out, uint32_t cap);
        bool (*set_language)(const char* lang);
        const char* (*tr)(const char* text);
        // ---- Platform services (shipping apps: iOS, Android) ----------------------------------------------
        // All asynchronous: calls return at once, states are polled each tick, and a platform without the
        // service reports it unavailable (desktop, web). Headless runs simulate every one (scenario
        // "services") and dumps show /services (what was shown, submitted, stored, scheduled). Ads (AdMob;
        // the app ID is a build setting, GAMIC_ADMOB_APP_ID_IOS / _ANDROID). ads_start gathers consent
        // (Google's form where the law needs it) and starts the SDK. ads_state: 0 idle, 1 gathering consent,
        // 2 waiting for ads_request_tracking (iOS: Apple's tracking prompt, so the game can explain first), 3
        // ready, 4 unavailable. ads_privacy_required: a settings screen must offer the privacy options
        // (ads_privacy_show). Formats: kind 0 interstitial, 1 rewarded. ad_load(kind, unit) preloads (unit:
        // the AdMob ad unit ID; use Google's test units in development). ad_status: 0 none, 1 loading, 2
        // loaded, 3 showing, 4 failed. ad_show shows a loaded ad (false if none; the game's audio is paused
        // meanwhile); when it closes ad_take_result gives 1 closed or 2 rewarded (a rewarded ad watched to
        // the end), once.
        void (*ads_start)(void);
        uint32_t (*ads_state)(void);
        void (*ads_request_tracking)(void);
        bool (*ads_privacy_required)(void);
        void (*ads_privacy_show)(void);
        void (*ad_load)(uint32_t kind, const char* unit);
        uint32_t (*ad_status)(uint32_t kind);
        bool (*ad_show)(uint32_t kind);
        uint32_t (*ad_take_result)(uint32_t kind);
        // Game services (Game Center / Google Play Games). gs_sign_in signs in (the platform's banner or
        // sheet); gs_state: 0 signed out, 1 signing in, 2 signed in, 3 unavailable. Scores, achievements
        // (unlocked fully; the engine sends each once a session) and the platform's screens need a signed-in
        // player and are dropped otherwise. gs_show: a leaderboard (scope 0 all time, 1 today), or "" for the
        // platform's dashboard.
        void (*gs_sign_in)(void);
        uint32_t (*gs_state)(void);
        void (*gs_submit)(const char* board, int64_t score);
        void (*gs_unlock)(const char* achievement);
        void (*gs_show)(const char* board, uint32_t scope);
        // Cloud key-value storage (iCloud; small data: a profile): cloud_set stores bytes, cloud_get copies
        // up to cap and returns the size (0 = none; cap 0 asks the size). cloud_changes counts values that
        // changed from another device since launch: when it moves, read again.
        bool (*cloud_set)(const char* key, const void* data, uint32_t bytes);
        uint32_t (*cloud_get)(const char* key, void* out, uint32_t cap);
        uint32_t (*cloud_changes)(void);
        // Local notifications (reminders): notify_request asks permission (the first time);
        // notify_permission: 0 not asked, 1 asking, 2 granted, 3 denied, 4 unavailable. notify_schedule(id,
        // title, body, date yyyymmdd, hhmm) fires once at that local time (the same id replaces);
        // notify_cancel drops pending ones whose id starts with prefix.
        void (*notify_request)(void);
        uint32_t (*notify_permission)(void);
        void (*notify_schedule)(const char* id, const char* title, const char* body, int32_t date,
                                int32_t hhmm);
        void (*notify_cancel)(const char* id_prefix);
        // A file an earlier version of the app left in its data folder (iOS: Application Support; Android:
        // files): copies up to cap bytes, returns the size (0 = none). Save import; scenarios:
        // services.app_files.
        uint32_t (*read_app_file)(const char* name, void* out, uint32_t cap);
        // Textures painted at runtime (maps, minimaps, generated art): create_texture registers (or replaces)
        // "gen:<name>" from width x height RGBA8 pixels (null: transparent) and returns it ({0} on bad
        // arguments, logged); load_texture("gen:<name>") finds it again. update_texture re-uploads a
        // rectangle of it (rgba: width x height pixels, tightly packed); false if the texture was not created
        // this way or the rectangle is outside it. Created textures survive hot reload and reset.
        GamicTexture (*create_texture)(const char* name, const uint8_t* rgba, uint32_t width,
                                       uint32_t height);
        bool (*update_texture)(GamicTexture texture, int32_t x, int32_t y, uint32_t width, uint32_t height,
                               const uint8_t* rgba);
        // Lit 2D (render only). Screen quads drawn between lit_begin and lit_end are drawn into a G-buffer at
        // the virtual resolution (one texel per art pixel) and lit together: a sun, a sky/ground ambient and
        // point lights shade each texel by its normal map, glow maps add light (and bloom), the plane's
        // haze is laid over, and the whole is snapped to the palette if one is given. Quads drawn after
        // lit_end (the HUD) and the UI are drawn on top, unlit. lit_layer sets the plane (0 = play plane,
        // 1 = farthest: its haze share; point lights reach it less) and how lit the next quads are (1 = lit,
        // 0 = their colour as it is), their depth in the play plane (0 = nearest: a nearer surface throws a
        // shadow on a farther one, along the sun) and how far, px, their swaying pixels move in the wind.
        // set_texture_maps attaches a normal map (rg: x, y of the normal, 0.5 = 0, +y down; b: occlusion,
        // 1 = none; a: bit 7 set = rigid, clear = sways in the wind; bits 0-6 = the px's depth * 126, 127 =
        // the layer's) and a glow map (rgb) to a texture; {0}: flat / none. A texture drawn mirrored (uv
        // reversed) has its normals mirrored with it.
        void (*lit_begin)(void);
        void (*lit_layer)(float plane, float lit, float depth, float sway);
        void (*lit_end)(const GamicLight2D* light);
        void (*set_texture_maps)(GamicTexture texture, GamicTexture normal, GamicTexture emissive);
    } GamicEngineAPI;

    // ---- Game -> engine exports -------------------------------------------------------------------
    typedef struct GamicGameExports
    {
        uint32_t api_version; // must equal GAMIC_ENGINE_API_VERSION
        const char* name;
        const GamicTypeDesc* state_type;        // the game's global state struct
        const GamicTypeDesc* const* components; // game-defined component types
        uint32_t component_count;

        // First launch, F6 reset, or scenario start: state is default-initialized, world is empty.
        void (*init)(void* state, const GamicEngineAPI* api, const GamicInitInfo* info);
        // After a hot reload (state and world were kept/migrated). Re-acquire derived data.
        void (*on_reload)(void* state, const GamicEngineAPI* api);
        // One fixed tick. Must be deterministic given state + world + input.
        void (*update)(void* state, const GamicEngineAPI* api, const GamicFrameInfo* frame);
        // Immediate-mode extras (HUD, debug lines). Components render automatically.
        void (*render)(const void* state, const GamicEngineAPI* api, const GamicRenderInfo* info);
    } GamicGameExports;

    typedef const GamicGameExports* (*GamicGetGameExportsFn)(void);

#ifdef __cplusplus
}
#endif
