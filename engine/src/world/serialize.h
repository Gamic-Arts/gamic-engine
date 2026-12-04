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

// The valid UTF-8 of text (char[N] state fields become JSON strings): a sequence cut off at the end is
// dropped, a bad byte becomes '?'.
std::string utf8_clean(const std::string& text);

// Turns asset paths into handles and back (the asset registry implements it).
class AssetResolver
{
public:
    virtual ~AssetResolver() = default;
    // The handle for path ("textures/a.png", "builtin:cube"), loading it if needed. kind: GAMIC_FIELD_MESH,
    // TEXTURE, SOUND or MATERIAL. Returns 0 and sets error when it can't be loaded.
    virtual uint32_t resolve(GamicFieldType kind, const std::string& path, std::string* error) = 0;
    // The path a handle was loaded from.
    virtual std::string path_of(GamicFieldType kind, uint32_t id) const = 0;
};

// Reads and writes the world as JSON. Every reading function returns false (or 0) with error set to a message
// naming the bad key and what was expected; error may be null.
class Serializer
{
public:
    // assets_dir: the folder scene and prefab paths are relative to.
    Serializer(World& world, AssetResolver& assets, std::string assets_dir)
        : world_(world), assets_(assets), assets_dir_(std::move(assets_dir))
    {}

    // One field of the instance at base, as JSON (an array for array fields).
    nlohmann::json field_to_json(const FieldInfo& field, const uint8_t* base) const;
    // Sets one field of the instance at base from JSON. An array may be shorter than the field: the rest keep
    // their values.
    bool field_from_json(const FieldInfo& field, const nlohmann::json& value, uint8_t* base,
                         std::string* error) const;

    // A whole component or state instance as {"field": value, ...}.
    nlohmann::json instance_to_json(const TypeInfo& type, const void* data) const;
    // Applies only the keys present in object (a partial update). Unknown keys are errors.
    bool instance_from_json(const TypeInfo& type, const nlohmann::json& object, void* data,
                            std::string* error) const;

    // {"id": .., "name": .., "Transform": {...}, ...}
    nlohmann::json entity_to_json(GamicEntity entity) const;
    // The entity's key in dumps: its name when unique, else "name#index" ("entity#index" without a name).
    std::string entity_key(GamicEntity entity) const;
    // Every entity: {key: entity_to_json, ...}.
    nlohmann::json world_to_json() const;
    // The entity a JSON reference names: a name, a dump key ("crate#7"), an id or a bare index; 0 if none.
    GamicEntity resolve_entity_ref(const nlohmann::json& ref) const;

    // Applies {"Transform": {...}, "RigidBody": {}} to the entity, adding missing components. Each component
    // is checked whole before it is written, so a bad field leaves it unchanged.
    bool apply_components(GamicEntity entity, const nlohmann::json& components, std::string* error);

    // Scene: {"entities": [ {"name": "..", "prefab": "prefabs/x.json", "components": {..}} ]}.
    // Two passes: every entity is created (named) first, so entity references can point forward. created
    // (optional) receives the new entities in order.
    bool load_scene(const nlohmann::json& scene, std::string* error,
                    std::vector<GamicEntity>* created = nullptr);
    // Loads a scene file (path relative to the assets folder).
    bool load_scene_file(const std::string& rel_path, std::string* error);
    // Creates an entity from a prefab file. name: "" to use the prefab's name. Returns 0 on error.
    GamicEntity spawn_prefab(const std::string& rel_path, const std::string& name, std::string* error);

    // Reads a JSON file relative to the assets folder (comments allowed).
    bool read_json_file(const std::string& rel_path, nlohmann::json& out, std::string* error) const;

private:
    // Merges prefab chains into one components object (later keys override).
    bool resolve_entity_desc(const nlohmann::json& desc, nlohmann::json& components, std::string& name,
                             std::string* error, int depth) const;
    nlohmann::json element_to_json(const FieldInfo& field, const uint8_t* bytes) const;
    bool element_from_json(const FieldInfo& field, const nlohmann::json& value, uint8_t* out,
                           std::string* error) const;

    World& world_;
    AssetResolver& assets_;
    std::string assets_dir_;
};

} // namespace gamic
