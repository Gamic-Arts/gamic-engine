// Sparse-set ECS with runtime-reflected component types. Components are raw POD bytes described
// by TypeInfo, so game-defined types live in engine memory and survive hot reload (with migration).
#pragma once

#include "world/types.h"

#include <gamic/game_api.h>

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace gamic {

// An entity id packs a slot index (low 32 bits, stored +1 so 0 is never a valid entity) and the slot's
// generation (high 32 bits, bumped when the slot is reused, so stale ids stop matching).
inline uint32_t entity_index(GamicEntity entity)
{
    return static_cast<uint32_t>(entity & 0xffffffffu) - 1u;
}
inline uint32_t entity_generation(GamicEntity entity)
{
    return static_cast<uint32_t>(entity >> 32);
}
inline GamicEntity make_entity(uint32_t index, uint32_t generation)
{
    return (static_cast<uint64_t>(generation) << 32) | (static_cast<uint64_t>(index) + 1u);
}

class World
{
public:
    // ---- types

    // Registers or replaces a component type. If a pool exists with a different layout, every instance is
    // migrated field by field and notes (optional) receives a description of the change. False with error set
    // for an empty name, a zero size, a name hash collision, or a game type named like a built-in one.
    bool register_type(const TypeInfo& info, std::vector<std::string>* notes, std::string* error);
    // The registered type with this id or name, or null.
    const TypeInfo* type(GamicComponentId id) const;
    const TypeInfo* type_by_name(const std::string& name) const;
    // Every registered type, sorted by name.
    std::vector<const TypeInfo*> types_sorted() const;
    // The registered type names, comma-separated (for error messages that list the valid ones).
    std::string type_names() const;

    // ---- entities

    // Creates an entity with no components. name: optional, for find() and dumps (need not be unique).
    GamicEntity create(const std::string& name = {});
    // Removes the entity and all its components; its id stops being alive. Does nothing for a dead id.
    void destroy(GamicEntity entity);
    bool alive(GamicEntity entity) const;
    // The first alive entity with this name (lowest index), or 0.
    GamicEntity find(const std::string& name) const;
    // The entity's name ("" for none or a dead entity).
    const std::string& name(GamicEntity entity) const;
    void set_name(GamicEntity entity, const std::string& name);
    // The alive entity in this slot, or 0.
    GamicEntity entity_at(uint32_t index) const;
    // Every alive entity, by ascending index.
    std::vector<GamicEntity> entities() const;
    size_t entity_count() const { return alive_count_; }
    // Destroys every entity (types stay registered).
    void clear();

    // ---- components

    // Adds a component initialized to the type's defaults and returns it; returns the existing one if the
    // entity already has it. Null for a dead entity or an unregistered type. Invalidates pointers to other
    // components of this type.
    void* add(GamicEntity entity, GamicComponentId id);
    // The entity's component of this type, or null.
    void* get(GamicEntity entity, GamicComponentId id);
    const void* get(GamicEntity entity, GamicComponentId id) const;
    // Removes the component; false if the entity didn't have it. Invalidates pointers to this type.
    bool remove(GamicEntity entity, GamicComponentId id);
    // The entities that have every one of the count component types, by ascending index.
    std::vector<GamicEntity> query(const GamicComponentId* ids, uint32_t count) const;
    // The entity's component types, sorted by type name.
    std::vector<GamicComponentId> components_of(GamicEntity entity) const;

    // Calls visit(entity, component bytes) for every component of this type, in pool order. visit must not
    // add or remove components of this type.
    template <class F> void each(GamicComponentId id, F&& visit)
    {
        auto it = pools_.find(id);
        if (it == pools_.end())
        {
            return;
        }
        Pool& pool = it->second;
        for (size_t i = 0; i < pool.dense.size(); ++i)
        {
            visit(entity_at(pool.dense[i]), pool.data.data() + i * pool.type->size);
        }
    }

private:
    struct Pool
    {
        const TypeInfo* type = nullptr;
        std::vector<uint8_t> data;
        std::vector<uint32_t> dense; // entity index per element
        std::vector<int32_t> sparse; // entity index -> element, -1 if absent
        // the element for an entity index, or -1
        int32_t find(uint32_t index) const { return index < sparse.size() ? sparse[index] : -1; }
    };

    std::unordered_map<GamicComponentId, std::unique_ptr<TypeInfo>> types_;
    std::unordered_map<GamicComponentId, Pool> pools_;
    std::vector<uint32_t> generations_;
    std::vector<uint8_t> alive_;
    std::vector<std::string> names_;
    std::vector<uint32_t> free_;
    size_t alive_count_ = 0;
};

} // namespace gamic
