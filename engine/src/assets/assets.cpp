// The asset registry: asset paths <-> stable handles, loading each asset once (see assets.h). Mesh geometry:
// assets_meshes.cpp.
#include "assets/assets.h"

#include "core/log.h"

#include <nlohmann/json.hpp>
#include <stb_image.h>

#include <filesystem>
#include <fstream>

namespace gamic {
namespace fs = std::filesystem;

namespace {

// "opaque|alpha|additive" -> BlendMode; false for another name.
bool parse_blend(const std::string& name, BlendMode& out)
{
    if (name == "opaque")
    {
        out = BlendMode::Opaque;
    }
    else if (name == "alpha")
    {
        out = BlendMode::Alpha;
    }
    else if (name == "additive")
    {
        out = BlendMode::Additive;
    }
    else
    {
        return false;
    }
    return true;
}

// "none|back|front" -> CullMode; false for another name.
bool parse_cull(const std::string& name, CullMode& out)
{
    if (name == "none")
    {
        out = CullMode::None;
    }
    else if (name == "back")
    {
        out = CullMode::Back;
    }
    else if (name == "front")
    {
        out = CullMode::Front;
    }
    else
    {
        return false;
    }
    return true;
}

} // namespace

uint32_t Assets::Table::add(const std::string& path)
{
    const auto id = static_cast<uint32_t>(paths.size());
    paths.push_back(path);
    ids[path] = id;
    return id;
}

uint32_t Assets::Table::fail(const std::string& path, const std::string& message, std::string* error)
{
    GAMIC_ERROR("assets", "%s", message.c_str());
    failures[path] = message;
    if (error)
    {
        *error = message;
    }
    return 0;
}

std::string Assets::full_path(const std::string& rel) const
{
    return (fs::path(assets_dir_) / rel).string();
}

uint32_t Assets::lookup(Table& table, const std::string& path, std::string* error, bool& found)
{
    found = false;
    if (auto it = table.ids.find(path); it != table.ids.end())
    {
        found = true;
        return it->second;
    }
    if (auto it = table.failures.find(path); it != table.failures.end())
    {
        found = true;
        if (error)
        {
            *error = it->second;
        }
    }
    return 0;
}

uint32_t Assets::texture(const std::string& path, std::string* error)
{
    bool found = false;
    uint32_t id = lookup(textures_, path, error, found);
    if (found)
    {
        return id;
    }
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load(full_path(path).c_str(), &width, &height, &channels, 4);
    if (!pixels)
    {
        return textures_.fail(path,
                              "texture \"" + path + "\": " + stbi_failure_reason() + " (looked at " +
                                  full_path(path) + ")",
                              error);
    }
    id = textures_.add(path);
    renderer_.set_texture(id, pixels, width, height);
    if (texture_sizes_.size() <= id)
    {
        texture_sizes_.resize(id + 1, Vec2{0, 0});
    }
    texture_sizes_[id] = Vec2{static_cast<float>(width), static_cast<float>(height)};
    stbi_image_free(pixels);
    GAMIC_DEBUG("assets", "texture %u = %s (%dx%d)", id, path.c_str(), width, height);
    return id;
}

// A "gen:" mesh nobody created yet: an error, except under --validate (the game would create it at runtime).
uint32_t Assets::missing_generated_mesh(const std::string& path, std::string* error)
{
    if (placeholder_gen_)
    {
        return meshes_.add(path);
    }
    if (error)
    {
        *error = "generated mesh \"" + path + "\" doesn't exist yet: the game must call create_mesh(\"" +
                 path.substr(4) + "\", ...) before anything refers to it";
    }
    return 0;
}

// Loads a glTF file that has a skin. Sets handled when it was skinned (or failed); otherwise the caller loads
// it as a static mesh.
uint32_t Assets::load_skinned_mesh(const std::string& path, std::string* error, bool& handled)
{
    SkinnedMeshData skinned;
    auto skeleton = std::make_unique<Skeleton>();
    bool is_skinned = false;
    std::string load_error;
    handled = true;
    if (!load_gltf_skinned(full_path(path), skinned, *skeleton, &is_skinned, &load_error))
    {
        return meshes_.fail(path, load_error, error);
    }
    if (!is_skinned)
    {
        handled = false;
        return 0;
    }
    const uint32_t id = meshes_.add(path);
    renderer_.set_skinned_mesh(id, skinned);
    GAMIC_DEBUG("assets", "skinned mesh %u = %s (%zu verts, %zu joints, clips: %s)", id, path.c_str(),
                skinned.vertices.size(), skeleton->joints.size(), skeleton->clip_names().c_str());
    skeletons_[id] = std::move(skeleton);
    return id;
}

uint32_t Assets::mesh(const std::string& path, std::string* error)
{
    bool found = false;
    uint32_t id = lookup(meshes_, path, error, found);
    if (found)
    {
        return id;
    }
    if (path.rfind("gen:", 0) == 0)
    {
        return missing_generated_mesh(path, error);
    }
    const bool builtin = path.rfind("builtin:", 0) == 0;
    if (!builtin)
    {
        bool handled = false;
        id = load_skinned_mesh(path, error, handled);
        if (handled)
        {
            return id;
        }
    }
    MeshData data;
    std::string load_error;
    if (builtin && !builtin_mesh(path.substr(8), data))
    {
        load_error = "unknown builtin mesh \"" + path + "\" (builtin:cube|plane|sphere|capsule)";
    }
    if (!builtin)
    {
        load_gltf(full_path(path), data, &load_error);
    }
    if (!load_error.empty())
    {
        return meshes_.fail(path, load_error, error);
    }
    id = meshes_.add(path);
    renderer_.set_mesh(id, data);
    GAMIC_DEBUG("assets", "mesh %u = %s (%zu verts, %zu tris)", id, path.c_str(), data.vertices.size(),
                data.indices.size() / 3);
    return id;
}

uint32_t Assets::sound(const std::string& path, std::string* error)
{
    bool found = false;
    uint32_t id = lookup(sounds_, path, error, found);
    if (found)
    {
        return id;
    }
    std::error_code exists_error;
    if (!fs::exists(full_path(path), exists_error))
    {
        return sounds_.fail(path, "sound \"" + path + "\" not found (looked at " + full_path(path) + ")",
                            error);
    }
    id = sounds_.add(path);
    sound_full_paths_.push_back(full_path(path));
    return id;
}

const Skeleton* Assets::skeleton(uint32_t mesh_id) const
{
    auto it = skeletons_.find(mesh_id);
    return it == skeletons_.end() ? nullptr : it->second.get();
}

const Skeleton* Assets::clip_source(uint32_t mesh_id, uint32_t library_id)
{
    const Skeleton* own = skeleton(mesh_id);
    if (!own || !library_id || library_id == mesh_id)
    {
        return own;
    }
    const uint64_t key = (uint64_t(mesh_id) << 32) | library_id;
    if (auto it = retargeted_.find(key); it != retargeted_.end())
    {
        return it->second.get();
    }
    const Skeleton* library = skeleton(library_id);
    if (!library)
    {
        GAMIC_WARN("assets", "Animator.library %s is not a skinned glTF: playing %s's own clips",
                   path_of(GAMIC_FIELD_MESH, library_id).c_str(), path_of(GAMIC_FIELD_MESH, mesh_id).c_str());
        return own;
    }
    // the library's clips, with each channel pointed at the joint of the same name on this mesh
    auto retargeted = std::make_unique<Skeleton>();
    size_t dropped = 0;
    for (const AnimClip& clip : library->clips)
    {
        AnimClip copy{clip.name, clip.duration, {}};
        for (const AnimChannel& channel : clip.channels)
        {
            const int joint = own->joint(library->joints[channel.joint].name.c_str());
            if (joint < 0)
            {
                ++dropped;
                continue;
            }
            copy.channels.push_back(channel);
            copy.channels.back().joint = joint;
        }
        retargeted->clips.push_back(std::move(copy));
    }
    if (dropped)
    {
        GAMIC_INFO("assets", "clips of %s on %s: %zu channels for joints it lacks dropped",
                   path_of(GAMIC_FIELD_MESH, library_id).c_str(), path_of(GAMIC_FIELD_MESH, mesh_id).c_str(),
                   dropped);
    }
    return (retargeted_[key] = std::move(retargeted)).get();
}

const std::string& Assets::sound_full_path(uint32_t id) const
{
    return id < sound_full_paths_.size() ? sound_full_paths_[id] : sound_full_paths_[0];
}

uint32_t Assets::reserve_texture(const std::string& name)
{
    if (auto it = textures_.ids.find(name); it != textures_.ids.end())
    {
        return it->second;
    }
    return textures_.add(name);
}

uint32_t Assets::create_texture(const std::string& name, const uint8_t* rgba, int width, int height,
                                std::string* error)
{
    const std::string path = "gen:" + name;
    if (name.empty() || width <= 0 || height <= 0 || width > 8192 || height > 8192)
    {
        const std::string problem = "create_texture \"" + name +
                                    "\": need a name and a size of 1..8192 px (got " + std::to_string(width) +
                                    "x" + std::to_string(height) + ")";
        GAMIC_ERROR("assets", "%s", problem.c_str());
        if (error)
        {
            *error = problem;
        }
        return 0;
    }
    uint32_t id = 0;
    if (auto it = textures_.ids.find(path); it != textures_.ids.end())
    {
        id = it->second;
    }
    else
    {
        textures_.failures.erase(path);
        id = textures_.add(path);
    }
    std::vector<uint8_t> blank;
    if (!rgba)
    {
        blank.assign(size_t(width) * size_t(height) * 4, 0);
        rgba = blank.data();
    }
    renderer_.set_texture(id, rgba, width, height);
    if (texture_sizes_.size() <= id)
    {
        texture_sizes_.resize(id + 1, Vec2{0, 0});
    }
    texture_sizes_[id] = Vec2{static_cast<float>(width), static_cast<float>(height)};
    if (created_textures_.size() <= id)
    {
        created_textures_.resize(id + 1, false);
    }
    created_textures_[id] = true;
    return id;
}

bool Assets::update_texture(uint32_t id, int x, int y, int width, int height, const uint8_t* rgba,
                            std::string* error)
{
    std::string problem;
    if (id >= created_textures_.size() || !created_textures_[id])
    {
        problem = "update_texture: texture " + std::to_string(id) + " was not made by create_texture";
    }
    else if (!rgba || width <= 0 || height <= 0 || x < 0 || y < 0 ||
             float(x + width) > texture_sizes_[id].x || float(y + height) > texture_sizes_[id].y)
    {
        problem = "update_texture \"" + textures_.paths[id] + "\": rectangle " + std::to_string(x) + "," +
                  std::to_string(y) + " " + std::to_string(width) + "x" + std::to_string(height) +
                  " is empty or outside the texture (" + std::to_string(int(texture_sizes_[id].x)) + "x" +
                  std::to_string(int(texture_sizes_[id].y)) + ")";
    }
    if (!problem.empty())
    {
        GAMIC_ERROR("assets", "%s", problem.c_str());
        if (error)
        {
            *error = problem;
        }
        return false;
    }
    renderer_.update_texture(id, x, y, width, height, rgba, uint32_t(width) * 4);
    return true;
}

uint32_t Assets::create_mesh(const std::string& name, const MeshData& data, std::string* error)
{
    const std::string path = "gen:" + name;
    std::string problem;
    if (name.empty() || data.vertices.empty() || data.indices.empty() || data.indices.size() % 3 != 0)
    {
        problem = "need a name, vertices and a multiple of 3 indices (got " +
                  std::to_string(data.vertices.size()) + " vertices, " + std::to_string(data.indices.size()) +
                  " indices)";
    }
    for (uint32_t index : data.indices)
    {
        if (problem.empty() && index >= data.vertices.size())
        {
            problem = "index " + std::to_string(index) + " is out of range (" +
                      std::to_string(data.vertices.size()) + " vertices)";
        }
    }
    if (!problem.empty())
    {
        const std::string message = "create_mesh(\"" + name + "\"): " + problem;
        GAMIC_ERROR("assets", "%s", message.c_str());
        if (error)
        {
            *error = message;
        }
        return 0;
    }
    auto it = meshes_.ids.find(path);
    const uint32_t id = it != meshes_.ids.end() ? it->second : meshes_.add(path);
    renderer_.set_mesh(id, data);
    return id;
}

uint32_t Assets::material(const std::string& path, std::string* error)
{
    bool found = false;
    uint32_t id = lookup(materials_, path, error, found);
    if (found)
    {
        return id;
    }
    const std::string label = "material \"" + path + "\"";
    std::ifstream file(full_path(path));
    if (!file)
    {
        return materials_.fail(path, label + " not found (looked at " + full_path(path) + ")", error);
    }
    const nlohmann::json doc = nlohmann::json::parse(file, nullptr, false);
    if (doc.is_discarded() || !doc.is_object())
    {
        return materials_.fail(path, label + ": invalid JSON", error);
    }
    for (const auto& item : doc.items())
    {
        const std::string& key = item.key();
        if (key != "shader" && key != "post" && key != "blend" && key != "cull" && key != "depth_test" &&
            key != "depth_write")
        {
            return materials_.fail(path,
                                   label + ": unknown key \"" + key +
                                       "\" (shader, post, blend, cull, depth_test, depth_write)",
                                   error);
        }
    }
    MaterialDesc desc;
    desc.name = path;
    const std::string shader = doc.value("shader", "");
    if (shader.empty())
    {
        return materials_.fail(path, label + ": missing \"shader\" (path to a .wgsl file under assets/)",
                               error);
    }
    desc.shader_path = full_path(shader);
    desc.post = doc.value("post", false);
    const std::string blend = doc.value("blend", "opaque");
    if (!parse_blend(blend, desc.blend))
    {
        return materials_.fail(path, label + ": unknown blend \"" + blend + "\" (opaque|alpha|additive)",
                               error);
    }
    const std::string cull = doc.value("cull", "none");
    if (!parse_cull(cull, desc.cull))
    {
        return materials_.fail(path, label + ": unknown cull \"" + cull + "\" (none|back|front)", error);
    }
    desc.depth_test = doc.value("depth_test", true);
    desc.depth_write = doc.value("depth_write", desc.blend == BlendMode::Opaque);
    id = materials_.add(path);
    // shader compile errors are logged; the id stays valid so hot reload can fix the shader
    renderer_.set_material(id, desc, nullptr);
    return id;
}

uint32_t Assets::resolve(GamicFieldType kind, const std::string& path, std::string* error)
{
    switch (kind)
    {
    case GAMIC_FIELD_TEXTURE:
        return texture(path, error);
    case GAMIC_FIELD_MESH:
        return mesh(path, error);
    case GAMIC_FIELD_SOUND:
        return sound(path, error);
    case GAMIC_FIELD_MATERIAL:
        return material(path, error);
    default:
        if (error)
        {
            *error = "not an asset field";
        }
        return 0;
    }
}

const Assets::Table& Assets::table(GamicFieldType kind) const
{
    switch (kind)
    {
    case GAMIC_FIELD_TEXTURE:
        return textures_;
    case GAMIC_FIELD_MESH:
        return meshes_;
    case GAMIC_FIELD_MATERIAL:
        return materials_;
    default:
        return sounds_;
    }
}

std::string Assets::path_of(GamicFieldType kind, uint32_t id) const
{
    const Table& paths = table(kind);
    return id < paths.paths.size() ? paths.paths[id] : "<invalid " + std::to_string(id) + ">";
}

} // namespace gamic
