// Components, entities, scenes, prefabs and world dumps <-> JSON (field values: serialize_fields.cpp).
#include "world/serialize.h"

#include <gamic/math.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace gamic {

using nlohmann::json;

namespace {

bool fail(std::string* error, const std::string& message)
{
    if (error)
    {
        *error = message;
    }
    return false;
}

// Merges an entity's "components" over what its prefabs gave: a component's fields are merged one by one; a
// component given as null or a non-object replaces it whole.
void merge_components(const json& overrides, json& components)
{
    for (const auto& [type_name, fields] : overrides.items())
    {
        if (!components.contains(type_name) || !fields.is_object() || !components[type_name].is_object())
        {
            components[type_name] = fields.is_null() ? json::object() : fields;
            continue;
        }
        for (const auto& [field_name, value] : fields.items())
        {
            components[type_name][field_name] = value;
        }
    }
}

} // namespace

// ---- Instances --------------------------------------------------------------------------------
json Serializer::instance_to_json(const TypeInfo& type, const void* data) const
{
    json object = json::object();
    for (const FieldInfo& field : type.fields)
    {
        object[field.name] = field_to_json(field, static_cast<const uint8_t*>(data));
    }
    return object;
}

bool Serializer::instance_from_json(const TypeInfo& type, const json& object, void* data,
                                    std::string* error) const
{
    if (!object.is_object())
    {
        return fail(error, type.name + ": expected an object of fields, got " + object.dump());
    }
    for (const auto& [key, value] : object.items())
    {
        const FieldInfo* field = type.field(key);
        if (!field)
        {
            return fail(error,
                        type.name + ": unknown field \"" + key + "\" (fields: " + type.field_names() + ")");
        }
        std::string field_error;
        if (!field_from_json(*field, value, static_cast<uint8_t*>(data), &field_error))
        {
            return fail(error, type.name + "." + key + ": " + field_error);
        }
    }
    return true;
}

// ---- Entities ---------------------------------------------------------------------------------
std::string Serializer::entity_key(GamicEntity entity) const
{
    const std::string& name = world_.name(entity);
    if (!name.empty() && world_.find(name) == entity)
    {
        // the name alone is the key when no other alive entity shares it
        const std::vector<GamicEntity> all = world_.entities();
        const bool shared = std::any_of(all.begin(), all.end(), [&](GamicEntity other)
        { return other != entity && world_.name(other) == name; });
        if (!shared)
        {
            return name;
        }
    }
    return (name.empty() ? std::string("entity") : name) + "#" + std::to_string(entity_index(entity));
}

GamicEntity Serializer::resolve_entity_ref(const json& ref) const
{
    if (ref.is_number_unsigned() || ref.is_number_integer())
    {
        auto id = ref.get<uint64_t>();
        if (world_.alive(id))
        {
            return id;
        }
        // also accept a bare index
        if (id <= 0xffffffffu)
        {
            return world_.entity_at(static_cast<uint32_t>(id));
        }
        return 0;
    }
    if (!ref.is_string())
    {
        return 0;
    }
    const auto key = ref.get<std::string>();
    if (auto hash = key.rfind('#'); hash != std::string::npos)
    {
        try
        {
            return world_.entity_at(static_cast<uint32_t>(std::stoul(key.substr(hash + 1))));
        }
        catch (...)
        {
            // not a number after '#': try it as a plain name
        }
    }
    return world_.find(key);
}

json Serializer::entity_to_json(GamicEntity entity) const
{
    json out;
    out["id"] = entity;
    out["name"] = world_.name(entity);
    for (GamicComponentId id : world_.components_of(entity))
    {
        const TypeInfo* type = world_.type(id);
        out[type->name] = instance_to_json(*type, world_.get(entity, id));
    }
    return out;
}

json Serializer::world_to_json() const
{
    json out = json::object();
    for (GamicEntity entity : world_.entities())
    {
        out[entity_key(entity)] = entity_to_json(entity);
    }
    return out;
}

bool Serializer::apply_components(GamicEntity entity, const json& components, std::string* error)
{
    if (!components.is_object())
    {
        return fail(error, "\"components\" must be an object, got " + components.dump());
    }
    for (const auto& [type_name, fields] : components.items())
    {
        const TypeInfo* type = world_.type_by_name(type_name);
        if (!type)
        {
            return fail(error,
                        "unknown component \"" + type_name + "\" (known: " + world_.type_names() + ")");
        }
        // Validate on a scratch copy first so a bad field doesn't leave a half-applied component.
        void* existing = world_.get(entity, type->id);
        std::vector<uint8_t> scratch(type->size);
        std::memcpy(scratch.data(), existing ? existing : type->defaults.data(), type->size);
        if (!fields.is_null() && !instance_from_json(*type, fields, scratch.data(), error))
        {
            return false;
        }
        void* dst = world_.add(entity, type->id);
        if (!dst)
        {
            return fail(error, "cannot add " + type_name + " to entity");
        }
        std::memcpy(dst, scratch.data(), type->size);
    }
    return true;
}

