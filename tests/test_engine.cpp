#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "world/serialize.h"
#include <doctest/doctest.h>

#include "core/args.h"
#include "core/timestep.h"
#include "debug/debug_server.h"
#include "input/input.h"
#include "render/renderer.h"
#include "scenario/scenario.h"

#include <gamic/game.h>

#include <SDL3/SDL_scancode.h>
#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <thread>

using nlohmann::json;

TEST_CASE("fixed timestep produces whole ticks and caps backlog")
{
    gamic::FixedTimestep timestep;
    timestep.step = 0.01;
    CHECK(timestep.advance(0.005) == 0);
    CHECK(timestep.advance(0.006) == 1);
    CHECK(timestep.alpha() == doctest::Approx(0.1).epsilon(1e-6));
    CHECK(timestep.advance(10.0) == timestep.max_steps_per_frame); // spiral-of-death guard
    CHECK(timestep.accumulator < timestep.step);
    CHECK(timestep.advance(-1.0) == 0);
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
    CHECK(map.binds_code(SDL_SCANCODE_SPACE));
    CHECK(map.binds_code(SDL_SCANCODE_LEFT));
    CHECK_FALSE(map.binds_code(SDL_SCANCODE_ESCAPE)); // the dev hotkey quits only when no action has Escape

    CHECK_FALSE(map.load_json(json::parse(R"({"actions":{"jump":["NotAKey"]}})"), &err));
    CHECK(err.find("NotAKey") != std::string::npos);
    CHECK_FALSE(map.load_json(json::parse(R"({"nope":{}})"), &err));

    // mouse buttons bind like keys
    REQUIRE(map.load_json(json::parse(R"({"actions":{"attack":["J","Mouse:Left"],"heavy":["Mouse:Right"]}})"),
                          &err));
    CHECK(map.binds_code(gamic::kMouseCodeBase));
    CHECK(map.binds_code(gamic::kMouseCodeBase + 1));
    CHECK_FALSE(map.binds_code(gamic::kMouseCodeBase + 2));
    CHECK(gamic::is_mouse_code(map.scancodes(map.index_of_name("attack")).back()));
    CHECK_FALSE(map.load_json(json::parse(R"({"actions":{"attack":["Mouse:Fourth"]}})"), &err));
    CHECK(err.find("Mouse:Left") != std::string::npos);
}

TEST_CASE("action state edge detection")
{
    gamic::ActionState state;
    state.resize(1);
    state.step({1});
    CHECK(state.down(0));
    CHECK(state.pressed(0));
    state.step({1});
    CHECK(state.down(0));
    CHECK_FALSE(state.pressed(0));
    state.step({0});
    CHECK_FALSE(state.down(0));
    CHECK(state.released(0));
    CHECK_FALSE(state.down(5)); // out of range is safe
}

TEST_CASE("scenario parsing")
{
    gamic::Scenario scenario;
    std::string err;
    REQUIRE(gamic::parse_scenario(json::parse(R"({
        "frames": 10, "seed": 7,
        "input": [{"frame": 2, "action": "jump"}],
        "screenshots": [{"frame": 10, "path": "a.png"}],
        "expect": [{"path": "/x", "op": ">", "value": 1}]
    })"),
                                  scenario, &err));
    CHECK(scenario.frames == 10);
    CHECK(scenario.seed == 7);
    CHECK(scenario.input.at(0).down); // default true
    CHECK(scenario.expect.at(0).op == ">");

    CHECK_FALSE(gamic::parse_scenario(
        json::parse(R"({"frames": 5, "screenshots": [{"frame": 6, "path": "x.png"}]})"), scenario, &err));
    CHECK_FALSE(gamic::parse_scenario(json::parse(R"({"expect": [{"path": "/x", "op": "~=", "value": 1}]})"),
                                      scenario, &err));
    CHECK_FALSE(gamic::parse_scenario(json::parse(R"({"input": [{"action": "jump"}]})"), scenario,
                                      &err)); // missing frame
}

TEST_CASE("expectation evaluation")
{
    json state = json::parse(R"({"tick": 5, "player": {"x": 2.5, "name": "bob"}})");
    auto eval = [&](const char* expects)
    {
        gamic::Scenario scenario;
        std::string err;
        REQUIRE(gamic::parse_scenario(json::parse(expects), scenario, &err));
        return gamic::evaluate_expectations(scenario.expect, state);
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
        float value = a.next_float();
        CHECK(value >= 0.0f);
        CHECK(value < 1.0f);
    }
}

// ---- UI layer --------------------------------------------------------------------------------
#include <gamic/ui.h>

