// Headless scenario runs: scripted input, screenshots (+ golden comparison), state dump, expectations.
#include "app/app.h"

#include "core/log.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

namespace gamic {
namespace fs = std::filesystem;

namespace {
bool write_text_file(const std::string& path, const std::string& text)
{
    std::error_code error;
    auto parent = fs::path(path).parent_path();
    if (!parent.empty())
    {
        fs::create_directories(parent, error);
    }
    std::ofstream out(path);
    out << text;
    return static_cast<bool>(out);
}
} // namespace

// ---- Headless scenario ------------------------------------------------------------------------
// Compares a scenario screenshot with its golden image (or replaces the golden with --update-goldens).
void App::check_golden(const ScenarioScreenshot& shot, std::vector<std::string>& failures)
{
    namespace fs = std::filesystem;
    std::error_code error;
    // Goldens are checked in next to assets/: relative paths resolve against the project root, not the
    // working directory (ctest runs from the build dir).
    fs::path golden_path(shot.golden);
    if (golden_path.is_relative())
    {
        golden_path = fs::absolute(assets_dir_, error).parent_path() / golden_path;
    }
    const std::string golden = golden_path.lexically_normal().string();
    if (args_.update_goldens)
    {
        fs::create_directories(fs::path(golden).parent_path(), error);
        fs::copy_file(shot.path, golden, fs::copy_options::overwrite_existing, error);
        if (error)
        {
            failures.push_back("cannot write golden " + golden + ": " + error.message());
        }
        else
        {
            GAMIC_INFO("scenario", "golden updated: %s", golden.c_str());
        }
        return;
    }
    if (!fs::exists(golden, error))
    {
        failures.push_back("golden " + golden +
                           " does not exist; run the scenario with --update-goldens, look at " + shot.path +
                           ", and commit the golden");
        return;
    }
    std::string diff_path = fs::path(shot.path).replace_extension(".diff.png").string();
    ImageDiff diff = compare_images(shot.path, golden, diff_path);
    char buf[512];
    if (!diff.ok)
    {
        std::snprintf(buf, sizeof(buf), "screenshot %s vs golden %s: %s", shot.path.c_str(), golden.c_str(),
                      diff.error.c_str());
        failures.push_back(buf);
    }
    else if (diff.mean_diff > shot.max_mean_diff || diff.changed_frac > shot.max_changed_frac)
    {
        std::snprintf(
            buf, sizeof(buf),
            "screenshot %s differs from golden %s: mean diff %.2f (max %.2f), %.2f%% pixels changed "
            "(max %.2f%%). Red pixels in %s. If the change is intended, rerun with --update-goldens.",
            shot.path.c_str(), golden.c_str(), static_cast<double>(diff.mean_diff),
            static_cast<double>(shot.max_mean_diff), static_cast<double>(diff.changed_frac) * 100.0,
            static_cast<double>(shot.max_changed_frac) * 100.0, diff_path.c_str());
        failures.push_back(buf);
    }
    else
    {
        fs::remove(diff_path, error);
        GAMIC_INFO("scenario", "%s matches golden (mean diff %.2f, %.3f%% changed)", shot.path.c_str(),
                   static_cast<double>(diff.mean_diff), static_cast<double>(diff.changed_frac) * 100.0);
    }
}

// One headless run of scenario_: its input as events by delivery tick, then a loop over the ticks that
// checks expectations, takes screenshots and delivers events, then the JSON summary on stdout.
struct ScenarioRun
{
    // A scripted input, delivered at the start of tick `frame`.
    struct Event
    {
        uint64_t frame = 0; // tick it is delivered to
        int action = -1;    // -1: not an action (a pointer event, or one of the kinds below)
        bool down = false;
        Vec2 pos;
        double time = 0; // when it happened (s)
        bool move = false;
        std::string click; // UI element id: press now, release next tick
        std::string pick_file;
        uint32_t finger = 0; // pointer id (0 = mouse)
        std::string command; // a game command
        bool has_mouse = false;
        float mouse_dx = 0;
        float mouse_dy = 0;
        float wheel = 0;
        int right = -1;
        int middle = -1;
        std::vector<std::string> speech; // heard (a speech result)
        bool speech_final = true;
        float mic_level = -1;
        int pad_stick = -1;
        float pad_x = 0;
        float pad_y = 0;
        std::string text;
        int ui_key = -1;
    };

