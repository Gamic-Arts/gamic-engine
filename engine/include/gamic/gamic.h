// gamic.h — the game-facing C++ layer. Game code includes only this header.
//
// A game is one reflected state struct whose member functions are the callbacks:
//
//   struct MyGame {
//       int score = 0;
//       void init(gamic::Game& g);          // optional: first launch / reset / scenario start
//       void update(gamic::Game& g);        // required: one fixed tick
//       void render(gamic::View& v) const;  // optional: HUD and debug lines
//       void on_reload(gamic::Game& g);     // optional: after a hot reload
//   };
//   GAMIC_STATE(MyGame, score)
//   GAMIC_GAME(MyGame, "mygame", ComponentA, ComponentB)
//
// Game and View are created fresh for every call (never store them). Everything here is header-only
// and talks to the engine through game_api.h, so the engine ABI is unaffected.
#pragma once

#include <gamic/game.h>
#include <gamic/meshes.h>
#include <gamic/ui.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace gamic {

// printf into a fixed buffer: ui.label_in(row, format("score %d", score)).
struct Text
{
    char str[256];
    operator const char*() const { return str; } // NOLINT(google-explicit-constructor)
};
#if defined(__clang__) || defined(__GNUC__)
__attribute__((format(printf, 1, 2)))
#endif
inline Text format(const char* fmt, ...)
{
    Text t{};
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(t.str, sizeof(t.str), fmt, args);
    va_end(args);
    return t;
}

// Named actions from assets/config/input.json.
class Input
{
public:
    explicit Input(const GamicEngineAPI* api) : api_(api) {}

    bool down(const char* action) const { return api_->action_down(action_id(action)); }
    bool pressed(const char* action) const { return api_->action_pressed(action_id(action)); }
    bool released(const char* action) const { return api_->action_released(action_id(action)); }

    // 2D axis from the actions <name>_left, <name>_right, <name>_down, <name>_up.
    // x = right, y = up, length <= 1 (diagonals are normalized).
    Vec2 axis(const char* name) const
    {
        auto held = [&](const char* dir)
        {
            return down(format("%s_%s", name, dir)) ? 1.0f : 0.0f;
        };
        return normalize_or_zero(Vec2{held("right") - held("left"), held("up") - held("down")});
    }

    GamicPointer pointer() const
    {
        GamicPointer p{};
        api_->pointer(&p);
        return p;
    }
    // Gamepad sticks (+y up, dead zone applied) and triggers this tick; buttons are actions ("Pad:A" in
    // input.json).
    GamicGamepad gamepad() const
    {
        GamicGamepad p{};
        api_->gamepad(&p);
        return p;
    }
    // Mouse motion/wheel/buttons this tick (camera orbit and zoom): bit 1 of buttons = right held.
    GamicMouse mouse() const
    {
        GamicMouse m{};
        api_->mouse(&m);
        return m;
    }

    // Events delivered this tick, oldest first, with sub-tick timestamps (`time`, `music_time`).
    // Use them when the exact moment matters (rhythm judging, swipes); `pressed`/`down` otherwise.
    std::vector<GamicInputEvent> events() const
    {
        std::vector<GamicInputEvent> out(16);
        uint32_t n = api_->input_events(out.data(), static_cast<uint32_t>(out.size()));
        if (n > out.size())
        {
            out.resize(n);
            n = api_->input_events(out.data(), n);
        }
        out.resize(n);
        return out;
    }
    static bool is(const GamicInputEvent& e, const char* action) { return e.action == action_id(action); }

private:
    const GamicEngineAPI* api_;
};

// A click on a UI document element with data-event-click="action('name', args...)".
struct UiAction
{
    GamicUiAction raw;
    bool is(const char* name) const { return std::strcmp(raw.name, name) == 0; }
    const char* element() const { return raw.element; }
    const char* text(uint32_t i) const { return i < raw.arg_count ? raw.args[i] : ""; }
    double number(uint32_t i, double fallback = 0) const
    {
        if (i >= raw.arg_count)
        {
            return fallback;
        }
        char* end = nullptr;
        const double v = std::strtod(raw.args[i], &end);
        return end != raw.args[i] ? v : fallback;
    }
};

