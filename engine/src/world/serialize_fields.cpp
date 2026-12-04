// Field values <-> JSON: one reflected field (number, vector, rotation, color, entity, asset, string, bytes)
// read from or written to its JSON form (conventions in serialize.h).
#include "world/serialize.h"

#include <gamic/math.h>

#include <cstring>

namespace gamic {

using nlohmann::json;

namespace {

bool fail(std::string* error, const std::string& message)
{
    if (error)
    {
        *error = message;
    }
    return false;
}

// The length of the UTF-8 sequence a lead byte starts (1..4), or 0 for a byte that can't start one.
size_t utf8_sequence_length(unsigned char lead)
{
    if (lead < 0x80)
    {
        return 1;
    }
    if ((lead >> 5) == 6)
    {
        return 2;
    }
    if ((lead >> 4) == 14)
    {
        return 3;
    }
    return (lead >> 3) == 30 ? 4 : 0;
}

bool read_floats(const json& value, float* out, int count, std::string* error, const char* what)
{
    if (!value.is_array() || static_cast<int>(value.size()) != count)
    {
        return fail(error, std::string("expected ") + what + " as an array of " + std::to_string(count) +
                               " numbers, got " + value.dump());
    }
    for (int i = 0; i < count; ++i)
    {
        if (!value[i].is_number())
        {
            return fail(error, std::string("expected numbers in ") + what + ", got " + value.dump());
        }
        out[i] = value[i].get<float>();
    }
    return true;
}

// count floats stored at bytes, as a JSON array (copied out: the bytes need not be float-aligned)
json floats(const uint8_t* bytes, int count)
{
    json array = json::array();
    for (int i = 0; i < count; ++i)
    {
        float value = 0;
        std::memcpy(&value, bytes + i * sizeof(float), sizeof(float));
        array.push_back(value);
    }
    return array;
}

int hex_value(char digit)
{
    if (digit >= '0' && digit <= '9')
    {
        return digit - '0';
    }
    if (digit >= 'a' && digit <= 'f')
    {
        return digit - 'a' + 10;
    }
    if (digit >= 'A' && digit <= 'F')
    {
        return digit - 'A' + 10;
    }
    return -1;
}

// The byte written as two hex digits at text[offset], or -1 if they are not hex digits.
int hex_byte(const std::string& text, size_t offset)
{
    const int high = hex_value(text[offset]);
    const int low = hex_value(text[offset + 1]);
    return high < 0 || low < 0 ? -1 : high * 16 + low;
}

template <class T> T read_raw(const uint8_t* bytes)
{
    T value;
    std::memcpy(&value, bytes, sizeof(T));
    return value;
}

template <class T> void write_raw(uint8_t* bytes, const T& value)
{
    std::memcpy(bytes, &value, sizeof(T));
}

// An integer field's value, by its enum name when the field has names.
template <class T> json enum_or_number(const FieldInfo& field, T value)
{
    if (!field.enum_names.empty() && value >= 0 && static_cast<size_t>(value) < field.enum_names.size())
    {
        return field.enum_names[static_cast<size_t>(value)];
    }
    return value;
}

json hex_string(const uint8_t* bytes, uint32_t size)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string text;
    for (uint32_t i = 0; i < size; ++i)
    {
        text += kDigits[bytes[i] >> 4];
        text += kDigits[bytes[i] & 15];
    }
    return text;
}

// Looks up an enum name; on failure, error lists the valid names.
bool parse_enum_name(const FieldInfo& field, const std::string& name, uint32_t& index, std::string* error)
{
    for (uint32_t i = 0; i < field.enum_names.size(); ++i)
    {
        if (field.enum_names[i] == name)
        {
            index = i;
            return true;
        }
    }
    std::string options;
    for (const std::string& option : field.enum_names)
    {
        options += (options.empty() ? "" : "|") + option;
    }
    return fail(error, "unknown value \"" + name + "\" (expected " + options + ")");
}

bool is_non_negative_integer(const json& value)
{
    return value.is_number_unsigned() || (value.is_number_integer() && value.get<int64_t>() >= 0);
}

bool parse_i32(const FieldInfo& field, const json& value, uint8_t* out, std::string* error)
{
    if (value.is_string() && !field.enum_names.empty())
    {
        uint32_t index = 0;
        if (!parse_enum_name(field, value.get<std::string>(), index, error))
        {
            return false;
        }
        write_raw(out, static_cast<int32_t>(index));
        return true;
    }
    if (!value.is_number_integer())
    {
        return fail(error, "expected an integer, got " + value.dump());
    }
    write_raw(out, value.get<int32_t>());
    return true;
}

bool parse_u32(const FieldInfo& field, const json& value, uint8_t* out, std::string* error)
{
    uint32_t number = 0;
    if (value.is_string() && !field.enum_names.empty())
    {
        if (!parse_enum_name(field, value.get<std::string>(), number, error))
        {
            return false;
        }
    }
    else if (is_non_negative_integer(value))
    {
        number = value.get<uint32_t>();
    }
    else
    {
        return fail(error, "expected a non-negative integer" +
                               std::string(field.enum_names.empty() ? "" : " or enum name") + ", got " +
                               value.dump());
    }
    write_raw(out, number);
    return true;
}

bool parse_quat(const json& value, uint8_t* out, std::string* error)
{
    Quat rotation;
    if (value.is_object() && value.contains("euler"))
    {
        float degrees[3];
        if (!read_floats(value["euler"], degrees, 3, error, "euler (degrees)"))
        {
            return false;
        }
        rotation = quat_euler(deg_to_rad(degrees[0]), deg_to_rad(degrees[1]), deg_to_rad(degrees[2]));
    }
    else if (value.is_object() && value.contains("axis"))
    {
        float axis[3];
        if (!read_floats(value["axis"], axis, 3, error, "axis"))
        {
            return false;
        }
        if (!value.value("angle", json()).is_number())
        {
            return fail(error, "axis-angle quat needs \"angle\" (degrees)");
        }
        rotation = quat_axis_angle({axis[0], axis[1], axis[2]}, deg_to_rad(value["angle"].get<float>()));
    }
    else
    {
        float parts[4];
        if (!read_floats(value, parts, 4, error, "quat [x,y,z,w] (or {\"euler\": [p,y,r]})"))
        {
            return false;
        }
        rotation = normalize(Quat{parts[0], parts[1], parts[2], parts[3]});
    }
    const float stored[4] = {rotation.x, rotation.y, rotation.z, rotation.w};
    std::memcpy(out, stored, sizeof(stored));
    return true;
}

bool parse_color(const json& value, uint8_t* out, std::string* error)
{
    float rgba[4] = {0, 0, 0, 1};
    if (value.is_string())
    {
        const auto text = value.get<std::string>();
        if (text.size() != 7 && text.size() != 9)
        {
            return fail(error, "color string must be #rrggbb or #rrggbbaa");
        }
        for (size_t i = 0; i * 2 + 1 < text.size(); ++i)
        {
            const int byte = hex_byte(text, 1 + i * 2);
            if (byte < 0)
            {
                return fail(error, "bad hex color " + text);
            }
            rgba[i] = static_cast<float>(byte) / 255.0f;
        }
    }
    else if (value.is_array() && value.size() == 3)
    {
        if (!read_floats(value, rgba, 3, error, "color"))
        {
            return false;
        }
    }
    else if (!read_floats(value, rgba, 4, error, "color [r,g,b(,a)]"))
    {
        return false;
    }
    std::memcpy(out, rgba, sizeof(rgba));
    return true;
}

bool parse_string(const FieldInfo& field, const json& value, uint8_t* out, std::string* error)
{
    if (!value.is_string())
    {
        return fail(error, "expected a string, got " + value.dump());
    }
    const auto text = value.get<std::string>();
    if (text.size() >= field.element_size())
    {
        return fail(error, "string too long (" + std::to_string(text.size()) +
                               " >= " + std::to_string(field.element_size()) + ")");
    }
    std::memset(out, 0, field.element_size());
    std::memcpy(out, text.data(), text.size());
    return true;
}

bool parse_bytes(const FieldInfo& field, const json& value, uint8_t* out, std::string* error)
{
    if (!value.is_string() || value.get<std::string>().size() != field.size * 2)
    {
        return fail(error, "expected a hex string of " + std::to_string(field.size * 2) + " chars");
    }
    const auto text = value.get<std::string>();
    for (uint32_t i = 0; i < field.size; ++i)
    {
        const int byte = hex_byte(text, i * 2);
        if (byte < 0)
        {
            return fail(error, "bad hex string");
        }
        out[i] = static_cast<uint8_t>(byte);
    }
    return true;
}

bool parse_number_field(const FieldInfo& field, const json& value, uint8_t* out, std::string* error)
{
    switch (field.type)
    {
    case GAMIC_FIELD_F32:
        if (!value.is_number())
        {
            return fail(error, "expected a number, got " + value.dump());
        }
        write_raw(out, value.get<float>());
        return true;
    case GAMIC_FIELD_I32:
        return parse_i32(field, value, out, error);
    case GAMIC_FIELD_U32:
        return parse_u32(field, value, out, error);
    case GAMIC_FIELD_U64:
        if (!is_non_negative_integer(value))
        {
            return fail(error, "expected a non-negative integer, got " + value.dump());
        }
        write_raw(out, value.get<uint64_t>());
        return true;
    default:
        if (!value.is_boolean())
        {
            return fail(error, "expected true/false, got " + value.dump());
        }
        *out = value.get<bool>() ? 1 : 0;
        return true;
    }
}

bool parse_vector_field(const FieldInfo& field, const json& value, uint8_t* out, std::string* error)
{
    if (field.type == GAMIC_FIELD_VEC2)
    {
        float parts[2];
        if (!read_floats(value, parts, 2, error, "vec2"))
        {
            return false;
        }
        std::memcpy(out, parts, sizeof(parts));
        return true;
    }
    float parts[3];
    if (value.is_number())
    {
        parts[0] = parts[1] = parts[2] = value.get<float>(); // one number: uniform (handy for scale)
    }
    else if (!read_floats(value, parts, 3, error, "vec3"))
    {
        return false;
    }
    std::memcpy(out, parts, sizeof(parts));
    return true;
}

} // namespace

