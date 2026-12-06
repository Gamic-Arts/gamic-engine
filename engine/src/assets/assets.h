// Asset registry: path <-> handle for textures, meshes and sounds. Handles are assigned in load
// order and never reused, so they are stable for the process lifetime (safe in game state).
//
// Mesh paths: "builtin:cube" (1x1x1), "builtin:plane" (1x1, XZ, +Y up), "builtin:sphere"
// (diameter 1), "builtin:capsule" (radius 0.5, cylinder half-height 0.5 => 2 tall), or a .gltf/.glb
// file (all triangle primitives merged, node transforms applied), or "gen:<name>" for a mesh the
// game created with create_mesh. Materials are JSON files (materials/*.json, see docs/MATERIALS.md).
#pragma once

#include "assets/skeleton.h"
#include "render/renderer.h"
#include "world/serialize.h"

#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace gamic {

class Assets : public AssetResolver
{
public:
    Assets(Renderer& renderer, std::string assets_dir)
        : renderer_(renderer), assets_dir_(std::move(assets_dir))
    {}

    // The handle for an asset path (relative to assets/), loading it on first use. Returns 0 and sets error
    // (optional) when it can't be loaded; a failure is logged once and remembered. texture: PNG/JPG; mesh:
    // see above; sound: any file the audio backend decodes (checked to exist); material: a JSON material.
    uint32_t texture(const std::string& path, std::string* error = nullptr);
    uint32_t mesh(const std::string& path, std::string* error = nullptr);
    uint32_t sound(const std::string& path, std::string* error = nullptr);
    uint32_t material(const std::string& path, std::string* error = nullptr);
    // A texture id for engine-generated content (e.g. "internal:font-atlas"); the caller uploads pixels.
    uint32_t reserve_texture(const std::string& name);
    // Pixel size of a loaded texture ({0, 0} if unknown).
    Vec2 texture_size(uint32_t id) const
    {
        return id < texture_sizes_.size() ? texture_sizes_[id] : Vec2{0, 0};
    }
    // --validate loads scenes without running the game, so "gen:" meshes are accepted as placeholders.
    void set_placeholder_generated_meshes(bool enabled) { placeholder_gen_ = enabled; }
    // Registers (or replaces) "gen:<name>" as a texture of width x height RGBA8 pixels (null: transparent);
    // returns its id, or 0 with an error.
    uint32_t create_texture(const std::string& name, const uint8_t* rgba, int width, int height,
                            std::string* error = nullptr);
    // Re-uploads a rectangle of a created texture (rgba: width x height pixels, tightly packed). False, with
    // an error, when the id is not a created texture or the rectangle is outside it.
    bool update_texture(uint32_t id, int x, int y, int width, int height, const uint8_t* rgba,
                        std::string* error = nullptr);
    // Registers (or replaces) "gen:<name>" with runtime geometry; returns its id or 0 with an error.
    uint32_t create_mesh(const std::string& name, const MeshData& data, std::string* error = nullptr);

    // Skeleton (joints + clips) for a skinned glTF mesh, or null for static meshes.
    const Skeleton* skeleton(uint32_t mesh_id) const;
    // Where an Animator's clips come from: the mesh's own skeleton, or (library != 0 and != mesh) a library
    // mesh's clips retargeted onto the mesh's joints by name (cached; channels of unknown joints dropped).
    // Null when the mesh is not skinned.
    const Skeleton* clip_source(uint32_t mesh_id, uint32_t library_id);

    // The absolute path of a path relative to assets/.
    std::string full_path(const std::string& rel) const;
    // The absolute path of a loaded sound ("" for an unknown id).
    const std::string& sound_full_path(uint32_t id) const;

    uint32_t resolve(GamicFieldType kind, const std::string& path, std::string* error) override;
    std::string path_of(GamicFieldType kind, uint32_t id) const override;

    // Generates the CPU data for a builtin mesh ("cube", "plane", "sphere", "capsule"); false for another
    // name.
    static bool builtin_mesh(const std::string& name, MeshData& out);
    // Loads every triangle primitive of a glTF file into one mesh, in world space (node transforms applied).
    static bool load_gltf(const std::string& full_path, MeshData& out, std::string* error);

private:
    // One kind of asset: id -> path, path -> id, and the paths that failed (with why).
    struct Table
    {
        std::vector<std::string> paths{""}; // index = id; [0] = none
        std::unordered_map<std::string, uint32_t> ids;
        std::unordered_map<std::string, std::string> failures;

        // Assigns the next id to path.
        uint32_t add(const std::string& path);
        // Logs message, remembers it for path, copies it into error and returns 0.
        uint32_t fail(const std::string& path, const std::string& message, std::string* error);
    };
    // The id of a path already loaded (found = true) or already failed (found = true, returns 0 with error).
    uint32_t lookup(Table& table, const std::string& path, std::string* error, bool& found);
    const Table& table(GamicFieldType kind) const;
    uint32_t missing_generated_mesh(const std::string& path, std::string* error);
    uint32_t load_skinned_mesh(const std::string& path, std::string* error, bool& handled);

    Renderer& renderer_;
    std::string assets_dir_;
    Table textures_;
    Table meshes_;
    Table sounds_;
    Table materials_;
    std::vector<Vec2> texture_sizes_{Vec2{0, 0}};
    std::vector<bool> created_textures_{false}; // index = texture id: made by create_texture
    bool placeholder_gen_ = false;
    std::vector<std::string> sound_full_paths_{""};
    std::map<uint32_t, std::unique_ptr<Skeleton>> skeletons_;
    std::map<uint64_t, std::unique_ptr<Skeleton>> retargeted_; // (mesh << 32 | library): clips only
};

} // namespace gamic