namespace detail {
// World access shared by Game (read/write) and View (read-only).
template <bool Mutable> class WorldAccess
{
public:
    template <class T> using Ref = std::conditional_t<Mutable, T, const T>;

    explicit WorldAccess(const GamicEngineAPI* api) : api_(api) {}
    const GamicEngineAPI* api() const { return api_; } // escape hatch to the raw C API

    Entity find(const char* name) const { return api_->find_entity(name); }
    bool alive(Entity e) const { return api_->is_alive(e); }
    const char* name(Entity e) const { return api_->entity_name(e); }

    // nullptr if e is dead or lacks T. Pointers die on add/remove of T or destroy; re-fetch after.
    template <class T> Ref<T>* get(Entity e) const
    {
        return static_cast<Ref<T>*>(api_->get_component(e, component_id<T>()));
    }
    template <class T> bool has(Entity e) const { return get<T>(e) != nullptr; }

    // Entities having all of Ts, ascending by index (deterministic order).
    template <class... Ts> std::vector<Entity> query() const
    {
        std::vector<Entity> out;
        for (GamicEntity e : Ecs{api_}.query<Ts...>())
        {
            out.emplace_back(e);
        }
        return out;
    }
    // f(Entity, T1&, T2&, ...) for every entity having all of Ts. f may add/remove/destroy.
    template <class... Ts, class F> void each(F&& f) const
    {
        for (Entity e : query<Ts...>())
        {
            if (!(has<Ts>(e) && ...))
            {
                continue;
            }
            f(e, *get<Ts>(e)...);
        }
    }

#if defined(__clang__) || defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    void log(const char* fmt, ...) const
    {
        char buf[1024];
        va_list args;
        va_start(args, fmt);
        std::vsnprintf(buf, sizeof(buf), fmt, args);
        va_end(args);
        api_->log(GAMIC_LOG_INFO, buf);
    }

protected:
    const GamicEngineAPI* api_;
};
} // namespace detail

// Safe-area insets in virtual px (see GamicFrameInfo).
struct Insets
{
    float left = 0, top = 0, right = 0, bottom = 0;
};

// Passed to init / update / on_reload: simulate, change the world, play sounds.
class Game : public detail::WorldAccess<true>
{
public:
    Game(const GamicEngineAPI* api, const GamicFrameInfo* frame, const GamicInitInfo* init = nullptr)
        : WorldAccess(api), input(api), tick(frame ? frame->tick : 0),
          dt(frame ? static_cast<float>(frame->dt) : 0.0f), time(frame ? frame->time : 0.0),
          width(frame ? frame->width : 0), height(frame ? frame->height : 0),
          safe(frame ? Insets{frame->safe_left, frame->safe_top, frame->safe_right, frame->safe_bottom}
                     : Insets{}),
          init_(init)
    {}

    Input input;
    uint64_t tick;         // index of the tick being simulated
    float dt;              // fixed timestep, seconds
    double time;           // tick * dt
    int32_t width, height; // virtual resolution (UI space)
    Insets
        safe; // virtual px covered by the notch / home indicator (0 on desktop); UI documents: safe_top etc.

    // ---- world
    Entity create(const char* name = nullptr) const { return api_->create_entity(name); }
    void destroy(Entity e) const { api_->destroy_entity(e); }
    template <class T> T* add(Entity e) const
    {
        return static_cast<T*>(api_->add_component(e, component_id<T>()));
    }
    template <class T> bool remove(Entity e) const { return api_->remove_component(e, component_id<T>()); }
    Entity spawn(const char* prefab, const char* name = nullptr) const
    {
        return api_->spawn_prefab(prefab, name);
    }
    bool load_scene(const char* path) const { return api_->load_scene(path); }
    // In init: loads the scene a scenario or --scene asked for, otherwise `default_path`.
    bool load_start_scene(const char* default_path) const
    {
        return load_scene(init_ && init_->scene ? init_->scene : default_path);
    }
    uint64_t seed() const { return init_ ? init_->seed : 0; } // init only: seed for gamic::Rng

