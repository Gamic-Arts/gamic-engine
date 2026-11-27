// The VibeEngineAPI function table: C trampolines forwarding to the single App instance.
#include "app/app.h"

#include "core/log.h"

#include <algorithm>
#include <cstring>

namespace vibe {
namespace {
App* g_app = nullptr;

void api_log(VibeLogLevel level, const char* message) {
    log_message(static_cast<LogLevel>(std::clamp(static_cast<int>(level), 0, 3)), "game", message ? message : "");
}
bool api_action_down(VibeActionId id) { return g_app->api_action(id, 0); }
bool api_action_pressed(VibeActionId id) { return g_app->api_action(id, 1); }
bool api_action_released(VibeActionId id) { return g_app->api_action(id, 2); }

VibeTexture api_load_texture(const char* path) { return {path ? g_app->assets().texture(path) : 0u}; }
VibeMesh api_load_mesh(const char* path) { return {path ? g_app->assets().mesh(path) : 0u}; }
VibeSound api_load_sound(const char* path) { return {path ? g_app->assets().sound(path) : 0u}; }

VibeEntity api_create_entity(const char* name) { return g_app->world().create(name ? name : ""); }
void api_destroy_entity(VibeEntity e) { g_app->world().destroy(e); }
bool api_is_alive(VibeEntity e) { return g_app->world().alive(e); }
VibeEntity api_find_entity(const char* name) { return name ? g_app->world().find(name) : 0; }
const char* api_entity_name(VibeEntity e) { return g_app->world().name(e).c_str(); }

void* api_add_component(VibeEntity e, VibeComponentId id) {
    void* p = g_app->world().add(e, id);
    if (!p && g_app->world().alive(e) && !g_app->world().type(id))
        VIBE_ERROR("world", "add_component: unknown component id 0x%08x (registered: %s)", id,
                   g_app->world().type_names().c_str());
    return p;
}
void* api_get_component(VibeEntity e, VibeComponentId id) { return g_app->world().get(e, id); }
bool api_remove_component(VibeEntity e, VibeComponentId id) { return g_app->world().remove(e, id); }

uint32_t api_query(const VibeComponentId* ids, uint32_t count, VibeEntity* out, uint32_t cap) {
    std::vector<VibeEntity> r = g_app->world().query(ids, count);
    uint32_t n = static_cast<uint32_t>(r.size());
    if (out) std::memcpy(out, r.data(), std::min(n, cap) * sizeof(VibeEntity));
    return n;
}

bool api_load_scene(const char* path) {
    if (!path) return false;
    g_app->world().clear();
    g_app->physics().reset();
    std::string err;
    if (!g_app->serializer().load_scene_file(path, &err)) {
        VIBE_ERROR("scene", "%s", err.c_str());
        return false;
    }
    VIBE_INFO("scene", "loaded %s (%zu entities)", path, g_app->world().entity_count());
    return true;
}

VibeEntity api_spawn_prefab(const char* path, const char* name) {
    if (!path) return 0;
    std::string err;
    VibeEntity e = g_app->serializer().spawn_prefab(path, name ? name : "", &err);
    if (!e) VIBE_ERROR("scene", "spawn_prefab(%s): %s", path, err.c_str());
    return e;
}

bool api_raycast(VibeVec3 origin, VibeVec3 dir, float max_distance, VibeRayHit* hit) {
    return g_app->physics().raycast(origin, dir, max_distance, hit);
}
uint32_t api_contacts(VibeContact* out, uint32_t cap) {
    const auto& c = g_app->physics().contacts();
    auto n = static_cast<uint32_t>(c.size());
    if (out) std::memcpy(out, c.data(), std::min(n, cap) * sizeof(VibeContact));
    return n;
}
void api_apply_impulse(VibeEntity e, VibeVec3 impulse) { g_app->physics().apply_impulse(e, impulse); }

void api_play_sound(VibeSound s, float volume) {
    if (s.id) g_app->audio().play(g_app->assets().sound_full_path(s.id), volume);
}

float api_animation_duration(VibeMesh mesh, const char* clip) {
    const Skeleton* sk = g_app->assets().skeleton(mesh.id);
    const AnimClip* c = sk && clip ? sk->clip(clip) : nullptr;
    return c ? c->duration : -1.0f;
}
void api_get_pointer(VibePointer* out) {
    if (out) *out = g_app->api_pointer();
}
VibeVec2 api_measure_text(const char* text, float scale) { return g_app->renderer().measure_text(text, scale); }

void api_set_clear_color(VibeColor c) { g_app->renderer().set_clear_color(c); }
void api_draw_text(VibeVec2 p, float scale, VibeColor c, const char* text) {
    if (g_app->in_render()) g_app->renderer().draw_text(p, scale, c, text);
}
void api_draw_rect(VibeVec2 p, VibeVec2 size, VibeColor c, VibeTexture t) {
    if (g_app->in_render()) g_app->renderer().draw_rect(p, size, c, t.id);
}
void api_debug_line(VibeVec3 a, VibeVec3 b, VibeColor c) {
    if (g_app->in_render()) g_app->renderer().debug_line(a, b, c);
}
} // namespace

void App::build_api() {
    g_app = this;
    api_.api_version = VIBE_ENGINE_API_VERSION;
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

} // namespace vibe
