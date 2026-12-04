#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "world/serialize.h"
#include <doctest/doctest.h>

#include "core/args.h"
#include "core/timestep.h"
#include "input/input.h"
#include "render/renderer.h"
#include "scenario/scenario.h"

#include <gamic/game.h>

#include <nlohmann/json.hpp>

#include <cstring>

using nlohmann::json;

TEST_CASE("fixed timestep produces whole ticks and caps backlog")
{
    gamic::FixedTimestep ts;
    ts.step = 0.01;
    CHECK(ts.advance(0.005) == 0);
    CHECK(ts.advance(0.006) == 1);
    CHECK(ts.alpha() == doctest::Approx(0.1).epsilon(1e-6));
    CHECK(ts.advance(10.0) == ts.max_steps_per_frame); // spiral-of-death guard
    CHECK(ts.accumulator < ts.step);
    CHECK(ts.advance(-1.0) == 0);
}

TEST_CASE("action ids are stable FNV-1a hashes")
{
    static_assert(gamic::action_id("move_left") == gamic::fnv1a("move_left"));
    CHECK(gamic::action_id("a") == 0xe40c292cu);
    CHECK(gamic::action_id("move_left") != gamic::action_id("move_right"));
}

TEST_CASE("action map loads and rejects bad configs")
{
    gamic::ActionMap map;
    std::string err;
    REQUIRE(map.load_json(json::parse(R"({"actions":{"jump":["Space"],"left":["A","Left"]}})"), &err));
    CHECK(map.count() == 2);
    CHECK(map.index_of(gamic::action_id("jump")) >= 0);
    CHECK(map.index_of_name("left") >= 0);
    CHECK(map.index_of_name("nope") == -1);

    CHECK_FALSE(map.load_json(json::parse(R"({"actions":{"jump":["NotAKey"]}})"), &err));
    CHECK(err.find("NotAKey") != std::string::npos);
    CHECK_FALSE(map.load_json(json::parse(R"({"nope":{}})"), &err));
}

TEST_CASE("action state edge detection")
{
    gamic::ActionState s;
    s.resize(1);
    s.step({1});
    CHECK(s.down(0));
    CHECK(s.pressed(0));
    s.step({1});
    CHECK(s.down(0));
    CHECK_FALSE(s.pressed(0));
    s.step({0});
    CHECK_FALSE(s.down(0));
    CHECK(s.released(0));
    CHECK_FALSE(s.down(5)); // out of range is safe
}

TEST_CASE("scenario parsing")
{
    gamic::Scenario sc;
    std::string err;
    REQUIRE(gamic::parse_scenario(json::parse(R"({
        "frames": 10, "seed": 7,
        "input": [{"frame": 2, "action": "jump"}],
        "screenshots": [{"frame": 10, "path": "a.png"}],
        "expect": [{"path": "/x", "op": ">", "value": 1}]
    })"),
                                  sc, &err));
    CHECK(sc.frames == 10);
    CHECK(sc.seed == 7);
    CHECK(sc.input.at(0).down); // default true
    CHECK(sc.expect.at(0).op == ">");

    CHECK_FALSE(gamic::parse_scenario(
        json::parse(R"({"frames": 5, "screenshots": [{"frame": 6, "path": "x.png"}]})"), sc, &err));
    CHECK_FALSE(gamic::parse_scenario(json::parse(R"({"expect": [{"path": "/x", "op": "~=", "value": 1}]})"),
                                      sc, &err));
    CHECK_FALSE(
        gamic::parse_scenario(json::parse(R"({"input": [{"action": "jump"}]})"), sc, &err)); // missing frame
}

TEST_CASE("expectation evaluation")
{
    json state = json::parse(R"({"tick": 5, "player": {"x": 2.5, "name": "bob"}})");
    auto eval = [&](const char* expects)
    {
        gamic::Scenario sc;
        std::string err;
        REQUIRE(gamic::parse_scenario(json::parse(expects), sc, &err));
        return gamic::evaluate_expectations(sc.expect, state);
    };
    CHECK(eval(R"({"expect":[{"path":"/tick","op":"==","value":5}]})").empty());
    CHECK(eval(R"({"expect":[{"path":"/tick","op":"==","value":5.0}]})").empty());
    CHECK(eval(R"({"expect":[{"path":"/player/x","op":"<","value":3}]})").empty());
    CHECK(eval(R"({"expect":[{"path":"/player/name","op":"==","value":"bob"}]})").empty());
    CHECK(eval(R"({"expect":[{"path":"/player","op":"exists"}]})").empty());
    CHECK(eval(R"({"expect":[{"path":"/player/x","op":">","value":3}]})").size() == 1);
    CHECK(eval(R"({"expect":[{"path":"/missing","op":"exists"}]})").size() == 1);
    CHECK(eval(R"({"expect":[{"path":"/player/name","op":">","value":1}]})").size() == 1);
}