    // ---- assets (by path; repeated loads return the same handle)
    GamicTexture texture(const char* path) const { return api_->load_texture(path); }
    Vec2 texture_size(GamicTexture t) const { return api_->texture_size(t); } // pixels; {0, 0} if unknown
    // Languages: the device's ("es-MX"), load a string table (assets/i18n/<lang>.json), translate English
    // text
    std::string language() const
    {
        char buf[32] = {};
        api_->language(buf, sizeof buf);
        return buf;
    }
    bool set_language(const char* lang) const { return api_->set_language(lang); }
    const char* tr(const char* text) const { return api_->tr(text); }
    // Background music: loop a PCM blob, crossfading from the current track ("" fades out); see bgm_play
    bool bgm_play(const char* blob, uint32_t channels, uint32_t rate, float volume = 1,
                  float fade_seconds = 0.9f) const
    {
        return api_->bgm_play(blob, channels, rate, volume, fade_seconds);
    }
    void bgm_set_volume(float volume) const { api_->bgm_set_volume(volume); }
    // The player's calendar date and clock (daily challenges): deterministic within a run (see
    // GamicLocalTime)
    GamicLocalTime local_time() const
    {
        GamicLocalTime t{};
        api_->local_time(&t);
        return t;
    }
    // The text of a file under assets/ (game data such as JSON tables); "" if missing (the engine logs it).
    std::string read_text(const char* path) const
    {
        std::string s(api_->read_asset(path, nullptr, 0), '\0');
        if (!s.empty())
        {
            api_->read_asset(path, s.data(), static_cast<uint32_t>(s.size()));
        }
        return s;
    }
    GamicMesh mesh(const char* path) const { return api_->load_mesh(path); }
    GamicSound sound(const char* path) const { return api_->load_sound(path); }
    GamicMaterial material(const char* path) const { return api_->load_material(path); } // materials/*.json
    GamicFont font(const char* path) const { return api_->load_font(path); }             // fonts/*.ttf|otf
    // Creates/replaces mesh "gen:<name>" (see gamic/meshes.h for builders); scenes may then use it.
    GamicMesh create_mesh(const char* name, const meshes::Mesh& m) const
    {
        return api_->create_mesh(name, m.vertices.data(), static_cast<uint32_t>(m.vertices.size()),
                                 m.indices.data(), static_cast<uint32_t>(m.indices.size()));
    }
    void play_sound(const char* path, float volume = 1.0f) const { api_->play_sound(sound(path), volume); }

    // ---- physics
    std::optional<GamicRayHit> raycast(Vec3 origin, Vec3 direction, float max_distance) const
    {
        GamicRayHit hit{};
        if (api_->raycast(origin, direction, max_distance, &hit))
        {
            return hit;
        }
        return std::nullopt;
    }
    // Contacts that began during the previous tick.
    std::vector<GamicContact> contacts() const
    {
        std::vector<GamicContact> out(64);
        uint32_t n = api_->contacts(out.data(), static_cast<uint32_t>(out.size()));
        if (n > out.size())
        {
            out.resize(n);
            n = api_->contacts(out.data(), n);
        }
        out.resize(n);
        return out;
    }
    // Entities that started touching e during the previous tick.
    std::vector<Entity> touching(Entity e) const
    {
        std::vector<Entity> out;
        for (const GamicContact& c : contacts())
        {
            if (c.a == e)
            {
                out.emplace_back(c.b);
            }
            else if (c.b == e)
            {
                out.emplace_back(c.a);
            }
        }
        return out;
    }
    void apply_impulse(Entity e, Vec3 impulse) const { api_->apply_impulse(e, impulse); }
    // Emits particles from `origin` with `emitter`'s ParticleEmitter settings (color may be HDR).
    void particle_burst(Entity emitter, Vec3 origin, uint32_t count, GamicColor color) const
    {
        api_->particle_burst(emitter, origin, count, color);
    }

