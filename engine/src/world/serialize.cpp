#include "world/serialize.h"

#include <gamic/math.h>

#include <cstring>
#include <filesystem>
#include <fstream>

namespace gamic {

// Keeps the valid UTF-8 sequences of s; a sequence cut off at the end is dropped, any other bad byte becomes
// '?'.
std::string utf8_clean(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();)
    {
        const auto c = static_cast<unsigned char>(s[i]);
        const size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        bool ok = n > 0 && i + n <= s.size();
        for (size_t k = 1; ok && k < n; ++k)
        {
            ok = (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80;
        }
        if (ok)
        {
            out.append(s, i, n), i += n;
        }
        else if (n > 0 && i + n > s.size())
        {
            break; // cut off at the end
        }
        else
        {
            out += '?', ++i;
        }
    }
    return out;
}

using nlohmann::json;

namespace {

bool fail(std::string* error, const std::string& msg)
{
    if (error)
    {
        *error = msg;
    }
    return false;
}

bool read_floats(const json& v, float* out, int n, std::string* error, const char* what)
{
    if (!v.is_array() || static_cast<int>(v.size()) != n)
    {
        return fail(error, std::string("expected ") + what + " as an array of " + std::to_string(n) +
                               " numbers, got " + v.dump());
    }
    for (int i = 0; i < n; ++i)
    {
        if (!v[i].is_number())
        {
            return fail(error, std::string("expected numbers in ") + what + ", got " + v.dump());
        }
        out[i] = v[i].get<float>();
    }
    return true;
}

json floats(const float* f, int n)
{
    json a = json::array();
    for (int i = 0; i < n; ++i)
    {
        a.push_back(f[i]);
    }
    return a;
}

int hexval(char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F')
    {
        return c - 'A' + 10;
    }
    return -1;
}

} // namespace

// ---- Fields -----------------------------------------------------------------------------------
json Serializer::field_to_json(const FieldInfo& f, const uint8_t* base) const
{
    auto element = [&](const uint8_t* p) -> json
    {
        switch (f.type)
        {
        case GAMIC_FIELD_F32:
        {
            float v;
            std::memcpy(&v, p, 4);
            return v;
        }
        case GAMIC_FIELD_I32:
        {
            int32_t v;
            std::memcpy(&v, p, 4);
            if (!f.enum_names.empty() && v >= 0 && size_t(v) < f.enum_names.size())
            {
                return f.enum_names[size_t(v)];
            }
            return v;
        }
        case GAMIC_FIELD_U32:
        {
            uint32_t v;
            std::memcpy(&v, p, 4);
            if (!f.enum_names.empty() && v < f.enum_names.size())
            {
                return f.enum_names[v];
            }
            return v;
        }
        case GAMIC_FIELD_U64:
        {
            uint64_t v;
            std::memcpy(&v, p, 8);
            return v;
        }
        case GAMIC_FIELD_BOOL:
            return *p != 0;
        case GAMIC_FIELD_VEC2:
        {
            float v[2];
            std::memcpy(v, p, 8);
            return floats(v, 2);
        }
        case GAMIC_FIELD_VEC3:
        {
            float v[3];
            std::memcpy(v, p, 12);
            return floats(v, 3);
        }
        case GAMIC_FIELD_QUAT:
        case GAMIC_FIELD_COLOR:
        {
            float v[4];
            std::memcpy(v, p, 16);
            return floats(v, 4);
        }
        case GAMIC_FIELD_ENTITY:
        {
            GamicEntity e;
            std::memcpy(&e, p, 8);
            if (e == 0)
            {
                return nullptr;
            }
            if (!world_.alive(e))
            {
                return e; // dangling: keep raw id visible
            }
            return entity_key(e);
        }
        case GAMIC_FIELD_MESH:
        case GAMIC_FIELD_TEXTURE:
        case GAMIC_FIELD_MATERIAL:
        case GAMIC_FIELD_SOUND:
        {
            uint32_t id;
            std::memcpy(&id, p, 4);
            if (id == 0)
            {
                return nullptr;
            }
            return assets_.path_of(f.type, id);
        }
        case GAMIC_FIELD_STRING:
        {
            // valid UTF-8 always: a char[N] cut mid-character (snprintf) or holding junk would make JSON
            // throw
            const char* s = reinterpret_cast<const char*>(p);
            return utf8_clean(std::string(s, strnlen(s, f.element_size())));
        }
        case GAMIC_FIELD_BYTES:
        {
            static const char* hex = "0123456789abcdef";
            std::string s;
            for (uint32_t i = 0; i < f.size; ++i)
            {
                s += hex[p[i] >> 4], s += hex[p[i] & 15];
            }
            return s;
        }
        }
        return nullptr;
    };
    const uint8_t* p = base + f.offset;
    if (f.count <= 1 || f.type == GAMIC_FIELD_BYTES)
    {
        return element(p); // char[N]: count 1; char[M][N]: M strings
    }
    json arr = json::array();
    for (uint32_t i = 0; i < f.count; ++i)
    {
        arr.push_back(element(p + i * f.element_size()));
    }
    return arr;
}

bool Serializer::field_from_json(const FieldInfo& f, const json& v, uint8_t* base, std::string* error) const
{
    auto element = [&](const json& j, uint8_t* p) -> bool
    {
        switch (f.type)
        {
        case GAMIC_FIELD_F32:
        {
            if (!j.is_number())
            {
                return fail(error, "expected a number, got " + j.dump());
            }
            float x = j.get<float>();
            std::memcpy(p, &x, 4);
            return true;
        }
        case GAMIC_FIELD_I32:
        {
            int32_t x = 0;
            if (j.is_string() && !f.enum_names.empty())
            {
                auto s = j.get<std::string>();
                bool found = false;
                for (size_t i = 0; i < f.enum_names.size(); ++i)
                {
                    if (f.enum_names[i] == s)
                    {
                        x = static_cast<int32_t>(i), found = true;
                    }
                }
                if (!found)
                {
                    std::string opts;
                    for (auto& n : f.enum_names)
                    {
                        opts += (opts.empty() ? "" : "|") + n;
                    }
                    return fail(error, "unknown value \"" + s + "\" (expected " + opts + ")");
                }
                std::memcpy(p, &x, 4);
                return true;
            }
            if (!j.is_number_integer())
            {
                return fail(error, "expected an integer, got " + j.dump());
            }
            x = j.get<int32_t>();
            std::memcpy(p, &x, 4);
            return true;
        }
        case GAMIC_FIELD_U32:
        {
            uint32_t x = 0;
            if (j.is_string() && !f.enum_names.empty())
            {
                auto s = j.get<std::string>();
                bool found = false;
                for (uint32_t i = 0; i < f.enum_names.size(); ++i)
                {
                    if (f.enum_names[i] == s)
                    {
                        x = i, found = true;
                    }
                }
                if (!found)
                {
                    std::string opts;
                    for (auto& n : f.enum_names)
                    {
                        opts += (opts.empty() ? "" : "|") + n;
                    }
                    return fail(error, "unknown value \"" + s + "\" (expected " + opts + ")");
                }
            }
            else if (j.is_number_unsigned() || (j.is_number_integer() && j.get<int64_t>() >= 0))
            {
                x = j.get<uint32_t>();
            }
            else
            {
                return fail(error, "expected a non-negative integer" +
                                       std::string(f.enum_names.empty() ? "" : " or enum name") + ", got " +
                                       j.dump());
            }
            std::memcpy(p, &x, 4);
            return true;
        }
        case GAMIC_FIELD_U64:
        {
            if (!j.is_number_unsigned() && !(j.is_number_integer() && j.get<int64_t>() >= 0))
            {
                return fail(error, "expected a non-negative integer, got " + j.dump());
            }
            uint64_t x = j.get<uint64_t>();
            std::memcpy(p, &x, 8);
            return true;
        }
        case GAMIC_FIELD_BOOL:
            if (!j.is_boolean())
            {
                return fail(error, "expected true/false, got " + j.dump());
            }
            *p = j.get<bool>() ? 1 : 0;
            return true;
        case GAMIC_FIELD_VEC2:
        {
            float x[2];
            if (!read_floats(j, x, 2, error, "vec2"))
            {
                return false;
            }
            std::memcpy(p, x, 8);
            return true;
        }
        case GAMIC_FIELD_VEC3:
        {
            float x[3];
            if (j.is_number())
            {
                x[0] = x[1] = x[2] = j.get<float>();
            }
            else if (!read_floats(j, x, 3, error, "vec3"))
            {
                return false;
            }
            std::memcpy(p, x, 12);
            return true;
        }
        case GAMIC_FIELD_QUAT:
        {
            Quat q;
            if (j.is_object() && j.contains("euler"))
            {
                float e[3];
                if (!read_floats(j["euler"], e, 3, error, "euler (degrees)"))
                {
                    return false;
                }
                q = quat_euler(deg_to_rad(e[0]), deg_to_rad(e[1]), deg_to_rad(e[2]));
            }
            else if (j.is_object() && j.contains("axis"))
            {
                float a[3];
                if (!read_floats(j["axis"], a, 3, error, "axis"))
                {
                    return false;
                }
                if (!j.value("angle", json()).is_number())
                {
                    return fail(error, "axis-angle quat needs \"angle\" (degrees)");
                }
                q = quat_axis_angle({a[0], a[1], a[2]}, deg_to_rad(j["angle"].get<float>()));
            }
            else
            {
                float x[4];
                if (!read_floats(j, x, 4, error, "quat [x,y,z,w] (or {\"euler\": [p,y,r]})"))
                {
                    return false;
                }
                q = normalize(Quat{x[0], x[1], x[2], x[3]});
            }
            float out[4] = {q.x, q.y, q.z, q.w};
            std::memcpy(p, out, 16);
            return true;
        }
        case GAMIC_FIELD_COLOR:
        {
            float c[4] = {0, 0, 0, 1};
            if (j.is_string())
            {
                auto s = j.get<std::string>();
                if (s.size() != 7 && s.size() != 9)
                {
                    return fail(error, "color string must be #rrggbb or #rrggbbaa");
                }
                for (size_t i = 0; i * 2 + 1 < s.size(); ++i)
                {
                    int hi = hexval(s[1 + i * 2]), lo = hexval(s[2 + i * 2]);
                    if (hi < 0 || lo < 0)
                    {
                        return fail(error, "bad hex color " + s);
                    }
                    c[i] = static_cast<float>(hi * 16 + lo) / 255.0f;
                }
            }
            else if (j.is_array() && j.size() == 3)
            {
                if (!read_floats(j, c, 3, error, "color"))
                {
                    return false;
                }
            }
            else if (!read_floats(j, c, 4, error, "color [r,g,b(,a)]"))
            {
                return false;
            }
            std::memcpy(p, c, 16);
            return true;
        }
        case GAMIC_FIELD_ENTITY:
        {
            GamicEntity e = 0;
            if (!j.is_null())
            {
                e = resolve_entity_ref(j);
                if (e == 0)
                {
                    return fail(error, "no entity matches " + j.dump());
                }
            }
            std::memcpy(p, &e, 8);
            return true;
        }
        case GAMIC_FIELD_MESH:
        case GAMIC_FIELD_TEXTURE:
        case GAMIC_FIELD_MATERIAL:
        case GAMIC_FIELD_SOUND:
        {
            uint32_t id = 0;
            if (j.is_string() && !j.get<std::string>().empty())
            {
                id = assets_.resolve(f.type, j.get<std::string>(), error);
                if (id == 0)
                {
                    return false;
                }
            }
            else if (!j.is_null() && !j.is_string())
            {
                return fail(error, std::string("expected a ") + field_type_name(f.type) +
                                       " path string, got " + j.dump());
            }
            std::memcpy(p, &id, 4);
            return true;
        }
        case GAMIC_FIELD_STRING:
        {
            if (!j.is_string())
            {
                return fail(error, "expected a string, got " + j.dump());
            }
            auto s = j.get<std::string>();
            if (s.size() >= f.element_size())
            {
                return fail(error, "string too long (" + std::to_string(s.size()) +
                                       " >= " + std::to_string(f.element_size()) + ")");
            }
            std::memset(p, 0, f.element_size());
            std::memcpy(p, s.data(), s.size());
            return true;
        }
        case GAMIC_FIELD_BYTES:
        {
            if (!j.is_string() || j.get<std::string>().size() != f.size * 2)
            {
                return fail(error, "expected a hex string of " + std::to_string(f.size * 2) + " chars");
            }
            auto s = j.get<std::string>();
            for (uint32_t i = 0; i < f.size; ++i)
            {
                int hi = hexval(s[i * 2]), lo = hexval(s[i * 2 + 1]);
                if (hi < 0 || lo < 0)
                {
                    return fail(error, "bad hex string");
                }
                p[i] = static_cast<uint8_t>(hi * 16 + lo);
            }
            return true;
        }
        }
        return fail(error, "unsupported field type");
    };

    uint8_t* p = base + f.offset;
    if (f.count <= 1 || f.type == GAMIC_FIELD_BYTES)
    {
        return element(v, p);
    }
    // A shorter array sets the leading elements; the rest keep their values (defaults when loading a scene).
    if (!v.is_array() || v.size() > f.count || v.empty())
    {
        return fail(error,
                    "expected an array of up to " + std::to_string(f.count) + " elements, got " + v.dump());
    }
    for (uint32_t i = 0; i < v.size(); ++i)
    {
        if (!element(v[i], p + i * f.element_size()))
        {
            return false;
        }
    }
    return true;
}

// ---- Instances --------------------------------------------------------------------------------
json Serializer::instance_to_json(const TypeInfo& t, const void* data) const
{
    json obj = json::object();
    for (const auto& f : t.fields)
    {
        obj[f.name] = field_to_json(f, static_cast<const uint8_t*>(data));
    }
    return obj;
}

bool Serializer::instance_from_json(const TypeInfo& t, const json& obj, void* data, std::string* error) const
{
    if (!obj.is_object())
    {
        return fail(error, t.name + ": expected an object of fields, got " + obj.dump());
    }
    for (const auto& [key, value] : obj.items())
    {
        const FieldInfo* f = t.field(key);
        if (!f)
        {
            return fail(error, t.name + ": unknown field \"" + key + "\" (fields: " + t.field_names() + ")");
        }
        std::string ferr;
        if (!field_from_json(*f, value, static_cast<uint8_t*>(data), &ferr))
        {
            return fail(error, t.name + "." + key + ": " + ferr);
        }
    }
    return true;
}

// ---- Entities ---------------------------------------------------------------------------------
std::string Serializer::entity_key(GamicEntity e) const
{
    const std::string& n = world_.name(e);
    if (!n.empty() && world_.find(n) == e)
    {
        // unique if no other alive entity shares the name
        bool dup = false;
        for (GamicEntity o : world_.entities())
        {
            if (o != e && world_.name(o) == n)
            {
                dup = true;
            }
        }
        if (!dup)
        {
            return n;
        }
    }
    return (n.empty() ? std::string("entity") : n) + "#" + std::to_string(entity_index(e));
}

GamicEntity Serializer::resolve_entity_ref(const json& ref) const
{
    if (ref.is_number_unsigned() || ref.is_number_integer())
    {
        auto id = ref.get<uint64_t>();
        if (world_.alive(id))
        {
            return id;
        }
        // also accept a bare index
        if (id <= 0xffffffffu)
        {
            return world_.entity_at(static_cast<uint32_t>(id));
        }
        return 0;
    }
    if (!ref.is_string())
    {
        return 0;
    }
    auto s = ref.get<std::string>();
    if (auto hash = s.rfind('#'); hash != std::string::npos)
    {
        try
        {
            uint32_t idx = static_cast<uint32_t>(std::stoul(s.substr(hash + 1)));
            return world_.entity_at(idx);
        }
        catch (...)
        {}
    }
    return world_.find(s);
}

json Serializer::entity_to_json(GamicEntity e) const
{
    json j;
    j["id"] = e;
    j["name"] = world_.name(e);
    for (GamicComponentId id : world_.components_of(e))
    {
        const TypeInfo* t = world_.type(id);
        j[t->name] = instance_to_json(*t, world_.get(e, id));
    }
    return j;
}

json Serializer::world_to_json() const
{
    json out = json::object();
    for (GamicEntity e : world_.entities())
    {
        out[entity_key(e)] = entity_to_json(e);
    }
    return out;
}

bool Serializer::apply_components(GamicEntity e, const json& components, std::string* error)
{
    if (!components.is_object())
    {
        return fail(error, "\"components\" must be an object, got " + components.dump());
    }
    for (const auto& [type_name, fields] : components.items())
    {
        const TypeInfo* t = world_.type_by_name(type_name);
        if (!t)
        {
            return fail(error,
                        "unknown component \"" + type_name + "\" (known: " + world_.type_names() + ")");
        }
        // Validate on a scratch copy first so a bad field doesn't leave a half-applied component.
        void* existing = world_.get(e, t->id);
        std::vector<uint8_t> scratch(t->size);
        std::memcpy(scratch.data(), existing ? existing : t->defaults.data(), t->size);
        if (!fields.is_null() && !instance_from_json(*t, fields, scratch.data(), error))
        {
            return false;
        }
        void* dst = world_.add(e, t->id);
        if (!dst)
        {
            return fail(error, "cannot add " + type_name + " to entity");
        }
        std::memcpy(dst, scratch.data(), t->size);
    }
    return true;
}

bool Serializer::read_json_file(const std::string& rel_path, json& out, std::string* error) const
{
    std::string path = (std::filesystem::path(assets_dir_) / rel_path).string();
    std::ifstream in(path);
    if (!in)
    {
        return fail(error, "cannot open " + rel_path + " (looked at " + path + ")");
    }
    out = json::parse(in, nullptr, false, /*ignore_comments=*/true);
    if (out.is_discarded())
    {
        return fail(error, "invalid JSON in " + rel_path);
    }
    return true;
}

bool Serializer::resolve_entity_desc(const json& desc, json& components, std::string& name,
                                     std::string* error, int depth) const
{
    if (!desc.is_object())
    {
        return fail(error, "entity entry must be an object, got " + desc.dump());
    }
    if (depth > 8)
    {
        return fail(error, "prefab nesting too deep (cycle?)");
    }
    for (const auto& [k, v] : desc.items())
    {
        if (k != "name" && k != "prefab" && k != "components" && k != "game" && k != "description")
        {
            return fail(error, "unknown entity key \"" + k + "\" (expected name, prefab, components)");
        }
    }
    if (desc.contains("prefab"))
    {
        if (!desc["prefab"].is_string())
        {
            return fail(error, "\"prefab\" must be a path string");
        }
        json prefab;
        if (!read_json_file(desc["prefab"].get<std::string>(), prefab, error))
        {
            return false;
        }
        if (!resolve_entity_desc(prefab, components, name, error, depth + 1))
        {
            return false;
        }
    }
    if (desc.contains("name"))
    {
        if (!desc["name"].is_string())
        {
            return fail(error, "\"name\" must be a string");
        }
        name = desc["name"].get<std::string>();
    }
    if (desc.contains("components"))
    {
        if (!desc["components"].is_object())
        {
            return fail(error, "\"components\" must be an object");
        }
        for (const auto& [type_name, fields] : desc["components"].items())
        {
            if (!components.contains(type_name) || !fields.is_object() || !components[type_name].is_object())
            {
                components[type_name] = fields.is_null() ? json::object() : fields;
            }
            else
            {
                for (const auto& [fk, fv] : fields.items())
                {
                    components[type_name][fk] = fv;
                }
            }
        }
    }
    return true;
}

bool Serializer::load_scene(const json& scene, std::string* error, std::vector<GamicEntity>* created)
{
    if (!scene.is_object() || !scene.contains("entities") || !scene["entities"].is_array())
    {
        return fail(error, "scene must be an object with an \"entities\" array");
    }
    struct Pending
    {
        GamicEntity e;
        json components;
    };
    std::vector<Pending> pending;
    size_t i = 0;
    for (const auto& desc : scene["entities"])
    {
        json components = json::object();
        std::string name;
        std::string err;
        if (!resolve_entity_desc(desc, components, name, &err, 0))
        {
            return fail(error, "entities[" + std::to_string(i) + "]: " + err);
        }
        pending.push_back({world_.create(name), std::move(components)});
        ++i;
    }
    for (size_t k = 0; k < pending.size(); ++k)
    {
        std::string err;
        if (!apply_components(pending[k].e, pending[k].components, &err))
        {
            std::string label = world_.name(pending[k].e);
            return fail(error, "entities[" + std::to_string(k) + "]" +
                                   (label.empty() ? "" : " (" + label + ")") + ": " + err);
        }
        if (created)
        {
            created->push_back(pending[k].e);
        }
    }
    return true;
}

bool Serializer::load_scene_file(const std::string& rel_path, std::string* error)
{
    json scene;
    if (!read_json_file(rel_path, scene, error))
    {
        return false;
    }
    std::string err;
    if (!load_scene(scene, &err))
    {
        return fail(error, rel_path + ": " + err);
    }
    return true;
}

GamicEntity Serializer::spawn_prefab(const std::string& rel_path, const std::string& name, std::string* error)
{
    json components = json::object();
    std::string prefab_name;
    json desc = {{"prefab", rel_path}};
    if (!resolve_entity_desc(desc, components, prefab_name, error, 0))
    {
        return 0;
    }
    GamicEntity e = world_.create(name.empty() ? prefab_name : name);
    if (!apply_components(e, components, error))
    {
        world_.destroy(e);
        return 0;
    }
    return e;
}

} // namespace gamic