bool Serializer::read_json_file(const std::string& rel_path, json& out, std::string* error) const
{
    std::string path = (std::filesystem::path(assets_dir_) / rel_path).string();
    std::ifstream file(path);
    if (!file)
    {
        return fail(error, "cannot open " + rel_path + " (looked at " + path + ")");
    }
    out = json::parse(file, nullptr, false, /*ignore_comments=*/true);
    if (out.is_discarded())
    {
        return fail(error, "invalid JSON in " + rel_path);
    }
    return true;
}

bool Serializer::resolve_entity_desc(const json& desc, json& components, std::string& name,
                                     std::string* error, int depth) const
{
    if (!desc.is_object())
    {
        return fail(error, "entity entry must be an object, got " + desc.dump());
    }
    if (depth > 8)
    {
        return fail(error, "prefab nesting too deep (cycle?)");
    }
    for (const auto& [key, value] : desc.items())
    {
        if (key != "name" && key != "prefab" && key != "components" && key != "game" && key != "description")
        {
            return fail(error, "unknown entity key \"" + key + "\" (expected name, prefab, components)");
        }
    }
    if (desc.contains("prefab"))
    {
        if (!desc["prefab"].is_string())
        {
            return fail(error, "\"prefab\" must be a path string");
        }
        json prefab;
        if (!read_json_file(desc["prefab"].get<std::string>(), prefab, error))
        {
            return false;
        }
        if (!resolve_entity_desc(prefab, components, name, error, depth + 1))
        {
            return false;
        }
    }
    if (desc.contains("name"))
    {
        if (!desc["name"].is_string())
        {
            return fail(error, "\"name\" must be a string");
        }
        name = desc["name"].get<std::string>();
    }
    if (desc.contains("components"))
    {
        if (!desc["components"].is_object())
        {
            return fail(error, "\"components\" must be an object");
        }
        merge_components(desc["components"], components);
    }
    return true;
}

bool Serializer::load_scene(const json& scene, std::string* error, std::vector<GamicEntity>* created)
{
    if (!scene.is_object() || !scene.contains("entities") || !scene["entities"].is_array())
    {
        return fail(error, "scene must be an object with an \"entities\" array");
    }
    struct Pending
    {
        GamicEntity entity;
        json components;
    };
    std::vector<Pending> pending;
    size_t index = 0;
    for (const auto& desc : scene["entities"])
    {
        json components = json::object();
        std::string name;
        std::string entry_error;
        if (!resolve_entity_desc(desc, components, name, &entry_error, 0))
        {
            return fail(error, "entities[" + std::to_string(index) + "]: " + entry_error);
        }
        pending.push_back({world_.create(name), std::move(components)});
        ++index;
    }
    for (size_t i = 0; i < pending.size(); ++i)
    {
        std::string entry_error;
        if (!apply_components(pending[i].entity, pending[i].components, &entry_error))
        {
            const std::string label = world_.name(pending[i].entity);
            return fail(error, "entities[" + std::to_string(i) + "]" +
                                   (label.empty() ? "" : " (" + label + ")") + ": " + entry_error);
        }
        if (created)
        {
            created->push_back(pending[i].entity);
        }
    }
    return true;
}

bool Serializer::load_scene_file(const std::string& rel_path, std::string* error)
{
    json scene;
    if (!read_json_file(rel_path, scene, error))
    {
        return false;
    }
    std::string scene_error;
    if (!load_scene(scene, &scene_error))
    {
        return fail(error, rel_path + ": " + scene_error);
    }
    return true;
}

GamicEntity Serializer::spawn_prefab(const std::string& rel_path, const std::string& name, std::string* error)
{
    json components = json::object();
    std::string prefab_name;
    json desc = {{"prefab", rel_path}};
    if (!resolve_entity_desc(desc, components, prefab_name, error, 0))
    {
        return 0;
    }
    GamicEntity entity = world_.create(name.empty() ? prefab_name : name);
    if (!apply_components(entity, components, error))
    {
        world_.destroy(entity);
        return 0;
    }
    return entity;
}

} // namespace gamic