    // ---- blobs: engine-owned arrays by name (survive hot reload, cleared on reset). For data that
    // doesn't fit the fixed-size state: song samples, beat grids, generated levels. T must be POD.
    template <class T> std::span<T> blob_alloc(const char* name, size_t count) const
    {
        static_assert(std::is_trivially_copyable_v<T>, "blob element types must be trivially copyable");
        return {static_cast<T*>(api_->blob_alloc(name, count * sizeof(T))), count};
    }
    template <class T> std::span<T> blob(const char* name) const
    {
        // empty if missing
        uint64_t bytes = 0;
        void* p = api_->blob_get(name, &bytes);
        return p ? std::span<T>{static_cast<T*>(p), static_cast<size_t>(bytes / sizeof(T))} : std::span<T>{};
    }
    void blob_free(const char* name) const { api_->blob_free(name); }

    // ---- WebSocket clients (text messages). Connect in the background; read with ws_receive each tick.
    enum class WsStatus : uint32_t
    {
        Connecting = 0,
        Open = 1,
        Closed = 2
    };
    uint32_t ws_open(const char* url) const { return api_->ws_open(url); } // 0 for a bad URL
    WsStatus ws_status(uint32_t ws) const { return static_cast<WsStatus>(api_->ws_status(ws)); }
    bool ws_send(uint32_t ws, std::string_view text) const
    {
        return api_->ws_send(ws, text.data(), static_cast<uint32_t>(text.size()));
    }
    std::optional<std::string> ws_receive(uint32_t ws) const
    {
        // the oldest waiting message, if any
        char small[1024];
        uint32_t n = api_->ws_receive(ws, small, sizeof small);
        if (n == 0)
        {
            return std::nullopt;
        }
        if (n < sizeof small)
        {
            return std::string(small, std::strlen(small) == 0 ? 0 : n);
        }
        std::string big(n + 1, '\0');
        n = api_->ws_receive(ws, big.data(), n + 1);
        big.resize(n);
        return big;
    }
    void ws_close(uint32_t ws) const { api_->ws_close(ws); }
    // Decodes WAV/MP3/FLAC (asset path or absolute) into a blob of interleaved floats.
    std::optional<GamicAudioInfo> decode_audio(const char* path, const char* blob_name) const
    {
        GamicAudioInfo info{};
        if (api_->decode_audio(path, blob_name, &info))
        {
            return info;
        }
        return std::nullopt;
    }

    // ---- music: one song whose position is the game clock (deterministic: derived from ticks).
    bool music_set(const char* blob_name, uint32_t channels, uint32_t sample_rate) const
    {
        return api_->music_set(blob_name, channels, sample_rate);
    }
    void music_play(double from_seconds = 0) const { api_->music_play(from_seconds); }
    void music_pause() const { api_->music_pause(); }
    double music_time() const { return api_->music_time(); } // song seconds at the start of this tick
    bool music_playing() const { return api_->music_playing(); }
    void music_volume(float v) const { api_->music_set_volume(v); }

    // ---- platform: file picking (async), save data, haptics
    void open_file_dialog(const char* filter_name, const char* extensions) const
    {
        api_->open_file_dialog(filter_name, extensions);
    }
    std::optional<std::string> take_picked_file() const
    {
        // a picked or dropped file, once
        char buf[1024];
        if (api_->take_picked_file(buf, sizeof(buf)))
        {
            return std::string(buf);
        }
        return std::nullopt;
    }
    template <class T> bool save(const char* name, const T& value) const
    {
        static_assert(std::is_trivially_copyable_v<T>, "save() stores raw bytes: use a POD struct");
        return api_->save_data(name, &value, sizeof(T));
    }
    template <class T> bool load(const char* name, T& value) const
    {
        // false if missing or a different size
        static_assert(std::is_trivially_copyable_v<T>, "load() reads raw bytes: use a POD struct");
        T tmp;
        if (api_->load_data(name, &tmp, sizeof(T)) != sizeof(T))
        {
            return false;
        }
        value = tmp;
        return true;
    }
    enum class Haptic : uint32_t
    {
        Light = 0,
        Medium = 1,
        Heavy = 2
    };
    void haptic(Haptic kind) const { api_->haptic(static_cast<uint32_t>(kind)); }

