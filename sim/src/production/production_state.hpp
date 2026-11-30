#pragma once

#include <cstdint>
#include <map>
#include <vector>

#include "simulation/number_types.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/production.hpp"
#include "ecs/entity.hpp"
#include "mow/sim/bytes.hpp"
#include "mow/sim/hash.hpp"

namespace rts {

// A finished job waiting for the simulation to spawn what it built.
struct CompletedConstruction {
    EntityId queue_entity_id;
    UnitType unit_type;
    FactionId faction_id;
    Fixed x, y;   // the queued target; a site claim is matched to it exactly
    bool is_structure = false;
    uint8_t structure_type = 0;
    uint8_t graded_structure = 0;
};

// Everything the economy remembers between ticks, as plain data.
//
// This is a world resource: it holds all of production's state, and its systems and orders
// (production/, economy/) hold none of their own, so the whole of it can be hashed,
// saved and replayed. Every map is keyed by id and ordered by it, so iterating
// one visits ids in ascending order on every machine. (They used to be
// unordered maps, whose order is the standard library's business.)
struct ProductionState {
    std::map<EntityId, ResourceNode> resource_nodes;
    std::map<EntityId, Extractor> extractors;
    // Never reused: a destroyed site must not free an id another site holds.
    EntityId next_extractor_id = 1000000;
    std::map<EntityId, Storage> storages;
    std::map<EntityId, ProductionLine> production_lines;
    std::map<EntityId, Transport> transports;
    // Faction production lines keyed by faction id.
    std::map<FactionId, EntityId> faction_production_lines;

    int extraction_count = 0;
    int construction_count = 0;
    int transport_count = 0;

    // Remaining unit completions allowed per faction this tick; a faction with
    // no entry is unlimited.
    std::map<FactionId, int> unit_slots;

    // Finished jobs, to be spawned by the simulation.
    std::vector<CompletedConstruction> completed_constructions;
};

// Field-by-field, little-endian, in id order. The same bytes feed the hash.
void write_production_state(mow::sim::ByteWriter& out, const ProductionState& state);
// Replaces `state`. Returns false (leaving it unspecified) on a short or malformed buffer.
bool read_production_state(mow::sim::ByteReader& in, ProductionState& state);
uint64_t hash_production_state(const ProductionState& state);

} // namespace rts
