// The GamicEngineAPI function table: C trampolines forwarding to the single App instance.
#include "app/app.h"

#include "core/log.h"

#include <algorithm>
#include <cstring>

namespace gamic {
namespace {
App* g_app = nullptr;

void api_log(GamicLogLevel level, const char* message) {
    log_message(static_cast<LogLevel>(std::clamp(static_cast<int>(level), 0, 3)), "game", message ? message : "");
}
bool api_action_down(GamicActionId id) { return g_app->api_action(id, 0); }
bool api_action_pressed(GamicActionId id) { return g_app->api_action(id, 1); }
bool api_action_released(GamicActionId id) { return g_app->api_action(id, 2); }

GamicTexture api_load_texture(const char* path) { return {path ? g_app->assets().texture(path) : 0u}; }
GamicMesh api_load_mesh(const char* path) { return {path ? g_app->assets().mesh(path) : 0u}; }
GamicSound api_load_sound(const char* path) { return {path ? g_app->assets().sound(path) : 0u}; }

GamicEntity api_create_entity(const char* name) { return g_app->world().create(name ? name : ""); }
void api_destroy_entity(GamicEntity e) { g_app->world().destroy(e); }
bool api_is_alive(GamicEntity e) { return g_app->world().alive(e); }
GamicEntity api_find_entity(const char* name) { return name ? g_app->world().find(name) : 0; }
const char* api_entity_name(GamicEntity e) { return g_app->world().name(e).c_str(); }

void* api_add_component(GamicEntity e, GamicComponentId id) {
    void* p = g_app->world().add(e, id);
    if (!p && g_app->world().alive(e) && !g_app->world().type(id))
        GAMIC_ERROR("world", "add_component: unknown component id 0x%08x (registered: %s)", id,
                   g_app->world().type_names().c_str());
    return p;
}
void* api_get_component(GamicEntity e, GamicComponentId id) { return g_app->world().get(e, id); }
bool api_remove_component(GamicEntity e, GamicComponentId id) { return g_app->world().remove(e, id); }

uint32_t api_query(const GamicComponentId* ids, uint32_t count, GamicEntity* out, uint32_t cap) {
    std::vector<GamicEntity> r = g_app->world().query(ids, count);
    uint32_t n = static_cast<uint32_t>(r.size());
    if (out) std::memcpy(out, r.data(), std::min(n, cap) * sizeof(GamicEntity));
    return n;
}

bool api_load_scene(const char* path) {
    if (!path) return false;
    g_app->world().clear();
    g_app->physics().reset();
    std::string err;
    if (!g_app->serializer().load_scene_file(path, &err)) {
        GAMIC_ERROR("scene", "%s", err.c_str());
        return false;
    }
    GAMIC_INFO("scene", "loaded %s (%zu entities)", path, g_app->world().entity_count());
    return true;
}

GamicEntity api_spawn_prefab(const char* path, const char* name) {
    if (!path) return 0;
    std::string err;
    GamicEntity e = g_app->serializer().spawn_prefab(path, name ? name : "", &err);
    if (!e) GAMIC_ERROR("scene", "spawn_prefab(%s): %s", path, err.c_str());
    return e;
}

bool api_raycast(GamicVec3 origin, GamicVec3 dir, float max_distance, GamicRayHit* hit) {
    return g_app->physics().raycast(origin, dir, max_distance, hit);
}
uint32_t api_contacts(GamicContact* out, uint32_t cap) {
    const auto& c = g_app->physics().contacts();
    auto n = static_cast<uint32_t>(c.size());
    if (out) std::memcpy(out, c.data(), std::min(n, cap) * sizeof(GamicContact));
    return n;
}
void api_apply_impulse(GamicEntity e, GamicVec3 impulse) { g_app->physics().apply_impulse(e, impulse); }

void api_play_sound(GamicSound s, float volume) {
    if (s.id) g_app->audio().play(g_app->assets().sound_full_path(s.id), volume);
}

float api_animation_duration(GamicMesh mesh, const char* clip) {
    const Skeleton* sk = g_app->assets().skeleton(mesh.id);
    const AnimClip* c = sk && clip ? sk->clip(clip) : nullptr;
    return c ? c->duration : -1.0f;
}
void api_get_pointer(GamicPointer* out) {
    if (out) *out = g_app->api_pointer();
}
GamicVec2 api_measure_text(const char* text, float scale) { return g_app->renderer().measure_text(text, scale); }

void api_set_clear_color(GamicColor c) { g_app->renderer().set_clear_color(c); }
void api_draw_text(GamicVec2 p, float scale, GamicColor c, const char* text) {
    if (g_app->in_render()) g_app->renderer().draw_text(p, scale, c, text);
}
void api_draw_rect(GamicVec2 p, GamicVec2 size, GamicColor c, GamicTexture t) {
    if (g_app->in_render()) g_app->renderer().draw_rect(p, size, c, t.id);
}
void api_debug_line(GamicVec3 a, GamicVec3 b, GamicColor c) {
    if (g_app->in_render()) g_app->renderer().debug_line(a, b, c);
}
} // namespace

void App::build_api() {
    g_app = this;
    api_.api_version = GAMIC_ENGINE_API_VERSION;
    api_.log = api_log;
    api_.action_down = api_action_down;
    api_.action_pressed = api_action_pressed;
    api_.action_released = api_action_released;
    api_.load_texture = api_load_texture;
    api_.load_mesh = api_load_mesh;
    api_.load_sound = api_load_sound;
    api_.create_entity = api_create_entity;
    api_.destroy_entity = api_destroy_entity;
    api_.is_alive = api_is_alive;
    api_.find_entity = api_find_entity;
    api_.entity_name = api_entity_name;
    api_.add_component = api_add_component;
    api_.get_component = api_get_component;
    api_.remove_component = api_remove_component;
    api_.query = api_query;
    api_.load_scene = api_load_scene;
    api_.spawn_prefab = api_spawn_prefab;
    api_.raycast = api_raycast;
    api_.contacts = api_contacts;
    api_.apply_impulse = api_apply_impulse;
    api_.play_sound = api_play_sound;
    api_.animation_duration = api_animation_duration;
    api_.pointer = api_get_pointer;
    api_.measure_text = api_measure_text;
    api_.set_clear_color = api_set_clear_color;
    api_.draw_text = api_draw_text;
    api_.draw_rect = api_draw_rect;
    api_.debug_line = api_debug_line;
}

} // namespace gamic
