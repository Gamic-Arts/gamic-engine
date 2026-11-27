// Engine-owned copies of reflection data (the game's GamicTypeDesc pointers die on dylib unload),
// plus layout hashing and field-by-field migration between two versions of a type.
#pragma once

#include <gamic/game_api.h>

#include <cstdint>
#include <string>
#include <vector>

namespace gamic {

struct FieldInfo {
    std::string name;
    GamicFieldType type;
    uint32_t offset = 0;
    uint32_t size = 0;  // total bytes
    uint32_t count = 1; // array length
    std::vector<std::string> enum_names;
    uint32_t element_size() const { return count ? size / count : size; }
};

struct TypeInfo {
    std::string name;
    GamicComponentId id = 0;
    uint32_t size = 0;
    uint32_t align = 1;
    std::vector<FieldInfo> fields;
    std::vector<uint8_t> defaults;
    uint64_t layout_hash = 0;
    bool builtin = false;

    const FieldInfo* field(const std::string& field_name) const;
    std::string field_names() const; // "a, b, c" for error messages
};

TypeInfo type_from_desc(const GamicTypeDesc& desc, bool builtin);
const char* field_type_name(GamicFieldType type);

// Copy fields that exist in both versions with the same name, type and element size.
// `dst` must already hold `to.defaults`. Appends human-readable notes about dropped/new fields.
void migrate_instance(const TypeInfo& from, const uint8_t* src, const TypeInfo& to, uint8_t* dst);
std::vector<std::string> describe_layout_change(const TypeInfo& from, const TypeInfo& to);

} // namespace gamic
