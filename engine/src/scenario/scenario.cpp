#include "scenario/scenario.h"

#include <fstream>

namespace vibe {
namespace {

bool fail(std::string* error, const std::string& msg) {
    if (error) *error = msg;
    return false;
}

} // namespace

bool parse_scenario(const nlohmann::json& doc, Scenario& out, std::string* error) {
    out = Scenario{};
    if (!doc.is_object()) return fail(error, "scenario must be a JSON object");
    try {
        out.description = doc.value("description", "");
        out.frames = doc.value("frames", uint64_t{60});
        out.seed = doc.value("seed", uint64_t{1});
        out.dump_state = doc.value("dump_state", "");

        for (const auto& e : doc.value("input", nlohmann::json::array())) {
            ScenarioInput in;
            in.frame = e.at("frame").get<uint64_t>();
            in.action = e.at("action").get<std::string>();
            in.down = e.value("down", true);
            out.input.push_back(std::move(in));
        }
        for (const auto& e : doc.value("screenshots", nlohmann::json::array())) {
            ScenarioScreenshot s;
            s.frame = e.at("frame").get<uint64_t>();
            s.path = e.at("path").get<std::string>();
            out.screenshots.push_back(std::move(s));
        }
        for (const auto& e : doc.value("expect", nlohmann::json::array())) {
            ScenarioExpect x;
            x.path = e.at("path").get<std::string>();
            x.op = e.value("op", "==");
            x.value = e.value("value", nlohmann::json());
            static const char* kOps[] = {"==", "!=", "<", "<=", ">", ">=", "exists"};
            bool known = false;
            for (const char* op : kOps) known |= x.op == op;
            if (!known) return fail(error, "unknown expect op \"" + x.op + "\" (use == != < <= > >= exists)");
            if (x.op != "exists" && x.value.is_null() && !e.contains("value"))
                return fail(error, "expect on \"" + x.path + "\" is missing \"value\"");
            out.expect.push_back(std::move(x));
        }
    } catch (const nlohmann::json::exception& ex) {
        return fail(error, std::string("scenario format error: ") + ex.what());
    }
    for (const auto& s : out.screenshots)
        if (s.frame > out.frames)
            return fail(error, "screenshot \"" + s.path + "\" at frame " + std::to_string(s.frame) +
                                   " is beyond scenario length (" + std::to_string(out.frames) + ")");
    return true;
}

bool load_scenario(const std::string& path, Scenario& out, std::string* error) {
    std::ifstream in(path);
    if (!in) return fail(error, "cannot open scenario: " + path);
    nlohmann::json doc = nlohmann::json::parse(in, nullptr, false);
    if (doc.is_discarded()) return fail(error, "invalid JSON in scenario: " + path);
    return parse_scenario(doc, out, error);
}

std::vector<std::string> evaluate_expectations(const std::vector<ScenarioExpect>& expects,
                                               const nlohmann::json& state) {
    std::vector<std::string> failures;
    for (const auto& x : expects) {
        nlohmann::json::json_pointer ptr;
        try {
            ptr = nlohmann::json::json_pointer(x.path);
        } catch (const nlohmann::json::exception&) {
            failures.push_back(x.path + ": invalid JSON pointer (must start with '/')");
            continue;
        }
        if (!state.contains(ptr)) {
            failures.push_back(x.path + ": not present in state dump");
            continue;
        }
        if (x.op == "exists") continue;

        const nlohmann::json& actual = state.at(ptr);
        bool ok = false;
        if (x.op == "==") {
            ok = (actual.is_number() && x.value.is_number()) ? actual.get<double>() == x.value.get<double>()
                                                             : actual == x.value;
        } else if (x.op == "!=") {
            ok = (actual.is_number() && x.value.is_number()) ? actual.get<double>() != x.value.get<double>()
                                                             : actual != x.value;
        } else {
            if (!actual.is_number() || !x.value.is_number()) {
                failures.push_back(x.path + ": op " + x.op + " needs numbers, got actual=" + actual.dump() +
                                   " expected=" + x.value.dump());
                continue;
            }
            double a = actual.get<double>(), b = x.value.get<double>();
            if (x.op == "<") ok = a < b;
            else if (x.op == "<=") ok = a <= b;
            else if (x.op == ">") ok = a > b;
            else if (x.op == ">=") ok = a >= b;
        }
        if (!ok) failures.push_back(x.path + ": expected " + x.op + " " + x.value.dump() + ", actual " + actual.dump());
    }
    return failures;
}

} // namespace vibe
