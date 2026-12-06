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
#include <gamic/gamic_platform.h>
#include <gamic/gamic_text.h>
#include <gamic/gamic_view.h>
#include <gamic/gamic_world.h>
#include <gamic/meshes.h>
#include <gamic/ui.h>

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

namespace gamic {

// Passed to init / update / on_reload: simulate, change the world, play sounds. The platform calls
// (sockets, saves, services, speech) come from detail::Platform (gamic_platform.h).
class Game : public detail::WorldAccess<true>, public detail::Platform
{
public:
    Game(const GamicEngineAPI* api, const GamicFrameInfo* frame, const GamicInitInfo* init = nullptr)
        : WorldAccess(api), Platform(api), input(api), tick(frame ? frame->tick : 0),
          dt(frame ? static_cast<float>(frame->dt) : 0.0f), time(frame ? frame->time : 0.0),
          width(frame ? frame->width : 0), height(frame ? frame->height : 0),
          safe(frame ? Insets{frame->safe_left, frame->safe_top, frame->safe_right, frame->safe_bottom}
                     : Insets{}),
          init_(init)
    {}

    Input input;
    uint64_t tick; // index of the tick being simulated
    float dt;      // fixed timestep, seconds
    double time;   // tick * dt
    int32_t width; // virtual resolution (UI space)
    int32_t height;
    // Virtual px covered by the notch / home indicator (0 on desktop); UI documents: safe_top etc.
    Insets safe;

    // ---- world
    // Creates an empty entity (name optional: find() and dumps use it).
    Entity create(const char* name = nullptr) const { return api_->create_entity(name); }
    // Destroys an entity and its components.
    void destroy(Entity entity) const { api_->destroy_entity(entity); }
    // Adds a T with its defaults (or returns the existing one).
    template <class T> T* add(Entity entity) const
    {
        return static_cast<T*>(api_->add_component(entity, component_id<T>()));
    }
    // Removes the entity's T; false if it had none.
    template <class T> bool remove(Entity entity) const
    {
        return api_->remove_component(entity, component_id<T>());
    }
    // Creates an entity from a prefab file (prefabs/*.json); no entity (logged) on failure.
    Entity spawn(const char* prefab, const char* name = nullptr) const
    {
        return api_->spawn_prefab(prefab, name);
    }
    // Destroys every entity, then loads a scene file (scenes/*.json); false (logged) on failure.
    bool load_scene(const char* path) const { return api_->load_scene(path); }
    // In init: loads the scene a scenario or --scene asked for, otherwise `default_path`.
    bool load_start_scene(const char* default_path) const
    {
        return load_scene(init_ && init_->scene ? init_->scene : default_path);
    }
    // In init: the seed for gamic::Rng (the scenario's or --seed); 0 elsewhere.
    uint64_t seed() const { return init_ ? init_->seed : 0; }

    // ---- assets (by path under assets/; repeated loads return the same handle)
    GamicTexture texture(const char* path) const { return api_->load_texture(path); }
    // A texture's size in pixels; {0, 0} if unknown.
    Vec2 texture_size(GamicTexture tex) const { return api_->texture_size(tex); }
    // A texture painted at runtime ("gen:<name>", pixels_wide x pixels_high RGBA8; null: transparent); see
    // game_api.h.
    GamicTexture create_texture(const char* name, uint32_t pixels_wide, uint32_t pixels_high,
                                const uint8_t* rgba = nullptr) const
    {
        return api_->create_texture(name, rgba, pixels_wide, pixels_high);
    }
    // Re-uploads a rectangle of a created texture (rgba: pixels_wide x pixels_high pixels, tightly packed).
    bool update_texture(GamicTexture tex, int32_t x, int32_t y, uint32_t pixels_wide, uint32_t pixels_high,
                        const uint8_t* rgba) const
    {
        return api_->update_texture(tex, x, y, pixels_wide, pixels_high, rgba);
    }
    // The normal map and glow map lit 2D draws a texture with ({0}: flat / none); see game_api.h.
    void set_texture_maps(GamicTexture tex, GamicTexture normal, GamicTexture emissive = {0}) const
    {
        api_->set_texture_maps(tex, normal, emissive);
    }
    // A model (glTF), or "builtin:cube|sphere|plane|capsule".
    GamicMesh mesh(const char* path) const { return api_->load_mesh(path); }
    GamicSound sound(const char* path) const { return api_->load_sound(path); }
    // A material, materials/*.json (its WGSL hot-reloads).
    GamicMaterial material(const char* path) const { return api_->load_material(path); }
    // A TrueType font, fonts/*.ttf|otf.
    GamicFont font(const char* path) const { return api_->load_font(path); }
    // Creates/replaces mesh "gen:<name>" (see gamic/meshes.h for builders); scenes may then use it.
    GamicMesh create_mesh(const char* name, const meshes::Mesh& mesh) const
    {
        return api_->create_mesh(name, mesh.vertices.data(), static_cast<uint32_t>(mesh.vertices.size()),
                                 mesh.indices.data(), static_cast<uint32_t>(mesh.indices.size()));
    }
    // The text of a file under assets/ (game data such as JSON tables); "" if missing (the engine logs it).
    std::string read_text(const char* path) const
    {
        std::string text(api_->read_asset(path, nullptr, 0), '\0');
        if (!text.empty())
        {
            api_->read_asset(path, text.data(), static_cast<uint32_t>(text.size()));
        }
        return text;
    }