    // ---- platform services (game_api.h): ads, Game Center / Play Games, cloud store, reminders. All async:
    // poll.
    enum class AdsState : uint32_t
    {
        Idle,
        Consent,
        NeedsTracking,
        Ready,
        Unavailable
    };
    enum class Ad : uint32_t
    {
        Interstitial = 0,
        Rewarded = 1
    };
    enum class AdStatus : uint32_t
    {
        None,
        Loading,
        Loaded,
        Showing,
        Failed
    };
    enum class AdResult : uint32_t
    {
        None,
        Closed,
        Rewarded
    };
    void ads_start() const { api_->ads_start(); }
    AdsState ads_state() const { return static_cast<AdsState>(api_->ads_state()); }
    void ads_request_tracking() const { api_->ads_request_tracking(); }
    bool ads_privacy_required() const { return api_->ads_privacy_required(); }
    void ads_privacy_show() const { api_->ads_privacy_show(); }
    void ad_load(Ad kind, const char* unit) const { api_->ad_load(static_cast<uint32_t>(kind), unit); }
    AdStatus ad_status(Ad kind) const
    {
        return static_cast<AdStatus>(api_->ad_status(static_cast<uint32_t>(kind)));
    }
    bool ad_show(Ad kind) const { return api_->ad_show(static_cast<uint32_t>(kind)); }
    AdResult ad_take_result(Ad kind) const
    {
        return static_cast<AdResult>(api_->ad_take_result(static_cast<uint32_t>(kind)));
    }
    enum class GsState : uint32_t
    {
        SignedOut,
        SigningIn,
        SignedIn,
        Unavailable
    };
    void gs_sign_in() const { api_->gs_sign_in(); }
    GsState gs_state() const { return static_cast<GsState>(api_->gs_state()); }
    void gs_submit(const char* board, int64_t score) const { api_->gs_submit(board, score); }
    void gs_unlock(const char* achievement) const { api_->gs_unlock(achievement); }
    void gs_show(const char* board = "", bool today = false) const { api_->gs_show(board, today ? 1u : 0u); }
    bool cloud_set(const char* key, const void* data, uint32_t bytes) const
    {
        return api_->cloud_set(key, data, bytes);
    }
    std::string cloud_get(const char* key) const
    {
        // "" if none
        std::string s(api_->cloud_get(key, nullptr, 0), '\0');
        if (!s.empty())
        {
            api_->cloud_get(key, s.data(), static_cast<uint32_t>(s.size()));
        }
        return s;
    }
    uint32_t cloud_changes() const { return api_->cloud_changes(); }
    enum class Notify : uint32_t
    {
        NotAsked,
        Asking,
        Granted,
        Denied,
        Unavailable
    };
    void notify_request() const { api_->notify_request(); }
    Notify notify_permission() const { return static_cast<Notify>(api_->notify_permission()); }
    void notify_schedule(const char* id, const char* title, const char* body, int32_t date,
                         int32_t hhmm) const
    {
        api_->notify_schedule(id, title, body, date, hhmm);
    }
    void notify_cancel(const char* id_prefix) const { api_->notify_cancel(id_prefix); }
    std::string read_app_file(const char* name) const
    {
        // "" if none
        std::string s(api_->read_app_file(name, nullptr, 0), '\0');
        if (!s.empty())
        {
            api_->read_app_file(name, s.data(), static_cast<uint32_t>(s.size()));
        }
        return s;
    }

