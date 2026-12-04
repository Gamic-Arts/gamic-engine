#include "core/i18n.h"
#include "core/log.h"

#include <SDL3/SDL_locale.h>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <vector>

namespace gamic {

bool I18n::set_language(const std::string& assets_dir, const std::string& lang, std::string* error)
{
    table_.clear();
    lang_ = lang.empty() ? "en" : lang;
    if (lang_ == "en")
    {
        return true;
    }
    const std::filesystem::path path = std::filesystem::path(assets_dir) / "i18n" / (lang_ + ".json");
    std::ifstream in(path);
    if (!in)
    {
        if (error)
        {
            *error = "no string table for \"" + lang_ + "\" (looked for " + path.string() + ")";
        }
        lang_ = "en";
        return false;
    }
    try
    {
        const nlohmann::json j = nlohmann::json::parse(in);
        for (const auto& [k, v] : j.items())
        {
            if (v.is_string())
            {
                table_[k] = v.get<std::string>();
            }
        }
    }
    catch (const std::exception& e)
    {
        if (error)
        {
            *error = path.string() + ": " + e.what();
        }
        table_.clear();
        lang_ = "en";
        return false;
    }
    GAMIC_INFO("i18n", "language %s: %zu strings", lang_.c_str(), table_.size());
    return true;
}

const char* I18n::tr(const char* text) const
{
    if (!text || table_.empty())
    {
        return text;
    }
    auto it = table_.find(text);
    return it == table_.end() ? text : it->second.c_str();
}

namespace {
// "MASTERY 3", "+15% POWER" -> the key "MASTERY %d", "+%d%% POWER" and the numbers {3}, {15}
std::string number_template(const std::string& text, std::vector<std::string>& numbers)
{
    std::string key;
    for (size_t i = 0; i < text.size();)
    {
        const char c = text[i];
        if (c >= '0' && c <= '9')
        {
            size_t j = i;
            while (j < text.size() && text[j] >= '0' && text[j] <= '9')
            {
                j++;
            }
            numbers.push_back(text.substr(i, j - i));
            key += "%d";
            i = j;
        }
        else
        {
            key += c == '%' ? "%%" : std::string(1, c);
            i++;
        }
    }
    return key;
}

// Fills a translated template's %d / %N$d with the numbers, %% -> %
std::string fill(const std::string& tmpl, const std::vector<std::string>& numbers)
{
    std::string out;
    size_t next = 0;
    for (size_t i = 0; i < tmpl.size(); i++)
    {
        if (tmpl[i] != '%' || i + 1 >= tmpl.size())
        {
            out += tmpl[i];
            continue;
        }
        if (tmpl[i + 1] == '%')
        {
            out += '%', i++;
            continue;
        }
        size_t j = i + 1, pos = 0;
        while (j < tmpl.size() && tmpl[j] >= '0' && tmpl[j] <= '9')
        {
            pos = pos * 10 + size_t(tmpl[j++] - '0');
        }
        if (j < tmpl.size() && tmpl[j] == '$')
        {
            j++;
        }
        else
        {
            j = i + 1, pos = 0;
        }
        if (j < tmpl.size() && tmpl[j] == 'd')
        {
            const size_t k = pos ? pos - 1 : next++;
            out += k < numbers.size() ? numbers[k] : "";
            i = j;
        }
        else
        {
            out += '%';
        }
    }
    return out;
}
} // namespace

bool I18n::translate(const std::string& in, std::string& out) const
{
    if (table_.empty())
    {
        return false;
    }
    const size_t a = in.find_first_not_of(" \t\r\n");
    if (a == std::string::npos)
    {
        return false;
    }
    const size_t b = in.find_last_not_of(" \t\r\n");
    const std::string text = in.substr(a, b - a + 1);
    if (auto it = table_.find(text); it != table_.end())
    {
        out = in.substr(0, a) + it->second + in.substr(b + 1);
        return true;
    }
    // Text with numbers in it (UI bindings: "LV {{ level }}") matches a key with %d in their place
    std::vector<std::string> numbers;
    const std::string key = number_template(text, numbers);
    if (numbers.empty())
    {
        return false;
    }
    auto it = table_.find(key);
    if (it == table_.end())
    {
        return false;
    }
    out = in.substr(0, a) + fill(it->second, numbers) + in.substr(b + 1);
    return true;
}

std::string preferred_language()
{
    int n = 0;
    SDL_Locale** locales = SDL_GetPreferredLocales(&n);
    std::string tag = "en";
    if (locales && n > 0 && locales[0] && locales[0]->language)
    {
        tag = locales[0]->language;
        if (locales[0]->country && *locales[0]->country)
        {
            tag += std::string("-") + locales[0]->country;
        }
    }
    SDL_free(locales);
    return tag;
}

} // namespace gamic
