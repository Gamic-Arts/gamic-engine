// The RmlUi data model "game": every bindable field of the reflected game state, read and written in
// place. Scalars and char[N] strings bind as values; fixed arrays of scalars bind as RmlUi arrays
// (`data-for="x : field"`, `field[2]`, `field.size`).
#pragma once

#include <memory>
#include <vector>

namespace Rml {
class DataModelConstructor;
class VariableDefinition;
} // namespace Rml

namespace gamic {

struct TypeInfo;

// `defs` owns the variable definitions; keep it alive (and unchanged) as long as the model exists.
void bind_state_fields(Rml::DataModelConstructor& ctor, const TypeInfo& type, std::vector<uint8_t>* state,
                       std::vector<std::unique_ptr<Rml::VariableDefinition>>& defs);

} // namespace gamic