    // ---- languages: string tables in assets/i18n/<lang>.json (English text -> translation)
    // The device's preferred language ("de", "es-MX"; scenarios: "locale", default "en").
    std::string language() const
    {
        char lang[32] = {};
        api_->language(lang, sizeof lang);
        return lang;
    }
    // Loads a language's table and re-translates open UI documents; false if there's no table.
    bool set_language(const char* lang) const { return api_->set_language(lang); }
    // The translation of English text, or the text itself.
    const char* tr(const char* text) const { return api_->tr(text); }

    // The player's calendar date and clock (daily challenges): deterministic within a run (see
    // GamicLocalTime).
    GamicLocalTime local_time() const
    {
        GamicLocalTime now{};
        api_->local_time(&now);
        return now;
    }

    // ---- physics
    // The first body hit along a ray (direction need not be normalized), or nullopt.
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
        uint32_t count = api_->contacts(out.data(), static_cast<uint32_t>(out.size()));
        if (count > out.size())
        {
            out.resize(count);
            count = api_->contacts(out.data(), count);
        }
        out.resize(count);
        return out;
    }
    // Entities that started touching this one during the previous tick.
    std::vector<Entity> touching(Entity entity) const
    {
        std::vector<Entity> out;
        for (const GamicContact& contact : contacts())
        {
            if (contact.a == entity)
            {
                out.emplace_back(contact.b);
            }
            else if (contact.b == entity)
            {
                out.emplace_back(contact.a);
            }
        }
        return out;
    }
    // Pushes a dynamic body (kg·m/s).
    void apply_impulse(Entity entity, Vec3 impulse) const { api_->apply_impulse(entity, impulse); }
    // Emits particles from `origin` with `emitter`'s ParticleEmitter settings (color may be HDR).
    void particle_burst(Entity emitter, Vec3 origin, uint32_t count, GamicColor color) const
    {
        api_->particle_burst(emitter, origin, count, color);
    }

    // ---- blobs: engine-owned arrays by name (survive hot reload, cleared on reset). For data that
    // doesn't fit the fixed-size state: song samples, beat grids, generated levels. T must be POD.
    // (Re)creates a blob of `count` zeroed elements.
    template <class T> std::span<T> blob_alloc(const char* name, size_t count) const
    {
        static_assert(std::is_trivially_copyable_v<T>, "blob element types must be trivially copyable");
        return {static_cast<T*>(api_->blob_alloc(name, count * sizeof(T))), count};
    }
    // A blob's elements; empty if missing.
    template <class T> std::span<T> blob(const char* name) const
    {
        uint64_t bytes = 0;
        void* data = api_->blob_get(name, &bytes);
        if (!data)
        {
            return {};
        }
        return {static_cast<T*>(data), static_cast<size_t>(bytes / sizeof(T))};
    }
    void blob_free(const char* name) const { api_->blob_free(name); }
    // Decodes WAV/MP3/FLAC (asset path or absolute) into a blob of interleaved floats; nullopt (logged) on
    // failure.
    std::optional<GamicAudioInfo> decode_audio(const char* path, const char* blob_name) const
    {
        GamicAudioInfo info{};
        if (api_->decode_audio(path, blob_name, &info))
        {
            return info;
        }
        return std::nullopt;
    }

    // ---- sound
    // Plays a sound file once (volume 0..1; above 1 amplifies).
    void play_sound(const char* path, float volume = 1.0f) const { api_->play_sound(sound(path), volume); }
    // Plays generated audio (interleaved floats, 1-2 channels) at its own rate; pan -1..1.
    void play_samples(std::span<const float> samples, uint32_t channels, uint32_t rate, float volume = 1,
                      float pan = 0) const
    {
        api_->play_samples(samples.data(), static_cast<uint32_t>(samples.size() / std::max(1u, channels)),
                           channels, rate, volume, pan);
    }
    // Background music: loops a PCM blob, crossfading from the current track ("" fades out).
    bool bgm_play(const char* blob, uint32_t channels, uint32_t rate, float volume = 1,
                  float fade_seconds = 0.9f) const
    {
        return api_->bgm_play(blob, channels, rate, volume, fade_seconds);
    }
    void bgm_set_volume(float volume) const { api_->bgm_set_volume(volume); }