std::string utf8_clean(const std::string& text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();)
    {
        const size_t length = utf8_sequence_length(static_cast<unsigned char>(text[i]));
        bool valid = length > 0 && i + length <= text.size();
        for (size_t k = 1; valid && k < length; ++k)
        {
            valid = (static_cast<unsigned char>(text[i + k]) & 0xC0) == 0x80;
        }
        if (valid)
        {
            out.append(text, i, length);
            i += length;
        }
        else if (length > 0 && i + length > text.size())
        {
            break; // cut off at the end
        }
        else
        {
            out += '?';
            ++i;
        }
    }
    return out;
}

json Serializer::element_to_json(const FieldInfo& field, const uint8_t* bytes) const
{
    switch (field.type)
    {
    case GAMIC_FIELD_F32:
        return read_raw<float>(bytes);
    case GAMIC_FIELD_I32:
        return enum_or_number(field, read_raw<int32_t>(bytes));
    case GAMIC_FIELD_U32:
        return enum_or_number(field, read_raw<uint32_t>(bytes));
    case GAMIC_FIELD_U64:
        return read_raw<uint64_t>(bytes);
    case GAMIC_FIELD_BOOL:
        return *bytes != 0;
    case GAMIC_FIELD_VEC2:
        return floats(bytes, 2);
    case GAMIC_FIELD_VEC3:
        return floats(bytes, 3);
    case GAMIC_FIELD_QUAT:
    case GAMIC_FIELD_COLOR:
        return floats(bytes, 4);
    case GAMIC_FIELD_ENTITY:
    {
        const auto entity = read_raw<GamicEntity>(bytes);
        if (entity == 0)
        {
            return nullptr;
        }
        return world_.alive(entity) ? json(entity_key(entity)) : json(entity); // dangling: the raw id shows
    }
    case GAMIC_FIELD_MESH:
    case GAMIC_FIELD_TEXTURE:
    case GAMIC_FIELD_MATERIAL:
    case GAMIC_FIELD_SOUND:
    {
        const auto id = read_raw<uint32_t>(bytes);
        return id == 0 ? json(nullptr) : json(assets_.path_of(field.type, id));
    }
    case GAMIC_FIELD_STRING:
    {
        // always valid UTF-8: a char[N] cut mid-character (snprintf) or holding junk would make JSON throw
        const char* text = reinterpret_cast<const char*>(bytes);
        return utf8_clean(std::string(text, strnlen(text, field.element_size())));
    }
    case GAMIC_FIELD_BYTES:
        return hex_string(bytes, field.size);
    }
    return nullptr;
}