TEST_CASE("command line parsing")
{
    gamic::Args a;
    std::string err;
    const char* argv1[] = {"gamic",        "--scenario",   "s.json", "--frames", "30",
                           "--screenshot", "10:out/a.png", "--size", "640x360"};
    REQUIRE(gamic::parse_args(9, argv1, a, &err));
    CHECK(a.headless);
    CHECK(a.frames.value() == 30);
    CHECK(a.screenshots.at(0).frame == 10);
    CHECK(a.screenshots.at(0).path == "out/a.png");
    CHECK(a.width == 640);

    const char* argv2[] = {"gamic", "--frames", "-3"};
    CHECK_FALSE(gamic::parse_args(3, argv2, a, &err));
    const char* argv3[] = {"gamic", "--bogus"};
    CHECK_FALSE(gamic::parse_args(2, argv3, a, &err));
}

TEST_CASE("rng is deterministic per seed")
{
    gamic::Rng a;
    gamic::Rng b;
    gamic::Rng c;
    a.seed(42);
    b.seed(42);
    c.seed(43);
    bool differs = false;
    for (int i = 0; i < 100; ++i)
    {
        uint32_t x = a.next_u32();
        CHECK(x == b.next_u32());
        differs |= x != c.next_u32();
    }
    CHECK(differs);
    for (int i = 0; i < 1000; ++i)
    {
        float f = a.next_float();
        CHECK(f >= 0.0f);
        CHECK(f < 1.0f);
    }
}

// ---- UI layer --------------------------------------------------------------------------------
#include <gamic/ui.h>

namespace {
GamicPointer g_ptr{};
void fake_pointer(GamicPointer* p)
{
    *p = g_ptr;
}
GamicVec2 fake_measure(const char* t, float s)
{
    return {static_cast<float>(std::strlen(t)) * 6 * s, 12 * s};
}
int g_rects = 0;
void fake_rect(GamicVec2, GamicVec2, GamicColor, GamicTexture)
{
    ++g_rects;
}
void fake_text(GamicVec2, float, GamicColor, const char*)
{}
} // namespace

TEST_CASE("ui: anchors, buttons click only in input mode on press")
{
    GamicEngineAPI api{};
    api.pointer = fake_pointer;
    api.measure_text = fake_measure;
    api.draw_rect = fake_rect;
    api.draw_text = fake_text;
    using namespace gamic::ui;
    Ui in{&api, 1280, 720, Ui::Mode::Input};
    Rect r = in.anchor(Anchor::BottomRight, {170, 44});
    CHECK(r.x == 1094);
    CHECK(r.y == 660);
    CHECK(in.anchor(Anchor::Center, {100, 100}).x == 590);

    g_ptr = {{1179, 682}, true, true, false};
    CHECK(Ui(&api, 1280, 720, Ui::Mode::Input).button(r, "Respawn"));
    g_rects = 0;
    CHECK_FALSE(Ui(&api, 1280, 720, Ui::Mode::Draw).button(r, "Respawn")); // draw never reports clicks
    CHECK(g_rects > 0);
    g_ptr = {{1179, 682}, true, false, false}; // held, not freshly pressed
    CHECK_FALSE(Ui(&api, 1280, 720, Ui::Mode::Input).button(r, "Respawn"));
    g_ptr = {{10, 10}, true, true, false}; // pressed elsewhere
    CHECK_FALSE(Ui(&api, 1280, 720, Ui::Mode::Input).button(r, "Respawn"));
    g_rects = 0;
    Ui(&api, 1280, 720, Ui::Mode::Input).panel(r);
    CHECK(g_rects == 0); // input mode draws nothing
}

// Gamepads through SDL's virtual gamepad: the same SDL path as a real controller (the device-added event, the
// standard button/axis mapping, polling), with the engine's bindings ("Pad:A", stick directions) and sticks.
#include "input/gamepad.h"
#include <SDL3/SDL.h>

