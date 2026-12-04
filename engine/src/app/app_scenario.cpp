// Headless scenario runs: scripted input, screenshots (+ golden comparison), state dump, expectations.
#include "app/app.h"
#include <cstdio>
#include <ctime>

#include "core/log.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

namespace gamic {
namespace fs = std::filesystem;

namespace {
bool write_text_file(const std::string& path, const std::string& text)
{
    std::error_code ec;
    auto parent = fs::path(path).parent_path();
    if (!parent.empty())
    {
        fs::create_directories(parent, ec);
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
    std::error_code ec;
    // Goldens are checked in next to assets/: relative paths resolve against the project root, not the
    // working directory (ctest runs from the build dir).
    fs::path golden_path(shot.golden);
    if (golden_path.is_relative())
    {
        golden_path = fs::absolute(assets_dir_, ec).parent_path() / golden_path;
    }
    const std::string golden = golden_path.lexically_normal().string();
    if (args_.update_goldens)
    {
        fs::create_directories(fs::path(golden).parent_path(), ec);
        fs::copy_file(shot.path, golden, fs::copy_options::overwrite_existing, ec);
        if (ec)
        {
            failures.push_back("cannot write golden " + golden + ": " + ec.message());
        }
        else
        {
            GAMIC_INFO("scenario", "golden updated: %s", golden.c_str());
        }
        return;
    }
    if (!fs::exists(golden, ec))
    {
        failures.push_back("golden " + golden +
                           " does not exist; run the scenario with --update-goldens, look at " + shot.path +
                           ", and commit the golden");
        return;
    }
    std::string diff_path = fs::path(shot.path).replace_extension(".diff.png").string();
    ImageDiff d = compare_images(shot.path, golden, diff_path);
    char buf[512];
    if (!d.ok)
    {
        std::snprintf(buf, sizeof(buf), "screenshot %s vs golden %s: %s", shot.path.c_str(), golden.c_str(),
                      d.error.c_str());
        failures.push_back(buf);
    }
    else if (d.mean_diff > shot.max_mean_diff || d.changed_frac > shot.max_changed_frac)
    {
        std::snprintf(
            buf, sizeof(buf),
            "screenshot %s differs from golden %s: mean diff %.2f (max %.2f), %.2f%% pixels changed "
            "(max %.2f%%). Red pixels in %s. If the change is intended, rerun with --update-goldens.",
            shot.path.c_str(), golden.c_str(), static_cast<double>(d.mean_diff),
            static_cast<double>(shot.max_mean_diff), static_cast<double>(d.changed_frac) * 100.0,
            static_cast<double>(shot.max_changed_frac) * 100.0, diff_path.c_str());
        failures.push_back(buf);
    }
    else
    {
        fs::remove(diff_path, ec);
        GAMIC_INFO("scenario", "%s matches golden (mean diff %.2f, %.3f%% changed)", shot.path.c_str(),
                   static_cast<double>(d.mean_diff), static_cast<double>(d.changed_frac) * 100.0);
    }
}

int App::run_headless()
{
    Scenario& sc = scenario_;
    if (args_.frames)
    {
        sc.frames = *args_.frames;
    }
    if (args_.seed)
    {
        sc.seed = *args_.seed;
    }
    if (!args_.dump_state.empty())
    {
        sc.dump_state = args_.dump_state;
    }
    if (!args_.scene.empty())
    {
        sc.scene = args_.scene;
    }
    for (const auto& s : args_.screenshots)
    {
        sc.screenshots.push_back(s);
    }
    scene_override_ = sc.scene;

    struct Event
    {
        uint64_t frame; // tick it is delivered to
        int action;     // -1 = pointer event
        bool down;
        Vec2 pos;
        double time; // when it happened (s)
        bool move;
        std::string click; // UI element id: press now, release next tick
        std::string pick_file;
        uint32_t finger = 0; // pointer id (0 = mouse)
        std::string command; // a game command
        bool has_mouse = false;
        float mdx = 0;
        float mdy = 0;
        float wheel = 0;
        int right = -1;
        std::vector<std::string> speech; // heard (a speech result)
        bool speech_final = true;
        float mic_level = -1;
        int pad_stick = -1;
        float pad_x = 0;
        float pad_y = 0;
        std::string text;
        int ui_key = -1;
    };
    std::vector<Event> events;
    for (const auto& in : sc.input)
    {
        const double time = in.time >= 0 ? in.time : static_cast<double>(in.frame) * timestep_.step;
        const uint64_t deliver = in.deliver_frame >= 0 ? static_cast<uint64_t>(in.deliver_frame) : in.frame;
        if (in.has_pointer)
        {
            events.push_back({deliver,
                              -1,
                              in.down,
                              {in.pointer_x, in.pointer_y},
                              time,
                              in.move,
                              in.click,
                              in.pick_file,
                              in.finger,
                              in.command,
                              in.has_mouse,
                              in.mouse_dx,
                              in.mouse_dy,
                              in.wheel,
                              in.right,
                              in.speech,
                              in.speech_final,
                              in.mic_level,
                              in.pad_stick,
                              in.pad_x,
                              in.pad_y,
                              in.text,
                              in.ui_key});
            continue;
        }
        int idx = action_map_.index_of_name(in.action);
        if (idx < 0)
        {
            std::string known;
            for (int a = 0; a < action_map_.count(); ++a)
            {
                known += (a ? ", " : "") + action_map_.name(a);
            }
            GAMIC_ERROR("scenario", "unknown action \"%s\" at frame %llu (known: %s)", in.action.c_str(),
                        static_cast<unsigned long long>(in.frame), known.c_str());
            return kExitSetup;
        }
        events.push_back({deliver, idx, in.down, {}, time, false, {}, {}, 0, {}, false, 0,
                          0,       0,   -1,      {}, true, -1,    -1, 0,  0, {}, -1});
    }
    std::stable_sort(events.begin(), events.end(),
                     [](const Event& a, const Event& b) { return a.frame < b.frame; });

    if (!sc.description.empty())
    {
        GAMIC_INFO("scenario", "%s", sc.description.c_str());
    }
    GAMIC_INFO("scenario", "game \"%s\", %llu ticks, seed %llu%s%s", game_.exports()->name,
               static_cast<unsigned long long>(sc.frames), static_cast<unsigned long long>(sc.seed),
               sc.scene.empty() ? "" : ", scene ", sc.scene.c_str());

    if (!sc.clock.empty())
    {
        int y;
        int mo;
        int d;
        int h = 0;
        int mi = 0;
        int s = 0;
        std::sscanf(sc.clock.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &s);
        std::tm tm{};
        tm.tm_year = y - 1900, tm.tm_mon = mo - 1, tm.tm_mday = d, tm.tm_hour = h, tm.tm_min = mi,
        tm.tm_sec = s;
        set_clock(static_cast<double>(timegm(&tm)), 0);
    }
    init_game(sc.seed);
    if (std::string from = !args_.load_state.empty() ? args_.load_state : sc.from_state; !from.empty())
    {
        std::error_code ec; // a scenario's from_state is relative to the project root (as goldens), else the
                            // working directory
        if (!sc.from_state.empty() && args_.load_state.empty() && fs::path(from).is_relative() &&
            !fs::exists(from, ec))
        {
            from = (fs::absolute(assets_dir_, ec).parent_path() / from).lexically_normal().string();
        }
        std::string e;
        if (!load_state(from, &e))
        {
            GAMIC_ERROR("scenario", "from_state: %s", e.c_str());
            return kExitSetup;
        }
    }
    std::vector<std::string> written;
    std::vector<std::string> failures;
    bool screenshot_failed = false;
    size_t next_event = 0;
    std::vector<uint8_t> script(action_map_.count(), 0);

    const auto started = std::chrono::steady_clock::now();
    for (uint64_t f = 0; f <= sc.frames && !game_.faulted(); ++f)
    {
        if (sc.realtime) // network tests: tick f happens no earlier than f steps after the start
        {
            std::this_thread::sleep_until(
                started + std::chrono::duration<double>(static_cast<double>(f) * timestep_.step));
        }
        std::vector<ScenarioExpect> now;
        for (const auto& x : sc.expect)
        {
            if (x.frame == static_cast<int64_t>(f) && f != sc.frames)
            {
                now.push_back(x);
            }
        }
        if (!now.empty())
        {
            for (auto& m : evaluate_expectations(now, dump()))
            {
                failures.push_back("[frame " + std::to_string(f) + "] " + m);
            }
        }
        for (const auto& shot : sc.screenshots)
        {
            if (shot.frame != f)
            {
                continue;
            }
            if (!render_frame(1.0f, shot.path))
            {
                screenshot_failed = true;
            }
            else if (renderer_.has_gpu())
            {
                written.push_back(shot.path);
                if (!shot.golden.empty())
                {
                    check_golden(shot, failures);
                }
            }
        }
        while (next_event < events.size() && events[next_event].frame == f)
        {
            const Event ev = events[next_event++];
            if (ev.has_mouse)
            {
                mouse_acc_.delta.x += ev.mdx, mouse_acc_.delta.y += ev.mdy, mouse_acc_.wheel += ev.wheel;
                if (ev.right >= 0)
                {
                    mouse_acc_.buttons = ev.right ? (mouse_acc_.buttons | 2u) : (mouse_acc_.buttons & ~2u);
                }
                continue;
            }
            if (!ev.command.empty())
            {
                queue_game_command(ev.command);
                continue;
            }
            if (ev.pad_stick >= 0)
            {
                gamepads_.simulate(ev.pad_stick == 0, {ev.pad_x, ev.pad_y});
                continue;
            }
            if (!ev.text.empty())
            {
                ui_.queue_text(ev.text);
                continue;
            }
            if (ev.ui_key >= 0)
            {
                ui_.queue_key(static_cast<UiKey>(ev.ui_key));
                continue;
            }
            if (ev.mic_level >= 0)
            {
                mic_.set_level(ev.mic_level);
                continue;
            }
            if (!ev.speech.empty())
            {
                speech_.inject({ev.speech_final, ev.speech});
                continue;
            }
            if (!ev.pick_file.empty())
            {
                platform_.push_picked_file(ev.pick_file);
                continue;
            }
            if (!ev.click.empty())
            {
                // press on the element's center now, release next tick
                Vec2 c;
                std::string err;
                if (!ui_.element_center(ev.click, c, &err))
                {
                    failures.push_back("[frame " + std::to_string(f) + "] click #" + ev.click + ": " + err);
                    continue;
                }
                pointer_pos_ = c;
                pointer_raw_ = pointer_latched_ = true;
                push_pointer_event(GAMIC_POINTER_DOWN, 0, c, ev.time, f);
                Event up{f + 1, -1,   false, c,  ev.time + timestep_.step,
                         false, {},   {},    0,  {},
                         false, 0,    0,     0,  -1,
                         {},    true, -1,    -1, 0,
                         0,     {},   -1};
                auto at = std::upper_bound(events.begin() + static_cast<long>(next_event), events.end(), up,
                                           [](const Event& a, const Event& b) { return a.frame < b.frame; });
                events.insert(at, up);
                continue;
            }
            if (ev.action >= 0)
            {
                script[ev.action] = ev.down ? 1 : 0;
                push_action_event(ev.action, ev.down, ev.time, ev.frame);
            }
            else if (ev.move)
            {
                pointer_pos_ = ev.pos;
                push_pointer_event(GAMIC_POINTER_MOVE, ev.finger, ev.pos, ev.time, ev.frame);
            }
            else
            {
                pointer_pos_ = ev.pos;
                pointer_raw_ = ev.down;
                if (ev.down)
                {
                    pointer_latched_ = true;
                }
                push_pointer_event(ev.down ? GAMIC_POINTER_DOWN : GAMIC_POINTER_UP, ev.finger, ev.pos,
                                   ev.time, ev.frame);
            }
        }
        if (f == sc.frames)
        {
            break;
        }
        raw_actions_ = script;
        tick();
    }

    nlohmann::json summary;
    summary["game"] = game_.exports()->name;
    summary["ticks"] = tick_;
    summary["seed"] = sc.seed;
    summary["renderer"] = renderer_.has_gpu() ? "gpu" : "null";
    summary["screenshots"] = written;
    summary["sounds_played"] = audio_.plays();
    summary["haptics"] = platform_.haptics();
    if (renderer_.has_gpu() && !written.empty())
    {
        const Renderer::Stats& st = renderer_.last_stats();
        summary["render"] = {{"meshes", st.meshes},
                             {"mesh_batches", st.mesh_batches},
                             {"draw_calls", st.draw_calls},
                             {"sprites", st.sprites},
                             {"fx_quads", st.fx_quads}};
    }
    if (game_.faulted())
    {
        summary["result"] = "crash";
        summary["error"] = game_.fault_message();
        std::cout << summary.dump() << std::endl;
        return kExitGameCrash;
    }

    nlohmann::json state = dump();
    if (!sc.dump_state.empty())
    {
        if (write_text_file(sc.dump_state, state.dump(2) + "\n"))
        {
            GAMIC_INFO("scenario", "state written: %s", sc.dump_state.c_str());
            summary["dump_state"] = sc.dump_state;
        }
        else
        {
            GAMIC_ERROR("scenario", "failed to write %s", sc.dump_state.c_str());
        }
    }
    std::vector<ScenarioExpect> final_expects;
    for (const auto& x : sc.expect)
    {
        if (x.frame < 0 || x.frame == static_cast<int64_t>(sc.frames))
        {
            final_expects.push_back(x);
        }
    }
    for (auto& m : evaluate_expectations(final_expects, state))
    {
        failures.push_back(m);
    }
    for (const auto& msg : failures)
    {
        GAMIC_ERROR("expect", "%s", msg.c_str());
    }
    summary["expectations"] = sc.expect.size();
    summary["failures"] = failures;
    int code = !failures.empty() ? kExitExpectFailed : screenshot_failed ? kExitSetup : kExitOk;
    summary["result"] = code == kExitOk ? "pass" : "fail";
    std::cout << summary.dump() << std::endl;
    return code;
}

} // namespace gamic
