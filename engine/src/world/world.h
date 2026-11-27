// Sparse-set ECS with runtime-reflected component types. Components are raw POD bytes described
// by TypeInfo, so game-defined types live in engine memory and survive hot reload (with migration).
#pragma once

#include "world/types.h"

#include <engine/game_api.h>

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace vibe {

inline uint32_t entity_index(VibeEntity e) { return static_cast<uint32_t>(e & 0xffffffffu) - 1u; }
inline uint32_t entity_generation(VibeEntity e) { return static_cast<uint32_t>(e >> 32); }
inline VibeEntity make_entity(uint32_t index, uint32_t generation) {
    return (static_cast<uint64_t>(generation) << 32) | (static_cast<uint64_t>(index) + 1u);
}

class World {
public:
    // ---- types
    // Registers or replaces a type. If a pool exists with a different layout, every instance is
    // migrated field-by-field and `notes` (optional) receives a description of the change.
    bool register_type(const TypeInfo& info, std::vector<std::string>* notes, std::string* error);
    const TypeInfo* type(VibeComponentId id) const;
    const TypeInfo* type_by_name(const std::string& name) const;
    std::vector<const TypeInfo*> types_sorted() const; // by name
    std::string type_names() const;

    // ---- entities
    VibeEntity create(const std::string& name = {});
    void destroy(VibeEntity e);
    bool alive(VibeEntity e) const;
    VibeEntity find(const std::string& name) const;
    const std::string& name(VibeEntity e) const;
    void set_name(VibeEntity e, const std::string& name);
    VibeEntity entity_at(uint32_t index) const; // alive entity with this index, or 0
    std::vector<VibeEntity> entities() const;   // alive, ascending index
    size_t entity_count() const { return alive_count_; }
    void clear();

    // ---- components
    void* add(VibeEntity e, VibeComponentId id); // default-initialized; returns existing if present
    void* get(VibeEntity e, VibeComponentId id);
    const void* get(VibeEntity e, VibeComponentId id) const;
    bool remove(VibeEntity e, VibeComponentId id);
    std::vector<VibeEntity> query(const VibeComponentId* ids, uint32_t count) const;
    std::vector<VibeComponentId> components_of(VibeEntity e) const; // sorted by type name

    template <class F> void each(VibeComponentId id, F&& f) {
        auto it = pools_.find(id);
        if (it == pools_.end()) return;
        Pool& p = it->second;
        for (size_t i = 0; i < p.dense.size(); ++i)
            f(entity_at(p.dense[i]), p.data.data() + i * p.type->size);
    }

private:
    struct Pool {
        const TypeInfo* type = nullptr;
        std::vector<uint8_t> data;
        std::vector<uint32_t> dense;  // entity index per element
        std::vector<int32_t> sparse;  // entity index -> element, -1 if absent
        int32_t find(uint32_t index) const { return index < sparse.size() ? sparse[index] : -1; }
    };

    std::unordered_map<VibeComponentId, std::unique_ptr<TypeInfo>> types_;
    std::unordered_map<VibeComponentId, Pool> pools_;
    std::vector<uint32_t> generations_;
    std::vector<uint8_t> alive_;
    std::vector<std::string> names_;
    std::vector<uint32_t> free_;
    size_t alive_count_ = 0;
};

} // namespace vibe