TEST_CASE("gamepad: an SDL virtual gamepad drives Pad: bindings and the sticks")
{
    REQUIRE(SDL_Init(SDL_INIT_GAMEPAD));
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "gamic test pad";
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    REQUIRE(id != 0);
    gamic::Gamepads pads;
    SDL_Event e;
    bool added = false;
    SDL_PumpEvents();
    while (SDL_PollEvent(&e)) // the engine opens pads on this event, as for a plugged-in controller
    {
        if (e.type == SDL_EVENT_GAMEPAD_ADDED)
        {
            pads.added(e.gdevice.which), added = true;
        }
    }
    REQUIRE(added);
    REQUIRE(pads.count() == 1);
    SDL_Joystick* js = SDL_GetJoystickFromID(id);
    REQUIRE(js != nullptr);
    CHECK_FALSE(pads.down(gamic::pad_code("Pad:A")));
    SDL_SetJoystickVirtualButton(js, SDL_GAMEPAD_BUTTON_SOUTH, true);
    SDL_SetJoystickVirtualAxis(js, SDL_GAMEPAD_AXIS_LEFTX, 32767);  // full right
    SDL_SetJoystickVirtualAxis(js, SDL_GAMEPAD_AXIS_LEFTY, -16384); // half up (SDL: -y is up)
    SDL_SetJoystickVirtualAxis(js, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
    SDL_UpdateJoysticks();
    CHECK(pads.down(gamic::pad_code("Pad:A")));
    CHECK_FALSE(pads.down(gamic::pad_code("Pad:B")));
    CHECK(pads.down(gamic::pad_code("Pad:LeftStickRight")));
    CHECK(pads.down(gamic::pad_code("Pad:RT")));
    CHECK_FALSE(pads.down(gamic::pad_code("Pad:LeftStickLeft")));
    const GamicGamepad s = pads.state();
    CHECK(s.connected);
    CHECK(s.left.x > 0.8f);
    CHECK(s.left.y > 0.2f); // +y up
    CHECK(s.right_trigger > 0.9f);
    CHECK(pads.code_of_button(SDL_GAMEPAD_BUTTON_SOUTH) == gamic::pad_code("Pad:A"));
    SDL_DetachVirtualJoystick(id);
    SDL_PumpEvents();
    while (SDL_PollEvent(&e))
    {
        if (e.type == SDL_EVENT_GAMEPAD_REMOVED)
        {
            pads.removed(e.gdevice.which);
        }
    }
    CHECK(pads.count() == 0);
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

TEST_CASE("char fields dump as valid UTF-8 (a cut-off sequence dropped, bad bytes replaced)")
{
    CHECK(gamic::utf8_clean("Caf\xC3\xA9") == "Caf\xC3\xA9"); // whole: kept
    CHECK(gamic::utf8_clean("ab\xC3") == "ab");               // snprintf cut it: dropped
    CHECK(gamic::utf8_clean("a\xE2\x80") == "a");             // a 3-byte sequence cut short
    CHECK(gamic::utf8_clean("a\xFF.b") == "a?.b");            // not UTF-8 at all: replaced
}

TEST_CASE("pixel-perfect display: whole-number zoom, centered; fractional only when the window is smaller")
{
    gamic::Renderer r; // no GPU: only the size bookkeeping
    r.set_resolution(384, 216);
    r.set_pixel_perfect(true);
    auto rect = r.display_rect(1920, 1080); // exactly 5x
    CHECK(rect.w == 1920);
    CHECK(rect.h == 1080);
    rect = r.display_rect(2000, 1200); // 5.2x -> 5x, letterboxed
    CHECK(rect.w == 1920);
    CHECK(rect.h == 1080);
    CHECK(rect.x == 40);
    CHECK(rect.y == 60);
    rect = r.display_rect(300, 200); // smaller than 1x: fit (fractional) rather than crop
    CHECK(rect.w == 300);
    r.set_pixel_perfect(false);
    CHECK(r.display_rect(2000, 1200).w == doctest::Approx(2000));
}

TEST_CASE("scenario display override")
{
    gamic::Scenario s;
    std::string err;
    CHECK(gamic::parse_scenario(json{{"display", {{"fit", "integer"}}}}, s, &err));
    CHECK(s.display["fit"] == "integer");
    CHECK_FALSE(gamic::parse_scenario(json{{"display", "integer"}}, s, &err));
    CHECK(err.find("display") != std::string::npos);
}

TEST_CASE("expect contains / excludes")
{
    const json state = {{"state", {{"flags", "met_bro,has_spectrum"}, {"list", {1, 2, 3}}}}};
    auto x = [](const char* path, const char* op, json v)
    {
        return gamic::ScenarioExpect{path, op, std::move(v), -1};
    };
    CHECK(gamic::evaluate_expectations({x("/state/flags", "contains", "has_spectrum"),
                                        x("/state/flags", "excludes", "gate_open"),
                                        x("/state/list", "contains", 2), x("/state/list", "excludes", 7)},
                                       state)
              .empty());
    CHECK(gamic::evaluate_expectations({x("/state/flags", "contains", "gate_open")}, state).size() == 1);
    CHECK(gamic::evaluate_expectations({x("/state/list", "contains", "2")}, state).size() == 1);
}