namespace {
GamicPointer g_ptr{};
void fake_pointer(GamicPointer* out)
{
    *out = g_ptr;
}
GamicVec2 fake_measure(const char* t, float scale)
{
    return {static_cast<float>(std::strlen(t)) * 6 * scale, 12 * scale};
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
    Ui input_ui{&api, 1280, 720, Ui::Mode::Input};
    Rect rect = input_ui.anchor(Anchor::BottomRight, {170, 44});
    CHECK(rect.x == 1094);
    CHECK(rect.y == 660);
    CHECK(input_ui.anchor(Anchor::Center, {100, 100}).x == 590);

    g_ptr = {{1179, 682}, true, true, false};
    CHECK(Ui(&api, 1280, 720, Ui::Mode::Input).button(rect, "Respawn"));
    g_rects = 0;
    CHECK_FALSE(Ui(&api, 1280, 720, Ui::Mode::Draw).button(rect, "Respawn")); // draw never reports clicks
    CHECK(g_rects > 0);
    g_ptr = {{1179, 682}, true, false, false}; // held, not freshly pressed
    CHECK_FALSE(Ui(&api, 1280, 720, Ui::Mode::Input).button(rect, "Respawn"));
    g_ptr = {{10, 10}, true, true, false}; // pressed elsewhere
    CHECK_FALSE(Ui(&api, 1280, 720, Ui::Mode::Input).button(rect, "Respawn"));
    g_rects = 0;
    Ui(&api, 1280, 720, Ui::Mode::Input).panel(rect);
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
    SDL_Event event;
    bool added = false;
    SDL_PumpEvents();
    while (SDL_PollEvent(&event)) // the engine opens pads on this event, as for a plugged-in controller
    {
        if (event.type == SDL_EVENT_GAMEPAD_ADDED)
        {
            pads.added(event.gdevice.which), added = true;
        }
    }
    REQUIRE(added);
    REQUIRE(pads.count() == 1);
    SDL_Joystick* joystick = SDL_GetJoystickFromID(id);
    REQUIRE(joystick != nullptr);
    CHECK_FALSE(pads.down(gamic::pad_code("Pad:A")));
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 32767);  // full right
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTY, -16384); // half up (SDL: -y is up)
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
    SDL_UpdateJoysticks();
    CHECK(pads.down(gamic::pad_code("Pad:A")));
    CHECK_FALSE(pads.down(gamic::pad_code("Pad:B")));
    CHECK(pads.down(gamic::pad_code("Pad:LeftStickRight")));
    CHECK(pads.down(gamic::pad_code("Pad:RT")));
    CHECK_FALSE(pads.down(gamic::pad_code("Pad:LeftStickLeft")));
    const GamicGamepad state = pads.state();
    CHECK(state.connected);
    CHECK(state.left.x > 0.8f);
    CHECK(state.left.y > 0.2f); // +y up
    CHECK(state.right_trigger > 0.9f);
    CHECK(pads.code_of_button(id, SDL_GAMEPAD_BUTTON_SOUTH) == gamic::pad_code("Pad:A"));
    SDL_DetachVirtualJoystick(id);
    SDL_PumpEvents();
    while (SDL_PollEvent(&event))
    {
        if (event.type == SDL_EVENT_GAMEPAD_REMOVED)
        {
            pads.removed(event.gdevice.which);
        }
    }
    CHECK(pads.count() == 0);
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

