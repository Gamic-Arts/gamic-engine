// The RmlUi data model "game": every bindable field of the reflected game state, read and written in
// place. Scalars and char[N] strings bind as values; fixed arrays of scalars bind as RmlUi arrays
// (`data-for="x : field"`, `field[2]`, `field.size`).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Rml {
class DataModelConstructor;
class VariableDefinition;
} // namespace Rml

namespace gamic {

struct TypeInfo;

// A bound field's bytes in the state (to dirty only what changed since the last tick).
struct BoundField
{
    std::string name;
    uint32_t offset = 0;
    uint32_t size = 0;
};

// Binds every field of the game state type that RmlUi can show (numbers, bools, strings, enums, and arrays
// of them) to the data model, by name. state: the state bytes, re-read on every access.
// `defs` owns the variable definitions; keep it alive (and unchanged) as long as the model exists.
// `bound` receives every field that was bound.
void bind_state_fields(Rml::DataModelConstructor& model, const TypeInfo& type, std::vector<uint8_t>* state,
                       std::vector<std::unique_ptr<Rml::VariableDefinition>>& defs,
                       std::vector<BoundField>& bound);

} // namespace gamic
