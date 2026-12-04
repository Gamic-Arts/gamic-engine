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
void read_value(const FieldInfo& f, const uint8_t* p, Rml::Variant& v)
{
    switch (f.type)
    {
    case GAMIC_FIELD_I32:
    {
        int32_t x;
        std::memcpy(&x, p, 4);
        if (!f.enum_names.empty() && x >= 0 && size_t(x) < f.enum_names.size())
        {
            v = f.enum_names[size_t(x)];
        }
        else
        {
            v = x;
        }
        break;
    }
    case GAMIC_FIELD_U32:
    {
        uint32_t x;
        std::memcpy(&x, p, 4);
        if (x < f.enum_names.size())
        {
            v = f.enum_names[x];
        }
        else
        {
            v = static_cast<int64_t>(x);
        }
        break;
    }
    case GAMIC_FIELD_U64:
    {
        uint64_t x;
        std::memcpy(&x, p, 8);
        v = static_cast<int64_t>(x);
        break;
    }
    case GAMIC_FIELD_F32:
    {
        float x;
        std::memcpy(&x, p, 4);
        v = x;
        break;
    }
    case GAMIC_FIELD_BOOL:
        v = *p != 0;
        break;
    default:
        v = Rml::String(reinterpret_cast<const char*>(p),
                        strnlen(reinterpret_cast<const char*>(p), f.element_size()));
    }
}

// Two-way bindings (data-value) write the state inside the tick.
void write_value(const FieldInfo& f, uint8_t* p, const Rml::Variant& v)
{
    switch (f.type)
    {
    case GAMIC_FIELD_I32:
    {
        const auto x = v.Get<int32_t>();
        std::memcpy(p, &x, 4);
        break;
    }
    case GAMIC_FIELD_U32:
    {
        const auto x = v.Get<uint32_t>();
        std::memcpy(p, &x, 4);
        break;
    }
    case GAMIC_FIELD_U64:
    {
        const auto x = static_cast<uint64_t>(v.Get<int64_t>());
        std::memcpy(p, &x, 8);
        break;
    }
    case GAMIC_FIELD_F32:
    {
        const auto x = v.Get<float>();
        std::memcpy(p, &x, 4);
        break;
    }
    case GAMIC_FIELD_BOOL:
        *p = v.Get<bool>() ? 1 : 0;
        break;
    default:
    {
        const auto s = v.Get<Rml::String>();
        std::memset(p, 0, f.element_size());
        std::memcpy(p, s.data(), std::min<size_t>(s.size(), f.element_size() - 1));
    }
    }
}

// One element of a field: a scalar, or element i of an array. The variable pointer carries i + 1.
class ElementDef final : public Rml::VariableDefinition
{
  public:
    ElementDef(FieldInfo f, std::vector<uint8_t>* state)
        : VariableDefinition(Rml::DataVariableType::Scalar), field_(std::move(f)), state_(state)
    {}
    bool Get(void* ptr, Rml::Variant& v) override
    {
        read_value(field_, at(ptr), v);
        return true;
    }
    bool Set(void* ptr, const Rml::Variant& v) override
    {
        write_value(field_, at(ptr), v);
        return true;
    }
    static void* index_ptr(uint32_t i) { return reinterpret_cast<void*>(static_cast<uintptr_t>(i) + 1); }

  private:
    uint8_t* at(void* ptr) const
    {
        const auto i = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ptr) - 1);
        return state_->data() + field_.offset + i * field_.element_size();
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
    Rml::DataVariable Child(void*, const Rml::DataAddressEntry& a) override
    {
        if (a.index < 0 || static_cast<uint32_t>(a.index) >= count_)
        {
            return {};
        }
        return Rml::DataVariable(element_, ElementDef::index_ptr(static_cast<uint32_t>(a.index)));
    }

  private:
    ElementDef* element_;
    uint32_t count_;
};

} // namespace

void bind_state_fields(Rml::DataModelConstructor& ctor, const TypeInfo& type, std::vector<uint8_t>* state,
                       std::vector<std::unique_ptr<Rml::VariableDefinition>>& defs,
                       std::vector<BoundField>& bound)
{
    for (const FieldInfo& f : type.fields)
    {
        if (!bindable(f.type))
        {
            continue;
        }
        bound.push_back({f.name, f.offset, f.size});
        FieldInfo element = f;
        const bool array = f.count > 1; // char[N] is one string (count 1); char[M][N] is M strings
        if (!array)
        {
            element.count = 1;
        }
        auto def = std::make_unique<ElementDef>(element, state);
        ElementDef* e = def.get();
        defs.push_back(std::move(def));
        if (!array)
        {
            ctor.BindCustomDataVariable(f.name, Rml::DataVariable(e, ElementDef::index_ptr(0)));
            continue;
        }
        auto arr = std::make_unique<ArrayDef>(e, f.count);
        ctor.BindCustomDataVariable(f.name, Rml::DataVariable(arr.get(), ElementDef::index_ptr(0)));
        defs.push_back(std::move(arr));
    }
}

} // namespace gamic
