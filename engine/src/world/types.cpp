#include "world/types.h"

#include <engine/game.h>

#include <algorithm>
#include <cstring>

namespace vibe {

const FieldInfo* TypeInfo::field(const std::string& field_name) const {
    for (const auto& f : fields)
        if (f.name == field_name) return &f;
    return nullptr;
}

std::string TypeInfo::field_names() const {
    std::string s;
    for (const auto& f : fields) s += (s.empty() ? "" : ", ") + f.name;
    return s;
}

const char* field_type_name(VibeFieldType type) {
    switch (type) {
    case VIBE_FIELD_F32: return "f32";
    case VIBE_FIELD_I32: return "i32";
    case VIBE_FIELD_U32: return "u32";
    case VIBE_FIELD_U64: return "u64";
    case VIBE_FIELD_BOOL: return "bool";
    case VIBE_FIELD_VEC2: return "vec2";
    case VIBE_FIELD_VEC3: return "vec3";
    case VIBE_FIELD_QUAT: return "quat";
    case VIBE_FIELD_COLOR: return "color";
    case VIBE_FIELD_ENTITY: return "entity";
    case VIBE_FIELD_MESH: return "mesh";
    case VIBE_FIELD_TEXTURE: return "texture";
    case VIBE_FIELD_SOUND: return "sound";
    case VIBE_FIELD_STRING: return "string";
    case VIBE_FIELD_BYTES: return "bytes";
    }
    return "?";
}

TypeInfo type_from_desc(const VibeTypeDesc& desc, bool builtin) {
    TypeInfo t;
    t.name = desc.name ? desc.name : "";
    t.id = fnv1a(t.name.c_str());
    t.size = desc.size;
    t.align = desc.align ? desc.align : 1;
    t.builtin = builtin;
    t.defaults.assign(t.size, 0);
    if (desc.defaults && t.size) std::memcpy(t.defaults.data(), desc.defaults, t.size);

    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void* p, size_t n) {
        auto* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    };
    mix(t.name.data(), t.name.size());
    mix(&t.size, sizeof(t.size));
    for (uint32_t i = 0; i < desc.field_count; ++i) {
        const VibeFieldDesc& fd = desc.fields[i];
        FieldInfo f;
        f.name = fd.name ? fd.name : "";
        f.type = fd.type;
        f.offset = fd.offset;
        f.size = fd.size;
        f.count = fd.count ? fd.count : 1;
        if (fd.enum_names) {
            std::string s = fd.enum_names;
            size_t start = 0;
            while (start <= s.size()) {
                size_t bar = s.find('|', start);
                if (bar == std::string::npos) bar = s.size();
                f.enum_names.push_back(s.substr(start, bar - start));
                start = bar + 1;
            }
        }
        mix(f.name.data(), f.name.size());
        mix(&f.type, sizeof(f.type));
        mix(&f.offset, sizeof(f.offset));
        mix(&f.size, sizeof(f.size));
        t.fields.push_back(std::move(f));
    }
    t.layout_hash = h;
    return t;
}

void migrate_instance(const TypeInfo& from, const uint8_t* src, const TypeInfo& to, uint8_t* dst) {
    for (const FieldInfo& nf : to.fields) {
        const FieldInfo* of = from.field(nf.name);
        if (!of || of->type != nf.type) continue;
        if (nf.type == VIBE_FIELD_STRING) {
            uint32_t n = std::min(of->size, nf.size);
            std::memcpy(dst + nf.offset, src + of->offset, n);
            if (nf.size) dst[nf.offset + nf.size - 1] = 0;
            continue;
        }
        if (of->element_size() != nf.element_size()) continue;
        uint32_t n = std::min(of->count, nf.count) * nf.element_size();
        std::memcpy(dst + nf.offset, src + of->offset, n);
    }
}

std::vector<std::string> describe_layout_change(const TypeInfo& from, const TypeInfo& to) {
    std::vector<std::string> notes;
    for (const FieldInfo& nf : to.fields) {
        const FieldInfo* of = from.field(nf.name);
        if (!of) notes.push_back("+" + nf.name + " (new, default value)");
        else if (of->type != nf.type || (nf.type != VIBE_FIELD_STRING && of->element_size() != nf.element_size()))
            notes.push_back("~" + nf.name + " (" + field_type_name(of->type) + " -> " + field_type_name(nf.type) +
                            ", reset to default)");
        else if (of->count != nf.count)
            notes.push_back("~" + nf.name + " (array " + std::to_string(of->count) + " -> " + std::to_string(nf.count) + ")");
    }
    for (const FieldInfo& of : from.fields)
        if (!to.field(of.name)) notes.push_back("-" + of.name + " (removed)");
    if (notes.empty()) notes.push_back("fields reordered/resized");
    return notes;
}

} // namespace vibe