json Serializer::field_to_json(const FieldInfo& field, const uint8_t* base) const
{
    const uint8_t* bytes = base + field.offset;
    if (field.count <= 1 || field.type == GAMIC_FIELD_BYTES)
    {
        return element_to_json(field, bytes); // char[N]: count 1; char[M][N]: M strings
    }
    json array = json::array();
    for (uint32_t i = 0; i < field.count; ++i)
    {
        array.push_back(element_to_json(field, bytes + i * field.element_size()));
    }
    return array;
}

bool Serializer::element_from_json(const FieldInfo& field, const json& value, uint8_t* out,
                                   std::string* error) const
{
    switch (field.type)
    {
    case GAMIC_FIELD_F32:
    case GAMIC_FIELD_I32:
    case GAMIC_FIELD_U32:
    case GAMIC_FIELD_U64:
    case GAMIC_FIELD_BOOL:
        return parse_number_field(field, value, out, error);
    case GAMIC_FIELD_VEC2:
    case GAMIC_FIELD_VEC3:
        return parse_vector_field(field, value, out, error);
    case GAMIC_FIELD_QUAT:
        return parse_quat(value, out, error);
    case GAMIC_FIELD_COLOR:
        return parse_color(value, out, error);
    case GAMIC_FIELD_ENTITY:
    {
        GamicEntity entity = 0;
        if (!value.is_null())
        {
            entity = resolve_entity_ref(value);
            if (entity == 0)
            {
                return fail(error, "no entity matches " + value.dump());
            }
        }
        write_raw(out, entity);
        return true;
    }
    case GAMIC_FIELD_MESH:
    case GAMIC_FIELD_TEXTURE:
    case GAMIC_FIELD_MATERIAL:
    case GAMIC_FIELD_SOUND:
    {
        uint32_t id = 0;
        if (value.is_string() && !value.get<std::string>().empty())
        {
            id = assets_.resolve(field.type, value.get<std::string>(), error);
            if (id == 0)
            {
                return false;
            }
        }
        else if (!value.is_null() && !value.is_string())
        {
            return fail(error, std::string("expected a ") + field_type_name(field.type) +
                                   " path string, got " + value.dump());
        }
        write_raw(out, id);
        return true;
    }
    case GAMIC_FIELD_STRING:
        return parse_string(field, value, out, error);
    case GAMIC_FIELD_BYTES:
        return parse_bytes(field, value, out, error);
    }
    return fail(error, "unsupported field type");
}

bool Serializer::field_from_json(const FieldInfo& field, const json& value, uint8_t* base,
                                 std::string* error) const
{
    uint8_t* bytes = base + field.offset;
    if (field.count <= 1 || field.type == GAMIC_FIELD_BYTES)
    {
        return element_from_json(field, value, bytes, error);
    }
    // A shorter array sets the leading elements; the rest keep their values (defaults when loading a scene).
    if (!value.is_array() || value.size() > field.count || value.empty())
    {
        return fail(error, "expected an array of up to " + std::to_string(field.count) + " elements, got " +
                               value.dump());
    }
    for (uint32_t i = 0; i < value.size(); ++i)
    {
        if (!element_from_json(field, value[i], bytes + i * field.element_size(), error))
        {
            return false;
        }
    }
    return true;
}

} // namespace gamic
