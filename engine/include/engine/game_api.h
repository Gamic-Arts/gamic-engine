// game_api.h — the ONLY contract between the engine executable and a game dylib.
//
// Rules (see CLAUDE.md "Hot reload rules"):
//  - Plain C types only. No STL, no virtuals, no exceptions across this boundary.
//  - Bump VIBE_ENGINE_API_VERSION whenever anything below changes layout or signature.
//  - The engine owns all persistent memory: the game's state block and the ECS world. Both are
//    described by reflection (VibeTypeDesc) so the engine can dump, edit, load and *migrate* them
//    when a hot reload changes their layout.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VIBE_ENGINE_API_VERSION 3u
#define VIBE_GAME_ENTRY_SYMBOL "vibe_get_game_exports"

#if defined(_WIN32)
#define VIBE_GAME_EXPORT __declspec(dllexport)
#else
#define VIBE_GAME_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

// ---- Basic types ------------------------------------------------------------------------------
typedef struct VibeVec2 { float x, y; } VibeVec2;
typedef struct VibeVec3 { float x, y, z; } VibeVec3;
typedef struct VibeQuat { float x, y, z, w; } VibeQuat;
typedef struct VibeColor { float r, g, b, a; } VibeColor;

// Entity handle: (generation << 32) | (index + 1). 0 is the null entity.
typedef uint64_t VibeEntity;
// Asset handles. id 0 = "none" (mesh), white (texture), silence (sound). Stable for the engine
// process lifetime, so safe to store in state/components. Scenes refer to assets by path.
typedef struct VibeMesh { uint32_t id; } VibeMesh;
typedef struct VibeTexture { uint32_t id; } VibeTexture;
typedef struct VibeSound { uint32_t id; } VibeSound;

typedef uint32_t VibeActionId;    // FNV-1a of the action name in assets/config/input.json
typedef uint32_t VibeComponentId; // FNV-1a of the component type name, e.g. "Transform"

typedef enum VibeLogLevel { VIBE_LOG_DEBUG = 0, VIBE_LOG_INFO = 1, VIBE_LOG_WARN = 2, VIBE_LOG_ERROR = 3 } VibeLogLevel;

// ---- Reflection -------------------------------------------------------------------------------
typedef enum VibeFieldType {
    VIBE_FIELD_F32 = 1,
    VIBE_FIELD_I32,
    VIBE_FIELD_U32,
    VIBE_FIELD_U64,
    VIBE_FIELD_BOOL,
    VIBE_FIELD_VEC2,
    VIBE_FIELD_VEC3,
    VIBE_FIELD_QUAT,
    VIBE_FIELD_COLOR,
    VIBE_FIELD_ENTITY,
    VIBE_FIELD_MESH,
    VIBE_FIELD_TEXTURE,
    VIBE_FIELD_SOUND,
    VIBE_FIELD_STRING, // char[N], NUL-terminated
    VIBE_FIELD_BYTES,  // opaque POD (e.g. an RNG); migrated only if the size matches
} VibeFieldType;

typedef struct VibeFieldDesc {
    const char* name;
    VibeFieldType type;
    uint32_t offset;
    uint32_t size;       // total bytes (element size * count)
    uint32_t count;      // array length; 1 for scalars
    const char* enum_names; // U32 enums: "static|dynamic|kinematic" (scenes may use the names); else NULL
} VibeFieldDesc;

typedef struct VibeTypeDesc {
    const char* name;
    uint32_t size;
    uint32_t align;
    const VibeFieldDesc* fields;
    uint32_t field_count;
    const void* defaults; // pointer to a default-constructed instance (size bytes)
} VibeTypeDesc;

// ---- Built-in components (rendered / simulated by the engine) ---------------------------------
typedef struct VibeTransform {
    VibeVec3 position;
    VibeQuat rotation;
    VibeVec3 scale;
} VibeTransform;

// 2D sprite drawn as a quad in the XY plane at Transform.position (size scaled by Transform.scale).
typedef struct VibeSprite {
    VibeTexture texture;
    VibeVec2 size;
    VibeColor color;
    VibeVec2 uv_min, uv_max; // equal => full texture
    int32_t order;           // draw order among sprites (low first)
} VibeSprite;

