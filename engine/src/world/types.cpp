// Reflection data copied from the game, layout hashes and migration between layouts (see types.h).
#include "world/types.h"

#include <gamic/game.h>

#include <algorithm>
#include <cstring>

namespace gamic {

const FieldInfo* TypeInfo::field(const std::string& field_name) const
{
    for (const FieldInfo& candidate : fields)
    {
        if (candidate.name == field_name)
        {
            return &candidate;
        }
    }
    return nullptr;
}

std::string TypeInfo::field_names() const
{
    std::string names;
    for (const FieldInfo& entry : fields)
    {
        names += (names.empty() ? "" : ", ") + entry.name;
    }
    return names;
}

const char* field_type_name(GamicFieldType type)
{
    switch (type)
    {
    case GAMIC_FIELD_F32:
        return "f32";
    case GAMIC_FIELD_I32:
        return "i32";
    case GAMIC_FIELD_U32:
        return "u32";
    case GAMIC_FIELD_U64:
        return "u64";
    case GAMIC_FIELD_BOOL:
        return "bool";
    case GAMIC_FIELD_VEC2:
        return "vec2";
    case GAMIC_FIELD_VEC3:
        return "vec3";
    case GAMIC_FIELD_QUAT:
        return "quat";
    case GAMIC_FIELD_COLOR:
        return "color";
    case GAMIC_FIELD_ENTITY:
        return "entity";
    case GAMIC_FIELD_MESH:
        return "mesh";
    case GAMIC_FIELD_TEXTURE:
        return "texture";
    case GAMIC_FIELD_SOUND:
        return "sound";
    case GAMIC_FIELD_STRING:
        return "string";
    case GAMIC_FIELD_BYTES:
        return "bytes";
    case GAMIC_FIELD_MATERIAL:
        return "material";
    }
    return "?";
}

namespace {

// "a|b|c" -> {"a", "b", "c"}
std::vector<std::string> split_enum_names(const std::string& joined)
{
    std::vector<std::string> names;
    size_t start = 0;
    while (start <= joined.size())
    {
        size_t bar = joined.find('|', start);
        if (bar == std::string::npos)
        {
            bar = joined.size();
        }
        names.push_back(joined.substr(start, bar - start));
        start = bar + 1;
    }
    return names;
}

// FNV-1a, fed piece by piece.
struct LayoutHash
{
    uint64_t value = 1469598103934665603ull;
    void mix(const void* data, size_t size)
    {
        const auto* bytes = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < size; ++i)
        {
            value = (value ^ bytes[i]) * 1099511628211ull;
        }
    }
};

} // namespace

TypeInfo type_from_desc(const GamicTypeDesc& desc, bool builtin)
{
    TypeInfo info;
    info.name = desc.name ? desc.name : "";
    info.id = fnv1a(info.name.c_str());
    info.size = desc.size;
    info.align = desc.align ? desc.align : 1;
    info.builtin = builtin;
    info.defaults.assign(info.size, 0);
    if (desc.defaults && info.size)
    {
        std::memcpy(info.defaults.data(), desc.defaults, info.size);
    }

    // the layout hash covers names, types, offsets and sizes: anything that changes how bytes are read
    LayoutHash hash;
    hash.mix(info.name.data(), info.name.size());
    hash.mix(&info.size, sizeof(info.size));
    for (uint32_t i = 0; i < desc.field_count; ++i)
    {
        const GamicFieldDesc& field_desc = desc.fields[i];
        FieldInfo field;
        field.name = field_desc.name ? field_desc.name : "";
        field.type = field_desc.type;
        field.offset = field_desc.offset;
        field.size = field_desc.size;
        field.count = field_desc.count ? field_desc.count : 1;
        if (field_desc.enum_names)
        {
            field.enum_names = split_enum_names(field_desc.enum_names);
        }
        hash.mix(field.name.data(), field.name.size());
        hash.mix(&field.type, sizeof(field.type));
        hash.mix(&field.offset, sizeof(field.offset));
        hash.mix(&field.size, sizeof(field.size));
        info.fields.push_back(std::move(field));
    }
    info.layout_hash = hash.value;
    return info;
}

void migrate_instance(const TypeInfo& from, const uint8_t* src, const TypeInfo& into, uint8_t* dst)
{
    for (const FieldInfo& new_field : into.fields)
    {
        const FieldInfo* old_field = from.field(new_field.name);
        if (!old_field || old_field->type != new_field.type)
        {
            continue;
        }
        if (new_field.type == GAMIC_FIELD_STRING && new_field.count <= 1 && old_field->count <= 1)
        {
            // one string: keep its prefix
            const uint32_t kept = std::min(old_field->size, new_field.size);
            std::memcpy(dst + new_field.offset, src + old_field->offset, kept);
            if (new_field.size)
            {
                dst[new_field.offset + new_field.size - 1] = 0;
            }
            continue;
        }
        if (old_field->element_size() != new_field.element_size())
        {
            continue;
        }
        const uint32_t kept = std::min(old_field->count, new_field.count) * new_field.element_size();
        std::memcpy(dst + new_field.offset, src + old_field->offset, kept);
    }
}

std::vector<std::string> describe_layout_change(const TypeInfo& from, const TypeInfo& into)
{
    std::vector<std::string> notes;
    for (const FieldInfo& new_field : into.fields)
    {
        const FieldInfo* old_field = from.field(new_field.name);
        if (!old_field)
        {
            notes.push_back("+" + new_field.name + " (new, default value)");
        }
        else if (old_field->type != new_field.type ||
                 ((new_field.type != GAMIC_FIELD_STRING || new_field.count > 1) &&
                  old_field->element_size() != new_field.element_size()))
        {
            notes.push_back("~" + new_field.name + " (" + field_type_name(old_field->type) + " -> " +
                            field_type_name(new_field.type) + ", reset to default)");
        }
        else if (old_field->count != new_field.count)
        {
            notes.push_back("~" + new_field.name + " (array " + std::to_string(old_field->count) + " -> " +
                            std::to_string(new_field.count) + ")");
        }
    }
    for (const FieldInfo& old_field : from.fields)
    {
        if (!into.field(old_field.name))
        {
            notes.push_back("-" + old_field.name + " (removed)");
        }
    }
    if (notes.empty())
    {
        notes.push_back("fields reordered/resized");
    }
    return notes;
}

} // namespace gamic
