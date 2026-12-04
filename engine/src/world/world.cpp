// The ECS: entities, component pools and type registration (see world.h).
#include "world/world.h"

#include <algorithm>
#include <cstring>

namespace gamic {
namespace {
const std::string kEmpty;
}

bool World::register_type(const TypeInfo& info, std::vector<std::string>* notes, std::string* error)
{
    if (info.name.empty() || info.size == 0)
    {
        if (error)
        {
            *error = "component type has empty name or zero size";
        }
        return false;
    }
    auto it = types_.find(info.id);
    if (it != types_.end() && it->second->name != info.name)
    {
        if (error)
        {
            *error = "component name hash collision: " + info.name + " vs " + it->second->name;
        }
        return false;
    }
    if (it != types_.end() && it->second->builtin && !info.builtin)
    {
        if (error)
        {
            *error = "component \"" + info.name + "\" conflicts with a built-in engine component";
        }
        return false;
    }
    auto fresh = std::make_unique<TypeInfo>(info);
    if (it == types_.end())
    {
        Pool& pool = pools_[info.id];
        pool.type = fresh.get();
        types_[info.id] = std::move(fresh);
        return true;
    }

    const TypeInfo& old = *it->second;
    Pool& pool = pools_[info.id];
    if (old.layout_hash != info.layout_hash && !pool.dense.empty())
    {
        std::vector<uint8_t> data(pool.dense.size() * fresh->size);
        for (size_t i = 0; i < pool.dense.size(); ++i)
        {
            uint8_t* dst = data.data() + i * fresh->size;
            std::memcpy(dst, fresh->defaults.data(), fresh->size);
            migrate_instance(old, pool.data.data() + i * old.size, *fresh, dst);
        }
        pool.data = std::move(data);
        if (notes)
        {
            *notes = describe_layout_change(old, *fresh);
        }
    }
    pool.type = fresh.get();
    it->second = std::move(fresh);
    return true;
}

const TypeInfo* World::type(GamicComponentId id) const
{
    auto it = types_.find(id);
    return it == types_.end() ? nullptr : it->second.get();
}

const TypeInfo* World::type_by_name(const std::string& name) const
{
    for (const auto& [id, type] : types_)
    {
        if (type->name == name)
        {
            return type.get();
        }
    }
    return nullptr;
}

std::vector<const TypeInfo*> World::types_sorted() const
{
    std::vector<const TypeInfo*> sorted;
    for (const auto& [id, type] : types_)
    {
        sorted.push_back(type.get());
    }
    std::sort(sorted.begin(), sorted.end(), [](auto* a, auto* b) { return a->name < b->name; });
    return sorted;
}

std::string World::type_names() const
{
    std::string names;
    for (const TypeInfo* type : types_sorted())
    {
        names += (names.empty() ? "" : ", ") + type->name;
    }
    return names;
}

GamicEntity World::create(const std::string& name)
{
    uint32_t index;
    if (!free_.empty())
    {
        index = free_.back();
        free_.pop_back();
    }
    else
    {
        index = static_cast<uint32_t>(generations_.size());
        generations_.push_back(0);
        alive_.push_back(0);
        names_.emplace_back();
    }
    alive_[index] = 1;
    names_[index] = name;
    ++alive_count_;
    return make_entity(index, generations_[index]);
}

bool World::alive(GamicEntity entity) const
{
    if (entity == 0)
    {
        return false;
    }
    uint32_t i = entity_index(entity);
    return i < alive_.size() && alive_[i] && generations_[i] == entity_generation(entity);
}

void World::destroy(GamicEntity entity)
{
    if (!alive(entity))
    {
        return;
    }
    for (auto& [id, pool] : pools_)
    {
        remove(entity, id);
    }
    uint32_t i = entity_index(entity);
    alive_[i] = 0;
    names_[i].clear();
    ++generations_[i];
    free_.push_back(i);
    --alive_count_;
}

GamicEntity World::find(const std::string& name) const
{
    if (name.empty())
    {
        return 0;
    }
    for (uint32_t i = 0; i < alive_.size(); ++i)
    {
        if (alive_[i] && names_[i] == name)
        {
            return make_entity(i, generations_[i]);
        }
    }
    return 0;
}

const std::string& World::name(GamicEntity entity) const
{
    return alive(entity) ? names_[entity_index(entity)] : kEmpty;
}

void World::set_name(GamicEntity entity, const std::string& name)
{
    if (alive(entity))
    {
        names_[entity_index(entity)] = name;
    }
}

GamicEntity World::entity_at(uint32_t index) const
{
    return index < alive_.size() && alive_[index] ? make_entity(index, generations_[index]) : 0;
}

std::vector<GamicEntity> World::entities() const
{
    std::vector<GamicEntity> alive;
    alive.reserve(alive_count_);
    for (uint32_t i = 0; i < alive_.size(); ++i)
    {
        if (alive_[i])
        {
            alive.push_back(make_entity(i, generations_[i]));
        }
    }
    return alive;
}

void World::clear()
{
    for (GamicEntity entity : entities())
    {
        destroy(entity);
    }
}

void* World::add(GamicEntity entity, GamicComponentId id)
{
    if (!alive(entity))
    {
        return nullptr;
    }
    auto pit = pools_.find(id);
    if (pit == pools_.end())
    {
        return nullptr;
    }
    Pool& pool = pit->second;
    uint32_t i = entity_index(entity);
    if (int32_t slot = pool.find(i); slot >= 0)
    {
        return pool.data.data() + static_cast<size_t>(slot) * pool.type->size;
    }
    if (pool.sparse.size() <= i)
    {
        pool.sparse.resize(i + 1, -1);
    }
    pool.sparse[i] = static_cast<int32_t>(pool.dense.size());
    pool.dense.push_back(i);
    pool.data.insert(pool.data.end(), pool.type->defaults.begin(), pool.type->defaults.end());
    return pool.data.data() + (pool.dense.size() - 1) * pool.type->size;
}

void* World::get(GamicEntity entity, GamicComponentId id)
{
    return const_cast<void*>(static_cast<const World*>(this)->get(entity, id));
}

const void* World::get(GamicEntity entity, GamicComponentId id) const
{
    if (!alive(entity))
    {
        return nullptr;
    }
    auto pit = pools_.find(id);
    if (pit == pools_.end())
    {
        return nullptr;
    }
    const Pool& pool = pit->second;
    int32_t slot = pool.find(entity_index(entity));
    return slot < 0 ? nullptr : pool.data.data() + static_cast<size_t>(slot) * pool.type->size;
}

bool World::remove(GamicEntity entity, GamicComponentId id)
{
    if (!alive(entity))
    {
        return false;
    }
    auto pit = pools_.find(id);
    if (pit == pools_.end())
    {
        return false;
    }
    Pool& pool = pit->second;
    uint32_t i = entity_index(entity);
    int32_t slot = pool.find(i);
    if (slot < 0)
    {
        return false;
    }
    const size_t element_size = pool.type->size;
    const size_t last = pool.dense.size() - 1;
    if (static_cast<size_t>(slot) != last)
    {
        std::memcpy(pool.data.data() + static_cast<size_t>(slot) * element_size,
                    pool.data.data() + last * element_size, element_size);
        pool.dense[slot] = pool.dense[last];
        pool.sparse[pool.dense[slot]] = slot;
    }
    pool.dense.pop_back();
    pool.data.resize(pool.dense.size() * element_size);
    pool.sparse[i] = -1;
    return true;
}

std::vector<GamicEntity> World::query(const GamicComponentId* ids, uint32_t count) const
{
    std::vector<GamicEntity> out;
    if (count == 0)
    {
        return entities();
    }
    const Pool* smallest = nullptr;
    std::vector<const Pool*> pools;
    for (uint32_t c = 0; c < count; ++c)
    {
        auto it = pools_.find(ids[c]);
        if (it == pools_.end())
        {
            return out;
        }
        pools.push_back(&it->second);
        if (!smallest || it->second.dense.size() < smallest->dense.size())
        {
            smallest = &it->second;
        }
    }
    for (uint32_t index : smallest->dense)
    {
        bool all = true;
        for (const Pool* pool : pools)
        {
            all = all && pool->find(index) >= 0;
        }
        if (all)
        {
            out.push_back(make_entity(index, generations_[index]));
        }
    }
    std::sort(out.begin(), out.end(),
              [](GamicEntity a, GamicEntity b) { return entity_index(a) < entity_index(b); });
    return out;
}

std::vector<GamicComponentId> World::components_of(GamicEntity entity) const
{
    std::vector<GamicComponentId> out;
    if (!alive(entity))
    {
        return out;
    }
    for (const TypeInfo* type : types_sorted())
    {
        auto it = pools_.find(type->id);
        if (it != pools_.end() && it->second.find(entity_index(entity)) >= 0)
        {
            out.push_back(type->id);
        }
    }
    return out;
}

} // namespace gamic
