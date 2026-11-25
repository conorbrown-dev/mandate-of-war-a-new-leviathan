#pragma once

// Component data as bytes: every component of every entity, field by field,
// little-endian, entities in ascending id.
//
// Each entity is written as its id, a bitmask of which components it has, then the
// components in a fixed order. The mask uses the position in kComponentOrder, NOT the
// runtime component type id (those are handed out in the order types are first used, which
// differs between runs), so the bytes do not depend on what ran first.
//
// A component type that exists in the simulation but is not listed in component_state.cpp
// would silently drop out of saves and hashes. unserialized_component_mask() reports it, and
// a test runs a whole match and requires it to be empty.

#include <cstdint>

#include "ecs/component_manager.hpp"
#include "mow/sim/bytes.hpp"

namespace rts {

void write_components(mow::sim::ByteWriter& out, const ComponentManager& components);

// Replaces everything in `components`. Returns false (leaving it empty) if the buffer is short,
// names an entity out of order, an unknown component or an out-of-range enum.
bool read_components(mow::sim::ByteReader& in, ComponentManager& components);

// Which component bits some entity holds that write_components does not know. Zero when the
// writer covers everything.
ComponentMask unserialized_component_mask(const ComponentManager& components);

}  // namespace rts