    ScenarioRun(App& running, Scenario& script_file) : app(running), scenario(script_file) {}

    App& app;
    Scenario& scenario;
    std::vector<Event> events;
    size_t next_event = 0;
    std::vector<uint8_t> script; // the scripted actions held down
    std::vector<std::string> written;
    std::vector<std::string> failures;
    bool screenshot_failed = false;

    static bool earlier(const Event& a, const Event& b) { return a.frame < b.frame; }

    // Command-line options override the scenario's own.
    void apply_args()
    {
        const Args& args = app.args_;
        if (args.frames)
        {
            scenario.frames = *args.frames;
        }
        if (args.seed)
        {
            scenario.seed = *args.seed;
        }
        if (!args.dump_state.empty())
        {
            scenario.dump_state = args.dump_state;
        }
        if (!args.scene.empty())
        {
            scenario.scene = args.scene;
        }
        for (const auto& requested : args.screenshots)
        {
            scenario.screenshots.push_back(requested);
        }
        app.scene_override_ = scenario.scene;
    }

    // The scenario's input as events, sorted by delivery tick. False (logged) for an unknown action.
    bool build_events()
    {
        for (const auto& input : scenario.input)
        {
            Event event;
            event.time = input.time >= 0 ? input.time : static_cast<double>(input.frame) * app.timestep_.step;
            event.frame = input.deliver_frame >= 0 ? static_cast<uint64_t>(input.deliver_frame) : input.frame;
            event.down = input.down;
            if (input.has_pointer)
            {
                event.pos = {input.pointer_x, input.pointer_y};
                event.move = input.move;
                event.click = input.click;
                event.pick_file = input.pick_file;
                event.finger = input.finger;
                event.command = input.command;
                event.has_mouse = input.has_mouse;
                event.mouse_dx = input.mouse_dx;
                event.mouse_dy = input.mouse_dy;
                event.wheel = input.wheel;
                event.right = input.right;
                event.middle = input.middle;
                event.speech = input.speech;
                event.speech_final = input.speech_final;
                event.mic_level = input.mic_level;
                event.pad_stick = input.pad_stick;
                event.pad_x = input.pad_x;
                event.pad_y = input.pad_y;
                event.text = input.text;
                event.ui_key = input.ui_key;
                events.push_back(std::move(event));
                continue;
            }
            event.action = app.action_map_.index_of_name(input.action);
            if (event.action < 0)
            {
                std::string known;
                for (int other = 0; other < app.action_map_.count(); ++other)
                {
                    known += (other ? ", " : "") + app.action_map_.name(other);
                }
                GAMIC_ERROR("scenario", "unknown action \"%s\" at frame %llu (known: %s)",
                            input.action.c_str(), static_cast<unsigned long long>(input.frame),
                            known.c_str());
                return false;
            }
            events.push_back(std::move(event));
        }
        std::stable_sort(events.begin(), events.end(), earlier);
        return true;
    }

    // The scenario's "clock" (YYYY-MM-DDTHH:MM:SS, UTC) as the game's calendar clock.
    void set_clock()
    {
        int year = 0;
        int month = 0;
        int day = 0;
        int hour = 0;
        int minute = 0;
        int second = 0;
        std::sscanf(scenario.clock.c_str(), "%d-%d-%dT%d:%d:%d", &year, &month, &day, &hour, &minute,
                    &second);
        std::tm calendar{};
        calendar.tm_year = year - 1900;
        calendar.tm_mon = month - 1;
        calendar.tm_mday = day;
        calendar.tm_hour = hour;
        calendar.tm_min = minute;
        calendar.tm_sec = second;
        app.set_clock(static_cast<double>(timegm(&calendar)), 0);
    }

    // Starts the game, from a saved state when the scenario or --load-state names one. False (logged) when
    // that state can't be loaded.
    bool start()
    {
        if (!scenario.description.empty())
        {
            GAMIC_INFO("scenario", "%s", scenario.description.c_str());
        }
        GAMIC_INFO("scenario", "game \"%s\", %llu ticks, seed %llu%s%s", app.game_.exports()->name,
                   static_cast<unsigned long long>(scenario.frames),
                   static_cast<unsigned long long>(scenario.seed), scenario.scene.empty() ? "" : ", scene ",
                   scenario.scene.c_str());
        if (!scenario.clock.empty())
        {
            set_clock();
        }
        app.init_game(scenario.seed);
        const Args& args = app.args_;
        std::string from = !args.load_state.empty() ? args.load_state : scenario.from_state;
        if (from.empty())
        {
            return true;
        }
        // A scenario's from_state is relative to the project root (as goldens), else the working directory.
        std::error_code fs_error;
        if (!scenario.from_state.empty() && args.load_state.empty() && fs::path(from).is_relative() &&
            !fs::exists(from, fs_error))
        {
            from = (fs::absolute(app.assets_dir_, fs_error).parent_path() / from).lexically_normal().string();
        }
        std::string error;
        if (!app.load_state(from, &error))
        {
            GAMIC_ERROR("scenario", "from_state: %s", error.c_str());
            return false;
        }
        return true;
    }