    // ---- UI documents (RmlUi, assets/ui/*.rml): the game state is the data model "game".
    uint32_t ui_document(const char* path) const { return api_->ui_load(path); } // starts hidden
    void ui_show(uint32_t document, bool visible = true) const { api_->ui_show(document, visible); }
    // This tick's game commands (scenarios, debug server, inspector console), in order: see game_api.h.
    // Speech recognition (game_api.h speech_*): start listening, then read speech_results() every tick.
    bool speech_start(const char* lang = "") const { return api_->speech_start(lang); }
    void speech_stop() const { api_->speech_stop(); }
    uint32_t speech_status(std::string* reason = nullptr) const
    {
        // 0 idle, 1 listening, 2 unavailable
        char buf[256] = {};
        const uint32_t s = api_->speech_status(buf, sizeof buf);
        if (reason)
        {
            *reason = buf;
        }
        return s;
    }
    std::vector<GamicSpeechResult> speech_results() const
    {
        std::vector<GamicSpeechResult> out(api_->speech_results(nullptr, 0));
        if (!out.empty())
        {
            api_->speech_results(out.data(), static_cast<uint32_t>(out.size()));
        }
        return out;
    }
    // Microphone loudness (game_api.h mic_*): open it, read mic_level() (0..1, -1 = closed/none) every tick.
    // Plays generated audio (interleaved floats, 1-2 channels) at its own rate; pan -1..1.
    void play_samples(std::span<const float> samples, uint32_t channels, uint32_t rate, float volume = 1,
                      float pan = 0) const
    {
        api_->play_samples(samples.data(), static_cast<uint32_t>(samples.size() / std::max(1u, channels)),
                           channels, rate, volume, pan);
    }
    bool mic_open() const { return api_->mic_open(); }
    void mic_close() const { api_->mic_close(); }
    float mic_level() const { return api_->mic_level(); }
    // A world point on screen (virtual px) as the last drawn frame showed it; nullopt behind the camera.
    std::optional<Vec2> world_to_screen(Vec3 p) const
    {
        GamicVec2 s;
        if (!api_->world_to_screen({p.x, p.y, p.z}, &s))
        {
            return std::nullopt;
        }
        return Vec2{s.x, s.y};
    }
    // Graphics quality (GamicGraphics: msaa 1|4, resolution 0.5..1, shadows 0..3); a settings menu sets it.
    GamicGraphics graphics() const
    {
        GamicGraphics s{};
        api_->graphics_get(&s);
        return s;
    }
    void set_graphics(const GamicGraphics& s) const { api_->graphics_set(&s); }
    // UI text size (accessibility): scales the dp unit of every UI document, 0.75..1.5.
    void ui_text_scale(float k) const { api_->ui_set_text_scale(k); }
    // Menu navigation for a gamepad (see game_api.h ui_navigate): move the focus, or click the focused
    // element.
    enum class Nav
    {
        Up = 0,
        Down,
        Left,
        Right,
        Accept
    };
    void ui_navigate(Nav n) const { api_->ui_navigate(static_cast<int32_t>(n)); }
    // A joint's animated position (before LimbIK) in the entity's model space, as last drawn (LimbIK
    // entities).
    std::optional<Vec3> joint_position(Entity e, const char* joint) const
    {
        GamicVec3 p;
        if (!api_->joint_position(e, joint, &p))
        {
            return std::nullopt;
        }
        return Vec3{p.x, p.y, p.z};
    }
    std::vector<std::string> commands() const
    {
        std::vector<std::string> out;
        char buf[512];
        for (uint32_t i = 0; api_->game_command(i, buf, sizeof buf) > 0; ++i)
        {
            out.emplace_back(buf);
        }
        return out;
    }
    std::vector<UiAction> ui_actions() const
    {
        // this tick's clicks, in order
        std::vector<UiAction> out;
        GamicUiAction buf[32];
        const uint32_t n = api_->ui_actions(buf, 32);
        for (uint32_t i = 0; i < n && i < 32; ++i)
        {
            out.push_back({buf[i]});
        }
        return out;
    }

    // UI in input mode: buttons return true on the tick they are clicked. Pair with View::ui().
    ui::Ui ui(ui::Style style = {}) const
    {
        return ui::Ui{api_, width, height, ui::Ui::Mode::Input, style}.safe_area(safe.left, safe.top,
                                                                                 safe.right, safe.bottom);
    }

private:
    const GamicInitInfo* init_;
};

