#include "assets/assets.h"

#include "core/log.h"

#include <cgltf.h>
#include <stb_image.h>

#include <cmath>
#include <filesystem>

namespace gamic {
namespace fs = std::filesystem;

namespace {

void add_quad(MeshData& m, Vec3 o, Vec3 u, Vec3 v, Vec3 n) {
    auto base = static_cast<uint32_t>(m.vertices.size());
    const Vec3 p[4] = {o, o + u, o + u + v, o + v};
    const float uv[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
    for (int i = 0; i < 4; ++i) m.vertices.push_back({p[i].x, p[i].y, p[i].z, n.x, n.y, n.z, uv[i][0], uv[i][1]});
    for (uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) m.indices.push_back(base + i);
}

// Latitude/longitude sphere; for a capsule the two hemispheres are pushed apart by half_height.
void make_rounded(MeshData& m, float radius, float half_height) {
    const int lon = 32, lat = 16; // lat must be even so the equator duplicates cleanly
    for (int y = 0; y <= lat + (half_height > 0 ? 1 : 0); ++y) {
        int ring = y > lat / 2 && half_height > 0 ? y - 1 : y; // duplicate the equator ring for capsules
        float theta = static_cast<float>(ring) / static_cast<float>(lat) * kPi;
        float offset = half_height > 0 ? (y <= lat / 2 ? half_height : -half_height) : 0.0f;
        for (int x = 0; x <= lon; ++x) {
            float phi = static_cast<float>(x) / static_cast<float>(lon) * 2 * kPi;
            Vec3 n{std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)};
            Vec3 p = n * radius + Vec3{0, offset, 0};
            float v = 0.5f - p.y / (2 * (radius + half_height));
            m.vertices.push_back({p.x, p.y, p.z, n.x, n.y, n.z, static_cast<float>(x) / lon, v});
        }
    }
    int rows = lat + (half_height > 0 ? 1 : 0);
    for (int y = 0; y < rows; ++y)
        for (int x = 0; x < lon; ++x) {
            uint32_t a = static_cast<uint32_t>(y * (lon + 1) + x), b = a + lon + 1;
            for (uint32_t i : {a, a + 1, b, a + 1, b + 1, b}) m.indices.push_back(i);
        }
}

void compute_flat_normals(MeshData& m) {
    MeshData out;
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const MeshVertex& a = m.vertices[m.indices[i]];
        const MeshVertex& b = m.vertices[m.indices[i + 1]];
        const MeshVertex& c = m.vertices[m.indices[i + 2]];
        Vec3 n = normalize_or_zero(cross(Vec3{b.px - a.px, b.py - a.py, b.pz - a.pz}, Vec3{c.px - a.px, c.py - a.py, c.pz - a.pz}));
        for (const MeshVertex* v : {&a, &b, &c}) {
            MeshVertex nv = *v;
            nv.nx = n.x, nv.ny = n.y, nv.nz = n.z;
            out.indices.push_back(static_cast<uint32_t>(out.vertices.size()));
            out.vertices.push_back(nv);
        }
    }
    m = std::move(out);
}

} // namespace

bool Assets::builtin_mesh(const std::string& name, MeshData& m) {
    m = {};
    if (name == "cube") {
        const float h = 0.5f;
        add_quad(m, {-h, -h, h}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1});    // +Z
        add_quad(m, {h, -h, -h}, {-1, 0, 0}, {0, 1, 0}, {0, 0, -1});  // -Z
        add_quad(m, {h, -h, h}, {0, 0, -1}, {0, 1, 0}, {1, 0, 0});    // +X
        add_quad(m, {-h, -h, -h}, {0, 0, 1}, {0, 1, 0}, {-1, 0, 0});  // -X
        add_quad(m, {-h, h, h}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0});    // +Y
        add_quad(m, {-h, -h, -h}, {1, 0, 0}, {0, 0, 1}, {0, -1, 0});  // -Y
        return true;
    }
    if (name == "plane") {
        add_quad(m, {-0.5f, 0, 0.5f}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0});
        return true;
    }
    if (name == "sphere") {
        make_rounded(m, 0.5f, 0.0f);
        return true;
    }
    if (name == "capsule") {
        make_rounded(m, 0.5f, 0.5f);
        return true;
    }
    return false;
}

