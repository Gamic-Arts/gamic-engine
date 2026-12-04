// Translations: string tables, number templates ("LV %d") and the device language.
#include "core/i18n.h"
#include "core/log.h"

#include <SDL3/SDL_locale.h>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <vector>

namespace gamic {

bool I18n::set_language(const std::string& assets_dir, const std::string& language, std::string* error)
{
    table_.clear();
    language_ = language.empty() ? "en" : language;
    if (language_ == "en")
    {
        return true;
    }
    const std::filesystem::path path = std::filesystem::path(assets_dir) / "i18n" / (language_ + ".json");
    std::ifstream file(path);
    if (!file)
    {
        if (error)
        {
            *error = "no string table for \"" + language_ + "\" (looked for " + path.string() + ")";
        }
        language_ = "en";
        return false;
    }
    try
    {
        const nlohmann::json json = nlohmann::json::parse(file);
        for (const auto& [english, translation] : json.items())
        {
            if (translation.is_string())
            {
                table_[english] = translation.get<std::string>();
            }
        }
    }
    catch (const std::exception& exception)
    {
        if (error)
        {
            *error = path.string() + ": " + exception.what();
        }
        table_.clear();
        language_ = "en";
        return false;
    }
    GAMIC_INFO("i18n", "language %s: %zu strings", language_.c_str(), table_.size());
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
bool is_digit(char letter)
{
    return letter >= '0' && letter <= '9';
}

// Replaces each run of digits with %d and collects the numbers: "MASTERY 3" gives the key "MASTERY %d" and
// {"3"}; "+15% POWER" gives "+%d%% POWER" and {"15"}.
std::string number_template(const std::string& text, std::vector<std::string>& numbers)
{
    std::string key;
    for (size_t i = 0; i < text.size();)
    {
        const char letter = text[i];
        if (is_digit(letter))
        {
            size_t j = i;
            while (j < text.size() && is_digit(text[j]))
            {
                j++;
            }
            numbers.push_back(text.substr(i, j - i));
            key += "%d";
            i = j;
        }
        else
        {
            key += letter == '%' ? "%%" : std::string(1, letter);
            i++;
        }
    }
    return key;
}

// Fills a translated template with the numbers: %d takes the next one, %N$d the Nth (translations can reorder
// them), and %% is a literal %.
std::string fill(const std::string& pattern, const std::vector<std::string>& numbers)
{
    std::string out;
    size_t next = 0;
    for (size_t i = 0; i < pattern.size(); i++)
    {
        if (pattern[i] != '%' || i + 1 >= pattern.size())
        {
            out += pattern[i];
            continue;
        }
        if (pattern[i + 1] == '%')
        {
            out += '%';
            i++;
            continue;
        }
        // %N$d: an explicit position
        size_t j = i + 1;
        size_t position = 0;
        while (j < pattern.size() && is_digit(pattern[j]))
        {
            position = position * 10 + size_t(pattern[j++] - '0');
        }
        if (j < pattern.size() && pattern[j] == '$')
        {
            j++;
        }
        else
        {
            j = i + 1;
            position = 0;
        }
        if (j < pattern.size() && pattern[j] == 'd')
        {
            const size_t index = position ? position - 1 : next++;
            out += index < numbers.size() ? numbers[index] : "";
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

bool I18n::translate(const std::string& text, std::string& out) const
{
    if (table_.empty())
    {
        return false;
    }
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
    {
        return false;
    }
    const size_t last = text.find_last_not_of(" \t\r\n");
    const std::string leading = text.substr(0, first);
    const std::string trailing = text.substr(last + 1);
    const std::string trimmed = text.substr(first, last - first + 1);
    if (auto it = table_.find(trimmed); it != table_.end())
    {
        out = leading + it->second + trailing;
        return true;
    }
    // Text with numbers in it (UI bindings: "LV {{ level }}") matches a key with %d in their place
    std::vector<std::string> numbers;
    const std::string key = number_template(trimmed, numbers);
    if (numbers.empty())
    {
        return false;
    }
    auto it = table_.find(key);
    if (it == table_.end())
    {
        return false;
    }
    out = leading + fill(it->second, numbers) + trailing;
    return true;
}

std::string preferred_language()
{
    int count = 0;
    SDL_Locale** locales = SDL_GetPreferredLocales(&count);
    std::string tag = "en";
    if (locales && count > 0 && locales[0] && locales[0]->language)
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
