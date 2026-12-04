// game_api.h — the ONLY contract between the engine executable and a game dylib.
//
// Rules (see CLAUDE.md "Hot reload rules"):
//  - Plain C types only. No STL, no virtuals, no exceptions across this boundary.
//  - Bump GAMIC_ENGINE_API_VERSION whenever anything below changes layout or signature.
//  - The engine owns all persistent memory: the game's state block and the ECS world. Both are
//    described by reflection (GamicTypeDesc) so the engine can dump, edit, load and *migrate* them
//    when a hot reload changes their layout.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GAMIC_ENGINE_API_VERSION 32u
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

    // ---- Basic types ------------------------------------------------------------------------------
    typedef struct GamicVec2
    {
        float x;
        float y;
    } GamicVec2;
    typedef struct GamicVec3
    {
        float x;
        float y;
        float z;
    } GamicVec3;
    typedef struct GamicQuat
    {
        float x;
        float y;
        float z;
        float w;
    } GamicQuat;
    typedef struct GamicColor
    {
        float r;
        float g;
        float b;
        float a;
    } GamicColor;

    // Entity handle: (generation << 32) | (index + 1). 0 is the null entity.
    typedef uint64_t GamicEntity;
    // Asset handles. id 0 = "none" (mesh), white (texture), silence (sound). Stable for the engine
    // process lifetime, so safe to store in state/components. Scenes refer to assets by path.
    typedef struct GamicMesh
    {
        uint32_t id;
    } GamicMesh;
    typedef struct GamicTexture
    {
        uint32_t id;
    } GamicTexture;
    typedef struct GamicSound
    {
        uint32_t id;
    } GamicSound;
    // Material asset (materials/*.json: a WGSL shader + render state; see docs/MATERIALS.md). 0 = built-in
    // lit.
    typedef struct GamicMaterial
    {
        uint32_t id;
    } GamicMaterial;
    // TrueType/OpenType font (load_font). 0 = the built-in debug font.
    typedef struct GamicFont
    {
        uint32_t id;
    } GamicFont;

    typedef uint32_t GamicActionId;    // FNV-1a of the action name in assets/config/input.json
    typedef uint32_t GamicComponentId; // FNV-1a of the component type name, e.g. "Transform"

    typedef enum GamicLogLevel
    {
        GAMIC_LOG_DEBUG = 0,
        GAMIC_LOG_INFO = 1,
        GAMIC_LOG_WARN = 2,
        GAMIC_LOG_ERROR = 3
    } GamicLogLevel;

    // ---- Reflection -------------------------------------------------------------------------------
    typedef enum GamicFieldType
    {
        GAMIC_FIELD_F32 = 1,
        GAMIC_FIELD_I32,
        GAMIC_FIELD_U32,
        GAMIC_FIELD_U64,
        GAMIC_FIELD_BOOL,
        GAMIC_FIELD_VEC2,
        GAMIC_FIELD_VEC3,
        GAMIC_FIELD_QUAT,
        GAMIC_FIELD_COLOR,
        GAMIC_FIELD_ENTITY,
        GAMIC_FIELD_MESH,
        GAMIC_FIELD_TEXTURE,
        GAMIC_FIELD_SOUND,
        GAMIC_FIELD_STRING, // char[N], NUL-terminated
        GAMIC_FIELD_BYTES,  // opaque POD (e.g. an RNG); migrated only if the size matches
        GAMIC_FIELD_MATERIAL,
    } GamicFieldType;

    typedef struct GamicFieldDesc
    {
        const char* name;
        GamicFieldType type;
        uint32_t offset;
        uint32_t size;          // total bytes (element size * count)
        uint32_t count;         // array length; 1 for scalars
        const char* enum_names; // U32 enums: "static|dynamic|kinematic" (scenes may use the names); else NULL
    } GamicFieldDesc;

    typedef struct GamicTypeDesc
    {
        const char* name;
        uint32_t size;
        uint32_t align;
        const GamicFieldDesc* fields;
        uint32_t field_count;
        const void* defaults; // pointer to a default-constructed instance (size bytes)
    } GamicTypeDesc;

    // ---- Built-in components (rendered / simulated by the engine) ---------------------------------
    typedef struct GamicTransform
    {
        GamicVec3 position;
        GamicQuat rotation;
        GamicVec3 scale;
    } GamicTransform;

    // 2D sprite drawn as a quad in the XY plane at Transform.position (size scaled by Transform.scale).
    typedef struct GamicSprite
    {
        GamicTexture texture;
        GamicVec2 size;
        GamicColor color;
        GamicVec2 uv_min; // equal => full texture
        GamicVec2 uv_max;
        int32_t order; // draw order among sprites (low first)
    } GamicSprite;

    // Flipbook animation of this entity's Sprite from a sheet (pixel art walk cycles, animated props). Sheet
    // frame i is the cell at column i % columns, row i / columns, whose top-left is origin + (column, row) *
    // stride in texture pixels (stride 0 => cell; a strip with 1 px gaps: stride = cell + 1). The clip is
    // frames[0..count). The engine advances `time` every tick and sets Sprite.uv_min/uv_max (deterministic).
    // To switch clips, write frames/count and set time to 0 (gamic::sprite_play does that only when the clip
    // actually changes).
    typedef struct GamicSpriteAnimator
    {
        GamicVec2 cell;     // frame size (texture px)
        GamicVec2 origin;   // top-left of sheet frame 0 (texture px)
        GamicVec2 stride;   // step between cells (texture px); 0 => cell
        int32_t columns;    // cells per row (>= 1)
        int32_t frames[16]; // the clip: sheet frame indices
        int32_t count;      // frames in the clip (1..16)
        float fps;          // frames per second
        bool loop;          // false: stops on the last frame and clears `playing`
        bool playing;       // false: holds the current frame
        float time;         // seconds into the clip
        int32_t frame;      // read-only: the sheet frame shown
    } GamicSpriteAnimator;

    typedef struct GamicMeshRenderer
    {
        GamicMesh mesh;
        GamicTexture texture;
        GamicColor color;
        float emissive; // 0..1: how much the surface ignores lighting (built-in material)
        bool cast_shadows;
        bool visible;
        GamicMaterial material; // 0 = built-in lit; otherwise a game WGSL material
        int32_t order;   // draw order (low first, e.g. a sky at -10); equal orders batch into instanced draws
        float params[8]; // per-instance values for materials (instances[i].params[0..2] in WGSL)
        float morph[8];  // morph target weights (skinned glTF meshes with targets, in the file's order)
    } GamicMeshRenderer;

    // Post-processing for the frame (the first PostProcess found is used): bloom, sRGB output, and an
    // optional game post shader (a material with "post": true) that runs last, before the UI.
    typedef struct GamicPostProcess
    {
        float bloom_strength;  // 0 = off
        float bloom_threshold; // HDR brightness where bloom starts (1 = only over-bright pixels)
        float bloom_radius;    // upsample filter radius (texels; 1 = tight)
        bool output_srgb;      // encode linear scene colors to sRGB for display
        GamicMaterial material;
        float params[16]; // the post shader's param(0..3)
    } GamicPostProcess;

    // Particles (see particle_burst): simulated by the engine each tick, deterministic per emitter seed.
    typedef struct GamicParticleEmitter
    {
        GamicTexture texture; // e.g. a soft radial glow; white square if none
        GamicColor color;     // HDR allowed (rgb > 1 blooms)
        float rate;           // particles per second while `emitting`
        bool emitting;
        uint32_t burst;         // set > 0 to emit that many next tick (the engine resets it to 0)
        float lifetime;         // seconds (each particle: 50-100% of it)
        float speed;            // initial speed in a random direction (each: 30-100% of it)
        GamicVec3 velocity;     // added to every new particle
        float drag;             // velocity *= exp(-drag * dt)
        float gravity;          // units / s^2 downward
        float size;             // world units (each: 50-150% of it)
        bool additive;          // add light (glow) instead of alpha blending
        uint32_t max_particles; // oldest are dropped beyond this
        uint32_t seed;          // per-emitter randomness
        uint32_t alive;         // output: live particles
    } GamicParticleEmitter;

    // Ribbon behind a moving entity (camera-facing, tapering and fading over `lifetime`).
    typedef struct GamicTrail
    {
        float width;      // half width at the newest point (world units)
        float lifetime;   // seconds a point lives
        GamicColor color; // HDR allowed
        GamicTexture texture;
        bool additive;
        float min_distance; // record a point after moving this far
        bool clear;         // set true to drop the history (respawn/teleport); the engine resets it
        uint32_t points;    // output: recorded points
    } GamicTrail;

    // Vertex of a mesh created at runtime (create_mesh).
    typedef struct GamicVertex
    {
        GamicVec3 position;
        GamicVec3 normal;
        GamicVec2 uv;
    } GamicVertex;

    typedef struct GamicCamera
    {
        float fov_y_deg;
        float near_plane;
        float far_plane;
        float ortho_height; // > 0 => orthographic with this many world units visible vertically
        float fog_density;  // exponential-squared distance fog toward the clear color (0 = off)
        bool active;        // the first active camera (lowest entity index) renders
    } GamicCamera;

    typedef struct GamicDirectionalLight
    {
        GamicVec3 direction; // direction the light travels
        GamicColor color;
        float intensity;
        GamicColor ambient;
        float shadow_extent; // half-size (world units) of the shadow-casting area around the camera target
    } GamicDirectionalLight;

    typedef enum GamicMotionType
    {
        GAMIC_MOTION_STATIC = 0,
        GAMIC_MOTION_DYNAMIC = 1,
        GAMIC_MOTION_KINEMATIC = 2
    } GamicMotionType;
    typedef enum GamicShapeType
    {
        GAMIC_SHAPE_BOX = 0,
        GAMIC_SHAPE_SPHERE = 1,
        GAMIC_SHAPE_CAPSULE = 2
    } GamicShapeType;

    // Physics body (Jolt). Shape is in local space and is NOT scaled by Transform.scale.
    // Editing Transform or linear/angular_velocity from game code teleports / sets velocity.
    typedef struct GamicRigidBody
    {
        uint32_t motion;        // GamicMotionType
        uint32_t shape;         // GamicShapeType
        GamicVec3 half_extents; // box
        float radius;           // sphere, capsule
        float half_height;      // capsule cylinder half height
        float mass;             // dynamic only; <= 0 => computed from density 1000
        float friction;
        float restitution;
        GamicVec3 linear_velocity;
        GamicVec3 angular_velocity;
        bool is_sensor; // reports contacts but does not collide
    } GamicRigidBody;

    // Kinematic capsule character (Jolt CharacterVirtual). Game sets velocity.x/z each tick (and
    // velocity.y to jump); the engine applies gravity, collides, and writes back position/on_ground.
    typedef struct GamicCharacterController
    {
        float radius;
        float half_height;
        float max_slope_deg;
        float gravity_scale;
        GamicVec3 velocity;
        bool on_ground; // output
    } GamicCharacterController;

    // Plays a skeletal animation clip of the entity's MeshRenderer mesh (a skinned glTF). The engine
    // advances `time` every tick (deterministic); rendering poses the mesh from clip + time.
    typedef struct GamicAnimator
    {
        char clip[32]; // clip name from the glTF; "" => rest pose
        float time;    // seconds into the clip
        float speed;   // playback rate (1 = normal)
        bool loop;
        bool playing; // set false by the engine when a non-looping clip ends
        float fade; // seconds to blend into a newly set clip (0 = cut); the engine notices the change itself
        GamicMesh
            library; // optional: a skinned glTF whose clips play on this skeleton (matched by joint name);
                     // 0 = the mesh's own clips. One clip set shared by many characters on the same rig.
        // engine-managed crossfade state (read-only for games): the clip fading out, its time, the new clip's
        // weight
        char fading[32];
        float fading_time;
        float blend;   // 0..1, 1 = only `clip`
        char last[32]; // the clip seen last tick (to notice a change)
    } GamicAnimator;

    // Attaches this entity's mesh to a joint of another entity's skinned mesh (a hat on a head, a sword in a
    // hand): each frame it is drawn at that joint's animated pose, then `offset`/`rotation` in the joint's
    // space, with this entity's Transform.scale. Its own Transform position/rotation are ignored while the
    // target draws.
    typedef struct GamicAttachment
    {
        GamicEntity target;
        char joint[32];
        GamicVec3 offset;
        GamicQuat rotation;
    } GamicAttachment;

    // Two-bone IK on this entity's skinned mesh, after the clip (hands on a held box, a foot on a step): each
    // used chain names its end joint (the hand, the foot; its parent bends, the grandparent turns), a target
    // for it and a hint the middle joint bends toward, both in the entity's model space (its Transform
    // undone), and a weight 0..1. An empty joint name ends the list.
    typedef struct GamicLimbIK
    {
        char joint[4][32];
        GamicVec3 target[4];
        GamicVec3 hint[4];
        float weight[4];
    } GamicLimbIK;

    // ---- Gamepad ------------------------------------------------------------------------------------
    // The analog part of a gamepad (buttons and stick directions bind to actions in input.json as "Pad:A",
    // "Pad:LeftStickUp"...): sticks with a dead zone, +y up, and triggers 0..1. connected: any pad is plugged
    // in.
    typedef struct GamicGamepad
    {
        bool connected;
        GamicVec2 left;
        GamicVec2 right;
        float left_trigger;
        float right_trigger;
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
    // this tick (+ = away from the user), and held buttons (bit 0 left, 1 right, 2 middle). For camera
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
        void (*destroy_entity)(GamicEntity e);
        bool (*is_alive)(GamicEntity e);
        GamicEntity (*find_entity)(const char* name); // first alive entity with that name, or 0
        const char* (*entity_name)(GamicEntity e);    // "" if unnamed
        void* (*add_component)(GamicEntity e, GamicComponentId type); // returns existing if present
        void* (*get_component)(GamicEntity e, GamicComponentId type);
        bool (*remove_component)(GamicEntity e, GamicComponentId type);
        // Entities having all `count` components, ascending by index. Returns the total match count
        // (may exceed cap; only cap are written).
        uint32_t (*query)(const GamicComponentId* types, uint32_t count, GamicEntity* out, uint32_t cap);
        bool (*load_scene)(const char* path); // destroys all entities, then loads (adds to world)
        GamicEntity (*spawn_prefab)(const char* path, const char* name);

        // physics
        bool (*raycast)(GamicVec3 origin, GamicVec3 direction, float max_distance, GamicRayHit* hit);
        uint32_t (*contacts)(GamicContact* out, uint32_t cap); // contacts begun during the previous tick
        void (*apply_impulse)(GamicEntity e, GamicVec3 impulse);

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
        void (*draw_text_font)(GamicFont font, GamicVec2 position, float px, GamicColor color,
                               const char* text);
        GamicVec2 (*measure_text_font)(GamicFont font, float px, const char* text);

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
        uint32_t (*ws_status)(uint32_t ws);
        bool (*ws_send)(uint32_t ws, const char* text, uint32_t bytes);
        uint32_t (*ws_receive)(uint32_t ws, char* out, uint32_t cap);
        void (*ws_close)(uint32_t ws);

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
