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
        Pool& p = pools_[info.id];
        p.type = fresh.get();
        types_[info.id] = std::move(fresh);
        return true;
    }

    const TypeInfo& old = *it->second;
    Pool& p = pools_[info.id];
    if (old.layout_hash != info.layout_hash && !p.dense.empty())
    {
        std::vector<uint8_t> data(p.dense.size() * fresh->size);
        for (size_t i = 0; i < p.dense.size(); ++i)
        {
            uint8_t* dst = data.data() + i * fresh->size;
            std::memcpy(dst, fresh->defaults.data(), fresh->size);
            migrate_instance(old, p.data.data() + i * old.size, *fresh, dst);
        }
        p.data = std::move(data);
        if (notes)
        {
            *notes = describe_layout_change(old, *fresh);
        }
    }
    p.type = fresh.get();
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
    for (const auto& [id, t] : types_)
    {
        if (t->name == name)
        {
            return t.get();
        }
    }
    return nullptr;
}

std::vector<const TypeInfo*> World::types_sorted() const
{
    std::vector<const TypeInfo*> v;
    for (const auto& [id, t] : types_)
    {
        v.push_back(t.get());
    }
    std::sort(v.begin(), v.end(), [](auto* a, auto* b) { return a->name < b->name; });
    return v;
}

std::string World::type_names() const
{
    std::string s;
    for (const TypeInfo* t : types_sorted())
    {
        s += (s.empty() ? "" : ", ") + t->name;
    }
    return s;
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

bool World::alive(GamicEntity e) const
{
    if (e == 0)
    {
        return false;
    }
    uint32_t i = entity_index(e);
    return i < alive_.size() && alive_[i] && generations_[i] == entity_generation(e);
}

void World::destroy(GamicEntity e)
{
    if (!alive(e))
    {
        return;
    }
    for (auto& [id, p] : pools_)
    {
        remove(e, id);
    }
    uint32_t i = entity_index(e);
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

const std::string& World::name(GamicEntity e) const
{
    return alive(e) ? names_[entity_index(e)] : kEmpty;
}

void World::set_name(GamicEntity e, const std::string& name)
{
    if (alive(e))
    {
        names_[entity_index(e)] = name;
    }
}

GamicEntity World::entity_at(uint32_t index) const
{
    return index < alive_.size() && alive_[index] ? make_entity(index, generations_[index]) : 0;
}

std::vector<GamicEntity> World::entities() const
{
    std::vector<GamicEntity> v;
    v.reserve(alive_count_);
    for (uint32_t i = 0; i < alive_.size(); ++i)
    {
        if (alive_[i])
        {
            v.push_back(make_entity(i, generations_[i]));
        }
    }
    return v;
}

void World::clear()
{
    for (GamicEntity e : entities())
    {
        destroy(e);
    }
}

void* World::add(GamicEntity e, GamicComponentId id)
{
    if (!alive(e))
    {
        return nullptr;
    }
    auto pit = pools_.find(id);
    if (pit == pools_.end())
    {
        return nullptr;
    }
    Pool& p = pit->second;
    uint32_t i = entity_index(e);
    if (int32_t k = p.find(i); k >= 0)
    {
        return p.data.data() + static_cast<size_t>(k) * p.type->size;
    }
    if (p.sparse.size() <= i)
    {
        p.sparse.resize(i + 1, -1);
    }
    p.sparse[i] = static_cast<int32_t>(p.dense.size());
    p.dense.push_back(i);
    p.data.insert(p.data.end(), p.type->defaults.begin(), p.type->defaults.end());
    return p.data.data() + (p.dense.size() - 1) * p.type->size;
}

void* World::get(GamicEntity e, GamicComponentId id)
{
    return const_cast<void*>(static_cast<const World*>(this)->get(e, id));
}

const void* World::get(GamicEntity e, GamicComponentId id) const
{
    if (!alive(e))
    {
        return nullptr;
    }
    auto pit = pools_.find(id);
    if (pit == pools_.end())
    {
        return nullptr;
    }
    const Pool& p = pit->second;
    int32_t k = p.find(entity_index(e));
    return k < 0 ? nullptr : p.data.data() + static_cast<size_t>(k) * p.type->size;
}

bool World::remove(GamicEntity e, GamicComponentId id)
{
    if (!alive(e))
    {
        return false;
    }
    auto pit = pools_.find(id);
    if (pit == pools_.end())
    {
        return false;
    }
    Pool& p = pit->second;
    uint32_t i = entity_index(e);
    int32_t k = p.find(i);
    if (k < 0)
    {
        return false;
    }
    const size_t sz = p.type->size;
    const size_t last = p.dense.size() - 1;
    if (static_cast<size_t>(k) != last)
    {
        std::memcpy(p.data.data() + static_cast<size_t>(k) * sz, p.data.data() + last * sz, sz);
        p.dense[k] = p.dense[last];
        p.sparse[p.dense[k]] = k;
    }
    p.dense.pop_back();
    p.data.resize(p.dense.size() * sz);
    p.sparse[i] = -1;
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
        for (const Pool* p : pools)
        {
            all = all && p->find(index) >= 0;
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

std::vector<GamicComponentId> World::components_of(GamicEntity e) const
{
    std::vector<GamicComponentId> out;
    if (!alive(e))
    {
        return out;
    }
    for (const TypeInfo* t : types_sorted())
    {
        auto it = pools_.find(t->id);
        if (it != pools_.end() && it->second.find(entity_index(e)) >= 0)
        {
            out.push_back(t->id);
        }
    }
    return out;
}

} // namespace gamic