    // Runs ticks 0..frames: before each, its mid-run expectations, screenshots and input.
    void run_ticks()
    {
        script.assign(app.action_map_.count(), 0);
        const auto started = std::chrono::steady_clock::now();
        for (uint64_t frame = 0; frame <= scenario.frames && !app.game_.faulted(); ++frame)
        {
            if (scenario.realtime) // network tests: tick f happens no earlier than f steps after the start
            {
                std::this_thread::sleep_until(
                    started + std::chrono::duration<double>(static_cast<double>(frame) * app.timestep_.step));
            }
            check_expectations(frame);
            take_screenshots(frame);
            while (next_event < events.size() && events[next_event].frame == frame)
            {
                deliver(events[next_event++]);
            }
            if (frame == scenario.frames)
            {
                break;
            }
            app.raw_actions_ = script;
            app.tick();
        }
    }

    // The expectations for this frame ("frame": N); the last frame's are checked with the final ones.
    void check_expectations(uint64_t frame)
    {
        std::vector<ScenarioExpect> now;
        for (const auto& expect : scenario.expect)
        {
            if (expect.frame == static_cast<int64_t>(frame) && frame != scenario.frames)
            {
                now.push_back(expect);
            }
        }
        if (now.empty())
        {
            return;
        }
        for (auto& message : evaluate_expectations(now, app.dump()))
        {
            failures.push_back("[frame " + std::to_string(frame) + "] " + message);
        }
    }

    void take_screenshots(uint64_t frame)
    {
        for (const auto& shot : scenario.screenshots)
        {
            if (shot.frame != frame)
            {
                continue;
            }
            if (!app.render_frame(1.0f, shot.path))
            {
                screenshot_failed = true;
            }
            else if (app.renderer_.has_gpu())
            {
                written.push_back(shot.path);
                if (!shot.golden.empty())
                {
                    app.check_golden(shot, failures);
                }
            }
        }
    }

    // Hands one event to the subsystem it is for. A copy: a click inserts its release into events.
    void deliver(Event event)
    {
        if (event.has_mouse)
        {
            GamicMouse& mouse = app.mouse_acc_;
            mouse.delta.x += event.mouse_dx;
            mouse.delta.y += event.mouse_dy;
            mouse.wheel += event.wheel;
            if (event.right >= 0)
            {
                app.mouse_button(1, event.right != 0, event.time, event.frame);
            }
            if (event.middle >= 0)
            {
                app.mouse_button(2, event.middle != 0, event.time, event.frame);
            }
        }
        else if (!event.command.empty())
        {
            app.queue_game_command(event.command);
        }
        else if (event.pad_stick >= 0)
        {
            app.gamepads_.simulate(event.pad_stick == 0, {event.pad_x, event.pad_y});
        }
        else if (!event.text.empty())
        {
            app.ui_.queue_text(event.text);
        }
        else if (event.ui_key >= 0)
        {
            app.ui_.queue_key(static_cast<UiKey>(event.ui_key));
        }
        else if (event.mic_level >= 0)
        {
            app.mic_.set_level(event.mic_level);
        }
        else if (!event.speech.empty())
        {
            app.speech_.inject({event.speech_final, event.speech});
        }
        else if (!event.pick_file.empty())
        {
            app.platform_.push_picked_file(event.pick_file);
        }
        else if (!event.click.empty())
        {
            click(event);
        }
        else
        {
            deliver_input(event);
        }
    }

