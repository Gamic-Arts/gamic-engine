// The GamicEngineAPI function table: C trampolines forwarding to the single App instance.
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
void api_destroy_entity(GamicEntity e)
{
    g_app->world().destroy(e);
}
bool api_is_alive(GamicEntity e)
{
    return g_app->world().alive(e);
}
GamicEntity api_find_entity(const char* name)
{
    return name ? g_app->world().find(name) : 0;
}
const char* api_entity_name(GamicEntity e)
{
    return g_app->world().name(e).c_str();
}

void* api_add_component(GamicEntity e, GamicComponentId id)
{
    void* p = g_app->world().add(e, id);
    if (!p && g_app->world().alive(e) && !g_app->world().type(id))
    {
        GAMIC_ERROR("world", "add_component: unknown component id 0x%08x (registered: %s)", id,
                    g_app->world().type_names().c_str());
    }
    return p;
}
void* api_get_component(GamicEntity e, GamicComponentId id)
{
    return g_app->world().get(e, id);
}
bool api_remove_component(GamicEntity e, GamicComponentId id)
{
    return g_app->world().remove(e, id);
}

uint32_t api_query(const GamicComponentId* ids, uint32_t count, GamicEntity* out, uint32_t cap)
{
    std::vector<GamicEntity> r = g_app->world().query(ids, count);
    uint32_t n = static_cast<uint32_t>(r.size());
    if (out)
    {
        std::memcpy(out, r.data(), std::min(n, cap) * sizeof(GamicEntity));
    }
    return n;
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
    GamicEntity e = g_app->serializer().spawn_prefab(path, name ? name : "", &err);
    if (!e)
    {
        GAMIC_ERROR("scene", "spawn_prefab(%s): %s", path, err.c_str());
    }
    return e;
}

bool api_raycast(GamicVec3 origin, GamicVec3 dir, float max_distance, GamicRayHit* hit)
{
    return g_app->physics().raycast(origin, dir, max_distance, hit);
}
uint32_t api_contacts(GamicContact* out, uint32_t cap)
{
    const auto& c = g_app->physics().contacts();
    auto n = static_cast<uint32_t>(c.size());
    if (out)
    {
        std::memcpy(out, c.data(), std::min(n, cap) * sizeof(GamicContact));
    }
    return n;
}
void api_apply_impulse(GamicEntity e, GamicVec3 impulse)
{
    g_app->physics().apply_impulse(e, impulse);
}

void api_play_sound(GamicSound s, float volume)
{
    if (s.id)
    {
        g_app->audio().play(g_app->assets().sound_full_path(s.id), volume);
    }
}

