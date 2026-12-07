#include "production/queue_orders.hpp"
#include "units/unit_groups.hpp"

#include <algorithm>

#include "ecs/components/factions.hpp"
#include "simulation/structure_sites.hpp"
#include "util/host_io.hpp"

namespace rts {

std::uint32_t build_ticks(legacy::Single seconds) {
    using legacy::Single;
    if (seconds <= Single()) return 0;
    if (seconds > Single::from_int(3600)) {
        const std::int64_t ticks = (seconds * Single::from_int(20)).to_fixed().floor_int();
        return static_cast<std::uint32_t>(std::min<std::int64_t>(ticks, 0xFFFFFFFFll));
    }
    // At most about 72,000 steps, each of which moves the bar.
    const Single whole = Single::from_int(1);
    const Single done = whole - Single::from_ratio(1, 10000);
    const Single step = Single::from_ratio(1, 20) / seconds;
    Single progress;
    for (std::uint32_t tick = 1;; ++tick) {
        const Single left = whole - progress;
        const Single after = progress + (left < step ? left : step);
        if (after >= done) return tick;
        progress = after;
    }
}

}  // namespace rts

namespace rts::construction {

namespace {
Amount structure_metal_cost(uint8_t structure_type) {
    const StructureKindRules* kind = structure_kind(structure_type);
    return kind ? kind->metal_cost : Amount::zero();
}

// A unit's price with its faction's discount or surcharge.
Amount discounted_price(FactionId faction, const UnitPrototype& prototype) {
    const auto& data = get_faction_start_data();
    const auto found = data.find(faction);
    const Amount list = prototype.material_cost;
    return found == data.end() ? list : list + mow::sim::product(list, found->second.unit_cost_discount);
}

// What a unit costs to order: its list price, and the Materials to fly it in if it needs a runway.
// One order: its whole group (units/unit_groups.hpp), each member at the unit's price.
Amount order_price(const UnitPrototype& prototype) {
    const Amount ferry = prototype.is_aircraft && prototype.requires_runway ? prototype.operational_material : Amount::zero();
    return (prototype.material_cost + ferry) * units::group_size(prototype);
}


std::uint32_t structure_build_ticks(uint8_t structure_type) {
    const StructureKindRules* kind = structure_kind(structure_type);
    return kind ? kind->build_ticks : 0;
}

const char* structure_display_name(uint8_t structure_type) {
    switch (structure_type) {
        case 0: return "FORWARD OUTPOST";
        case 1: return "RADAR MAST";
        case 2: return "AIRFIELD";
        case 3: return "FLOODLIGHT";
        default: return "UNKNOWN STRUCTURE";
    }
}
}  // namespace

EntityId faction_line(const ProductionState& state, FactionId faction) {
    auto it = state.faction_production_lines.find(faction);
    return it == state.faction_production_lines.end() ? INVALID_ENTITY : it->second;
}

EntityId faction_storage(const ProductionState& state, FactionId faction) {
    const auto line = state.production_lines.find(faction_line(state, faction));
    return line == state.production_lines.end() ? INVALID_ENTITY : line->second.storage_id;
}

Amount unit_metal_cost(FactionId faction_id, UnitType unit_type) {
    const auto& prototypes = get_unit_prototypes();
    auto it = prototypes.find(unit_type);
    if (it == prototypes.end()) {
        return Amount::zero();
    }
    
    // One order: its whole group, each member at the unit's price.
    return discounted_price(faction_id, it->second) * units::group_size(it->second);
}

std::uint32_t unit_build_ticks(UnitType unit_type) {
    const auto found = get_unit_prototypes().find(unit_type);
    return found == get_unit_prototypes().end() ? 0u : build_ticks(found->second.build_time_seconds);
}

void add_to_queue(ProductionState& state, EntityId production_line_id, const ConstructionQueueEntry& entry) {
    auto it = state.production_lines.find(production_line_id);
    if (it != state.production_lines.end()) {
        it->second.queue.push(entry);
    }
}

bool deduct_faction_resources(ProductionState& state, FactionId faction, Amount metal, Amount energy) {
    auto line_it = state.production_lines.find(faction_line(state, faction));
    if (line_it == state.production_lines.end()) return false;
    
    auto storage_it = state.storages.find(line_it->second.storage_id);
    if (storage_it == state.storages.end()) return false;
    
    auto& funds = storage_it->second;
    if (funds.tactical.materials.current < metal) return false;
    funds.tactical.materials.current -= metal;
    funds.metal_storage = funds.tactical.materials.current;
    (void)energy; // temporary signature bridge; Power is not spent.
    return true;
}

bool can_queue_unit(const ProductionState& state, EntityId line_id, FactionId faction, UnitType type) {
    auto line = state.production_lines.find(line_id);
    auto proto = get_unit_prototypes().find(type);
    if (faction_line(state, faction) != line_id || line == state.production_lines.end() ||
        proto == get_unit_prototypes().end() || proto->second.faction != faction || proto->second.cargo_transport ||
        line->second.queue.size() >= static_cast<size_t>(line->second.max_jobs)) return false;
    // Strategic authorization is a later migration. Tactical acquisition must
    // not use Research-project completion as a currency-like availability gate.
    auto storage = state.storages.find(line->second.storage_id);
    if (storage == state.storages.end()) return false;
    const auto& funds = storage->second;
    return funds.tactical.materials.current >= order_price(proto->second);
}

bool queue_unit(ProductionState& state, EntityId line_id, FactionId faction, UnitType type, Fixed x, Fixed y) {
    if (!can_queue_unit(state, line_id, faction, type)) return false;
    const auto& p = get_unit_prototypes().at(type);
    auto& line = state.production_lines.at(line_id);
    auto& funds = state.storages.at(line.storage_id);
    // Reserve full build costs once.
    funds.tactical.materials.current -= order_price(p);
    funds.metal_storage = funds.tactical.materials.current;
    ConstructionQueueEntry entry{};
    entry.type = ConstructionQueueEntry::Type::UNIT;
    entry.unit_type = type; entry.faction_id = faction;
    entry.total_cost_metal = order_price(p);
    entry.total_ticks = build_ticks(p.build_time_seconds);
    entry.target_x = x; entry.target_y = y;
    line.queue.push(entry);
    return true;
}

bool can_queue_structure(const ProductionState& state, EntityId line_id, FactionId faction, uint8_t structure_type,
    Amount earthworks_material, Amount earthworks_fuel, int earthworks_jobs) {
    if (structure_type > 3 || faction_line(state, faction) != line_id) return false;
    auto line = state.production_lines.find(line_id);
    if (line == state.production_lines.end() ||
        line->second.queue.size() + static_cast<size_t>(earthworks_jobs) >= static_cast<size_t>(line->second.max_jobs)) return false;
    auto storage = state.storages.find(line->second.storage_id);
    if (storage == state.storages.end()) return false;
    const Amount metal = structure_metal_cost(structure_type) + earthworks_material;
    const auto& funds = storage->second;
    return funds.tactical.materials.current >= metal && funds.tactical.fuel.current >= earthworks_fuel;
}

void queue_earthworks(ProductionState& state, EntityId line_id, FactionId faction, uint8_t graded_structure, Fixed x, Fixed y,
    Amount material, Amount fuel, legacy::Single seconds) {
    auto& line = state.production_lines.at(line_id);
    ConstructionQueueEntry entry{};
    entry.type = ConstructionQueueEntry::Type::BUILDING;
    entry.unit_type = static_cast<UnitType>(0);
    entry.faction_id = faction;
    entry.structure_type = EARTHWORKS_JOB;
    entry.graded_structure = graded_structure;
    entry.display_name = "EARTHWORKS";
    entry.total_cost_metal = material;
    entry.total_ticks = build_ticks(seconds);
    entry.total_cost_fuel = fuel;
    entry.pays_as_built = true;
    entry.target_x = x; entry.target_y = y;
    line.queue.push(std::move(entry));
}

bool queue_structure(ProductionState& state, EntityId line_id, FactionId faction, uint8_t structure_type, Fixed x, Fixed y) {
    if (!can_queue_structure(state, line_id, faction, structure_type)) return false;
    auto& line = state.production_lines.at(line_id);
    const Amount metal = structure_metal_cost(structure_type);
    ConstructionQueueEntry entry{};
    entry.type = ConstructionQueueEntry::Type::BUILDING;
    entry.unit_type = static_cast<UnitType>(0);
    entry.faction_id = faction;
    entry.structure_type = structure_type;
    entry.display_name = structure_display_name(structure_type);
    entry.total_cost_metal = metal;
    entry.total_ticks = structure_build_ticks(structure_type);
    entry.pays_as_built = true;
    entry.target_x = x; entry.target_y = y;
    line.queue.push(std::move(entry));
    return true;
}

bool can_queue_requisition(const ProductionState& state, EntityId line_id, FactionId faction, UnitType type, Fixed x, Fixed y) {
    (void)x; (void)y;
    if (faction_line(state, faction) != line_id) return false;
    auto line = state.production_lines.find(line_id);
    if (line == state.production_lines.end() || line->second.queue.size() >= static_cast<size_t>(line->second.max_jobs)) return false;
    auto proto = get_unit_prototypes().find(type);
    if (proto == get_unit_prototypes().end() || proto->second.faction != faction) return false;
    auto storage = state.storages.find(line->second.storage_id);
    if (storage == state.storages.end()) return false;
    const auto& funds = storage->second;
    return funds.tactical.materials.current >= order_price(proto->second);
}

bool queue_requisition(ProductionState& state, EntityId line_id, FactionId faction, UnitType type, Fixed x, Fixed y) {
    if (!can_queue_requisition(state, line_id, faction, type, x, y)) return false;
    auto& line = state.production_lines.at(line_id);
    auto& funds = state.storages.at(line.storage_id);
    const auto& p = get_unit_prototypes().at(type);
    funds.tactical.materials.current -= order_price(p);
    funds.metal_storage = funds.tactical.materials.current;
    ConstructionQueueEntry entry{};
    entry.type = ConstructionQueueEntry::Type::UNIT;
    entry.unit_type = type;
    entry.faction_id = faction;
    entry.total_cost_metal = order_price(p);
    entry.total_ticks = build_ticks(p.build_time_seconds);
    entry.target_x = x;
    entry.target_y = y;
    line.queue.push(entry);
    return true;
}

}  // namespace rts::construction