bool Assets::load_gltf(const std::string& path, MeshData& out, std::string* error) {
    out = {};
    cgltf_options options{};
    cgltf_data* data = nullptr;
    if (cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success) {
        if (error) *error = "cannot parse glTF " + path;
        return false;
    }
    if (cgltf_load_buffers(&options, data, path.c_str()) != cgltf_result_success) {
        cgltf_free(data);
        if (error) *error = "cannot load glTF buffers for " + path;
        return false;
    }
    bool need_normals = false;
    for (cgltf_size ni = 0; ni < data->nodes_count; ++ni) {
        const cgltf_node& node = data->nodes[ni];
        if (!node.mesh) continue;
        float world[16];
        cgltf_node_transform_world(&node, world);
        Mat4 M;
        for (int i = 0; i < 16; ++i) M.m[i] = world[i];
        for (cgltf_size pi = 0; pi < node.mesh->primitives_count; ++pi) {
            const cgltf_primitive& prim = node.mesh->primitives[pi];
            if (prim.type != cgltf_primitive_type_triangles) continue;
            const cgltf_accessor *pos = nullptr, *nrm = nullptr, *uv = nullptr;
            for (cgltf_size a = 0; a < prim.attributes_count; ++a) {
                const cgltf_attribute& attr = prim.attributes[a];
                if (attr.type == cgltf_attribute_type_position) pos = attr.data;
                else if (attr.type == cgltf_attribute_type_normal) nrm = attr.data;
                else if (attr.type == cgltf_attribute_type_texcoord && attr.index == 0) uv = attr.data;
            }
            if (!pos) continue;
            need_normals = need_normals || !nrm;
            auto base = static_cast<uint32_t>(out.vertices.size());
            for (cgltf_size v = 0; v < pos->count; ++v) {
                float p[3] = {0, 0, 0}, n[3] = {0, 1, 0}, t[2] = {0, 0};
                cgltf_accessor_read_float(pos, v, p, 3);
                if (nrm) cgltf_accessor_read_float(nrm, v, n, 3);
                if (uv) cgltf_accessor_read_float(uv, v, t, 2);
                Vec3 wp = transform_point(M, {p[0], p[1], p[2]});
                Vec3 wn = normalize_or_zero(Vec3{M.at(0, 0) * n[0] + M.at(0, 1) * n[1] + M.at(0, 2) * n[2],
                                                 M.at(1, 0) * n[0] + M.at(1, 1) * n[1] + M.at(1, 2) * n[2],
                                                 M.at(2, 0) * n[0] + M.at(2, 1) * n[1] + M.at(2, 2) * n[2]});
                out.vertices.push_back({wp.x, wp.y, wp.z, wn.x, wn.y, wn.z, t[0], t[1]});
            }
            if (prim.indices) {
                for (cgltf_size i = 0; i < prim.indices->count; ++i)
                    out.indices.push_back(base + static_cast<uint32_t>(cgltf_accessor_read_index(prim.indices, i)));
            } else {
                for (cgltf_size i = 0; i < pos->count; ++i) out.indices.push_back(base + static_cast<uint32_t>(i));
            }
        }
    }
    cgltf_free(data);
    if (out.vertices.empty()) {
        if (error) *error = "glTF " + path + " contains no triangle meshes";
        return false;
    }
    if (need_normals) compute_flat_normals(out);
    return true;
}

std::string Assets::full_path(const std::string& rel) const { return (fs::path(assets_dir_) / rel).string(); }

uint32_t Assets::lookup(Table& t, const std::string& path, std::string* error, bool& found) {
    found = false;
    if (auto it = t.ids.find(path); it != t.ids.end()) {
        found = true;
        return it->second;
    }
    if (auto it = t.failures.find(path); it != t.failures.end()) {
        found = true;
        if (error) *error = it->second;
        return 0;
    }
    return 0;
}

uint32_t Assets::texture(const std::string& path, std::string* error) {
    bool found;
    uint32_t id = lookup(textures_, path, error, found);
    if (found) return id;
    int w = 0, h = 0, n = 0;
    stbi_uc* pixels = stbi_load(full_path(path).c_str(), &w, &h, &n, 4);
    if (!pixels) {
        std::string msg = "texture \"" + path + "\": " + stbi_failure_reason() + " (looked at " + full_path(path) + ")";
        GAMIC_ERROR("assets", "%s", msg.c_str());
        textures_.failures[path] = msg;
        if (error) *error = msg;
        return 0;
    }
    id = static_cast<uint32_t>(textures_.paths.size());
    textures_.paths.push_back(path);
    textures_.ids[path] = id;
    renderer_.set_texture(id, pixels, w, h);
    stbi_image_free(pixels);
    GAMIC_DEBUG("assets", "texture %u = %s (%dx%d)", id, path.c_str(), w, h);
    return id;
}