// Passed to render: read the world, draw HUD and debug lines. Cannot change components.
class View : public detail::WorldAccess<false>
{
public:
    View(const GamicEngineAPI* api, const GamicRenderInfo* info)
        : WorldAccess(api), alpha(info->alpha), width(info->width), height(info->height),
          safe{info->safe_left, info->safe_top, info->safe_right, info->safe_bottom}, dt(info->dt),
          tick(info->tick)
    {}

    float alpha;           // interpolation factor between the last two ticks
    int32_t width, height; // virtual resolution (UI space)
    Insets safe;           // see Game::safe
    double dt;             // fixed timestep, seconds
    uint64_t tick;         // ticks simulated so far

    // Song position matching what this frame shows (interpolated like transforms).
    double music_time() const
    {
        const double t = api_->music_time();
        return api_->music_playing() ? t - (1.0 - alpha) * dt : t;
    }
    // Border box {x, y, w, h} (virtual px) of a visible UI document element, to draw aligned with it.
    // A world point on screen (virtual px) with this frame's camera; nullopt behind the camera.
    std::optional<Vec2> world_to_screen(Vec3 p) const
    {
        GamicVec2 s;
        if (!api_->world_to_screen({p.x, p.y, p.z}, &s))
        {
            return std::nullopt;
        }
        return Vec2{s.x, s.y};
    }
    std::optional<ui::Rect> ui_rect(const char* id) const
    {
        float r[4];
        if (!api_->ui_element_rect(id, r))
        {
            return std::nullopt;
        }
        return ui::Rect{r[0], r[1], r[2], r[3]};
    }
    // Read-only blob access (see Game::blob).
    template <class T> std::span<const T> blob(const char* name) const
    {
        uint64_t bytes = 0;
        const void* p = api_->blob_get(name, &bytes);
        return p ? std::span<const T>{static_cast<const T*>(p), static_cast<size_t>(bytes / sizeof(T))}
                 : std::span<const T>{};
    }

    void clear(GamicColor color) const { api_->set_clear_color(color); }
    // Seconds this frame shows (interpolated sim time; same clock as materials' time()).
    double time() const { return (static_cast<double>(tick) - (1.0 - alpha)) * dt; }
    // Shader globals for all materials this frame: globals[i] (vec4) in WGSL. Up to 16 vec4.
    void globals(std::initializer_list<GamicColor> vec4s) const
    {
        float v[64] = {};
        uint32_t n = 0;
        for (const GamicColor& c : vec4s)
        {
            if (n < 64)
            {
                v[n++] = c.r, v[n++] = c.g, v[n++] = c.b, v[n++] = c.a;
            }
        }
        api_->set_shader_globals(v, n);
    }
    // Screen-space quad: corners clockwise from top-left (virtual px). additive = glow.
    // nearest: sample tex without smoothing (pixel art scaled up stays hard-edged)
    void quad(const Vec2 (&corners)[4], GamicColor color, bool additive = false, GamicTexture tex = {0},
              bool nearest = false) const
    {
        const GamicVec2 c[4] = {corners[0], corners[1], corners[2], corners[3]};
        api_->draw_quad(c, nullptr, color, tex,
                        (additive ? GAMIC_QUAD_ADDITIVE : 0u) | (nearest ? GAMIC_QUAD_NEAREST : 0u));
    }
    void text(Vec2 pos, const char* str, float scale = 1.5f, GamicColor color = kWhite) const
    {
        api_->draw_text(pos, scale, color, str);
    }
    void rect(Vec2 pos, Vec2 size, GamicColor color) const
    {
        api_->draw_rect(pos, size, color, GamicTexture{0});
    }
    // A texture (or the uv_min..uv_max part of it: a sprite-sheet frame) as a screen rectangle, tinted by
    // `color` (multiplied); additive adds it onto what is below (glows).
    void image(GamicTexture tex, Vec2 pos, Vec2 size, Vec2 uv_min = {0, 0}, Vec2 uv_max = {1, 1},
               GamicColor color = kWhite, bool additive = false, bool nearest = false) const
    {
        const GamicVec2 c[4] = {pos, {pos.x + size.x, pos.y}, pos + size, {pos.x, pos.y + size.y}};
        const GamicVec2 uv[4] = {uv_min, {uv_max.x, uv_min.y}, uv_max, {uv_min.x, uv_max.y}};
        api_->draw_quad(c, uv, color, tex,
                        (additive ? GAMIC_QUAD_ADDITIVE : 0u) | (nearest ? GAMIC_QUAD_NEAREST : 0u));
    }
    GamicTexture texture(const char* path) const
    {
        return api_->load_texture(path);
    } // cached after the first load
    Vec2 texture_size(GamicTexture t) const { return api_->texture_size(t); }
    GamicFont font(const char* path) const { return api_->load_font(path); } // fonts/*.ttf|otf (cached)
    // TrueType text: px = size in virtual pixels, pos = top-left of the first line.
    void text(GamicFont font, Vec2 pos, const char* str, float px, GamicColor color = kWhite) const
    {
        api_->draw_text_font(font, pos, px, color, str);
    }
    Vec2 measure(GamicFont font, const char* str, float px) const
    {
        return api_->measure_text_font(font, px, str);
    }
    void line(Vec3 a, Vec3 b, GamicColor color) const { api_->debug_line(a, b, color); }