float api_animation_duration(GamicMesh mesh, const char* clip)
{
    const Skeleton* sk = g_app->assets().skeleton(mesh.id);
    const AnimClip* c = sk && clip ? sk->clip(clip) : nullptr;
    return c ? c->duration : -1.0f;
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

void api_set_clear_color(GamicColor c)
{
    g_app->renderer().set_clear_color(c);
}
void api_draw_text(GamicVec2 p, float scale, GamicColor c, const char* text)
{
    if (g_app->in_render())
    {
        g_app->renderer().draw_text(p, scale, c, text);
    }
}
void api_draw_rect(GamicVec2 p, GamicVec2 size, GamicColor c, GamicTexture t)
{
    if (g_app->in_render())
    {
        g_app->renderer().draw_rect(p, size, c, t.id);
    }
}
void api_debug_line(GamicVec3 a, GamicVec3 b, GamicColor c)
{
    if (g_app->in_render())
    {
        g_app->renderer().debug_line(a, b, c);
    }
}
bool api_speech_start(const char* lang)
{
    return g_app->speech().start(lang ? lang : "");
}
void api_speech_stop()
{
    g_app->speech().stop();
}
uint32_t api_speech_status(char* reason, uint32_t cap)
{
    if (reason && cap)
    {
        std::snprintf(reason, cap, "%s", g_app->speech().reason().c_str());
    }
    return static_cast<uint32_t>(g_app->speech().state());
}
uint32_t api_speech_results(GamicSpeechResult* out, uint32_t max)
{
    const auto& rs = g_app->speech().results();
    if (!out)
    {
        return static_cast<uint32_t>(rs.size());
    }
    uint32_t n = 0;
    for (; n < max && n < rs.size(); ++n)
    {
        GamicSpeechResult& r = out[n];
        r = {};
        r.final = rs[n].final;
        for (const auto& a : rs[n].alternatives)
        {
            if (r.count >= 5)
            {
                break;
            }
            std::snprintf(r.alternatives[r.count++], sizeof r.alternatives[0], "%s", a.c_str());
        }
    }
    return n;
}
void api_play_samples(const float* samples, uint32_t frames, uint32_t channels, uint32_t rate, float volume,
                      float pan)
{
    g_app->audio().play_samples(samples, frames, channels, rate, volume, pan);
}
bool api_world_to_screen(GamicVec3 p, GamicVec2* out)
{
    Vec2 s;
    if (!out || !g_app->world_to_screen({p.x, p.y, p.z}, s))
    {
        return false;
    }
    *out = {s.x, s.y};
    return true;
}
void api_gamepad(GamicGamepad* out)
{
    if (out)
    {
        *out = g_app->gamepads().state();
    }
}
bool api_joint_position(GamicEntity e, const char* joint, GamicVec3* out)
{
    Vec3 p;
    if (!out || !joint || !g_app->joint_position(e, joint, p))
    {
        return false;
    }
    *out = {p.x, p.y, p.z};
    return true;
}
void api_graphics_set(const GamicGraphics* s)
{
    if (s)
    {
        g_app->set_graphics(*s);
    }
}
void api_graphics_get(GamicGraphics* out)
{
    if (out)
    {
        *out = g_app->graphics();
    }
}
void api_ui_set_text_scale(float k)
{
    g_app->ui().set_text_scale(k);
}
void api_ui_navigate(int32_t d)
{
    if (d >= 0 && d <= 4)
    {
        g_app->ui().navigate(static_cast<UiNav>(d));
    }
}
bool api_mic_open()
{
    return g_app->mic().open();
}
void api_mic_close()
{
    g_app->mic().close();
}
float api_mic_level()
{
    return g_app->mic().level();
}
uint32_t api_ws_open(const char* url)
{
    return url ? g_app->websockets().open(url) : 0;
}
uint32_t api_ws_status(uint32_t ws)
{
    return static_cast<uint32_t>(g_app->websockets().status(ws));
}
bool api_ws_send(uint32_t ws, const char* text, uint32_t bytes)
{
    return text && g_app->websockets().send(ws, std::string_view(text, bytes));
}
uint32_t api_ws_receive(uint32_t ws, char* out, uint32_t cap)
{
    return g_app->websockets().receive(ws, out, cap);
}
void api_ws_close(uint32_t ws)
{
    g_app->websockets().close(ws);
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
    std::error_code ec;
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
    const std::string l = g_app->language();
    if (out && cap)
    {
        std::snprintf(out, cap, "%s", l.c_str());
    }
    return static_cast<uint32_t>(l.size());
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
GamicMesh api_create_mesh(const char* name, const GamicVertex* v, uint32_t nv, const uint32_t* idx,
                          uint32_t ni)
{
    MeshData data;
    if (v && nv)
    {
        // game vertices have no color: white
        data.vertices.reserve(nv);
        for (uint32_t i = 0; i < nv; ++i)
        {
            data.vertices.push_back({v[i].position.x, v[i].position.y, v[i].position.z, v[i].normal.x,
                                     v[i].normal.y, v[i].normal.z, v[i].uv.x, v[i].uv.y});
        }
    }
    if (idx && ni)
    {
        data.indices.assign(idx, idx + ni);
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
    const Vec2 p[4] = {corners[0], corners[1], corners[2], corners[3]};
    const Vec2 def[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const Vec2 uv[4] = {uvs ? Vec2(uvs[0]) : def[0], uvs ? Vec2(uvs[1]) : def[1], uvs ? Vec2(uvs[2]) : def[2],
                        uvs ? Vec2(uvs[3]) : def[3]};
    g_app->renderer().draw_screen_quad(p, uv, color, tex.id,
                                       (flags & GAMIC_QUAD_ADDITIVE) ? BlendMode::Additive : BlendMode::Alpha,
                                       (flags & GAMIC_QUAD_NEAREST) == 0);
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
void api_draw_text_font(GamicFont font, GamicVec2 pos, float px, GamicColor color, const char* text)
{
    if (!g_app->in_render())
    {
        return;
    }
    if (font.id == 0)
    {
        g_app->renderer().draw_text(pos, px / 10.0f, color, text);
    }
    else
    {
        g_app->fonts().draw(font.id, pos, px, color, text);
    }
}
GamicVec2 api_measure_text_font(GamicFont font, float px, const char* text)
{
    if (font.id == 0)
    {
        return g_app->renderer().measure_text(text, px / 10.0f);
    }
    return g_app->fonts().measure(font.id, px, text);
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
    std::ifstream in(std::filesystem::path(g_app->assets_dir()) / path, std::ios::binary | std::ios::ate);
    if (!in)
    {
        GAMIC_ERROR("assets", "read_asset: no file %s under %s", path, g_app->assets_dir().c_str());
        return 0;
    }
    const auto size = static_cast<uint32_t>(in.tellg());
    if (out && cap)
    {
        in.seekg(0);
        in.read(static_cast<char*>(out), std::min(size, cap));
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
    const auto& c = g_app->game_commands();
    if (index >= c.size())
    {
        return 0;
    }
    if (out && cap)
    {
        std::snprintf(out, cap, "%s", c[index].c_str());
    }
    return static_cast<uint32_t>(c[index].size() + 1);
}
bool api_ui_element_rect(const char* id, float* xywh)
{
    return id && xywh && g_app->ui().element_rect(id, xywh);
}
void api_open_file_dialog(const char* name, const char* ext)
{
    g_app->platform().open_file_dialog(g_app->window(), name ? name : "Files", ext ? ext : "");
}
bool api_take_picked_file(char* out, uint32_t cap)
{
    std::string p;
    if (!out || cap == 0 || !g_app->platform().take_picked_file(p))
    {
        return false;
    }
    std::strncpy(out, p.c_str(), cap - 1);
    out[cap - 1] = '\0';
    if (p.size() >= cap)
    {
        GAMIC_WARN("platform", "picked path truncated to %u bytes: %s", cap - 1, p.c_str());
    }
    return true;
}
bool api_save_data(const char* name, const void* data, uint32_t bytes)
{
    return name && (data || bytes == 0) && g_app->platform().save(name, data, bytes);
}
uint32_t api_load_data(const char* name, void* out, uint32_t cap)
{
    return name ? g_app->platform().load(name, out, cap) : 0;
}
void api_haptic(uint32_t kind)
{
    g_app->platform().haptic(kind);
}

// platform services (platform/services.h)
std::string str_or_empty(const char* s)
{
    return s ? std::string(s) : std::string();
}
void api_ads_start()
{
    g_app->services().ads_start();
}
uint32_t api_ads_state()
{
    return static_cast<uint32_t>(g_app->services().ads_state());
}
void api_ads_request_tracking()
{
    g_app->services().ads_request_tracking();
}
bool api_ads_privacy_required()
{
    return g_app->services().ads_privacy_required();
}
void api_ads_privacy_show()
{
    g_app->services().ads_privacy_show();
}
void api_ad_load(uint32_t kind, const char* unit)
{
    g_app->services().ad_load(kind, str_or_empty(unit));
}
uint32_t api_ad_status(uint32_t kind)
{
    return static_cast<uint32_t>(g_app->services().ad_status(kind));
}
bool api_ad_show(uint32_t kind)
{
    return g_app->services().ad_show(kind);
}
uint32_t api_ad_take_result(uint32_t kind)
{
    return static_cast<uint32_t>(g_app->services().ad_take_result(kind));
}
void api_gs_sign_in()
{
    g_app->services().gs_sign_in();
}
uint32_t api_gs_state()
{
    return static_cast<uint32_t>(g_app->services().gs_state());
}
void api_gs_submit(const char* board, int64_t score)
{
    g_app->services().gs_submit(str_or_empty(board), score);
}
void api_gs_unlock(const char* id)
{
    g_app->services().gs_unlock(str_or_empty(id));
}
void api_gs_show(const char* board, uint32_t scope)
{
    g_app->services().gs_show(str_or_empty(board), scope);
}
bool api_cloud_set(const char* key, const void* data, uint32_t bytes)
{
    return data && g_app->services().cloud_set(str_or_empty(key), data, bytes);
}
uint32_t api_cloud_get(const char* key, void* out, uint32_t cap)
{
    return g_app->services().cloud_get(str_or_empty(key), out, cap);
}
uint32_t api_cloud_changes()
{
    return g_app->services().cloud_changes();
}
void api_notify_request()
{
    g_app->services().notify_request();
}
uint32_t api_notify_permission()
{
    return static_cast<uint32_t>(g_app->services().notify_permission());
}
void api_notify_schedule(const char* id, const char* title, const char* body, int32_t date, int32_t hhmm)
{
    g_app->services().notify_schedule(str_or_empty(id), str_or_empty(title), str_or_empty(body), date, hhmm);
}
void api_notify_cancel(const char* prefix)
{
    g_app->services().notify_cancel(str_or_empty(prefix));
}
uint32_t api_read_app_file(const char* name, void* out, uint32_t cap)
{
    return g_app->services().read_app_file(str_or_empty(name), out, cap);
}
uint32_t api_get_input_events(GamicInputEvent* out, uint32_t cap)
{
    const auto& ev = g_app->api_input_events();
    if (out)
    {
        for (uint32_t i = 0; i < cap && i < ev.size(); ++i)
        {
            out[i] = ev[i];
        }
    }
    return static_cast<uint32_t>(ev.size());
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
    api_.log = api_log;
    api_.action_down = api_action_down;
    api_.action_pressed = api_action_pressed;
    api_.action_released = api_action_released;
    api_.load_texture = api_load_texture;
    api_.load_mesh = api_load_mesh;
    api_.texture_size = api_texture_size;
    api_.local_time = api_local_time;
    api_.bgm_play = api_bgm_play;
    api_.bgm_set_volume = api_bgm_set_volume;
    api_.language = api_language;
    api_.set_language = api_set_language;
    api_.tr = api_tr;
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
    api_.blob_alloc = api_blob_alloc;
    api_.ws_open = api_ws_open;
    api_.ws_status = api_ws_status;
    api_.ws_send = api_ws_send;
    api_.ws_receive = api_ws_receive;
    api_.ws_close = api_ws_close;
    api_.blob_get = api_blob_get;
    api_.blob_free = api_blob_free;
    api_.decode_audio = api_decode_audio;
    api_.music_set = api_music_set;
    api_.music_play = api_music_play;
    api_.music_pause = api_music_pause;
    api_.music_time = api_music_time;
    api_.music_playing = api_music_playing;
    api_.music_set_volume = api_music_set_volume;
    api_.input_events = api_get_input_events;
    api_.load_material = api_load_material;
    api_.create_mesh = api_create_mesh;
    api_.set_shader_globals = api_set_shader_globals;
    api_.draw_quad = api_draw_quad;
    api_.particle_burst = api_particle_burst;
    api_.load_font = api_load_font;
    api_.draw_text_font = api_draw_text_font;
    api_.measure_text_font = api_measure_text_font;
    api_.ui_load = api_ui_load;
    api_.ui_show = api_ui_show;
    api_.ui_actions = api_ui_actions;
    api_.game_command = api_game_command;
    api_.mouse = api_mouse;
    api_.read_asset = api_read_asset;
    api_.speech_start = api_speech_start;
    api_.speech_stop = api_speech_stop;
    api_.speech_status = api_speech_status;
    api_.speech_results = api_speech_results;
    api_.mic_open = api_mic_open;
    api_.mic_close = api_mic_close;
    api_.mic_level = api_mic_level;
    api_.play_samples = api_play_samples;
    api_.world_to_screen = api_world_to_screen;
    api_.gamepad = api_gamepad;
    api_.joint_position = api_joint_position;
    api_.graphics_set = api_graphics_set;
    api_.graphics_get = api_graphics_get;
    api_.ui_set_text_scale = api_ui_set_text_scale;
    api_.ui_navigate = api_ui_navigate;
    api_.ui_element_rect = api_ui_element_rect;
    api_.open_file_dialog = api_open_file_dialog;
    api_.take_picked_file = api_take_picked_file;
    api_.save_data = api_save_data;
    api_.load_data = api_load_data;
    api_.haptic = api_haptic;
    api_.ads_start = api_ads_start;
    api_.ads_state = api_ads_state;
    api_.ads_request_tracking = api_ads_request_tracking;
    api_.ads_privacy_required = api_ads_privacy_required;
    api_.ads_privacy_show = api_ads_privacy_show;
    api_.ad_load = api_ad_load;
    api_.ad_status = api_ad_status;
    api_.ad_show = api_ad_show;
    api_.ad_take_result = api_ad_take_result;
    api_.gs_sign_in = api_gs_sign_in;
    api_.gs_state = api_gs_state;
    api_.gs_submit = api_gs_submit;
    api_.gs_unlock = api_gs_unlock;
    api_.gs_show = api_gs_show;
    api_.cloud_set = api_cloud_set;
    api_.cloud_get = api_cloud_get;
    api_.cloud_changes = api_cloud_changes;
    api_.notify_request = api_notify_request;
    api_.notify_permission = api_notify_permission;
    api_.notify_schedule = api_notify_schedule;
    api_.notify_cancel = api_notify_cancel;
    api_.read_app_file = api_read_app_file;
}

} // namespace gamic
