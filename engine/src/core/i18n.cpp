#include "core/i18n.h"
#include "core/log.h"

#include <SDL3/SDL_locale.h>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace gamic {

bool I18n::set_language(const std::string& assets_dir, const std::string& lang, std::string* error) {
    table_.clear();
    lang_ = lang.empty() ? "en" : lang;
    if (lang_ == "en") return true;
    const std::filesystem::path path = std::filesystem::path(assets_dir) / "i18n" / (lang_ + ".json");
    std::ifstream in(path);
    if (!in) {
        if (error) *error = "no string table for \"" + lang_ + "\" (looked for " + path.string() + ")";
        lang_ = "en";
        return false;
    }
    try {
        const nlohmann::json j = nlohmann::json::parse(in);
        for (const auto& [k, v] : j.items())
            if (v.is_string()) table_[k] = v.get<std::string>();
    } catch (const std::exception& e) {
        if (error) *error = path.string() + ": " + e.what();
        table_.clear();
        lang_ = "en";
        return false;
    }
    GAMIC_INFO("i18n", "language %s: %zu strings", lang_.c_str(), table_.size());
    return true;
}

const char* I18n::tr(const char* text) const {
    if (!text || table_.empty()) return text;
    auto it = table_.find(text);
    return it == table_.end() ? text : it->second.c_str();
}

bool I18n::translate(const std::string& in, std::string& out) const {
    if (table_.empty()) return false;
    const size_t a = in.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return false;
    const size_t b = in.find_last_not_of(" \t\r\n");
    auto it = table_.find(in.substr(a, b - a + 1));
    if (it == table_.end()) return false;
    out = in.substr(0, a) + it->second + in.substr(b + 1);
    return true;
}

std::string preferred_language() {
    int n = 0;
    SDL_Locale** locales = SDL_GetPreferredLocales(&n);
    std::string tag = "en";
    if (locales && n > 0 && locales[0] && locales[0]->language) {
        tag = locales[0]->language;
        if (locales[0]->country && *locales[0]->country) tag += std::string("-") + locales[0]->country;
    }
    SDL_free(locales);
    return tag;
}

} // namespace gamic