    // UI in draw mode: the same layout function as in update, now drawing.
    ui::Ui ui(ui::Style style = {}) const
    {
        return ui::Ui{api_, width, height, ui::Ui::Mode::Draw, style}.safe_area(safe.left, safe.top,
                                                                                safe.right, safe.bottom);
    }
};

namespace detail {
template <class S> void init_thunk(void* mem, const GamicEngineAPI* api, const GamicInitInfo* info)
{
    if constexpr (requires(S& s, Game& g) { s.init(g); })
    {
        Game g{api, nullptr, info};
        static_cast<S*>(mem)->init(g);
    }
}
template <class S> void reload_thunk(void* mem, const GamicEngineAPI* api)
{
    if constexpr (requires(S& s, Game& g) { s.on_reload(g); })
    {
        Game g{api, nullptr};
        static_cast<S*>(mem)->on_reload(g);
    }
}
template <class S> void update_thunk(void* mem, const GamicEngineAPI* api, const GamicFrameInfo* frame)
{
    Game g{api, frame};
    static_cast<S*>(mem)->update(g);
}
template <class S> void render_thunk(const void* mem, const GamicEngineAPI* api, const GamicRenderInfo* info)
{
    if constexpr (requires(const S& s, View& v) { s.render(v); })
    {
        View v{api, info};
        static_cast<const S*>(mem)->render(v);
    }
}

template <class S, class... Components> const GamicGameExports* game_exports(const char* name)
{
    static_assert(requires(S& s, Game& g) { s.update(g); }, "game state needs `void update(gamic::Game& g)`");
    static_assert(std::is_trivially_copyable_v<S>, "game state must be trivially copyable (see CLAUDE.md)");
    static_assert((std::is_trivially_copyable_v<Components> && ...), "components must be trivially copyable");
    static const GamicTypeDesc* const kComponents[] = {&type_desc<Components>()..., nullptr};
    static const GamicGameExports kExports = {
        GAMIC_ENGINE_API_VERSION,
        name,
        &type_desc<S>(),
        kComponents,
        static_cast<uint32_t>(sizeof...(Components)),
        &init_thunk<S>,
        &reload_thunk<S>,
        &update_thunk<S>,
        &render_thunk<S>,
    };
    return &kExports;
}
} // namespace detail

} // namespace gamic

// Export the game: state struct, name (used by --game), then the game's own component types.
#define GAMIC_GAME(State, NAME, ...)                                                                         \
    extern "C" GAMIC_GAME_EXPORT const GamicGameExports* gamic_get_game_exports(void)                        \
    {                                                                                                        \
        return ::gamic::detail::game_exports<State __VA_OPT__(, ) __VA_ARGS__>(NAME);                        \
    }
