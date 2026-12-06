// Reading scenario files, checking their expectations against a state dump, and comparing screenshots with
// golden images (see scenario.h).
#include "scenario/scenario.h"

#include <stb_image.h>
#include <stb_image_write.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <optional>

namespace gamic {
namespace {

using nlohmann::json;

constexpr int kChangedThreshold = 24; // a pixel counts as changed when a channel differs by more than this
constexpr const char* kUiKeys[] = {"Backspace", "Delete", "Left", "Right", "Home", "End", "Enter"};
constexpr const char* kExpectOps[] = {"==", "!=", "<", "<=", ">", ">=", "exists", "contains", "excludes"};

bool fail(std::string* error, const std::string& message)
{
    if (error)
    {
        *error = message;
    }
    return false;
}

bool valid_clock(const std::string& clock)
{
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    const int fields =
        std::sscanf(clock.c_str(), "%d-%d-%dT%d:%d:%d", &year, &month, &day, &hour, &minute, &second);
    return fields >= 3 && month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

// The run's settings: everything but input, screenshots and expectations.
bool parse_settings(const json& doc, Scenario& out, std::string* error)
{
    out.description = doc.value("description", "");
    out.game = doc.value("game", "");
    out.scene = doc.value("scene", "");
    out.frames = doc.value("frames", uint64_t{60});
    out.seed = doc.value("seed", uint64_t{1});
    out.realtime = doc.value("realtime", false);
    out.clock = doc.value("clock", "");
    out.locale = doc.value("locale", "");
    out.dump_state = doc.value("dump_state", "");
    out.from_state = doc.value("from_state", "");
    if (doc.contains("services"))
    {
        out.services = doc["services"];
    }
    if (!out.clock.empty() && !valid_clock(out.clock))
    {
        return fail(error, "\"clock\" must be a date and time like \"2026-11-30T18:00:00\" (or just "
                           "\"2026-11-30\"), got \"" +
                               out.clock + "\"");
    }
    if (doc.contains("resolution"))
    {
        const json& resolution = doc["resolution"];
        if (!resolution.is_array() || resolution.size() != 2 || resolution[0].get<int>() < 16 ||
            resolution[1].get<int>() < 16)
        {
            return fail(error,
                        "\"resolution\" must be [width, height] in pixels (each >= 16), e.g. [720, 1560]");
        }
        out.width = resolution[0].get<int>();
        out.height = resolution[1].get<int>();
    }
    if (doc.contains("display"))
    {
        out.display = doc["display"];
        if (!out.display.is_object())
        {
            return fail(
                error,
                "\"display\" must be an object of config/display.json keys, e.g. {\"fit\": \"integer\"}");
        }
    }
    if (doc.contains("safe_area"))
    {
        const json& insets = doc["safe_area"];
        if (!insets.is_array() || insets.size() != 4)
        {
            return fail(error, "\"safe_area\" must be [left, top, right, bottom] insets in virtual px, "
                               "e.g. [0, 80, 0, 50]");
        }
        for (size_t i = 0; i < 4; ++i)
        {
            out.safe_area[i] = insets[i].get<float>();
        }
    }
    return true;
}

// When the event happens: "time" (seconds, sub-tick) or "frame", and an optional late "deliver_frame".
bool parse_timing(const json& entry, ScenarioInput& input, std::string* error)
{
    if (entry.contains("time"))
    {
        input.time = entry["time"].get<double>();
        if (input.time < 0)
        {
            return fail(error, "input \"time\" must be >= 0 (seconds)");
        }
        input.frame = static_cast<uint64_t>(input.time * 60.0 + 1e-9); // the tick containing it (60 Hz)
    }
    else
    {
        input.frame = entry.at("frame").get<uint64_t>();
    }
    input.deliver_frame = entry.value("deliver_frame", int64_t{-1});
    if (input.deliver_frame >= 0 && static_cast<uint64_t>(input.deliver_frame) < input.frame)
    {
        return fail(error, "input \"deliver_frame\" " + std::to_string(input.deliver_frame) +
                               " is before the event happens (frame " + std::to_string(input.frame) + ")");
    }
    input.move = entry.value("move", false);
    return true;
}

bool parse_mouse(const json& entry, ScenarioInput& input, std::string* error)
{
    if (entry.contains("mouse"))
    {
        const json& motion = entry["mouse"];
        if (!motion.is_array() || motion.size() != 2)
        {
            return fail(error, "\"mouse\" must be [dx, dy] in window px");
        }
        input.mouse_dx = motion[0].get<float>();
        input.mouse_dy = motion[1].get<float>();
    }
    input.has_mouse = true;
    input.wheel = entry.value("wheel", 0.0f);
    if (entry.contains("right"))
    {
        input.right = entry["right"].get<bool>() ? 1 : 0;
    }
    if (entry.contains("middle"))
    {
        input.middle = entry["middle"].get<bool>() ? 1 : 0;
    }
    return true;
}

bool parse_pad(const json& entry, ScenarioInput& input, std::string* error)
{
    const bool left = entry.contains("pad_left");
    const json& stick = entry[left ? "pad_left" : "pad_right"];
    if (!stick.is_array() || stick.size() != 2)
    {
        return fail(error, "\"pad_left\" / \"pad_right\" take [x, y] (-1..1, +y up)");
    }
    input.pad_stick = left ? 0 : 1;
    input.pad_x = stick[0].get<float>();
    input.pad_y = stick[1].get<float>();
    return true;
}

bool parse_key(const json& entry, ScenarioInput& input, std::string* error)
{
    const std::string key = entry["key"].get<std::string>();
    for (int i = 0; i < static_cast<int>(std::size(kUiKeys)); ++i)
    {
        if (key == kUiKeys[i])
        {
            input.ui_key = i;
        }
    }
    if (input.ui_key < 0)
    {
        return fail(error, "\"key\" \"" + key + "\": use Backspace, Delete, Left, Right, Home, End or Enter");
    }
    return true;
}

bool parse_speech(const json& entry, ScenarioInput& input, std::string* error)
{
    const json& heard = entry["speech"];
    if (heard.is_string())
    {
        input.speech.push_back(heard.get<std::string>());
    }
    else if (heard.is_array())
    {
        for (const json& alternative : heard)
        {
            input.speech.push_back(alternative.get<std::string>());
        }
    }
    if (input.speech.empty())
    {
        return fail(error, "\"speech\" takes a transcript or a list of them, best first");
    }
    input.speech_final = entry.value("final", true);
    return true;
}

// Input that is not an action or a pointer event (mouse, gamepad stick, typing, a command...). Sets handled
// when the entry is one of those; has_pointer then marks it as "not an action" for the runner.
bool parse_special_input(const json& entry, ScenarioInput& input, bool& handled, std::string* error)
{
    handled = true;
    input.has_pointer = true;
    if (entry.contains("mouse") || entry.contains("wheel") || entry.contains("right") ||
        entry.contains("middle"))
    {
        return parse_mouse(entry, input, error);
    }
    if (entry.contains("pad_left") || entry.contains("pad_right"))
    {
        return parse_pad(entry, input, error);
    }
    if (entry.contains("text") && entry["text"].is_string())
    {
        input.text = entry["text"].get<std::string>();
        return true;
    }
    if (entry.contains("key") && entry["key"].is_string())
    {
        return parse_key(entry, input, error);
    }
    if (entry.contains("mic_level"))
    {
        input.mic_level = entry["mic_level"].get<float>();
        return true;
    }
    if (entry.contains("speech"))
    {
        return parse_speech(entry, input, error);
    }
    if (entry.contains("command"))
    {
        input.command = entry["command"].get<std::string>();
        return true;
    }
    if (entry.contains("pick_file"))
    {
        input.pick_file = entry["pick_file"].get<std::string>();
        return true;
    }
    if (entry.contains("click"))
    {
        const std::string target = entry["click"].get<std::string>();
        if (target.empty() || target[0] != '#')
        {
            return fail(error, "\"click\" takes an element id like \"#play\" (got \"" + target + "\")");
        }
        input.click = target.substr(1);
        return true;
    }
    handled = false;
    input.has_pointer = false;
    return true;
}

bool parse_input(const json& entry, ScenarioInput& input, std::string* error)
{
    if (!parse_timing(entry, input, error))
    {
        return false;
    }
    bool handled = false;
    if (!parse_special_input(entry, input, handled, error))
    {
        return false;
    }
    if (handled)
    {
        return true;
    }
    if (entry.contains("pointer"))
    {
        const json& point = entry["pointer"];
        if (!point.is_array() || point.size() != 2)
        {
            return fail(error, "\"pointer\" must be [x, y] in virtual pixels");
        }
        input.has_pointer = true;
        input.pointer_x = point[0].get<float>();
        input.pointer_y = point[1].get<float>();
        input.finger = entry.value("finger", 0u);
    }
    else
    {
        input.action = entry.at("action").get<std::string>();
    }
    input.down = entry.value("down", true);
    return true;
}

bool parse_expect(const json& entry, uint64_t frames, ScenarioExpect& expect, std::string* error)
{
    expect.path = entry.at("path").get<std::string>();
    expect.op = entry.value("op", "==");
    expect.value = entry.value("value", json());
    expect.frame = entry.value("frame", int64_t{-1});
    if (expect.frame > static_cast<int64_t>(frames))
    {
        return fail(error, "expect on \"" + expect.path + "\" at frame " + std::to_string(expect.frame) +
                               " is beyond scenario length");
    }
    const bool known = std::any_of(std::begin(kExpectOps), std::end(kExpectOps),
                                   [&](const char* known_op) { return expect.op == known_op; });
    if (!known)
    {
        return fail(error,
                    "unknown expect op \"" + expect.op + "\" (use == != < <= > >= exists contains excludes)");
    }
    if (expect.op != "exists" && expect.value.is_null() && !entry.contains("value"))
    {
        return fail(error, "expect on \"" + expect.path + "\" is missing \"value\"");
    }
    return true;
}

bool parse_lists(const json& doc, Scenario& out, std::string* error)
{
    for (const json& entry : doc.value("input", json::array()))
    {
        ScenarioInput input;
        if (!parse_input(entry, input, error))
        {
            return false;
        }
        out.input.push_back(std::move(input));
    }
    for (const json& entry : doc.value("screenshots", json::array()))
    {
        ScenarioScreenshot shot;
        shot.frame = entry.at("frame").get<uint64_t>();
        shot.path = entry.at("path").get<std::string>();
        shot.golden = entry.value("golden", std::string{});
        shot.max_mean_diff = entry.value("max_mean_diff", shot.max_mean_diff);
        shot.max_changed_frac = entry.value("max_changed_frac", shot.max_changed_frac);
        out.screenshots.push_back(std::move(shot));
    }
    for (const json& entry : doc.value("expect", json::array()))
    {
        ScenarioExpect expect;
        if (!parse_expect(entry, out.frames, expect, error))
        {
            return false;
        }
        out.expect.push_back(std::move(expect));
    }
    return true;
}

// float32 values round-trip through JSON as doubles (0.8f -> 0.800000011920929), so numeric equality uses a
// tiny relative tolerance.
bool nearly_equal(double a, double b)
{
    return std::fabs(a - b) <= 1e-6 * std::max({1.0, std::fabs(a), std::fabs(b)});
}

// Why actual fails the expectation, or nothing when it passes.
std::optional<std::string> check(const ScenarioExpect& expect, const json& actual)
{
    const bool numbers = actual.is_number() && expect.value.is_number();
    bool passed = false;
    if (expect.op == "==" || expect.op == "!=")
    {
        const bool equal =
            numbers ? nearly_equal(actual.get<double>(), expect.value.get<double>()) : actual == expect.value;
        passed = expect.op == "==" ? equal : !equal;
    }
    else if (expect.op == "contains" || expect.op == "excludes")
    {
        // a substring of a string, or an element of an array
        bool has = false;
        if (actual.is_string() && expect.value.is_string())
        {
            has = actual.get<std::string>().find(expect.value.get<std::string>()) != std::string::npos;
        }
        else if (actual.is_array())
        {
            has = std::find(actual.begin(), actual.end(), expect.value) != actual.end();
        }
        else
        {
            return expect.path + ": op " + expect.op +
                   " needs a string or an array, got actual=" + actual.dump();
        }
        passed = expect.op == "contains" ? has : !has;
    }
    else
    {
        if (!numbers)
        {
            return expect.path + ": op " + expect.op + " needs numbers, got actual=" + actual.dump() +
                   " expected=" + expect.value.dump();
        }
        const auto value = actual.get<double>();
        const auto limit = expect.value.get<double>();
        passed = (expect.op == "<" && value < limit) || (expect.op == "<=" && value <= limit) ||
                 (expect.op == ">" && value > limit) || (expect.op == ">=" && value >= limit);
    }
    if (passed)
    {
        return std::nullopt;
    }
    return expect.path + ": expected " + expect.op + " " + expect.value.dump() + ", actual " + actual.dump();
}

} // namespace

bool parse_scenario(const json& doc, Scenario& out, std::string* error)
{
    out = Scenario{};
    if (!doc.is_object())
    {
        return fail(error, "scenario must be a JSON object");
    }
    try
    {
        if (!parse_settings(doc, out, error) || !parse_lists(doc, out, error))
        {
            return false;
        }
    }
    catch (const json::exception& exception)
    {
        return fail(error, std::string("scenario format error: ") + exception.what());
    }
    for (const ScenarioScreenshot& shot : out.screenshots)
    {
        if (shot.frame > out.frames)
        {
            return fail(error, "screenshot \"" + shot.path + "\" at frame " + std::to_string(shot.frame) +
                                   " is beyond scenario length (" + std::to_string(out.frames) + ")");
        }
    }
    return true;
}

bool load_scenario(const std::string& path, Scenario& out, std::string* error)
{
    std::ifstream file(path);
    if (!file)
    {
        return fail(error, "cannot open scenario: " + path);
    }
    json doc = json::parse(file, nullptr, false);
    if (doc.is_discarded())
    {
        return fail(error, "invalid JSON in scenario: " + path);
    }
    return parse_scenario(doc, out, error);
}

std::vector<std::string> evaluate_expectations(const std::vector<ScenarioExpect>& expects, const json& state)
{
    std::vector<std::string> failures;
    for (const ScenarioExpect& expect : expects)
    {
        json::json_pointer pointer;
        try
        {
            pointer = json::json_pointer(expect.path);
        }
        catch (const json::exception&)
        {
            failures.push_back(expect.path + ": invalid JSON pointer (must start with '/')");
            continue;
        }
        if (!state.contains(pointer))
        {
            failures.push_back(expect.path + ": not present in state dump");
            continue;
        }
        if (expect.op == "exists")
        {
            continue;
        }
        if (std::optional<std::string> failure = check(expect, state.at(pointer)))
        {
            failures.push_back(std::move(*failure));
        }
    }
    return failures;
}

ImageDiff compare_images(const std::string& a, const std::string& b, const std::string& diff_path)
{
    ImageDiff result;
    int width_a = 0;
    int height_a = 0;
    int width_b = 0;
    int height_b = 0;
    int channels = 0;
    stbi_uc* pixels_a = stbi_load(a.c_str(), &width_a, &height_a, &channels, 4);
    stbi_uc* pixels_b = stbi_load(b.c_str(), &width_b, &height_b, &channels, 4);
    if (!pixels_a || !pixels_b)
    {
        result.error = std::string("cannot load ") + (!pixels_a ? a : b);
    }
    else if (width_a != width_b || height_a != height_b)
    {
        result.error = a + " is " + std::to_string(width_a) + "x" + std::to_string(height_a) + " but " + b +
                       " is " + std::to_string(width_b) + "x" + std::to_string(height_b);
    }
    else
    {
        const size_t pixels = static_cast<size_t>(width_a) * static_cast<size_t>(height_a);
        uint64_t sum = 0;
        size_t changed = 0;
        // the visualization: changed pixels red, the rest dimmed so the differences stand out
        std::vector<stbi_uc> picture;
        if (!diff_path.empty())
        {
            picture.assign(pixels_a, pixels_a + pixels * 4);
        }
        for (size_t i = 0; i < pixels; ++i)
        {
            int worst = 0;
            for (size_t channel = 0; channel < 3; ++channel)
            {
                const int difference =
                    std::abs(int(pixels_a[i * 4 + channel]) - int(pixels_b[i * 4 + channel]));
                sum += static_cast<uint64_t>(difference);
                worst = std::max(worst, difference);
            }
            const bool pixel_changed = worst > kChangedThreshold;
            changed += pixel_changed ? 1 : 0;
            if (picture.empty())
            {
                continue;
            }
            for (size_t channel = 0; channel < 3; ++channel)
            {
                stbi_uc& value = picture[i * 4 + channel];
                const stbi_uc red_only = channel == 0 ? 255 : 0;
                value = pixel_changed ? red_only : static_cast<stbi_uc>(value / 3);
            }
            if (pixel_changed)
            {
                picture[i * 4 + 3] = 255;
            }
        }
        result.ok = true;
        result.mean_diff = static_cast<float>(static_cast<double>(sum) / static_cast<double>(pixels * 3));
        result.changed_frac = static_cast<float>(static_cast<double>(changed) / static_cast<double>(pixels));
        if (!picture.empty())
        {
            stbi_write_png(diff_path.c_str(), width_a, height_a, 4, picture.data(), width_a * 4);
        }
    }
    stbi_image_free(pixels_a);
    stbi_image_free(pixels_b);
    return result;
}

} // namespace gamic