    // ---- music: one song whose position is the game clock (deterministic: derived from ticks).
    // Sets the song (a blob of interleaved floats); stops any current one.
    bool music_set(const char* blob_name, uint32_t channels, uint32_t sample_rate) const
    {
        return api_->music_set(blob_name, channels, sample_rate);
    }
    // Starts the song, or seeks it, at from_seconds.
    void music_play(double from_seconds = 0) const { api_->music_play(from_seconds); }
    void music_pause() const { api_->music_pause(); }
    // Song seconds at the start of this tick.
    double music_time() const { return api_->music_time(); }
    bool music_playing() const { return api_->music_playing(); }
    void music_volume(float volume) const { api_->music_set_volume(volume); }

    // ---- UI documents (RmlUi, assets/ui/*.rml): the game state is the data model "game".
    // Loads a document; returns its id (0, logged, on failure). Documents start hidden.
    uint32_t ui_document(const char* path) const { return api_->ui_load(path); }
    void ui_show(uint32_t document, bool visible = true) const { api_->ui_show(document, visible); }
    // This tick's clicks on document elements, in order.
    std::vector<UiAction> ui_actions() const
    {
        constexpr uint32_t kMaxActions = 32;
        GamicUiAction actions[kMaxActions];
        const uint32_t count = api_->ui_actions(actions, kMaxActions);
        std::vector<UiAction> out;
        for (uint32_t i = 0; i < count && i < kMaxActions; ++i)
        {
            out.push_back({actions[i]});
        }
        return out;
    }
    // UI text size (accessibility): scales the dp unit of every UI document, 0.75..1.5.
    void ui_text_scale(float scale) const { api_->ui_set_text_scale(scale); }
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
    void ui_navigate(Nav direction) const { api_->ui_navigate(static_cast<int32_t>(direction)); }
    // UI in input mode: buttons return true on the tick they are clicked. Pair with View::ui().
    ui::Ui ui(ui::Style style = {}) const
    {
        return ui::Ui{api_, width, height, ui::Ui::Mode::Input, style}.safe_area(safe.left, safe.top,
                                                                                 safe.right, safe.bottom);
    }

    // ---- rendering state
    // A world point on screen (virtual px) as the last drawn frame showed it; nullopt behind the camera.
    std::optional<Vec2> world_to_screen(Vec3 point) const
    {
        GamicVec2 screen;
        if (!api_->world_to_screen({point.x, point.y, point.z}, &screen))
        {
            return std::nullopt;
        }
        return Vec2{screen.x, screen.y};
    }
    // Graphics quality (GamicGraphics: msaa 1|4, resolution 0.5..1, shadows 0..3); a settings menu sets it.
    GamicGraphics graphics() const
    {
        GamicGraphics settings{};
        api_->graphics_get(&settings);
        return settings;
    }
    void set_graphics(const GamicGraphics& settings) const { api_->graphics_set(&settings); }
    // A joint's animated position (before LimbIK) in the entity's model space, as last drawn (LimbIK
    // entities); nullopt if unknown.
    std::optional<Vec3> joint_position(Entity entity, const char* joint) const
    {
        GamicVec3 pos;
        if (!api_->joint_position(entity, joint, &pos))
        {
            return std::nullopt;
        }
        return Vec3{pos.x, pos.y, pos.z};
    }

    // This tick's game commands (scenarios, debug server, inspector console), in order: see game_api.h.
    std::vector<std::string> commands() const
    {
        std::vector<std::string> out;
        char command[512];
        for (uint32_t i = 0; api_->game_command(i, command, sizeof command) > 0; ++i)
        {
            out.emplace_back(command);
        }
        return out;
    }

private:
    const GamicInitInfo* init_;
};

namespace detail {
template <class S> void init_thunk(void* mem, const GamicEngineAPI* api, const GamicInitInfo* info)
{
    if constexpr (requires(S& state, Game& g) { state.init(g); })
    {
        Game g{api, nullptr, info};
        static_cast<S*>(mem)->init(g);
    }
}
template <class S> void reload_thunk(void* mem, const GamicEngineAPI* api)
{
    if constexpr (requires(S& state, Game& g) { state.on_reload(g); })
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
    if constexpr (requires(const S& state, View& v) { state.render(v); })
    {
        View v{api, info};
        static_cast<const S*>(mem)->render(v);
    }
}

template <class S, class... Components> const GamicGameExports* game_exports(const char* name)
{
    static_assert(requires(S& state, Game& g) { state.update(g); },
                  "game state needs `void update(gamic::Game& g)`");
    static_assert(std::is_trivially_copyable_v<S>, "game state must be trivially copyable (see CLAUDE.md)");
    static_assert((std::is_trivially_copyable_v<Components> && ...), "components must be trivially copyable");
    // NOLINTNEXTLINE(readability-identifier-naming): a constant table (clang-tidy reads arrays as variables)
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
