// The GamicEngineAPI function table: C trampolines forwarding to the single App instance. Platform calls
// (speech, websockets, files, ads, game services, cloud, reminders): app_api_platform.cpp.
#include "app/app_api.h"
#include "app/app.h"

#include <fstream>

#include "audio/decode.h"
#include "core/log.h"

#include <algorithm>
#include <cstring>
#include <filesystem>

namespace gamic {
namespace {
App* g_app = nullptr;

void api_log(GamicLogLevel level, const char* message)
{
    log_message(static_cast<LogLevel>(std::clamp(static_cast<int>(level), 0, 3)), "game",
                message ? message : "");
}
bool api_action_down(GamicActionId id)
{
    return g_app->api_action(id, 0);
}
bool api_action_pressed(GamicActionId id)
{
    return g_app->api_action(id, 1);
}
bool api_action_released(GamicActionId id)
{
    return g_app->api_action(id, 2);
}

GamicTexture api_load_texture(const char* path)
{
    return {path ? g_app->assets().texture(path) : 0u};
}
GamicVec2 api_texture_size(GamicTexture t)
{
    return g_app->assets().texture_size(t.id);
}
GamicTexture api_create_texture(const char* name, const uint8_t* rgba, uint32_t width, uint32_t height)
{
    return {g_app->assets().create_texture(name ? name : "", rgba, int(width), int(height))};
}
bool api_update_texture(GamicTexture texture, int32_t x, int32_t y, uint32_t width, uint32_t height,
                        const uint8_t* rgba)
{
    return g_app->assets().update_texture(texture.id, x, y, int(width), int(height), rgba);
}
void api_local_time(GamicLocalTime* out)
{
    if (out)
    {
        g_app->local_time(out);
    }
}
GamicMesh api_load_mesh(const char* path)
{
    return {path ? g_app->assets().mesh(path) : 0u};
}
GamicSound api_load_sound(const char* path)
{
    return {path ? g_app->assets().sound(path) : 0u};
}

GamicEntity api_create_entity(const char* name)
{
    return g_app->world().create(name ? name : "");
}
void api_destroy_entity(GamicEntity entity)
{
    g_app->world().destroy(entity);
}
bool api_is_alive(GamicEntity entity)
{
    return g_app->world().alive(entity);
}
GamicEntity api_find_entity(const char* name)
{
    return name ? g_app->world().find(name) : 0;
}
const char* api_entity_name(GamicEntity entity)
{
    return g_app->world().name(entity).c_str();
}

void* api_add_component(GamicEntity entity, GamicComponentId id)
{
    void* component = g_app->world().add(entity, id);
    if (!component && g_app->world().alive(entity) && !g_app->world().type(id))
    {
        GAMIC_ERROR("world", "add_component: unknown component id 0x%08x (registered: %s)", id,
                    g_app->world().type_names().c_str());
    }
    return component;
}
void* api_get_component(GamicEntity entity, GamicComponentId id)
{
    return g_app->world().get(entity, id);
}
bool api_remove_component(GamicEntity entity, GamicComponentId id)
{
    return g_app->world().remove(entity, id);
}

uint32_t api_query(const GamicComponentId* ids, uint32_t count, GamicEntity* out, uint32_t cap)
{
    std::vector<GamicEntity> found = g_app->world().query(ids, count);
    uint32_t found_count = static_cast<uint32_t>(found.size());
    if (out)
    {
        std::memcpy(out, found.data(), std::min(found_count, cap) * sizeof(GamicEntity));
    }
    return found_count;
}

bool api_load_scene(const char* path)
{
    if (!path)
    {
        return false;
    }
    g_app->world().clear();
    g_app->physics().reset();
    std::string err;
    if (!g_app->serializer().load_scene_file(path, &err))
    {
        GAMIC_ERROR("scene", "%s", err.c_str());
        return false;
    }
    GAMIC_INFO("scene", "loaded %s (%zu entities)", path, g_app->world().entity_count());
    return true;
}

GamicEntity api_spawn_prefab(const char* path, const char* name)
{
    if (!path)
    {
        return 0;
    }
    std::string err;
    GamicEntity entity = g_app->serializer().spawn_prefab(path, name ? name : "", &err);
    if (!entity)
    {
        GAMIC_ERROR("scene", "spawn_prefab(%s): %s", path, err.c_str());
    }
    return entity;
}

bool api_raycast(GamicVec3 origin, GamicVec3 dir, float max_distance, GamicRayHit* hit)
{
    return g_app->physics().raycast(origin, dir, max_distance, hit);
}
uint32_t api_contacts(GamicContact* out, uint32_t cap)
{
    const auto& contacts = g_app->physics().contacts();
    auto count = static_cast<uint32_t>(contacts.size());
    if (out)
    {
        std::memcpy(out, contacts.data(), std::min(count, cap) * sizeof(GamicContact));
    }
    return count;
}
void api_apply_impulse(GamicEntity entity, GamicVec3 impulse)
{
    g_app->physics().apply_impulse(entity, impulse);
}

void api_play_sound(GamicSound sound, float volume)
{
    if (sound.id)
    {
        g_app->audio().play(g_app->assets().sound_full_path(sound.id), volume);
    }
}

float api_animation_duration(GamicMesh mesh, const char* clip)
{
    const Skeleton* skeleton = g_app->assets().skeleton(mesh.id);
    const AnimClip* anim_clip = skeleton && clip ? skeleton->clip(clip) : nullptr;
    return anim_clip ? anim_clip->duration : -1.0f;
}
void api_get_pointer(GamicPointer* out)
{
    if (out)
    {
        *out = g_app->api_pointer();
    }
}
GamicVec2 api_measure_text(const char* text, float scale)
{
    return g_app->renderer().measure_text(text, scale);
}

void api_set_clear_color(GamicColor color)
{
    g_app->renderer().set_clear_color(color);
}
void api_draw_text(GamicVec2 pos, float scale, GamicColor color, const char* text)
{
    if (g_app->in_render())
    {
        g_app->renderer().draw_text(pos, scale, color, text);
    }
}
void api_draw_rect(GamicVec2 pos, GamicVec2 size, GamicColor color, GamicTexture t)
{
    if (g_app->in_render())
    {
        g_app->renderer().draw_rect(pos, size, color, t.id);
    }
}
void api_debug_line(GamicVec3 a, GamicVec3 b, GamicColor color)
{
    if (g_app->in_render())
    {
        g_app->renderer().debug_line(a, b, color);
    }
}
void api_play_samples(const float* samples, uint32_t frames, uint32_t channels, uint32_t rate, float volume,
                      float pan)
{
    g_app->audio().play_samples(samples, frames, channels, rate, volume, pan);
}
bool api_world_to_screen(GamicVec3 point, GamicVec2* out)
{
    Vec2 screen;
    if (!out || !g_app->world_to_screen({point.x, point.y, point.z}, screen))
    {
        return false;
    }
    *out = {screen.x, screen.y};
    return true;
}
void api_gamepad(GamicGamepad* out)
{
    if (out)
    {
        *out = g_app->gamepads().state();
    }
}
bool api_joint_position(GamicEntity entity, const char* joint, GamicVec3* out)
{
    Vec3 pos;
    if (!out || !joint || !g_app->joint_position(entity, joint, pos))
    {
        return false;
    }
    *out = {pos.x, pos.y, pos.z};
    return true;
}
void api_graphics_set(const GamicGraphics* settings)
{
    if (settings)
    {
        g_app->set_graphics(*settings);
    }
}
void api_graphics_get(GamicGraphics* out)
{
    if (out)
    {
        *out = g_app->graphics();
    }
}
void api_ui_set_text_scale(float scale)
{
    g_app->ui().set_text_scale(scale);
}
void api_ui_navigate(int32_t direction)
{
    if (direction >= 0 && direction <= 4)
    {
        g_app->ui().navigate(static_cast<UiNav>(direction));
    }
}

void* api_blob_alloc(const char* name, uint64_t bytes)
{
    return name ? g_app->blob_alloc(name, bytes) : nullptr;
}
void* api_blob_get(const char* name, uint64_t* bytes)
{
    return name ? g_app->blob_get(name, bytes) : nullptr;
}
void api_blob_free(const char* name)
{
    if (name)
    {
        g_app->blob_free(name);
    }
}

bool api_decode_audio(const char* path, const char* blob, GamicAudioInfo* info)
{
    if (!path || !blob)
    {
        return false;
    }
    namespace fs = std::filesystem;
    std::error_code fs_error;
    std::string full = fs::path(path).is_absolute() ? path : (fs::path(g_app->assets_dir()) / path).string();
    DecodedAudio audio;
    std::string err;
    if (!decode_audio_file(full, audio, &err))
    {
        GAMIC_ERROR("audio", "decode_audio: %s", err.c_str());
        return false;
    }
    void* dst = g_app->blob_alloc(blob, audio.samples.size() * sizeof(float));
    std::memcpy(dst, audio.samples.data(), audio.samples.size() * sizeof(float));
    if (info)
    {
        *info = {audio.frames, audio.channels, audio.sample_rate,
                 static_cast<double>(audio.frames) / audio.sample_rate};
    }
    GAMIC_INFO("audio", "decoded %s -> blob \"%s\" (%.2f s, %u ch, %u Hz)", path, blob,
               static_cast<double>(audio.frames) / audio.sample_rate, audio.channels, audio.sample_rate);
    return true;
}

bool api_bgm_play(const char* blob, uint32_t channels, uint32_t rate, float volume, float fade)
{
    if (!blob || !*blob)
    {
        g_app->audio().bgm_play("", nullptr, 0, 0, 0, 0, fade);
        return true;
    }
    uint64_t bytes = 0;
    auto* pcm = static_cast<const float*>(g_app->blob_get(blob, &bytes));
    if (!pcm || channels == 0 || channels > 2 || rate == 0)
    {
        GAMIC_ERROR("audio", "bgm_play(\"%s\", %u ch, %u Hz): %s", blob, channels, rate,
                    !pcm ? "no blob by that name (create it with blob_alloc or decode_audio)"
                         : "channels must be 1 or 2 and the rate > 0");
        return false;
    }
    g_app->audio().bgm_play(blob, pcm, static_cast<uint32_t>(bytes / sizeof(float) / channels), channels,
                            rate, volume, fade);
    return true;
}
void api_bgm_set_volume(float v)
{
    g_app->audio().bgm_set_volume(v);
}
uint32_t api_language(char* out, uint32_t cap)
{
    const std::string language = g_app->language();
    if (out && cap)
    {
        std::snprintf(out, cap, "%s", language.c_str());
    }
    return static_cast<uint32_t>(language.size());
}
bool api_set_language(const char* lang)
{
    return g_app->set_language(lang ? lang : "");
}
const char* api_tr(const char* text)
{
    return g_app->i18n().tr(text);
}
bool api_music_set(const char* blob, uint32_t channels, uint32_t sample_rate)
{
    uint64_t bytes = 0;
    auto* pcm = static_cast<const float*>(blob ? g_app->blob_get(blob, &bytes) : nullptr);
    if (!pcm)
    {
        GAMIC_ERROR("music", "music_set: no blob named \"%s\" (create it with blob_alloc or decode_audio)",
                    blob ? blob : "");
        return false;
    }
    if (channels == 0)
    {
        GAMIC_ERROR("music", "music_set(\"%s\"): channels must be >= 1", blob);
        return false;
    }
    return g_app->music().set(pcm, bytes / sizeof(float) / channels, channels, sample_rate, blob);
}
void api_music_play(double from)
{
    g_app->music().play(from, g_app->current_tick());
}
void api_music_pause()
{
    g_app->music().pause(g_app->current_tick(), g_app->step_seconds());
}
double api_music_time()
{
    return g_app->music().time(g_app->current_tick(), g_app->step_seconds());
}
bool api_music_playing()
{
    return g_app->music().playing();
}
void api_music_set_volume(float v)
{
    g_app->music().set_volume(v);
}
GamicMaterial api_load_material(const char* path)
{
    return {path ? g_app->assets().material(path) : 0u};
}
GamicMesh api_create_mesh(const char* name, const GamicVertex* v, uint32_t vertex_count, const uint32_t* idx,
                          uint32_t index_count)
{
    MeshData data;
    if (v && vertex_count)
    {
        // game vertices have no color: white
        data.vertices.reserve(vertex_count);
        for (uint32_t i = 0; i < vertex_count; ++i)
        {
            data.vertices.push_back({v[i].position.x, v[i].position.y, v[i].position.z, v[i].normal.x,
                                     v[i].normal.y, v[i].normal.z, v[i].uv.x, v[i].uv.y});
        }
    }
    if (idx && index_count)
    {
        data.indices.assign(idx, idx + index_count);
    }
    return {g_app->assets().create_mesh(name ? name : "", data)};
}
void api_set_shader_globals(const float* values, uint32_t count)
{
    if (g_app->in_render())
    {
        g_app->renderer().set_globals(values, count);
    }
}
void api_draw_quad(const GamicVec2* corners, const GamicVec2* uvs, GamicColor color, GamicTexture tex,
                   uint32_t flags)
{
    if (!g_app->in_render() || !corners)
    {
        return;
    }
    const Vec2 points[4] = {corners[0], corners[1], corners[2], corners[3]};
    const Vec2 def[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const Vec2 uv[4] = {uvs ? Vec2(uvs[0]) : def[0], uvs ? Vec2(uvs[1]) : def[1], uvs ? Vec2(uvs[2]) : def[2],
                        uvs ? Vec2(uvs[3]) : def[3]};
    g_app->renderer().draw_screen_quad(points, uv, color, tex.id,
                                       (flags & GAMIC_QUAD_ADDITIVE) ? BlendMode::Additive : BlendMode::Alpha,
                                       (flags & GAMIC_QUAD_NEAREST) == 0);
}
void api_lit_begin()
{
    if (g_app->in_render())
    {
        g_app->renderer().begin_lit_2d();
    }
}
void api_lit_layer(float plane, float lit, float depth, float sway)
{
    if (g_app->in_render())
    {
        g_app->renderer().set_lit_layer(plane, lit, depth, sway);
    }
}
void api_lit_end(const GamicLight2D* light)
{
    if (!g_app->in_render())
    {
        return;
    }
    Light2D out;
    if (light)
    {
        out.sun_toward = light->sun_toward;
        out.sun = light->sun;
        out.sky = light->sky;
        out.ground = light->ground;
        out.haze = light->haze;
        out.emissive_gain = light->emissive_gain;
        out.bloom_strength = light->bloom_strength;
        out.bloom_threshold = light->bloom_threshold;
        for (uint32_t index = 0; light->points && index < light->point_count; index++)
        {
            const GamicPointLight2D& point = light->points[index];
            out.points.push_back({point.position, point.height, point.radius, point.color});
        }
        if (light->palette)
        {
            out.palette.assign(light->palette, light->palette + light->palette_count);
        }
        out.far_ambient = light->far_ambient;
        out.rim = light->rim;
        out.rim_width = light->rim_width;
        out.shadow = light->shadow;
        out.shadow_reach = light->shadow_reach;
        out.glow_spill = light->glow_spill;
        out.spill_radius = light->spill_radius;
        out.dapple = light->dapple;
        out.dapple_scale = light->dapple_scale;
        out.world_origin = Vec2(light->world_origin);
        out.time = light->time;
        out.dither = light->dither;
        out.view = std::clamp(light->view, 0, GAMIC_LIT_VIEWS - 1);
    }
    g_app->renderer().end_lit_2d(out);
}
void api_set_texture_maps(GamicTexture texture, GamicTexture normal, GamicTexture emissive)
{
    g_app->renderer().set_texture_maps(texture.id, normal.id, emissive.id);
}
void api_particle_burst(GamicEntity emitter, GamicVec3 origin, uint32_t count, GamicColor color)
{
    if (g_app->in_render())
    {
        return; // simulation state: update only
    }
    g_app->effects().burst(emitter, origin, count, color);
}
GamicFont api_load_font(const char* path)
{
    if (!path)
    {
        return {0};
    }
    std::string err;
    uint32_t id = g_app->fonts().load(g_app->assets().full_path(path), &err);
    if (!id)
    {
        GAMIC_ERROR("fonts", "load_font(\"%s\"): %s", path, err.c_str());
    }
    return {id};
}
void api_draw_text_font(GamicFont font, GamicVec2 pos, float size_px, GamicColor color, const char* text)
{
    if (!g_app->in_render())
    {
        return;
    }
    if (font.id == 0)
    {
        g_app->renderer().draw_text(pos, size_px / 10.0f, color, text);
    }
    else
    {
        g_app->fonts().draw(font.id, pos, size_px, color, text);
    }
}
GamicVec2 api_measure_text_font(GamicFont font, float size_px, const char* text)
{
    if (font.id == 0)
    {
        return g_app->renderer().measure_text(text, size_px / 10.0f);
    }
    return g_app->fonts().measure(font.id, size_px, text);
}
uint32_t api_ui_load(const char* path)
{
    if (!path)
    {
        return 0;
    }
    std::string err;
    uint32_t id = g_app->ui().load(path, &err);
    if (!id)
    {
        GAMIC_ERROR("ui", "ui_load(\"%s\"): %s", path, err.c_str());
    }
    return id;
}
void api_ui_show(uint32_t doc, bool visible)
{
    g_app->ui().show(doc, visible);
}
uint32_t api_ui_actions(GamicUiAction* out, uint32_t cap)
{
    const auto& a = g_app->ui().actions();
    if (out)
    {
        for (uint32_t i = 0; i < cap && i < a.size(); ++i)
        {
            out[i] = a[i];
        }
    }
    return static_cast<uint32_t>(a.size());
}
uint32_t api_read_asset(const char* path, void* out, uint32_t cap)
{
    if (!path)
    {
        return 0;
    }
    std::ifstream file(std::filesystem::path(g_app->assets_dir()) / path, std::ios::binary | std::ios::ate);
    if (!file)
    {
        GAMIC_ERROR("assets", "read_asset: no file %s under %s", path, g_app->assets_dir().c_str());
        return 0;
    }
    const auto size = static_cast<uint32_t>(file.tellg());
    if (out && cap)
    {
        file.seekg(0);
        file.read(static_cast<char*>(out), std::min(size, cap));
    }
    return size;
}
void api_mouse(GamicMouse* out)
{
    if (out)
    {
        *out = g_app->mouse_this_tick();
    }
}
uint32_t api_game_command(uint32_t index, char* out, uint32_t cap)
{
    const auto& commands = g_app->game_commands();
    if (index >= commands.size())
    {
        return 0;
    }
    if (out && cap)
    {
        std::snprintf(out, cap, "%s", commands[index].c_str());
    }
    return static_cast<uint32_t>(commands[index].size() + 1);
}
bool api_ui_element_rect(const char* id, float* xywh)
{
    return id && xywh && g_app->ui().element_rect(id, xywh);
}
uint32_t api_get_input_events(GamicInputEvent* out, uint32_t cap)
{
    const auto& events = g_app->api_input_events();
    if (out)
    {
        for (uint32_t i = 0; i < cap && i < events.size(); ++i)
        {
            out[i] = events[i];
        }
    }
    return static_cast<uint32_t>(events.size());
}

// Entities, components, scenes, physics, input, assets and blobs.
void fill_world_api(GamicEngineAPI& api)
{
    api.api_version = GAMIC_ENGINE_API_VERSION;
    api.log = api_log;
    api.action_down = api_action_down;
    api.action_pressed = api_action_pressed;
    api.action_released = api_action_released;
    api.load_texture = api_load_texture;
    api.load_mesh = api_load_mesh;
    api.texture_size = api_texture_size;
    api.create_texture = api_create_texture;
    api.update_texture = api_update_texture;
    api.lit_begin = api_lit_begin;
    api.lit_layer = api_lit_layer;
    api.lit_end = api_lit_end;
    api.set_texture_maps = api_set_texture_maps;
    api.local_time = api_local_time;
    api.language = api_language;
    api.set_language = api_set_language;
    api.tr = api_tr;
    api.load_sound = api_load_sound;
    api.create_entity = api_create_entity;
    api.destroy_entity = api_destroy_entity;
    api.is_alive = api_is_alive;
    api.find_entity = api_find_entity;
    api.entity_name = api_entity_name;
    api.add_component = api_add_component;
    api.get_component = api_get_component;
    api.remove_component = api_remove_component;
    api.query = api_query;
    api.load_scene = api_load_scene;
    api.spawn_prefab = api_spawn_prefab;
    api.raycast = api_raycast;
    api.contacts = api_contacts;
    api.apply_impulse = api_apply_impulse;
    api.animation_duration = api_animation_duration;
    api.pointer = api_get_pointer;
    api.blob_alloc = api_blob_alloc;
    api.blob_get = api_blob_get;
    api.blob_free = api_blob_free;
    api.input_events = api_get_input_events;
    api.game_command = api_game_command;
    api.mouse = api_mouse;
    api.read_asset = api_read_asset;
    api.gamepad = api_gamepad;
    api.joint_position = api_joint_position;
}

// Drawing (render), materials, meshes from code, fonts, and UI documents.
void fill_drawing_api(GamicEngineAPI& api)
{
    api.measure_text = api_measure_text;
    api.set_clear_color = api_set_clear_color;
    api.draw_text = api_draw_text;
    api.draw_rect = api_draw_rect;
    api.debug_line = api_debug_line;
    api.load_material = api_load_material;
    api.create_mesh = api_create_mesh;
    api.set_shader_globals = api_set_shader_globals;
    api.draw_quad = api_draw_quad;
    api.particle_burst = api_particle_burst;
    api.load_font = api_load_font;
    api.draw_text_font = api_draw_text_font;
    api.measure_text_font = api_measure_text_font;
    api.ui_load = api_ui_load;
    api.ui_show = api_ui_show;
    api.ui_actions = api_ui_actions;
    api.world_to_screen = api_world_to_screen;
    api.graphics_set = api_graphics_set;
    api.graphics_get = api_graphics_get;
    api.ui_set_text_scale = api_ui_set_text_scale;
    api.ui_navigate = api_ui_navigate;
    api.ui_element_rect = api_ui_element_rect;
}

// Sounds, generated samples, decoded audio, the music clock and background music.
void fill_audio_api(GamicEngineAPI& api)
{
    api.bgm_play = api_bgm_play;
    api.bgm_set_volume = api_bgm_set_volume;
    api.play_sound = api_play_sound;
    api.decode_audio = api_decode_audio;
    api.music_set = api_music_set;
    api.music_play = api_music_play;
    api.music_pause = api_music_pause;
    api.music_time = api_music_time;
    api.music_playing = api_music_playing;
    api.music_set_volume = api_music_set_volume;
    api.play_samples = api_play_samples;
}
} // namespace

// ---- Blobs ------------------------------------------------------------------------------------
void* App::blob_alloc(const std::string& name, uint64_t bytes)
{
    if (music_.source() == name)
    {
        GAMIC_WARN("music", "blob \"%s\" re-allocated while it is the current song: music stopped",
                   name.c_str());
        music_.clear();
    }
    std::vector<uint8_t>& b = blobs_[name];
    b.assign(static_cast<size_t>(bytes), 0);
    return b.empty() ? static_cast<void*>(&b) : b.data(); // non-null even for 0 bytes
}

void* App::blob_get(const std::string& name, uint64_t* bytes)
{
    auto it = blobs_.find(name);
    if (bytes)
    {
        *bytes = it == blobs_.end() ? 0 : it->second.size();
    }
    if (it == blobs_.end())
    {
        return nullptr;
    }
    return it->second.empty() ? static_cast<void*>(&it->second) : it->second.data();
}

void App::blob_free(const std::string& name)
{
    if (music_.source() == name)
    {
        music_.clear();
    }
    blobs_.erase(name);
}

void App::build_api()
{
    g_app = this;
    api_.api_version = GAMIC_ENGINE_API_VERSION;
    fill_world_api(api_);
    fill_drawing_api(api_);
    fill_audio_api(api_);
    fill_platform_api(api_, this);
}

} // namespace gamic
