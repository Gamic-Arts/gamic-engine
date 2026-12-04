// Skeletal animation data from glTF: skin (joints + inverse bind matrices), clips (TRS channels),
// and CPU pose evaluation producing per-joint skinning matrices for the GPU.
#pragma once

#include <gamic/math.h>

#include <cstdint>
#include <string>
#include <vector>

namespace gamic {

constexpr int kMaxJoints = 128;

struct SkinnedVertex
{
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
    uint8_t joints[4];
    float weights[4];
    uint8_t color[4]; // glTF COLOR_0 as RGBA8 (white when the mesh has none)
};

constexpr int kMaxMorphs = 8; // morph target weights per draw (MeshRenderer.morph)

struct SkinnedMeshData
{
    std::vector<SkinnedVertex> vertices;
    std::vector<uint32_t> indices;
    // glTF morph targets (POSITION deltas), target-major: morphs[k * vertices.size() + v]; primitives
    // without targets contribute zeros. The first kMaxMorphs targets are kept.
    std::vector<Vec3> morphs;
    uint32_t morph_targets = 0;
};

struct Joint
{
    std::string name;
    int parent = -1; // index into Skeleton::joints, -1 = root joint
    Mat4 base;       // world transform of non-joint ancestors (roots only; identity otherwise)
    Mat4 inverse_bind;
    Vec3 t;
    Quat r;
    Vec3 s{1, 1, 1};
    // spring bone (glTF node extras "gamic_spring": {"stiffness", "gravity", "drag"}; VRM 0 springs): after
    // the clip, the joint turns so its tail (its first child, else 7 cm on along its parent's direction) lags
    // behind
    bool spring = false;
    float stiffness = 1, gravity = 0, drag = 0.4f;
    int child = -1;
};

struct AnimChannel
{
    enum Path
    {
        Translation,
        Rotation,
        Scale
    } path = Translation;
    enum Interp
    {
        Linear,
        Step,
        Cubic
    } interp = Linear;
    int joint = 0;
    std::vector<float> times;
    std::vector<float> values; // 3 (T/S) or 4 (R) floats per key; x3 for cubic (in, value, out)
};

struct AnimClip
{
    std::string name;
    float duration = 0;
    std::vector<AnimChannel> channels;
};

struct Skeleton
{
    std::vector<Joint> joints;
    std::vector<int> order; // parents before children
    std::vector<AnimClip> clips;
    bool has_springs = false;
    const AnimClip* clip(const std::string& name) const;
    int joint(const char* name) const; // index by name, -1 if none
    std::string clip_names() const;
};

// Fills `out` with joints.size() skinning matrices (global * inverse_bind) for `clip` at `time`
// (clip may be null => rest pose). Time is clamped to [0, duration].
// A crossfade: the clip fading out, its time, and the new clip's weight (1 = only the new clip).
struct PoseFade
{
    const AnimClip* from = nullptr;
    float from_time = 0;
    float weight = 1;
};
// Two-bone IK after the clip: `end` (a hand, a foot) reaches `target` with its middle joint bending toward
// `hint` (both in the mesh's space), bone lengths kept, blended by weight (LimbIK, game_api.h).
struct IkChain
{
    int end = -1;
    Vec3 target, hint;
    float weight = 0;
};
struct PoseIk
{
    const IkChain* chains = nullptr;
    int count = 0;
    std::vector<Mat4>* animated = nullptr; // if set: the globals before the IK (what the clip posed)
};
void evaluate_pose(const Skeleton& skeleton, const AnimClip* clip, float time, std::vector<Mat4>& out,
                   std::vector<Mat4>* globals = nullptr, const PoseFade& fade = {},
                   const PoseIk& ik = {}); // globals: each joint's mesh-space pose

// Spring bones carry state between frames (their tails, in world space), per drawn entity.
struct SpringState
{
    std::vector<Vec3> tail, prev;
    bool ready = false;
};
// evaluate_pose plus the skeleton's spring joints, simulated for `dt` seconds in world space (`model` is the
// entity's matrix, so walking swings them). Render-only: never feeds back into the simulation.
void evaluate_pose_springs(const Skeleton& skeleton, const AnimClip* clip, float time, const Mat4& model,
                           float dt, SpringState& state, std::vector<Mat4>& out,
                           std::vector<Mat4>* globals = nullptr, const PoseFade& fade = {},
                           const PoseIk& ik = {});

// Loads a glTF whose first skinned primitive defines the mesh. `skinned` is false (and nothing is
// written) if the file has no skin; callers then use the static loader.
bool load_gltf_skinned(const std::string& path, SkinnedMeshData& mesh, Skeleton& skeleton, bool* skinned,
                       std::string* error);

} // namespace gamic
