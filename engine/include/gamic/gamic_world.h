// gamic_world.h — part of gamic.h (include that): world access shared by Game (read/write) and View
// (read-only), and the safe-area insets.
#pragma once

#include <gamic/game.h>

#include <cstdarg>
#include <cstdio>
#include <type_traits>
#include <vector>

namespace gamic {

// Safe-area insets in virtual px (see GamicFrameInfo).
struct Insets
{
    float left = 0;
    float top = 0;
    float right = 0;
    float bottom = 0;
};

namespace detail {

// World access shared by Game (Mutable: components can be changed) and View (read-only).
template <bool Mutable> class WorldAccess
{
public:
    template <class T> using Ref = std::conditional_t<Mutable, T, const T>;

    explicit WorldAccess(const GamicEngineAPI* api) : api_(api) {}
    // The raw C API, for anything this layer doesn't wrap.
    const GamicEngineAPI* api() const { return api_; }

    // The first alive entity with this name, or no entity.
    Entity find(const char* name) const { return api_->find_entity(name); }
    // Whether the entity still exists.
    bool alive(Entity entity) const { return api_->is_alive(entity); }
    // The entity's name ("" if it has none).
    const char* name(Entity entity) const { return api_->entity_name(entity); }

    // nullptr if the entity is dead or lacks T. Pointers die on add/remove of T or destroy; re-fetch after.
    template <class T> Ref<T>* get(Entity entity) const
    {
        return static_cast<Ref<T>*>(api_->get_component(entity, component_id<T>()));
    }
    template <class T> bool has(Entity entity) const { return get<T>(entity) != nullptr; }

    // Entities having all of Ts, ascending by index (deterministic order).
    template <class... Ts> std::vector<Entity> query() const
    {
        std::vector<Entity> out;
        for (GamicEntity entity : Ecs{api_}.query<Ts...>())
        {
            out.emplace_back(entity);
        }
        return out;
    }
    // callback(Entity, T1&, T2&, ...) for every entity having all of Ts. callback may add/remove/destroy.
    template <class... Ts, class F> void each(F&& callback) const
    {
        for (Entity entity : query<Ts...>())
        {
            if (!(has<Ts>(entity) && ...))
            {
                continue;
            }
            callback(entity, *get<Ts>(entity)...);
        }
    }

    // Logs a printf-style message (up to 1 KB) under the "game" category.
#if defined(__clang__) || defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    void log(const char* fmt, ...) const
    {
        char message[1024];
        va_list args;
        va_start(args, fmt);
        std::vsnprintf(message, sizeof(message), fmt, args);
        va_end(args);
        api_->log(GAMIC_LOG_INFO, message);
    }

protected:
    const GamicEngineAPI* api_;
};

} // namespace detail
} // namespace gamic
