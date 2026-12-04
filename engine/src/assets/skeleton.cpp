#include "assets/skeleton.h"

#include <cgltf.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

namespace gamic {
namespace {

Mat4 mat_from(const float* m16)
{
    Mat4 m;
    for (int i = 0; i < 16; ++i)
    {
        m.m[i] = m16[i];
    }
    return m;
}

Quat slerp(Quat a, Quat b, float t)
{
    float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (d < 0)
    {
        b = {-b.x, -b.y, -b.z, -b.w}, d = -d;
    }
    if (d > 0.9995f)
    {
        return nlerp(a, b, t);
    }
    float th = std::acos(std::clamp(d, -1.0f, 1.0f)), s = std::sin(th);
    float wa = std::sin((1 - t) * th) / s, wb = std::sin(t * th) / s;
    return normalize({a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb});
}

// Returns key index k and blend factor so that times[k] <= time <= times[k+1].
void find_key(const std::vector<float>& times, float time, size_t& k, float& f)
{
    if (times.size() < 2 || time <= times.front())
    {
        k = 0, f = 0;
        return;
    }
    if (time >= times.back())
    {
        k = times.size() - 1, f = 0;
        return;
    }
    auto it = std::upper_bound(times.begin(), times.end(), time);
    k = static_cast<size_t>(it - times.begin()) - 1;
    float span = times[k + 1] - times[k];
    f = span > 0 ? (time - times[k]) / span : 0.0f;
}

void sample(const AnimChannel& ch, float time, Joint& j)
{
    if (ch.times.empty())
    {
        return;
    }
    const int n = ch.path == AnimChannel::Rotation ? 4 : 3;
    const int stride = ch.interp == AnimChannel::Cubic ? 3 * n : n;
    const int off = ch.interp == AnimChannel::Cubic ? n : 0; // cubic: use the value, not tangents
    size_t k;
    float f;
    find_key(ch.times, time, k, f);
    if (ch.interp == AnimChannel::Step)
    {
        f = 0;
    }
    const float* a = &ch.values[k * stride + off];
    const float* b = k + 1 < ch.times.size() ? &ch.values[(k + 1) * stride + off] : a;
    if (ch.path == AnimChannel::Rotation)
    {
        j.r = slerp({a[0], a[1], a[2], a[3]}, {b[0], b[1], b[2], b[3]}, f);
    }
    else
    {
        Vec3 v = lerp(Vec3{a[0], a[1], a[2]}, Vec3{b[0], b[1], b[2]}, f);
        (ch.path == AnimChannel::Translation ? j.t : j.s) = v;
    }
}

} // namespace

const AnimClip* Skeleton::clip(const std::string& name) const
{
    for (const auto& c : clips)
    {
        if (c.name == name)
        {
            return &c;
        }
    }
    return nullptr;
}

std::string Skeleton::clip_names() const
{
    std::string s;
    for (const auto& c : clips)
    {
        s += (s.empty() ? "" : ", ") + c.name;
    }
    return s;
}

namespace {
Quat quat_from_mat(const Mat4& m)
{
    // rotation part (columns normalised: tolerates scale)
    Vec3 x = normalize_or_zero(transform_dir(m, {1, 0, 0})),
         y = normalize_or_zero(transform_dir(m, {0, 1, 0})),
         z = normalize_or_zero(transform_dir(m, {0, 0, 1}));
    float tr = x.x + y.y + z.z;
    Quat q;
    if (tr > 0)
    {
        float s = std::sqrt(tr + 1) * 2;
        q = {(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, .25f * s};
    }
    else if (x.x > y.y && x.x > z.z)
    {
        float s = std::sqrt(1 + x.x - y.y - z.z) * 2;
        q = {.25f * s, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s};
    }
    else if (y.y > z.z)
    {
        float s = std::sqrt(1 + y.y - x.x - z.z) * 2;
        q = {(y.x + x.y) / s, .25f * s, (z.y + y.z) / s, (z.x - x.z) / s};
    }
    else
    {
        float s = std::sqrt(1 + z.z - x.x - y.y) * 2;
        q = {(z.x + x.z) / s, (z.y + y.z) / s, .25f * s, (x.y - y.x) / s};
    }
    return normalize(q);
}
Quat conj(Quat q)
{
    return {-q.x, -q.y, -q.z, q.w};
}
Quat from_to(Vec3 a, Vec3 b)
{
    // shortest arc
    a = normalize_or_zero(a), b = normalize_or_zero(b);
    float d = dot(a, b);
    if (d < -0.9999f)
    {
        Vec3 axis = normalize_or_zero(cross({1, 0, 0}, a));
        if (length(axis) < 1e-3f)
        {
            axis = normalize_or_zero(cross({0, 1, 0}, a));
        }
        return quat_axis_angle(axis, 3.14159265f);
    }
    Vec3 c = cross(a, b);
    return normalize(Quat{c.x, c.y, c.z, 1 + d});
}
} // namespace

// The local joint poses of `clip` at `time`, crossfaded from fade.from (lerp translation/scale, nlerp
// rotation).
static std::vector<Joint> sample_pose(const Skeleton& sk, const AnimClip* clip, float time,
                                      const PoseFade& fade)
{
    std::vector<Joint> pose = sk.joints;
    if (clip)
    {
        const float t = std::clamp(time, 0.0f, clip->duration);
        for (const auto& ch : clip->channels)
        {
            sample(ch, t, pose[ch.joint]);
        }
    }
    if (fade.from && fade.weight < 1)
    {
        std::vector<Joint> old = sk.joints;
        const float t = std::clamp(fade.from_time, 0.0f, fade.from->duration);
        for (const auto& ch : fade.from->channels)
        {
            sample(ch, t, old[ch.joint]);
        }
        const float w = std::clamp(fade.weight, 0.0f, 1.0f);
        for (size_t i = 0; i < pose.size(); ++i)
        {
            pose[i].t = old[i].t + (pose[i].t - old[i].t) * w;
            pose[i].s = old[i].s + (pose[i].s - old[i].s) * w;
            pose[i].r = nlerp(old[i].r, pose[i].r, w);
        }
    }
    return pose;
}

// The globals of a pose (mesh space), parents before children.
static void pose_globals(const Skeleton& sk, const std::vector<Joint>& pose, std::vector<Mat4>& global)
{
    global.resize(pose.size());
    for (int i : sk.order)
    {
        const Joint& j = pose[i];
        global[i] = (j.parent >= 0 ? global[j.parent] : j.base) * mat4_trs(j.t, normalize(j.r), j.s);
    }
}

// Two-bone IK (MaidWF's CharClip.TwoBone): the end joint to the target, the middle joint bending toward the
// hint, bone lengths kept, blended by the weight. Rotations are changed in the pose's local frames; globals
// recomputed.
static void apply_ik(const Skeleton& sk, std::vector<Joint>& pose, std::vector<Mat4>& global,
                     const PoseIk& ik)
{
    auto pos = [&](int i)
    {
        return Vec3{global[i].at(0, 3), global[i].at(1, 3), global[i].at(2, 3)};
    };
    auto turn = [&](int i, Quat delta) {   // rotate joint i by `delta` in mesh space
        const Mat4& parent = pose[i].parent >= 0 ? global[pose[i].parent] : pose[i].base;
        const Quat pr = quat_from_mat(parent), world = normalize(delta * quat_from_mat(global[i]));
        pose[i].r = normalize(conj(pr) * world);
        pose_globals(sk, pose, global);
    };
    for (int c = 0; c < ik.count; ++c)
    {
        const IkChain& ch = ik.chains[c];
        const float k = std::clamp(ch.weight, 0.0f, 1.0f);
        if (k <= 0.001f || ch.end < 0 || ch.end >= static_cast<int>(pose.size()))
        {
            continue;
        }
        const int fore = pose[ch.end].parent, upper = fore >= 0 ? pose[fore].parent : -1;
        if (upper < 0)
        {
            continue;
        }
        const Vec3 sh = pos(upper), el = pos(fore), wr = pos(ch.end);
        const Vec3 target = wr + (ch.target - wr) * k;
        const float l1 = length(el - sh), l2 = length(wr - el);
        const Vec3 v = target - sh;
        if (dot(v, v) < 1e-8f || l1 < 1e-4f || l2 < 1e-4f)
        {
            continue;
        }
        const float d = std::clamp(length(v), std::fabs(l1 - l2) + 1e-4f, l1 + l2 - 1e-4f);
        const Vec3 ax = normalize_or_zero(v);
        auto off_axis = [&](Vec3 p)
        {
            return p - ax * dot(p, ax);
        };
        Vec3 bend = off_axis(ch.hint - sh);
        if (dot(bend, bend) < 1e-8f)
        {
            bend = off_axis(el - sh);
        }
        if (dot(bend, bend) < 1e-8f)
        {
            continue;
        }
        const float along = (l1 * l1 - l2 * l2 + d * d) / (2 * d);
        const Vec3 want_el =
            el + (sh + ax * along +
                  normalize_or_zero(bend) * std::sqrt(std::max(0.0f, l1 * l1 - along * along)) - el) *
                     k;
        turn(upper, from_to(el - sh, want_el - sh));
        turn(fore, from_to(pos(ch.end) - pos(fore), sh + ax * d - pos(fore)));
    }
}

void evaluate_pose_springs(const Skeleton& sk, const AnimClip* clip, float time, const Mat4& model, float dt,
                           SpringState& st, std::vector<Mat4>& out, std::vector<Mat4>* globals,
                           const PoseFade& fade, const PoseIk& ik)
{
    std::vector<Joint> pose = sample_pose(sk, clip, time, fade);
    const size_t n = pose.size();
    if (st.tail.size() != n)
    {
        st = SpringState{std::vector<Vec3>(n), std::vector<Vec3>(n), false};
    }
    dt = std::clamp(dt, 0.0f, 1.0f / 20);
    std::vector<Mat4> global(n), world(n);
    for (int i : sk.order)
    {
        Joint& j = pose[i];
        const Mat4 parent = j.parent >= 0 ? global[j.parent] : j.base;
        if (j.spring)
        {
            // the bone's axis toward its tail, in its local frame
            Vec3 axis = j.child >= 0 ? pose[j.child].t : Vec3{0, 0.07f, 0};
            const float len = length(axis) * length(transform_dir(model * parent, normalize_or_zero(axis)));
            axis = normalize_or_zero(axis);
            const Mat4 pw = model * parent;
            const Vec3 head = transform_point(pw, j.t);
            const Quat prot = quat_from_mat(pw), rest = normalize(prot * normalize(j.r));
            const Vec3 rest_dir = rotate(rest, axis);
            if (!st.ready)
            {
                st.tail[i] = st.prev[i] = head + rest_dir * len;
            }
            // VRMSpringBoneLogic: inertia (less drag), stiffness toward the animated direction, gravity; keep
            // the length
            Vec3 next = st.tail[i] + (st.tail[i] - st.prev[i]) * (1 - j.drag) +
                        rest_dir * (j.stiffness * dt) + Vec3{0, -1, 0} * (j.gravity * dt);
            next = head + normalize_or_zero(next - head) * len;
            st.prev[i] = st.tail[i];
            st.tail[i] = next;
            const Quat world_rot = normalize(from_to(rest_dir, next - head) * rest);
            j.r = normalize(conj(prot) * world_rot);
        }
        global[i] = parent * mat4_trs(j.t, normalize(j.r), j.s);
    }
    st.ready = true;
    if (ik.animated)
    {
        *ik.animated = global;
    }
    if (ik.count)
    {
        apply_ik(sk, pose, global, ik);
    }
    out.resize(n);
    for (size_t i = 0; i < n; ++i)
    {
        out[i] = global[i] * pose[i].inverse_bind;
    }
    if (globals)
    {
        *globals = global;
    }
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

void evaluate_pose(const Skeleton& sk, const AnimClip* clip, float time, std::vector<Mat4>& out,
                   std::vector<Mat4>* globals, const PoseFade& fade, const PoseIk& ik)
{
    std::vector<Joint> pose = sample_pose(sk, clip, time, fade);
    std::vector<Mat4> global;
    pose_globals(sk, pose, global);
    if (ik.animated)
    {
        *ik.animated = global;
    }
    if (ik.count)
    {
        apply_ik(sk, pose, global, ik);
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

bool load_gltf_skinned(const std::string& path, SkinnedMeshData& mesh, Skeleton& sk, bool* skinned,
                       std::string* error)
{
    *skinned = false;
    cgltf_options options{};
    cgltf_data* data = nullptr;
    if (cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success)
    {
        if (error)
        {
            *error = "cannot parse glTF " + path;
        }
        return false;
    }
    struct Free
    {
        cgltf_data* d;
        ~Free() { cgltf_free(d); }
    } guard{data};
    if (cgltf_load_buffers(&options, data, path.c_str()) != cgltf_result_success)
    {
        if (error)
        {
            *error = "cannot load glTF buffers for " + path;
        }
        return false;
    }
    const cgltf_node* mesh_node = nullptr;
    for (cgltf_size i = 0; i < data->nodes_count && !mesh_node; ++i)
    {
        if (data->nodes[i].mesh && data->nodes[i].skin)
        {
            mesh_node = &data->nodes[i];
        }
    }
    if (!mesh_node)
    {
        return true; // not skinned
    }
    const cgltf_skin* skin = mesh_node->skin;
    if (skin->joints_count > static_cast<cgltf_size>(kMaxJoints))
    {
        if (error)
        {
            *error = path + ": skin has " + std::to_string(skin->joints_count) + " joints (max " +
                     std::to_string(kMaxJoints) + ")";
        }
        return false;
    }

    // ---- skeleton
    sk = {};
    auto joint_index = [&](const cgltf_node* n) -> int
    {
        for (cgltf_size i = 0; i < skin->joints_count; ++i)
        {
            if (skin->joints[i] == n)
            {
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    for (cgltf_size i = 0; i < skin->joints_count; ++i)
    {
        const cgltf_node* n = skin->joints[i];
        Joint j;
        j.name = n->name ? n->name : "joint" + std::to_string(i);
        j.parent = n->parent ? joint_index(n->parent) : -1;
        if (j.parent < 0 && n->parent)
        {
            float w[16];
            cgltf_node_transform_world(n->parent, w);
            j.base = mat_from(w);
        }
        if (n->has_translation)
        {
            j.t = {n->translation[0], n->translation[1], n->translation[2]};
        }
        if (n->has_rotation)
        {
            j.r = {n->rotation[0], n->rotation[1], n->rotation[2], n->rotation[3]};
        }
        if (n->has_scale)
        {
            j.s = {n->scale[0], n->scale[1], n->scale[2]};
        }
        if (skin->inverse_bind_matrices)
        {
            float m[16];
            cgltf_accessor_read_float(skin->inverse_bind_matrices, i, m, 16);
            j.inverse_bind = mat_from(m);
        }
        sk.joints.push_back(j);
    }
    for (cgltf_size i = 0; i < skin->joints_count; ++i)
    {
        // spring settings and the tail joint
        const cgltf_node* n = skin->joints[i];
        if (n->children_count > 0)
        {
            sk.joints[i].child = joint_index(n->children[0]);
        }
        const char* x = n->extras.data;
        if (!x || !std::strstr(x, "gamic_spring"))
        {
            continue;
        }
        try
        {
            const auto j = nlohmann::json::parse(x).at("gamic_spring");
            Joint& jt = sk.joints[i];
            jt.spring = true;
            sk.has_springs = true;
            jt.stiffness = j.value("stiffness", 1.0f);
            jt.gravity = j.value("gravity", 0.0f);
            jt.drag = j.value("drag", 0.4f);
        }
        catch (const std::exception& e)
        {
            if (error)
            {
                *error =
                    path + ": joint " + sk.joints[i].name + ": bad gamic_spring extras (" + e.what() + ")";
            }
            return false;
        }
    }
    std::vector<int> depth(sk.joints.size(), 0);
    for (size_t i = 0; i < sk.joints.size(); ++i)
    {
        for (int p = sk.joints[i].parent; p >= 0; p = sk.joints[p].parent)
        {
            ++depth[i];
        }
    }
    for (size_t i = 0; i < sk.joints.size(); ++i)
    {
        sk.order.push_back(static_cast<int>(i));
    }
    std::stable_sort(sk.order.begin(), sk.order.end(), [&](int a, int b) { return depth[a] < depth[b]; });

    // ---- clips
    for (cgltf_size ai = 0; ai < data->animations_count; ++ai)
    {
        const cgltf_animation& anim = data->animations[ai];
        AnimClip clip;
        clip.name = anim.name ? anim.name : "clip" + std::to_string(ai);
        for (cgltf_size ci = 0; ci < anim.channels_count; ++ci)
        {
            const cgltf_animation_channel& c = anim.channels[ci];
            int j = joint_index(c.target_node);
            if (j < 0 || c.target_path == cgltf_animation_path_type_weights)
            {
                continue;
            }
            AnimChannel ch;
            ch.joint = j;
            ch.path = c.target_path == cgltf_animation_path_type_rotation ? AnimChannel::Rotation
                      : c.target_path == cgltf_animation_path_type_scale  ? AnimChannel::Scale
                                                                          : AnimChannel::Translation;
            ch.interp = c.sampler->interpolation == cgltf_interpolation_type_step ? AnimChannel::Step
                        : c.sampler->interpolation == cgltf_interpolation_type_cubic_spline
                            ? AnimChannel::Cubic
                            : AnimChannel::Linear;
            const cgltf_accessor* in = c.sampler->input;
            const cgltf_accessor* out = c.sampler->output;
            ch.times.resize(in->count);
            for (cgltf_size k = 0; k < in->count; ++k)
            {
                cgltf_accessor_read_float(in, k, &ch.times[k], 1);
            }
            const int n = ch.path == AnimChannel::Rotation ? 4 : 3;
            ch.values.resize(out->count * static_cast<size_t>(n));
            for (cgltf_size k = 0; k < out->count; ++k)
            {
                cgltf_accessor_read_float(out, k, &ch.values[k * n], n);
            }
            if (!ch.times.empty())
            {
                clip.duration = std::max(clip.duration, ch.times.back());
            }
            clip.channels.push_back(std::move(ch));
        }
        sk.clips.push_back(std::move(clip));
    }

    // ---- geometry (all primitives of the skinned mesh, in mesh-node space)
    mesh = {};
    struct MorphPrim
    {
        uint32_t base, target;
        const cgltf_accessor* deltas;
    };
    std::vector<MorphPrim> morph_prims;
    for (cgltf_size pi = 0; pi < mesh_node->mesh->primitives_count; ++pi)
    {
        const cgltf_primitive& prim = mesh_node->mesh->primitives[pi];
        if (prim.type != cgltf_primitive_type_triangles)
        {
            continue;
        }
        const cgltf_accessor *pos = nullptr, *nrm = nullptr, *uv = nullptr, *jnt = nullptr, *wgt = nullptr,
                             *col = nullptr;
        for (cgltf_size a = 0; a < prim.attributes_count; ++a)
        {
            const cgltf_attribute& at = prim.attributes[a];
            if (at.type == cgltf_attribute_type_position)
            {
                pos = at.data;
            }
            else if (at.type == cgltf_attribute_type_normal)
            {
                nrm = at.data;
            }
            else if (at.type == cgltf_attribute_type_texcoord && at.index == 0)
            {
                uv = at.data;
            }
            else if (at.type == cgltf_attribute_type_joints && at.index == 0)
            {
                jnt = at.data;
            }
            else if (at.type == cgltf_attribute_type_weights && at.index == 0)
            {
                wgt = at.data;
            }
            else if (at.type == cgltf_attribute_type_color && at.index == 0)
            {
                col = at.data;
            }
        }
        if (!pos || !jnt || !wgt)
        {
            continue;
        }
        auto base = static_cast<uint32_t>(mesh.vertices.size());
        for (cgltf_size v = 0; v < pos->count; ++v)
        {
            SkinnedVertex sv{};
            float p[3] = {0, 0, 0}, n[3] = {0, 1, 0}, t[2] = {0, 0}, w[4] = {1, 0, 0, 0};
            cgltf_uint ji[4] = {0, 0, 0, 0};
            cgltf_accessor_read_float(pos, v, p, 3);
            if (nrm)
            {
                cgltf_accessor_read_float(nrm, v, n, 3);
            }
            if (uv)
            {
                cgltf_accessor_read_float(uv, v, t, 2);
            }
            cgltf_accessor_read_uint(jnt, v, ji, 4);
            cgltf_accessor_read_float(wgt, v, w, 4);
            float c[4] = {1, 1, 1, 1};
            if (col)
            {
                cgltf_accessor_read_float(col, v, c, col->type == cgltf_type_vec3 ? 3 : 4);
            }
            for (int k = 0; k < 4; ++k)
            {
                sv.color[k] = static_cast<uint8_t>(std::lround(std::clamp(c[k], 0.0f, 1.0f) * 255.0f));
            }
            float sum = w[0] + w[1] + w[2] + w[3];
            for (int k = 0; k < 4; ++k)
            {
                sv.joints[k] = static_cast<uint8_t>(std::min<cgltf_uint>(ji[k], kMaxJoints - 1));
                sv.weights[k] = sum > 0 ? w[k] / sum : (k == 0 ? 1.0f : 0.0f);
            }
            sv.px = p[0], sv.py = p[1], sv.pz = p[2], sv.nx = n[0], sv.ny = n[1], sv.nz = n[2], sv.u = t[0],
            sv.v = t[1];
            mesh.vertices.push_back(sv);
        }
        for (cgltf_size k = 0; k < prim.targets_count && k < static_cast<cgltf_size>(kMaxMorphs); ++k)
        {
            for (cgltf_size a = 0; a < prim.targets[k].attributes_count; ++a)
            {
                const cgltf_attribute& at = prim.targets[k].attributes[a];
                if (at.type != cgltf_attribute_type_position || at.data->count != pos->count)
                {
                    continue;
                }
                morph_prims.push_back({base, static_cast<uint32_t>(k), at.data});
                mesh.morph_targets = std::max(mesh.morph_targets, static_cast<uint32_t>(k + 1));
            }
        }
        if (prim.indices)
        {
            for (cgltf_size i = 0; i < prim.indices->count; ++i)
            {
                mesh.indices.push_back(base +
                                       static_cast<uint32_t>(cgltf_accessor_read_index(prim.indices, i)));
            }
        }
        else
        {
            for (cgltf_size i = 0; i < pos->count; ++i)
            {
                mesh.indices.push_back(base + static_cast<uint32_t>(i));
            }
        }
    }
    if (mesh.morph_targets > 0)
    {
        const size_t nv = mesh.vertices.size();
        mesh.morphs.assign(nv * mesh.morph_targets, Vec3{});
        for (const MorphPrim& mp : morph_prims)
        {
            for (cgltf_size v = 0; v < mp.deltas->count; ++v)
            {
                float d[3] = {0, 0, 0};
                cgltf_accessor_read_float(mp.deltas, v, d, 3);
                mesh.morphs[mp.target * nv + mp.base + v] = {d[0], d[1], d[2]};
            }
        }
    }
    if (mesh.vertices.empty())
    {
        if (error)
        {
            *error = path + ": skinned mesh has no primitive with POSITION/JOINTS_0/WEIGHTS_0";
        }
        return false;
    }
    *skinned = true;
    return true;
}

} // namespace gamic
