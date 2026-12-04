#include "scenario/scenario.h"

#include <stb_image.h>
#include <stb_image_write.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>

namespace gamic {
namespace {

bool fail(std::string* error, const std::string& msg)
{
    if (error)
    {
        *error = msg;
    }
    return false;
}

} // namespace

bool parse_scenario(const nlohmann::json& doc, Scenario& out, std::string* error)
{
    out = Scenario{};
    if (!doc.is_object())
    {
        return fail(error, "scenario must be a JSON object");
    }
    try
    {
        out.description = doc.value("description", "");
        out.game = doc.value("game", "");
        out.scene = doc.value("scene", "");
        out.frames = doc.value("frames", uint64_t{60});
        out.seed = doc.value("seed", uint64_t{1});
        out.realtime = doc.value("realtime", false);
        out.clock = doc.value("clock", "");
        out.locale = doc.value("locale", "");
        if (doc.contains("services"))
        {
            out.services = doc["services"];
        }
        if (!out.clock.empty())
        {
            int y, mo, d, h = 0, mi = 0, s = 0;
            if (std::sscanf(out.clock.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &s) < 3 || mo < 1 ||
                mo > 12 || d < 1 || d > 31)
            {
                if (error)
                {
                    *error = "\"clock\" must be a date and time like \"2026-11-30T18:00:00\" (or just "
                             "\"2026-11-30\"), got \"" +
                             out.clock + "\"";
                }
                return false;
            }
        }
        out.dump_state = doc.value("dump_state", "");
        out.from_state = doc.value("from_state", "");
        if (doc.contains("resolution"))
        {
            const auto& r = doc["resolution"];
            if (!r.is_array() || r.size() != 2 || r[0].get<int>() < 16 || r[1].get<int>() < 16)
            {
                return fail(
                    error, "\"resolution\" must be [width, height] in pixels (each >= 16), e.g. [720, 1560]");
            }
            out.width = r[0].get<int>(), out.height = r[1].get<int>();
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
            const auto& r = doc["safe_area"];
            if (!r.is_array() || r.size() != 4)
            {
                return fail(error, "\"safe_area\" must be [left, top, right, bottom] insets in virtual px, "
                                   "e.g. [0, 80, 0, 50]");
            }
            for (int i = 0; i < 4; ++i)
            {
                out.safe_area[i] = r[size_t(i)].get<float>();
            }
        }

        for (const auto& e : doc.value("input", nlohmann::json::array()))
        {
            ScenarioInput in;
            if (e.contains("time"))
            {
                in.time = e["time"].get<double>();
                if (in.time < 0)
                {
                    return fail(error, "input \"time\" must be >= 0 (seconds)");
                }
                in.frame = static_cast<uint64_t>(in.time * 60.0 + 1e-9); // the tick containing it (60 Hz)
            }
            else
            {
                in.frame = e.at("frame").get<uint64_t>();
            }
            in.deliver_frame = e.value("deliver_frame", int64_t{-1});
            if (in.deliver_frame >= 0 && static_cast<uint64_t>(in.deliver_frame) < in.frame)
            {
                return fail(error, "input \"deliver_frame\" " + std::to_string(in.deliver_frame) +
                                       " is before the event happens (frame " + std::to_string(in.frame) +
                                       ")");
            }
            in.move = e.value("move", false);
            if (e.contains("mouse") || e.contains("wheel") || e.contains("right"))
            {
                in.has_mouse = in.has_pointer = true; // not an action
                if (e.contains("mouse"))
                {
                    const auto& m = e["mouse"];
                    if (!m.is_array() || m.size() != 2)
                    {
                        return fail(error, "\"mouse\" must be [dx, dy] in window px");
                    }
                    in.mouse_dx = m[0].get<float>(), in.mouse_dy = m[1].get<float>();
                }
                in.wheel = e.value("wheel", 0.0f);
                if (e.contains("right"))
                {
                    in.right = e["right"].get<bool>() ? 1 : 0;
                }
                out.input.push_back(std::move(in));
                continue;
            }
            if (e.contains("pad_left") || e.contains("pad_right"))
            {
                const bool left = e.contains("pad_left");
                const auto& v = e[left ? "pad_left" : "pad_right"];
                if (!v.is_array() || v.size() != 2)
                {
                    return fail(error, "\"pad_left\" / \"pad_right\" take [x, y] (-1..1, +y up)");
                }
                in.pad_stick = left ? 0 : 1, in.pad_x = v[0].get<float>(), in.pad_y = v[1].get<float>();
                in.has_pointer = true; // not an action
                out.input.push_back(std::move(in));
                continue;
            }
            if (e.contains("text") && e["text"].is_string())
            {
                in.text = e["text"].get<std::string>();
                in.has_pointer = true; // not an action
                out.input.push_back(std::move(in));
                continue;
            }
            if (e.contains("key") && e["key"].is_string())
            {
                static const char* kKeys[] = {"Backspace", "Delete", "Left", "Right", "Home", "End", "Enter"};
                const std::string k = e["key"].get<std::string>();
                for (int i = 0; i < 7; ++i)
                {
                    if (k == kKeys[i])
                    {
                        in.ui_key = i;
                    }
                }
                if (in.ui_key < 0)
                {
                    return fail(error, "\"key\" \"" + k +
                                           "\": use Backspace, Delete, Left, Right, Home, End or Enter");
                }
                in.has_pointer = true; // not an action
                out.input.push_back(std::move(in));
                continue;
            }
            if (e.contains("mic_level"))
            {
                in.mic_level = e["mic_level"].get<float>();
                in.has_pointer = true; // not an action
                out.input.push_back(std::move(in));
                continue;
            }
            if (e.contains("speech"))
            {
                const auto& sp = e["speech"];
                if (sp.is_string())
                {
                    in.speech.push_back(sp.get<std::string>());
                }
                else if (sp.is_array())
                {
                    for (const auto& a : sp)
                    {
                        in.speech.push_back(a.get<std::string>());
                    }
                }
                if (in.speech.empty())
                {
                    return fail(error, "\"speech\" takes a transcript or a list of them, best first");
                }
                in.speech_final = e.value("final", true);
                in.has_pointer = true; // not an action
                out.input.push_back(std::move(in));
                continue;
            }
            if (e.contains("command"))
            {
                in.command = e["command"].get<std::string>();
                in.has_pointer = true; // not an action
                out.input.push_back(std::move(in));
                continue;
            }
            if (e.contains("pick_file"))
            {
                in.pick_file = e["pick_file"].get<std::string>();
                in.has_pointer = true; // not an action
                out.input.push_back(std::move(in));
                continue;
            }
            if (e.contains("click"))
            {
                std::string c = e["click"].get<std::string>();
                if (c.empty() || c[0] != '#')
                {
                    return fail(error, "\"click\" takes an element id like \"#play\" (got \"" + c + "\")");
                }
                in.click = c.substr(1);
                in.has_pointer = true;
                out.input.push_back(std::move(in));
                continue;
            }
            if (e.contains("pointer"))
            {
                const auto& p = e["pointer"];
                if (!p.is_array() || p.size() != 2)
                {
                    return fail(error, "\"pointer\" must be [x, y] in virtual pixels");
                }
                in.has_pointer = true;
                in.pointer_x = p[0].get<float>();
                in.pointer_y = p[1].get<float>();
                in.finger = e.value("finger", 0u);
            }
            else
            {
                in.action = e.at("action").get<std::string>();
            }
            in.down = e.value("down", true);
            out.input.push_back(std::move(in));
        }
        for (const auto& e : doc.value("screenshots", nlohmann::json::array()))
        {
            ScenarioScreenshot s;
            s.frame = e.at("frame").get<uint64_t>();
            s.path = e.at("path").get<std::string>();
            s.golden = e.value("golden", std::string{});
            s.max_mean_diff = e.value("max_mean_diff", s.max_mean_diff);
            s.max_changed_frac = e.value("max_changed_frac", s.max_changed_frac);
            out.screenshots.push_back(std::move(s));
        }
        for (const auto& e : doc.value("expect", nlohmann::json::array()))
        {
            ScenarioExpect x;
            x.path = e.at("path").get<std::string>();
            x.op = e.value("op", "==");
            x.value = e.value("value", nlohmann::json());
            x.frame = e.value("frame", int64_t{-1});
            if (x.frame > static_cast<int64_t>(out.frames))
            {
                return fail(error, "expect on \"" + x.path + "\" at frame " + std::to_string(x.frame) +
                                       " is beyond scenario length");
            }
            static const char* kOps[] = {"==", "!=", "<", "<=", ">", ">=", "exists", "contains", "excludes"};
            bool known = false;
            for (const char* op : kOps)
            {
                known |= x.op == op;
            }
            if (!known)
            {
                return fail(error, "unknown expect op \"" + x.op +
                                       "\" (use == != < <= > >= exists contains excludes)");
            }
            if (x.op != "exists" && x.value.is_null() && !e.contains("value"))
            {
                return fail(error, "expect on \"" + x.path + "\" is missing \"value\"");
            }
            out.expect.push_back(std::move(x));
        }
    }
    catch (const nlohmann::json::exception& ex)
    {
        return fail(error, std::string("scenario format error: ") + ex.what());
    }
    for (const auto& s : out.screenshots)
    {
        if (s.frame > out.frames)
        {
            return fail(error, "screenshot \"" + s.path + "\" at frame " + std::to_string(s.frame) +
                                   " is beyond scenario length (" + std::to_string(out.frames) + ")");
        }
    }
    return true;
}

bool load_scenario(const std::string& path, Scenario& out, std::string* error)
{
    std::ifstream in(path);
    if (!in)
    {
        return fail(error, "cannot open scenario: " + path);
    }
    nlohmann::json doc = nlohmann::json::parse(in, nullptr, false);
    if (doc.is_discarded())
    {
        return fail(error, "invalid JSON in scenario: " + path);
    }
    return parse_scenario(doc, out, error);
}

namespace {
// float32 values round-trip through JSON as doubles (0.8f -> 0.800000011920929), so numeric
// equality uses a tiny relative tolerance.
bool num_eq(double a, double b)
{
    return std::fabs(a - b) <= 1e-6 * std::max({1.0, std::fabs(a), std::fabs(b)});
}
} // namespace

std::vector<std::string> evaluate_expectations(const std::vector<ScenarioExpect>& expects,
                                               const nlohmann::json& state)
{
    std::vector<std::string> failures;
    for (const auto& x : expects)
    {
        nlohmann::json::json_pointer ptr;
        try
        {
            ptr = nlohmann::json::json_pointer(x.path);
        }
        catch (const nlohmann::json::exception&)
        {
            failures.push_back(x.path + ": invalid JSON pointer (must start with '/')");
            continue;
        }
        if (!state.contains(ptr))
        {
            failures.push_back(x.path + ": not present in state dump");
            continue;
        }
        if (x.op == "exists")
        {
            continue;
        }

        const nlohmann::json& actual = state.at(ptr);
        bool ok = false;
        if (x.op == "==")
        {
            ok = (actual.is_number() && x.value.is_number())
                     ? num_eq(actual.get<double>(), x.value.get<double>())
                     : actual == x.value;
        }
        else if (x.op == "!=")
        {
            ok = (actual.is_number() && x.value.is_number())
                     ? !num_eq(actual.get<double>(), x.value.get<double>())
                     : actual != x.value;
        }
        else if (x.op == "contains" || x.op == "excludes")
        {
            // a substring of a string, or an element of an array
            bool has = false;
            if (actual.is_string() && x.value.is_string())
            {
                has = actual.get<std::string>().find(x.value.get<std::string>()) != std::string::npos;
            }
            else if (actual.is_array())
            {
                has = std::find(actual.begin(), actual.end(), x.value) != actual.end();
            }
            else
            {
                failures.push_back(x.path + ": op " + x.op +
                                   " needs a string or an array, got actual=" + actual.dump());
                continue;
            }
            ok = x.op == "contains" ? has : !has;
        }
        else
        {
            if (!actual.is_number() || !x.value.is_number())
            {
                failures.push_back(x.path + ": op " + x.op + " needs numbers, got actual=" + actual.dump() +
                                   " expected=" + x.value.dump());
                continue;
            }
            double a = actual.get<double>(), b = x.value.get<double>();
            if (x.op == "<")
            {
                ok = a < b;
            }
            else if (x.op == "<=")
            {
                ok = a <= b;
            }
            else if (x.op == ">")
            {
                ok = a > b;
            }
            else if (x.op == ">=")
            {
                ok = a >= b;
            }
        }
        if (!ok)
        {
            failures.push_back(x.path + ": expected " + x.op + " " + x.value.dump() + ", actual " +
                               actual.dump());
        }
    }
    return failures;
}

ImageDiff compare_images(const std::string& a, const std::string& b, const std::string& diff_path)
{
    ImageDiff r;
    int aw = 0, ah = 0, bw = 0, bh = 0, n = 0;
    stbi_uc* pa = stbi_load(a.c_str(), &aw, &ah, &n, 4);
    stbi_uc* pb = stbi_load(b.c_str(), &bw, &bh, &n, 4);
    if (!pa || !pb)
    {
        r.error = std::string("cannot load ") + (!pa ? a : b);
    }
    else if (aw != bw || ah != bh)
    {
        r.error = a + " is " + std::to_string(aw) + "x" + std::to_string(ah) + " but " + b + " is " +
                  std::to_string(bw) + "x" + std::to_string(bh);
    }
    else
    {
        const size_t pixels = static_cast<size_t>(aw) * static_cast<size_t>(ah);
        uint64_t sum = 0;
        size_t changed = 0;
        std::vector<stbi_uc> vis;
        if (!diff_path.empty())
        {
            vis.assign(pa, pa + pixels * 4);
        }
        for (size_t i = 0; i < pixels; ++i)
        {
            int worst = 0;
            for (int c = 0; c < 3; ++c)
            {
                int d = std::abs(int(pa[i * 4 + c]) - int(pb[i * 4 + c]));
                sum += static_cast<uint64_t>(d);
                worst = std::max(worst, d);
            }
            if (worst > 24)
            {
                ++changed;
                if (!vis.empty())
                {
                    vis[i * 4] = 255, vis[i * 4 + 1] = 0, vis[i * 4 + 2] = 0, vis[i * 4 + 3] = 255;
                }
            }
            else if (!vis.empty())
            {
                // dim unchanged pixels so differences stand out
                for (int c = 0; c < 3; ++c)
                {
                    vis[i * 4 + c] = static_cast<stbi_uc>(vis[i * 4 + c] / 3);
                }
            }
        }
        r.ok = true;
        r.mean_diff = static_cast<float>(static_cast<double>(sum) / static_cast<double>(pixels * 3));
        r.changed_frac = static_cast<float>(static_cast<double>(changed) / static_cast<double>(pixels));
        if (!vis.empty())
        {
            stbi_write_png(diff_path.c_str(), aw, ah, 4, vis.data(), aw * 4);
        }
    }
    stbi_image_free(pa);
    stbi_image_free(pb);
    return r;
}

} // namespace gamic
