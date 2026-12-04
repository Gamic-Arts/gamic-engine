// Translations (Game::tr, set_language): a string table per language in assets/i18n/<lang>.json, an object
// from the English text to its translation ({"NEW RUN": "NUEVA PARTIDA", "Act %d": "Acto %d"}). Text without
// an entry stays as it is. UI documents translate their static text through the same table.
#pragma once
#include <string>
#include <unordered_map>

namespace gamic {

class I18n
{
public:
    // Loads assets_dir/i18n/<language>.json. "" or "en" clears the table (English is the source text).
    // Returns false, with the table cleared and the reason in *error, when the file is missing or invalid.
    bool set_language(const std::string& assets_dir, const std::string& language, std::string* error);

    // The current language tag ("en" when no table is loaded).
    const std::string& language() const { return language_; }

    // The translation of text, or text itself when there is none. The pointer stays valid until the language
    // changes.
    const char* tr(const char* text) const;

    // Translates a UI text node, keeping its leading and trailing whitespace. Returns false when there is no
    // entry. Text with numbers also matches a key with %d (or %N$d) in their place:
    // "LV 3" matches "LV %d", whose translation "ST %d" gives "ST 3".
    bool translate(const std::string& text, std::string& out) const;

    // The number of entries in the loaded table.
    size_t size() const { return table_.size(); }

private:
    std::string language_;
    std::unordered_map<std::string, std::string> table_;
};

// The device's preferred language as a BCP 47 tag ("de", "es-MX", "pt-BR", "ja"); "en" when unknown.
std::string preferred_language();

} // namespace gamic
