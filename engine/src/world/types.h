// Engine-owned copies of reflection data (the game's GamicTypeDesc pointers die on dylib unload),
// plus layout hashing and field-by-field migration between two versions of a type.
#pragma once

#include <gamic/game_api.h>

#include <cstdint>
#include <string>
#include <vector>

namespace gamic {

// One reflected field of a component or state type.
struct FieldInfo
{
    std::string name;
    GamicFieldType type;
    uint32_t offset = 0;
    uint32_t size = 0;  // total bytes
    uint32_t count = 1; // array length
    std::vector<std::string> enum_names;
    uint32_t element_size() const { return count ? size / count : size; }
};

// A reflected type: its fields, default bytes and a hash of its layout (for hot-reload migration).
struct TypeInfo
{
    std::string name;
    GamicComponentId id = 0;
    uint32_t size = 0;
    uint32_t align = 1;
    std::vector<FieldInfo> fields;
    std::vector<uint8_t> defaults;
    uint64_t layout_hash = 0;
    bool builtin = false;

    // The field with this name, or null.
    const FieldInfo* field(const std::string& field_name) const;
    std::string field_names() const; // "a, b, c" for error messages
};

// Copies a game's type description into engine-owned memory and computes its layout hash. builtin: an
// engine component (games may not register a type of the same name).
TypeInfo type_from_desc(const GamicTypeDesc& desc, bool builtin);

// The name of a field type as dumps and error messages show it ("f32", "vec3", ...).
const char* field_type_name(GamicFieldType type);

// Copies one instance from the old layout into the new one: fields with the same name, type and element size
// are kept (arrays keep the common prefix; a string keeps what fits). dst must already hold into.defaults.
void migrate_instance(const TypeInfo& from, const uint8_t* src, const TypeInfo& into, uint8_t* dst);

// One note per change between two layouts ("+speed (new, default value)", "-old (removed)", ...).
std::vector<std::string> describe_layout_change(const TypeInfo& from, const TypeInfo& into);

} // namespace gamic