// A pad that calls itself a Switch Pro Controller, opened under a name; the bottom button of an Xbox-labelled
// one reaches SDL as the right button.
static void check_switch_pad(const char* name, bool swapped)
{
    REQUIRE(SDL_Init(SDL_INIT_GAMEPAD));
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.vendor_id = 0x057e;
    desc.product_id = 0x2009;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = name;
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    REQUIRE(id != 0);
    gamic::Gamepads pads;
    pads.added(id);
    REQUIRE(pads.count() == 1);
    SDL_Joystick* joystick = SDL_GetJoystickFromID(id);
    REQUIRE(joystick != nullptr);
    struct Face
    {
        SDL_GamepadButton sent;
        const char* plain;
        const char* unswapped;
    };
    const Face faces[] = {{SDL_GAMEPAD_BUTTON_EAST, "Pad:B", "Pad:A"},
                          {SDL_GAMEPAD_BUTTON_SOUTH, "Pad:A", "Pad:B"},
                          {SDL_GAMEPAD_BUTTON_NORTH, "Pad:Y", "Pad:X"},
                          {SDL_GAMEPAD_BUTTON_WEST, "Pad:X", "Pad:Y"},
                          {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, "Pad:RB", "Pad:RB"}};
    for (const Face& face : faces)
    {
        const int code = gamic::pad_code(swapped ? face.unswapped : face.plain);
        const int other = gamic::pad_code(swapped ? face.plain : face.unswapped);
        SDL_SetJoystickVirtualButton(joystick, face.sent, true);
        SDL_UpdateJoysticks();
        CHECK(pads.down(code));
        CHECK(pads.down(other) == (code == other));
        CHECK(pads.code_of_button(id, face.sent) == code);
        SDL_SetJoystickVirtualButton(joystick, face.sent, false);
        SDL_UpdateJoysticks();
    }
    pads.removed(id);
    SDL_DetachVirtualJoystick(id);
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

TEST_CASE(
    "gamepad: a GameSir pad posing as a Switch pad has its face buttons put back; a real one is left alone")
{
    check_switch_pad("GameSir-X5 Lite_S", true);
    check_switch_pad("Pro Controller", false);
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
    gamic::Renderer renderer; // no GPU: only the size bookkeeping
    renderer.set_resolution(384, 216);
    renderer.set_pixel_perfect(true);
    auto rect = renderer.display_rect(1920, 1080); // exactly 5x
    CHECK(rect.w == 1920);
    CHECK(rect.h == 1080);
    rect = renderer.display_rect(2000, 1200); // 5.2x -> 5x, letterboxed
    CHECK(rect.w == 1920);
    CHECK(rect.h == 1080);
    CHECK(rect.x == 40);
    CHECK(rect.y == 60);
    rect = renderer.display_rect(300, 200); // smaller than 1x: fit (fractional) rather than crop
    CHECK(rect.w == 300);
    renderer.set_pixel_perfect(false);
    CHECK(renderer.display_rect(2000, 1200).w == doctest::Approx(2000));
}

TEST_CASE("scenario display override")
{
    gamic::Scenario scenario;
    std::string err;
    CHECK(gamic::parse_scenario(json{{"display", {{"fit", "integer"}}}}, scenario, &err));
    CHECK(scenario.display["fit"] == "integer");
    CHECK_FALSE(gamic::parse_scenario(json{{"display", "integer"}}, scenario, &err));
    CHECK(err.find("display") != std::string::npos);
}

TEST_CASE("expect contains / excludes")
{
    const json state = {{"state", {{"flags", "met_guard,has_key"}, {"list", {1, 2, 3}}}}};
    auto x = [](const char* path, const char* comparison, json v)
    {
        return gamic::ScenarioExpect{path, comparison, std::move(v), -1};
    };
    CHECK(gamic::evaluate_expectations({x("/state/flags", "contains", "has_key"),
                                        x("/state/flags", "excludes", "gate_open"),
                                        x("/state/list", "contains", 2), x("/state/list", "excludes", 7)},
                                       state)
              .empty());
    CHECK(gamic::evaluate_expectations({x("/state/flags", "contains", "gate_open")}, state).size() == 1);
    CHECK(gamic::evaluate_expectations({x("/state/list", "contains", "2")}, state).size() == 1);
}

namespace {
// A connection to a debug server on this computer, as a client would open it.
int connect_to(int port)
{
    const int client = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<uint16_t>(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    REQUIRE(connect(client, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0);
    return client;
}

// Polls for up to a second, until a request arrives. Returns every request that did.
std::vector<gamic::DebugServer::Request> poll_for_requests(gamic::DebugServer& server, int max_polls)
{
    std::vector<gamic::DebugServer::Request> all;
    for (int i = 0; i < max_polls && all.empty(); ++i)
    {
        all = server.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return all;
}
} // namespace

TEST_CASE("debug server: a command arrives, a web page's request doesn't")
{
    gamic::DebugServer server;
    std::string error;
    REQUIRE(server.start(0, &error));

    // what a browser sends for fetch("http://127.0.0.1:7777", {method: "POST", body: '{"cmd": ...}'})
    const int page = connect_to(server.port());
    const std::string http = "POST / HTTP/1.1\r\nHost: 127.0.0.1\r\nOrigin: https://example.com\r\n\r\n"
                             "{\"cmd\":\"save_state\",\"path\":\"x.json\"}\n";
    REQUIRE(send(page, http.data(), http.size(), 0) == static_cast<ssize_t>(http.size()));
    CHECK(poll_for_requests(server, 20).empty());
    char answer[512] = {};
    CHECK(recv(page, answer, sizeof answer - 1, 0) > 0);
    CHECK(std::string(answer).find("connection closed") != std::string::npos);
    CHECK(recv(page, answer, sizeof answer, 0) <= 0); // closed
    close(page);

    const int tool = connect_to(server.port());
    const std::string command = "{\"cmd\":\"status\"}\n";
    REQUIRE(send(tool, command.data(), command.size(), 0) == static_cast<ssize_t>(command.size()));
    const auto requests = poll_for_requests(server, 100);
    REQUIRE(requests.size() == 1);
    CHECK(requests[0].body["cmd"] == "status");
    close(tool);
}

TEST_CASE("debug commands write inside the project only")
{
    const auto root = std::filesystem::temp_directory_path() / "gamic_path_test";
    std::filesystem::create_directories(root / "out");
    std::error_code ignored;
    std::filesystem::create_directory_symlink(root.parent_path(), root / "link", ignored);
    CHECK(gamic::path_inside("out/shot.png", root));
    CHECK(gamic::path_inside("out/new/folder/shot.png", root));
    CHECK(gamic::path_inside(root / "out" / "shot.png", root));
    CHECK_FALSE(gamic::path_inside("../shot.png", root));
    CHECK_FALSE(gamic::path_inside("out/../../shot.png", root));
    CHECK_FALSE(gamic::path_inside("/tmp/shot.png", root));
    CHECK_FALSE(gamic::path_inside("link/shot.png", root));
    CHECK_FALSE(gamic::path_inside("", root));
    std::filesystem::remove_all(root);
}
