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
    // Loads i18n/<lang>.json under assets_dir; "" or "en" clears (the source text). False (and cleared) if
    // missing.
    bool set_language(const std::string& assets_dir, const std::string& lang, std::string* error);
    const std::string& language() const { return lang_; }
    // The translation of text, or text itself; the pointer stays valid until the language changes
    const char* tr(const char* text) const;
    // Translates text whose leading/trailing whitespace is kept (UI text nodes); false if there's no entry.
    // Text with numbers also matches a key with %d (or %N$d) in their place: "LV 3" -> "LV %d" -> "ST 3".
    bool translate(const std::string& in, std::string& out) const;
    size_t size() const { return table_.size(); }

  private:
    std::string lang_;
    std::unordered_map<std::string, std::string> table_;
};

// The device's preferred language as a BCP 47 tag ("de", "es-MX", "pt-BR", "ja"); "en" when unknown
std::string preferred_language();

} // namespace gamic
