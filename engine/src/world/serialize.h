// JSON <-> reflected data: field values, components, entities, scenes, prefabs, world dumps.
//
// JSON conventions (see docs/SCENES.md):
//   vec2/vec3        [x, y(, z)]       vec3 also accepts a single number (uniform, handy for scale)
//   quat             [x, y, z, w] | {"euler": [pitch, yaw, roll] (degrees)} | {"axis": [..], "angle": deg}
//   color            [r, g, b(, a)] | "#rrggbb" | "#rrggbbaa"
//   entity           "name" | numeric id | null
//   mesh/texture/sound  "path/relative/to/assets" | "builtin:cube" | null
//   u32 enums        number or name ("dynamic")
#pragma once

#include "world/world.h"

#include <nlohmann/json.hpp>

#include <string>

namespace gamic {

// The valid UTF-8 of s (char[N] state fields become JSON strings): a sequence cut off at the end is dropped,
// a bad byte becomes '?'.
std::string utf8_clean(const std::string& s);

class AssetResolver
{
  public:
    virtual ~AssetResolver() = default;
    // kind is GAMIC_FIELD_MESH / TEXTURE / SOUND / MATERIAL. Returns 0 and sets error on failure.
    virtual uint32_t resolve(GamicFieldType kind, const std::string& path, std::string* error) = 0;
    virtual std::string path_of(GamicFieldType kind, uint32_t id) const = 0;
};

class Serializer
{
  public:
    Serializer(World& world, AssetResolver& assets, std::string assets_dir)
        : world_(world), assets_(assets), assets_dir_(std::move(assets_dir))
    {}

    nlohmann::json field_to_json(const FieldInfo& f, const uint8_t* base) const;
    bool field_from_json(const FieldInfo& f, const nlohmann::json& v, uint8_t* base,
                         std::string* error) const;

    nlohmann::json instance_to_json(const TypeInfo& t, const void* data) const;
    // Applies only the keys present in obj (partial update). Unknown keys are errors.
    bool instance_from_json(const TypeInfo& t, const nlohmann::json& obj, void* data,
                            std::string* error) const;

    nlohmann::json entity_to_json(GamicEntity e) const; // {"id":..,"name":..,"Transform":{...},...}
    std::string entity_key(GamicEntity e) const;        // unique, stable key used in dumps
    nlohmann::json world_to_json() const;               // { key: entity_json, ... }
    GamicEntity resolve_entity_ref(const nlohmann::json& ref) const; // name, key ("crate#7"), or id

    // components: {"Transform": {...}, "RigidBody": {}}. Adds missing components.
    bool apply_components(GamicEntity e, const nlohmann::json& components, std::string* error);

    // Scene: {"entities": [ {"name": "..", "prefab": "prefabs/x.json", "components": {..}} ]}.
    // Two-pass: all entities are created (named) first, so entity references can point forward.
    bool load_scene(const nlohmann::json& scene, std::string* error,
                    std::vector<GamicEntity>* created = nullptr);
    bool load_scene_file(const std::string& rel_path, std::string* error);
    GamicEntity spawn_prefab(const std::string& rel_path, const std::string& name, std::string* error);

    bool read_json_file(const std::string& rel_path, nlohmann::json& out, std::string* error) const;

  private:
    // Merges prefab chains into one components object (later keys override).
    bool resolve_entity_desc(const nlohmann::json& desc, nlohmann::json& components, std::string& name,
                             std::string* error, int depth) const;

    World& world_;
    AssetResolver& assets_;
    std::string assets_dir_;
};

} // namespace gamic
