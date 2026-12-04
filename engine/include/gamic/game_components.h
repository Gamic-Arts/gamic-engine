// game_components.h — the built-in components the engine simulates and renders (Transform, MeshRenderer,
// RigidBody, ...), as plain C structs. Part of game_api.h (include that); their reflection is in game.h.
#pragma once

#include <gamic/game_types.h>

#ifdef __cplusplus
extern "C"
{
#endif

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

#ifdef __cplusplus
}
#endif