typedef struct VibeMeshRenderer {
    VibeMesh mesh;
    VibeTexture texture;
    VibeColor color;
    float emissive; // 0..1: how much the surface ignores lighting
    bool cast_shadows;
    bool visible;
} VibeMeshRenderer;

typedef struct VibeCamera {
    float fov_y_deg;
    float near_plane;
    float far_plane;
    float ortho_height; // > 0 => orthographic with this many world units visible vertically
    float fog_density;  // exponential-squared distance fog toward the clear color (0 = off)
    bool active;        // the first active camera (lowest entity index) renders
} VibeCamera;

typedef struct VibeDirectionalLight {
    VibeVec3 direction; // direction the light travels
    VibeColor color;
    float intensity;
    VibeColor ambient;
    float shadow_extent; // half-size (world units) of the shadow-casting area around the camera target
} VibeDirectionalLight;

typedef enum VibeMotionType { VIBE_MOTION_STATIC = 0, VIBE_MOTION_DYNAMIC = 1, VIBE_MOTION_KINEMATIC = 2 } VibeMotionType;
typedef enum VibeShapeType { VIBE_SHAPE_BOX = 0, VIBE_SHAPE_SPHERE = 1, VIBE_SHAPE_CAPSULE = 2 } VibeShapeType;

// Physics body (Jolt). Shape is in local space and is NOT scaled by Transform.scale.
// Editing Transform or linear/angular_velocity from game code teleports / sets velocity.
typedef struct VibeRigidBody {
    uint32_t motion; // VibeMotionType
    uint32_t shape;  // VibeShapeType
    VibeVec3 half_extents; // box
    float radius;          // sphere, capsule
    float half_height;     // capsule cylinder half height
    float mass;            // dynamic only; <= 0 => computed from density 1000
    float friction;
    float restitution;
    VibeVec3 linear_velocity;
    VibeVec3 angular_velocity;
    bool is_sensor; // reports contacts but does not collide
} VibeRigidBody;

// Kinematic capsule character (Jolt CharacterVirtual). Game sets velocity.x/z each tick (and
// velocity.y to jump); the engine applies gravity, collides, and writes back position/on_ground.
typedef struct VibeCharacterController {
    float radius;
    float half_height;
    float max_slope_deg;
    float gravity_scale;
    VibeVec3 velocity;
    bool on_ground; // output
} VibeCharacterController;

// Plays a skeletal animation clip of the entity's MeshRenderer mesh (a skinned glTF). The engine
// advances `time` every tick (deterministic); rendering poses the mesh from clip + time.
typedef struct VibeAnimator {
    char clip[32]; // clip name from the glTF; "" => rest pose
    float time;    // seconds into the clip
    float speed;   // playback rate (1 = normal)
    bool loop;
    bool playing;  // set false by the engine when a non-looping clip ends
} VibeAnimator;

// ---- Queries / events -------------------------------------------------------------------------
typedef struct VibeRayHit {
    VibeEntity entity;
    VibeVec3 point;
    VibeVec3 normal;
    float distance;
} VibeRayHit;

typedef struct VibeContact {
    VibeEntity a, b;
    VibeVec3 point;
    VibeVec3 normal; // from a to b
} VibeContact;

// Mouse/touch pointer in virtual-resolution pixels (same space as draw_rect/draw_text).
// Sampled once per tick like actions; scenarios and the debug server can drive it.
typedef struct VibePointer {
    VibeVec2 position;
    bool down;     // button held this tick
    bool pressed;  // went down this tick
    bool released; // went up this tick
} VibePointer;

typedef struct VibeFrameInfo {
    uint64_t tick; // index of the tick being simulated (0-based)
    double dt;     // fixed timestep in seconds
    double time;   // tick * dt
    int32_t width, height; // virtual resolution (for UI hit-testing in update)
} VibeFrameInfo;

typedef struct VibeRenderInfo {
    uint64_t tick;
    float alpha; // interpolation factor between previous and current tick
    int32_t width, height; // virtual resolution
} VibeRenderInfo;

