#include "ui/ui_model.h"

#include "world/types.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#include <RmlUi/Core.h>
#pragma clang diagnostic pop

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace gamic {
namespace {

bool bindable(GamicFieldType t)
{
    switch (t)
    {
    case GAMIC_FIELD_I32:
    case GAMIC_FIELD_U32:
    case GAMIC_FIELD_U64:
    case GAMIC_FIELD_F32:
    case GAMIC_FIELD_BOOL:
    case GAMIC_FIELD_STRING:
        return true;
    default:
        return false; // vectors, colors, handles, entities
    }
}

// Reads one element (enum fields as their names).
void read_value(const FieldInfo& field, const uint8_t* bytes, Rml::Variant& value)
{
    switch (field.type)
    {
    case GAMIC_FIELD_I32:
    {
        int32_t number;
        std::memcpy(&number, bytes, 4);
        if (!field.enum_names.empty() && number >= 0 && size_t(number) < field.enum_names.size())
        {
            value = field.enum_names[size_t(number)];
        }
        else
        {
            value = number;
        }
        break;
    }
    case GAMIC_FIELD_U32:
    {
        uint32_t number;
        std::memcpy(&number, bytes, 4);
        if (number < field.enum_names.size())
        {
            value = field.enum_names[number];
        }
        else
        {
            value = static_cast<int64_t>(number);
        }
        break;
    }
    case GAMIC_FIELD_U64:
    {
        uint64_t number;
        std::memcpy(&number, bytes, 8);
        value = static_cast<int64_t>(number);
        break;
    }
    case GAMIC_FIELD_F32:
    {
        float number;
        std::memcpy(&number, bytes, 4);
        value = number;
        break;
    }
    case GAMIC_FIELD_BOOL:
        value = *bytes != 0;
        break;
    default:
        value = Rml::String(reinterpret_cast<const char*>(bytes),
                            strnlen(reinterpret_cast<const char*>(bytes), field.element_size()));
    }
}

// Two-way bindings (data-value) write the state inside the tick.
void write_value(const FieldInfo& field, uint8_t* bytes, const Rml::Variant& value)
{
    switch (field.type)
    {
    case GAMIC_FIELD_I32:
    {
        const auto number = value.Get<int32_t>();
        std::memcpy(bytes, &number, 4);
        break;
    }
    case GAMIC_FIELD_U32:
    {
        const auto number = value.Get<uint32_t>();
        std::memcpy(bytes, &number, 4);
        break;
    }
    case GAMIC_FIELD_U64:
    {
        const auto number = static_cast<uint64_t>(value.Get<int64_t>());
        std::memcpy(bytes, &number, 8);
        break;
    }
    case GAMIC_FIELD_F32:
    {
        const auto number = value.Get<float>();
        std::memcpy(bytes, &number, 4);
        break;
    }
    case GAMIC_FIELD_BOOL:
        *bytes = value.Get<bool>() ? 1 : 0;
        break;
    default:
    {
        const auto text = value.Get<Rml::String>();
        std::memset(bytes, 0, field.element_size());
        std::memcpy(bytes, text.data(), std::min<size_t>(text.size(), field.element_size() - 1));
    }
    }
}

// One element of a field: a scalar, or element i of an array. The variable pointer carries i + 1.
class ElementDef final : public Rml::VariableDefinition
{
public:
    ElementDef(FieldInfo field, std::vector<uint8_t>* state)
        : VariableDefinition(Rml::DataVariableType::Scalar), field_(std::move(field)), state_(state)
    {}
    bool Get(void* pointer, Rml::Variant& value) override
    {
        read_value(field_, at(pointer), value);
        return true;
    }
    bool Set(void* pointer, const Rml::Variant& value) override
    {
        write_value(field_, at(pointer), value);
        return true;
    }
    static void* index_ptr(uint32_t i) { return reinterpret_cast<void*>(static_cast<uintptr_t>(i) + 1); }

private:
    uint8_t* at(void* ptr) const
    {
        const auto index = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ptr) - 1);
        return state_->data() + field_.offset + index * field_.element_size();
    }
    FieldInfo field_;
    std::vector<uint8_t>* state_; // re-read every access: the state buffer can be reallocated
};

class ArrayDef final : public Rml::VariableDefinition
{
public:
    ArrayDef(ElementDef* element, uint32_t count)
        : VariableDefinition(Rml::DataVariableType::Array), element_(element), count_(count)
    {}
    int Size(void*) override { return static_cast<int>(count_); }
    Rml::DataVariable Child(void*, const Rml::DataAddressEntry& address) override
    {
        if (address.index < 0 || static_cast<uint32_t>(address.index) >= count_)
        {
            return {};
        }
        return Rml::DataVariable(element_, ElementDef::index_ptr(static_cast<uint32_t>(address.index)));
    }

private:
    ElementDef* element_;
    uint32_t count_;
};

} // namespace

void bind_state_fields(Rml::DataModelConstructor& model, const TypeInfo& type, std::vector<uint8_t>* state,
                       std::vector<std::unique_ptr<Rml::VariableDefinition>>& defs,
                       std::vector<BoundField>& bound)
{
    for (const FieldInfo& field : type.fields)
    {
        if (!bindable(field.type))
        {
            continue;
        }
        bound.push_back({field.name, field.offset, field.size});
        FieldInfo element = field;
        const bool array = field.count > 1; // char[N] is one string (count 1); char[M][N] is M strings
        if (!array)
        {
            element.count = 1;
        }
        auto definition = std::make_unique<ElementDef>(element, state);
        ElementDef* element_def = definition.get();
        defs.push_back(std::move(definition));
        if (!array)
        {
            model.BindCustomDataVariable(field.name,
                                         Rml::DataVariable(element_def, ElementDef::index_ptr(0)));
            continue;
        }
        auto array_def = std::make_unique<ArrayDef>(element_def, field.count);
        model.BindCustomDataVariable(field.name,
                                     Rml::DataVariable(array_def.get(), ElementDef::index_ptr(0)));
        defs.push_back(std::move(array_def));
    }
}

} // namespace gamic
