// Skeletal poses: sampling clips, crossfades, two-bone IK and spring bones, producing the skinning matrices
// the GPU uses (see skeleton.h; loading from glTF: skeleton_gltf.cpp).
#include "assets/skeleton.h"

#include <algorithm>
#include <cmath>

namespace gamic {
namespace {

constexpr float kMaxSpringStep = 1.0f / 20; // s: longer frames are simulated as this, so springs stay stable
constexpr float kDefaultSpringTail = 0.07f; // m: a spring joint without children gets a tail this long

Quat slerp(Quat a, Quat b, float t)
{
    float alignment = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (alignment < 0)
    {
        b = {-b.x, -b.y, -b.z, -b.w}; // the shorter way round
        alignment = -alignment;
    }
    if (alignment > 0.9995f)
    {
        return nlerp(a, b, t);
    }
    const float angle = std::acos(std::clamp(alignment, -1.0f, 1.0f));
    const float sine = std::sin(angle);
    const float weight_a = std::sin((1 - t) * angle) / sine;
    const float weight_b = std::sin(t * angle) / sine;
    return normalize({a.x * weight_a + b.x * weight_b, a.y * weight_a + b.y * weight_b,
                      a.z * weight_a + b.z * weight_b, a.w * weight_a + b.w * weight_b});
}

// The key index and blend fraction so that times[key] <= time <= times[key + 1].
void find_key(const std::vector<float>& times, float time, size_t& key, float& fraction)
{
    fraction = 0;
    if (times.size() < 2 || time <= times.front())
    {
        key = 0;
        return;
    }
    if (time >= times.back())
    {
        key = times.size() - 1;
        return;
    }
    auto it = std::upper_bound(times.begin(), times.end(), time);
    key = static_cast<size_t>(it - times.begin()) - 1;
    const float span = times[key + 1] - times[key];
    fraction = span > 0 ? (time - times[key]) / span : 0.0f;
}

void sample(const AnimChannel& channel, float time, Joint& joint)
{
    if (channel.times.empty())
    {
        return;
    }
    const int width = channel.path == AnimChannel::Rotation ? 4 : 3;
    const bool cubic = channel.interp == AnimChannel::Cubic;
    const int stride = cubic ? 3 * width : width;
    const int offset = cubic ? width : 0; // cubic keys are (in-tangent, value, out-tangent): use the value
    size_t key = 0;
    float fraction = 0;
    find_key(channel.times, time, key, fraction);
    if (channel.interp == AnimChannel::Step)
    {
        fraction = 0;
    }
    const float* from = &channel.values[key * stride + offset];
    const float* next = key + 1 < channel.times.size() ? &channel.values[(key + 1) * stride + offset] : from;
    if (channel.path == AnimChannel::Rotation)
    {
        joint.rotation =
            slerp({from[0], from[1], from[2], from[3]}, {next[0], next[1], next[2], next[3]}, fraction);
        return;
    }
    const Vec3 value = lerp(Vec3{from[0], from[1], from[2]}, Vec3{next[0], next[1], next[2]}, fraction);
    (channel.path == AnimChannel::Translation ? joint.translation : joint.scale) = value;
}

// The rotation part of a matrix (columns normalized, so scale is tolerated).
Quat quat_from_mat(const Mat4& matrix)
{
    const Vec3 x = normalize_or_zero(transform_dir(matrix, {1, 0, 0}));
    const Vec3 y = normalize_or_zero(transform_dir(matrix, {0, 1, 0}));
    const Vec3 z = normalize_or_zero(transform_dir(matrix, {0, 0, 1}));
    const float trace = x.x + y.y + z.z;
    Quat rotation;
    if (trace > 0)
    {
        const float scale = std::sqrt(trace + 1) * 2;
        rotation = {(y.z - z.y) / scale, (z.x - x.z) / scale, (x.y - y.x) / scale, .25f * scale};
    }
    else if (x.x > y.y && x.x > z.z)
    {
        const float scale = std::sqrt(1 + x.x - y.y - z.z) * 2;
        rotation = {.25f * scale, (y.x + x.y) / scale, (z.x + x.z) / scale, (y.z - z.y) / scale};
    }
    else if (y.y > z.z)
    {
        const float scale = std::sqrt(1 + y.y - x.x - z.z) * 2;
        rotation = {(y.x + x.y) / scale, .25f * scale, (z.y + y.z) / scale, (z.x - x.z) / scale};
    }
    else
    {
        const float scale = std::sqrt(1 + z.z - x.x - y.y) * 2;
        rotation = {(z.x + x.z) / scale, (z.y + y.z) / scale, .25f * scale, (x.y - y.x) / scale};
    }
    return normalize(rotation);
}

Quat conjugate(Quat rotation)
{
    return {-rotation.x, -rotation.y, -rotation.z, rotation.w};
}

// The shortest rotation turning direction a onto direction b.
Quat from_to(Vec3 a, Vec3 b)
{
    a = normalize_or_zero(a);
    b = normalize_or_zero(b);
    const float alignment = dot(a, b);
    if (alignment < -0.9999f)
    {
        // opposite: any axis across them will do
        Vec3 axis = normalize_or_zero(cross({1, 0, 0}, a));
        if (length(axis) < 1e-3f)
        {
            axis = normalize_or_zero(cross({0, 1, 0}, a));
        }
        return quat_axis_angle(axis, 3.14159265f);
    }
    const Vec3 axis = cross(a, b);
    return normalize(Quat{axis.x, axis.y, axis.z, 1 + alignment});
}

std::vector<Joint> sample_clip(const Skeleton& skeleton, const AnimClip& clip, float time)
{
    std::vector<Joint> pose = skeleton.joints;
    const float clamped = std::clamp(time, 0.0f, clip.duration);
    for (const AnimChannel& channel : clip.channels)
    {
        sample(channel, clamped, pose[channel.joint]);
    }
    return pose;
}

// The local joint poses of clip at time, crossfaded from fade.from (lerp translation and scale, nlerp
// rotation).
std::vector<Joint> sample_pose(const Skeleton& skeleton, const AnimClip* clip, float time,
                               const PoseFade& fade)
{
    std::vector<Joint> pose = clip ? sample_clip(skeleton, *clip, time) : skeleton.joints;
    if (fade.from && fade.weight < 1)
    {
        const std::vector<Joint> old = sample_clip(skeleton, *fade.from, fade.from_time);
        const float weight = std::clamp(fade.weight, 0.0f, 1.0f);
        for (size_t i = 0; i < pose.size(); ++i)
        {
            pose[i].translation = old[i].translation + (pose[i].translation - old[i].translation) * weight;
            pose[i].scale = old[i].scale + (pose[i].scale - old[i].scale) * weight;
            pose[i].rotation = nlerp(old[i].rotation, pose[i].rotation, weight);
        }
    }
    return pose;
}

Mat4 local_matrix(const Joint& joint)
{
    return mat4_trs(joint.translation, normalize(joint.rotation), joint.scale);
}

// The globals of a pose (mesh space), parents before children.
void pose_globals(const Skeleton& skeleton, const std::vector<Joint>& pose, std::vector<Mat4>& global)
{
    global.resize(pose.size());
    for (int i : skeleton.order)
    {
        const Joint& joint = pose[i];
        global[i] = (joint.parent >= 0 ? global[joint.parent] : joint.base) * local_matrix(joint);
    }
}

Vec3 joint_position(const std::vector<Mat4>& global, int joint)
{
    return {global[joint].at(0, 3), global[joint].at(1, 3), global[joint].at(2, 3)};
}

// Rotates a joint by delta in mesh space (changing its local rotation), then recomputes the globals.
void turn_joint(const Skeleton& skeleton, std::vector<Joint>& pose, std::vector<Mat4>& global, int joint,
                Quat delta)
{
    const Mat4& parent = pose[joint].parent >= 0 ? global[pose[joint].parent] : pose[joint].base;
    const Quat parent_rotation = quat_from_mat(parent);
    const Quat turned = normalize(delta * quat_from_mat(global[joint]));
    pose[joint].rotation = normalize(conjugate(parent_rotation) * turned);
    pose_globals(skeleton, pose, global);
}

// Solves one chain: the end joint toward the target, the middle joint bending toward the hint.
void solve_chain(const Skeleton& skeleton, std::vector<Joint>& pose, std::vector<Mat4>& global,
                 const IkChain& chain)
{
    const float weight = std::clamp(chain.weight, 0.0f, 1.0f);
    if (weight <= 0.001f || chain.end < 0 || chain.end >= static_cast<int>(pose.size()))
    {
        return;
    }
    const int middle = pose[chain.end].parent;
    const int root = middle >= 0 ? pose[middle].parent : -1;
    if (root < 0)
    {
        return;
    }
    const Vec3 root_pos = joint_position(global, root);
    const Vec3 middle_pos = joint_position(global, middle);
    const Vec3 end_pos = joint_position(global, chain.end);
    const Vec3 target = end_pos + (chain.target - end_pos) * weight;
    const float upper_length = length(middle_pos - root_pos);
    const float lower_length = length(end_pos - middle_pos);
    const Vec3 reach = target - root_pos;
    if (dot(reach, reach) < 1e-8f || upper_length < 1e-4f || lower_length < 1e-4f)
    {
        return;
    }
    // the distance the chain can actually span, and the plane it bends in
    const float distance = std::clamp(length(reach), std::fabs(upper_length - lower_length) + 1e-4f,
                                      upper_length + lower_length - 1e-4f);
    const Vec3 axis = normalize_or_zero(reach);
    auto off_axis = [&](Vec3 offset)
    {
        return offset - axis * dot(offset, axis);
    };
    Vec3 bend = off_axis(chain.hint - root_pos);
    if (dot(bend, bend) < 1e-8f)
    {
        bend = off_axis(middle_pos - root_pos);
    }
    if (dot(bend, bend) < 1e-8f)
    {
        return;
    }
    // law of cosines: how far along the axis the middle joint sits, and how far out toward the bend
    const float along =
        (upper_length * upper_length - lower_length * lower_length + distance * distance) / (2 * distance);
    const float out = std::sqrt(std::max(0.0f, upper_length * upper_length - along * along));
    const Vec3 wanted_middle =
        middle_pos + (root_pos + axis * along + normalize_or_zero(bend) * out - middle_pos) * weight;
    turn_joint(skeleton, pose, global, root, from_to(middle_pos - root_pos, wanted_middle - root_pos));
    turn_joint(skeleton, pose, global, middle,
               from_to(joint_position(global, chain.end) - joint_position(global, middle),
                       root_pos + axis * distance - joint_position(global, middle)));
}

// Two-bone IK (MaidWF's CharClip.TwoBone) for each chain, blended by its weight. Rotations change in the
// pose's local frames; globals are recomputed.
void apply_ik(const Skeleton& skeleton, std::vector<Joint>& pose, std::vector<Mat4>& global, const PoseIk& ik)
{
    for (int i = 0; i < ik.count; ++i)
    {
        solve_chain(skeleton, pose, global, ik.chains[i]);
    }
}

// Moves a spring joint's tail one step and turns the joint toward it (VRMSpringBoneLogic: inertia less drag,
// stiffness toward the animated direction, gravity; the bone keeps its length).
void step_spring(const std::vector<Joint>& pose, int index, const Mat4& parent_world, float dt,
                 SpringState& state, Joint& joint)
{
    // the bone's axis toward its tail, in its local frame
    Vec3 axis = joint.child >= 0 ? pose[joint.child].translation : Vec3{0, kDefaultSpringTail, 0};
    const float bone_length = length(axis) * length(transform_dir(parent_world, normalize_or_zero(axis)));
    axis = normalize_or_zero(axis);
    const Vec3 head = transform_point(parent_world, joint.translation);
    const Quat parent_rotation = quat_from_mat(parent_world);
    const Quat rest = normalize(parent_rotation * normalize(joint.rotation));
    const Vec3 rest_dir = rotate(rest, axis);
    if (!state.ready)
    {
        state.tail[index] = state.previous[index] = head + rest_dir * bone_length;
    }
    Vec3 next = state.tail[index] + (state.tail[index] - state.previous[index]) * (1 - joint.drag) +
                rest_dir * (joint.stiffness * dt) + Vec3{0, -1, 0} * (joint.gravity * dt);
    next = head + normalize_or_zero(next - head) * bone_length;
    state.previous[index] = state.tail[index];
    state.tail[index] = next;
    const Quat world_rotation = normalize(from_to(rest_dir, next - head) * rest);
    joint.rotation = normalize(conjugate(parent_rotation) * world_rotation);
}

// The skinning matrices of a posed skeleton, after IK, and the globals the caller asked for.
void finish_pose(const Skeleton& skeleton, std::vector<Joint>& pose, std::vector<Mat4>& global,
                 std::vector<Mat4>& out, std::vector<Mat4>* globals, const PoseIk& ik)
{
    if (ik.animated)
    {
        *ik.animated = global;
    }
    if (ik.count)
    {
        apply_ik(skeleton, pose, global, ik);
    }
    out.resize(pose.size());
    for (size_t i = 0; i < pose.size(); ++i)
    {
        out[i] = global[i] * pose[i].inverse_bind;
    }
    if (globals)
    {
        *globals = std::move(global);
    }
}

} // namespace

const AnimClip* Skeleton::clip(const std::string& name) const
{
    for (const AnimClip& candidate : clips)
    {
        if (candidate.name == name)
        {
            return &candidate;
        }
    }
    return nullptr;
}

std::string Skeleton::clip_names() const
{
    std::string names;
    for (const AnimClip& entry : clips)
    {
        names += (names.empty() ? "" : ", ") + entry.name;
    }
    return names;
}

int Skeleton::joint(const char* name) const
{
    for (size_t i = 0; i < joints.size(); ++i)
    {
        if (joints[i].name == name)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void evaluate_pose_springs(const Skeleton& skeleton, const AnimClip* clip, float time,
                           const SpringFrame& frame, std::vector<Mat4>& out, std::vector<Mat4>* globals,
                           const PoseFade& fade, const PoseIk& ik)
{
    SpringState& state = *frame.state;
    std::vector<Joint> pose = sample_pose(skeleton, clip, time, fade);
    const size_t count = pose.size();
    if (state.tail.size() != count)
    {
        state = SpringState{std::vector<Vec3>(count), std::vector<Vec3>(count), false};
    }
    const float dt = std::clamp(frame.dt, 0.0f, kMaxSpringStep);
    std::vector<Mat4> global(count);
    for (int i : skeleton.order)
    {
        Joint& joint = pose[i];
        const Mat4 parent = joint.parent >= 0 ? global[joint.parent] : joint.base;
        if (joint.spring)
        {
            step_spring(pose, i, frame.model * parent, dt, state, joint);
        }
        global[i] = parent * local_matrix(joint);
    }
    state.ready = true;
    finish_pose(skeleton, pose, global, out, globals, ik);
}

void evaluate_pose(const Skeleton& skeleton, const AnimClip* clip, float time, std::vector<Mat4>& out,
                   std::vector<Mat4>* globals, const PoseFade& fade, const PoseIk& ik)
{
    std::vector<Joint> pose = sample_pose(skeleton, clip, time, fade);
    std::vector<Mat4> global;
    pose_globals(skeleton, pose, global);
    finish_pose(skeleton, pose, global, out, globals, ik);
}

} // namespace gamic