    // Presses on a UI element's center now and releases it next tick.
    void click(const Event& event)
    {
        Vec2 point;
        std::string error;
        if (!app.ui_.element_center(event.click, point, &error))
        {
            failures.push_back("[frame " + std::to_string(event.frame) + "] click #" + event.click + ": " +
                               error);
            return;
        }
        app.pointer_pos_ = point;
        app.pointer_raw_ = true;
        app.pointer_latched_ = true;
        app.push_pointer_event(GAMIC_POINTER_DOWN, 0, point, event.time, event.frame);
        app.mouse_button(0, true, event.time, event.frame);
        Event release;
        release.frame = event.frame + 1;
        release.pos = point;
        release.time = event.time + app.timestep_.step;
        auto next =
            std::upper_bound(events.begin() + static_cast<long>(next_event), events.end(), release, earlier);
        events.insert(next, release);
    }

    // An action press/release or a pointer move/press/release.
    void deliver_input(const Event& event)
    {
        if (event.action >= 0)
        {
            script[event.action] = event.down ? 1 : 0;
            app.push_action_event(event.action, event.down, event.time, event.frame);
        }
        else if (event.move)
        {
            app.pointer_pos_ = event.pos;
            app.push_pointer_event(GAMIC_POINTER_MOVE, event.finger, event.pos, event.time, event.frame);
        }
        else
        {
            app.pointer_pos_ = event.pos;
            app.pointer_raw_ = event.down;
            if (event.down)
            {
                app.pointer_latched_ = true;
            }
            app.push_pointer_event(event.down ? GAMIC_POINTER_DOWN : GAMIC_POINTER_UP, event.finger,
                                   event.pos, event.time, event.frame);
            if (event.finger == 0) // the mouse pointer's button is the left one
            {
                app.mouse_button(0, event.down, event.time, event.frame);
            }
        }
    }

    // Prints the JSON summary and returns the exit code.
    int finish()
    {
        nlohmann::json summary;
        summary["game"] = app.game_.exports()->name;
        summary["ticks"] = app.tick_;
        summary["seed"] = scenario.seed;
        summary["renderer"] = app.renderer_.has_gpu() ? "gpu" : "null";
        summary["screenshots"] = written;
        summary["sounds_played"] = app.audio_.plays();
        summary["haptics"] = app.platform_.haptics();
        if (app.renderer_.has_gpu() && !written.empty())
        {
            const Renderer::Stats& stats = app.renderer_.last_stats();
            summary["render"] = {{"meshes", stats.meshes},
                                 {"mesh_batches", stats.mesh_batches},
                                 {"draw_calls", stats.draw_calls},
                                 {"sprites", stats.sprites},
                                 {"fx_quads", stats.fx_quads}};
        }
        if (app.game_.faulted())
        {
            summary["result"] = "crash";
            summary["error"] = app.game_.fault_message();
            std::cout << summary.dump() << std::endl;
            return kExitGameCrash;
        }
        check_final_state(summary);
        summary["expectations"] = scenario.expect.size();
        summary["failures"] = failures;
        int code = kExitOk;
        if (!failures.empty())
        {
            code = kExitExpectFailed;
        }
        else if (screenshot_failed)
        {
            code = kExitSetup;
        }
        summary["result"] = code == kExitOk ? "pass" : "fail";
        std::cout << summary.dump() << std::endl;
        return code;
    }

    // Writes the final state ("dump_state") and checks the final expectations against it.
    void check_final_state(nlohmann::json& summary)
    {
        nlohmann::json state = app.dump();
        if (!scenario.dump_state.empty())
        {
            if (write_text_file(scenario.dump_state, state.dump(2) + "\n"))
            {
                GAMIC_INFO("scenario", "state written: %s", scenario.dump_state.c_str());
                summary["dump_state"] = scenario.dump_state;
            }
            else
            {
                GAMIC_ERROR("scenario", "failed to write %s", scenario.dump_state.c_str());
            }
        }
        std::vector<ScenarioExpect> final_expects;
        for (const auto& expect : scenario.expect)
        {
            if (expect.frame < 0 || expect.frame == static_cast<int64_t>(scenario.frames))
            {
                final_expects.push_back(expect);
            }
        }
        for (auto& message : evaluate_expectations(final_expects, state))
        {
            failures.push_back(message);
        }
        for (const auto& failure : failures)
        {
            GAMIC_ERROR("expect", "%s", failure.c_str());
        }
    }
};

int App::run_headless()
{
    ScenarioRun run(*this, scenario_);
    run.apply_args();
    if (!run.build_events() || !run.start())
    {
        return kExitSetup;
    }
    run.run_ticks();
    return run.finish();
}

} // namespace gamic