typedef struct VibeInitInfo {
    uint64_t seed;
    const char* scene; // scene override from a scenario/CLI, or NULL => use the game's default
} VibeInitInfo;

// ---- Engine -> game function table ------------------------------------------------------------
// Component pointers returned by add/get stay valid until the next add/remove of that component
// type or entity destruction. Re-fetch after structural changes.
typedef struct VibeEngineAPI {
    uint32_t api_version;
    void (*log)(VibeLogLevel level, const char* message);

    // input
    bool (*action_down)(VibeActionId action);
    bool (*action_pressed)(VibeActionId action);
    bool (*action_released)(VibeActionId action);

    // assets (paths relative to assets/; meshes also accept "builtin:cube|sphere|plane|capsule")
    VibeTexture (*load_texture)(const char* path);
    VibeMesh (*load_mesh)(const char* path);
    VibeSound (*load_sound)(const char* path);

    // world
    VibeEntity (*create_entity)(const char* name); // name may be NULL
    void (*destroy_entity)(VibeEntity e);
    bool (*is_alive)(VibeEntity e);
    VibeEntity (*find_entity)(const char* name); // first alive entity with that name, or 0
    const char* (*entity_name)(VibeEntity e);    // "" if unnamed
    void* (*add_component)(VibeEntity e, VibeComponentId type); // returns existing if present
    void* (*get_component)(VibeEntity e, VibeComponentId type);
    bool (*remove_component)(VibeEntity e, VibeComponentId type);
    // Entities having all `count` components, ascending by index. Returns the total match count
    // (may exceed cap; only cap are written).
    uint32_t (*query)(const VibeComponentId* types, uint32_t count, VibeEntity* out, uint32_t cap);
    bool (*load_scene)(const char* path); // destroys all entities, then loads (adds to world)
    VibeEntity (*spawn_prefab)(const char* path, const char* name);

    // physics
    bool (*raycast)(VibeVec3 origin, VibeVec3 direction, float max_distance, VibeRayHit* hit);
    uint32_t (*contacts)(VibeContact* out, uint32_t cap); // contacts begun during the previous tick
    void (*apply_impulse)(VibeEntity e, VibeVec3 impulse);

    // audio
    void (*play_sound)(VibeSound sound, float volume);

    // animation
    float (*animation_duration)(VibeMesh mesh, const char* clip); // seconds, or -1 if unknown

    // pointer + text metrics (for UI)
    void (*pointer)(VibePointer* out);
    VibeVec2 (*measure_text)(const char* text, float scale); // pixel size draw_text would cover

    // immediate-mode drawing (call from render)
    void (*set_clear_color)(VibeColor color);
    void (*draw_text)(VibeVec2 position, float scale, VibeColor color, const char* text); // screen px, top-left
    void (*draw_rect)(VibeVec2 position, VibeVec2 size, VibeColor color, VibeTexture texture); // screen px
    void (*debug_line)(VibeVec3 a, VibeVec3 b, VibeColor color); // world space, depth tested
} VibeEngineAPI;

// ---- Game -> engine exports -------------------------------------------------------------------
typedef struct VibeGameExports {
    uint32_t api_version; // must equal VIBE_ENGINE_API_VERSION
    const char* name;
    const VibeTypeDesc* state_type;          // the game's global state struct
    const VibeTypeDesc* const* components;   // game-defined component types
    uint32_t component_count;

    // First launch, F6 reset, or scenario start: state is default-initialized, world is empty.
    void (*init)(void* state, const VibeEngineAPI* api, const VibeInitInfo* info);
    // After a hot reload (state and world were kept/migrated). Re-acquire derived data.
    void (*on_reload)(void* state, const VibeEngineAPI* api);
    // One fixed tick. Must be deterministic given state + world + input.
    void (*update)(void* state, const VibeEngineAPI* api, const VibeFrameInfo* frame);
    // Immediate-mode extras (HUD, debug lines). Components render automatically.
    void (*render)(const void* state, const VibeEngineAPI* api, const VibeRenderInfo* info);
} VibeGameExports;

typedef const VibeGameExports* (*VibeGetGameExportsFn)(void);

#ifdef __cplusplus
}
#endif