uint32_t Assets::mesh(const std::string& path, std::string* error) {
    bool found;
    uint32_t id = lookup(meshes_, path, error, found);
    if (found) return id;
    MeshData data;
    std::string err;
    bool ok;
    if (path.rfind("builtin:", 0) != 0) {
        SkinnedMeshData skinned;
        auto sk = std::make_unique<Skeleton>();
        bool is_skinned = false;
        if (!load_gltf_skinned(full_path(path), skinned, *sk, &is_skinned, &err)) {
            GAMIC_ERROR("assets", "mesh: %s", err.c_str());
            meshes_.failures[path] = err;
            if (error) *error = err;
            return 0;
        }
        if (is_skinned) {
            id = static_cast<uint32_t>(meshes_.paths.size());
            meshes_.paths.push_back(path);
            meshes_.ids[path] = id;
            renderer_.set_skinned_mesh(id, skinned);
            GAMIC_DEBUG("assets", "skinned mesh %u = %s (%zu verts, %zu joints, clips: %s)", id, path.c_str(),
                       skinned.vertices.size(), sk->joints.size(), sk->clip_names().c_str());
            skeletons_[id] = std::move(sk);
            return id;
        }
    }
    if (path.rfind("builtin:", 0) == 0) {
        ok = builtin_mesh(path.substr(8), data);
        if (!ok) err = "unknown builtin mesh \"" + path + "\" (builtin:cube|plane|sphere|capsule)";
    } else {
        ok = load_gltf(full_path(path), data, &err);
    }
    if (!ok) {
        GAMIC_ERROR("assets", "mesh: %s", err.c_str());
        meshes_.failures[path] = err;
        if (error) *error = err;
        return 0;
    }
    id = static_cast<uint32_t>(meshes_.paths.size());
    meshes_.paths.push_back(path);
    meshes_.ids[path] = id;
    renderer_.set_mesh(id, data);
    GAMIC_DEBUG("assets", "mesh %u = %s (%zu verts, %zu tris)", id, path.c_str(), data.vertices.size(),
               data.indices.size() / 3);
    return id;
}

uint32_t Assets::sound(const std::string& path, std::string* error) {
    bool found;
    uint32_t id = lookup(sounds_, path, error, found);
    if (found) return id;
    std::error_code ec;
    if (!fs::exists(full_path(path), ec)) {
        std::string msg = "sound \"" + path + "\" not found (looked at " + full_path(path) + ")";
        GAMIC_ERROR("assets", "%s", msg.c_str());
        sounds_.failures[path] = msg;
        if (error) *error = msg;
        return 0;
    }
    id = static_cast<uint32_t>(sounds_.paths.size());
    sounds_.paths.push_back(path);
    sounds_.ids[path] = id;
    sound_full_paths_.push_back(full_path(path));
    return id;
}

const Skeleton* Assets::skeleton(uint32_t mesh_id) const {
    auto it = skeletons_.find(mesh_id);
    return it == skeletons_.end() ? nullptr : it->second.get();
}

const std::string& Assets::sound_full_path(uint32_t id) const {
    return id < sound_full_paths_.size() ? sound_full_paths_[id] : sound_full_paths_[0];
}

uint32_t Assets::resolve(GamicFieldType kind, const std::string& path, std::string* error) {
    switch (kind) {
    case GAMIC_FIELD_TEXTURE: return texture(path, error);
    case GAMIC_FIELD_MESH: return mesh(path, error);
    case GAMIC_FIELD_SOUND: return sound(path, error);
    default:
        if (error) *error = "not an asset field";
        return 0;
    }
}

std::string Assets::path_of(GamicFieldType kind, uint32_t id) const {
    const Table* t = kind == GAMIC_FIELD_TEXTURE ? &textures_ : kind == GAMIC_FIELD_MESH ? &meshes_ : &sounds_;
    return id < t->paths.size() ? t->paths[id] : "<invalid " + std::to_string(id) + ">";
}

} // namespace gamic
