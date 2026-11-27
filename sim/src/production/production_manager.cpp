#include "simulation/coord.hpp"
#include "production/production_manager.hpp"
#include "util/host_io.hpp"
#include <algorithm>
#include <bit>
#include "ecs/components/factions.hpp"
#include "simulation/structure_sites.hpp"
#include "simulation/fuel_supply.hpp"
#include "simulation/motion_math.hpp"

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

namespace {
// Unit data still holds its build time as a float; this is the seam. (Not a number: never built.)
std::uint32_t unit_build_ticks(const UnitPrototype& prototype) {
    const auto seconds = legacy::Single::from_bits(std::bit_cast<std::uint32_t>(prototype.build_time_seconds));
    return seconds ? build_ticks(*seconds) : 0u;
}

// A resource site is picked within this distance of the click; a click this near an extractor means it.
constexpr Fixed kClaimRadius = Fixed::from_int(8);
constexpr Fixed kExtractorTolerance = Fixed::from_int(5);

constexpr Amount structure_metal_cost(uint8_t structure_type) {
    switch (structure_type) {
        case 0: return Amount::from_int(300);
        case 1: return Amount::from_int(450);
        case 2: return Amount::from_int(600);
        case 3: return Amount::from_int(380);
        default: return Amount::zero();
    }
}

// A unit's price with its faction's discount or surcharge.
Amount discounted_price(FactionId faction, const UnitPrototype& prototype) {
    const auto& data = get_faction_start_data();
    const auto found = data.find(faction);
    const Amount list = to_amount(prototype.material_cost);
    return found == data.end() ? list : list + mow::sim::product(list, found->second.unit_cost_discount);
}

// What a unit costs to order: its list price, and the Materials to fly it in if it needs a runway.
Amount order_price(const UnitPrototype& prototype) {
    const Amount ferry = prototype.is_aircraft && prototype.requires_runway ? to_amount(prototype.operational_material) : Amount::zero();
    return to_amount(prototype.material_cost) + ferry;
}


// 20, 28, 36 and 24 seconds.
constexpr uint32_t structure_build_ticks(uint8_t structure_type) {
    switch (structure_type) {
        case 0: return 400;
        case 1: return 560;
        case 2: return 720;
        case 3: return 480;
        default: return 0;
    }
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
} // namespace

void ProductionManager::add_unit_to_queue(EntityId production_line_id, FactionId faction_id, UnitType unit_type) {
    const auto& prototypes = get_unit_prototypes();
    auto it = prototypes.find(unit_type);
    if (it == prototypes.end()) {
        log_message("Unknown unit type: %d\n", static_cast<int>(unit_type));
        return;
    }
    
    const Amount material_cost = discounted_price(faction_id, it->second);
    
    ConstructionQueueEntry entry{};
    entry.entity_id = NULL_ENTITY;  // Will be assigned when unit is spawned
    entry.type = ConstructionQueueEntry::Type::UNIT;
    entry.unit_type = unit_type;
    entry.faction_id = faction_id;
    entry.total_cost_metal = material_cost;
    entry.pays_as_built = true;
    entry.total_ticks = unit_build_ticks(it->second);
    entry.completed = false;
    
    add_to_queue(production_line_id, entry);
}

void ProductionManager::add_resource_node(EntityId node_id, const ResourceNode& node) {
    state_.resource_nodes[node_id] = node;
}

void ProductionManager::extract_resource(EntityId extractor_id) {
    auto found = state_.extractors.find(extractor_id);
    if (found == state_.extractors.end()) return;
    auto& extractor = found->second;
    auto node_it = state_.resource_nodes.find(extractor.resource_node_id);
    if (!extractor.active || node_it == state_.resource_nodes.end() ||
        extractor.extraction_rate <= Amount::zero()) return;
    auto& node = node_it->second;
    if (node.depleted) return;
    Amount amount = mow::sim::min(node.amount, extractor.extraction_rate);
    auto storage = state_.storages.find(extractor.storage_id);
    Amount* balance = nullptr;
    if (storage != state_.storages.end()) {
        Amount capacity;
        switch (node.type) {
            case ResourceNode::Type::METAL:
                balance = &storage->second.tactical.materials.current;
                capacity = storage->second.tactical.materials.max;
                break;
            case ResourceNode::Type::ENERGY:
                balance = &storage->second.tactical.fuel.current;
                capacity = storage->second.tactical.fuel.capacity;
                break;
        }
        amount = mow::sim::min(amount, mow::sim::max(Amount::zero(), capacity - *balance));
    }
    if (amount <= Amount::zero()) return;
    if (balance) *balance += amount;
    if (storage != state_.storages.end() && node.type == ResourceNode::Type::METAL)
        storage->second.metal_storage = storage->second.tactical.materials.current;
    if (storage != state_.storages.end() && node.type == ResourceNode::Type::ENERGY)
        storage->second.energy_storage = storage->second.tactical.fuel.current;
    node.amount -= amount;
    node.depleted = node.amount <= Amount::zero();
    ++state_.extraction_count;
}

void ProductionManager::add_storage(EntityId storage_id, const Storage& storage) {
    Storage migrated = storage;
    // TEMPORARY Phase-1 bridge: legacy content creates Energy wallets.  They
    // are not Power; preserve them solely for old queues while exposing a
    // capacity-based Power state to new code. Remove in Phase 2.
    migrated.tactical.materials = {storage.metal_storage, storage.metal_capacity, Amount::zero()};
    migrated.tactical.fuel = {Amount::zero(), storage.energy_capacity};
    migrated.tactical.power = {};
    state_.storages[storage_id] = migrated;
}

bool ProductionManager::add_tactical_storage(EntityId storage_id, const Storage& storage) {
    if (storage.tactical.materials.max < Amount::zero() || storage.tactical.fuel.capacity < Amount::zero()) return false;
    state_.storages[storage_id] = storage;
    return true;
}

const TacticalResources* ProductionManager::tactical_resources(EntityId storage_id) const {
    const auto it = state_.storages.find(storage_id);
    return it == state_.storages.end() ? nullptr : &it->second.tactical;
}

TacticalResources* ProductionManager::tactical_resources(EntityId storage_id) {
    const auto it = state_.storages.find(storage_id);
    return it == state_.storages.end() ? nullptr : &it->second.tactical;
}

bool ProductionManager::set_tactical_power(EntityId storage_id, Amount generation_mw, Amount demand_mw) {
    if (generation_mw < Amount::zero() || demand_mw < Amount::zero()) return false;
    auto* resources = tactical_resources(storage_id);
    if (!resources) return false;
    resources->power = {generation_mw, demand_mw};
    return true;
}

void ProductionManager::update_storage(EntityId storage_id, Amount metal, Amount energy) {
    auto it = state_.storages.find(storage_id);
    if (it != state_.storages.end()) {
        it->second.tactical.materials.current = mow::sim::clamp(it->second.tactical.materials.current + metal, Amount::zero(), it->second.tactical.materials.max);
        it->second.tactical.fuel.current = mow::sim::clamp(it->second.tactical.fuel.current + energy, Amount::zero(), it->second.tactical.fuel.capacity);
        it->second.metal_storage = it->second.tactical.materials.current;
        it->second.energy_storage = it->second.tactical.fuel.current;
    }
}

void ProductionManager::add_to_queue(EntityId production_line_id, const ConstructionQueueEntry& entry) {
    auto it = state_.production_lines.find(production_line_id);
    if (it != state_.production_lines.end()) {
        it->second.queue.push(entry);
    }
}

void ProductionManager::complete_construction(EntityId entity_id) {
    state_.construction_count++;
}

void ProductionManager::add_production_line(EntityId line_id, const ProductionLine& line) {
    state_.production_lines[line_id] = line;
}

void ProductionManager::add_transport(EntityId transport_id, const Transport& transport) {
    state_.transports[transport_id] = transport;
}

void ProductionManager::update_transports() {
    
    for (auto& [id, transport] : state_.transports) {
        (void)id;
        state_.transport_count++;
    }
}

void ProductionManager::update_extractors() {
    std::vector<EntityId> ids;
    for (const auto& [id, extractor] : state_.extractors) ids.push_back(id);
    std::sort(ids.begin(), ids.end());   // total-order: ids are unique
    for (auto id : ids) extract_resource(id);
}

void ProductionManager::update_construction_queues() {
    std::vector<EntityId> ids;
    for (const auto& [id, line] : state_.production_lines) ids.push_back(id);
    std::sort(ids.begin(), ids.end());   // total-order: ids are unique
    for (auto id : ids) {
        auto& line = state_.production_lines.at(id);
        line.active_jobs = 0;
        if (line.queue.empty()) continue;
        auto& entry = line.queue.front();
        auto storage = state_.storages.find(line.storage_id);
        if (storage == state_.storages.end() || entry.total_ticks == 0) continue;
        const bool is_unit = entry.type == ConstructionQueueEntry::Type::UNIT;
        const auto slots = state_.unit_slots.find(entry.faction_id);
        if (is_unit && slots != state_.unit_slots.end() && slots->second <= 0) continue;
        const std::uint32_t after = entry.done_ticks + 1;
        const bool finishes = after >= entry.total_ticks;
        Amount metal, fuel;
        if (entry.pays_as_built) {
            // By now the job has cost this share of its price, rounded down to a millionth, and all
            // of it when it finishes, so the charges add up to exactly the price.
            const auto owed = [&](Amount price) { return mow::sim::share(price, after, entry.total_ticks); };
            metal = owed(entry.total_cost_metal) - entry.paid_metal;
            fuel = owed(entry.total_cost_fuel) - entry.paid_fuel;
        }
        auto& funds = storage->second;
        if (funds.tactical.materials.current < metal || funds.tactical.fuel.current < fuel) continue;
        funds.tactical.materials.current -= metal;
        funds.metal_storage = funds.tactical.materials.current;
        if (fuel > Amount::zero()) {
            funds.tactical.fuel.current -= fuel;
            funds.energy_storage = funds.tactical.fuel.current;
        }
        entry.paid_metal += metal;
        entry.paid_fuel += fuel;
        entry.done_ticks = after;
        line.active_jobs = 1;
        if (finishes) {
            state_.completed_constructions.push_back({entry.entity_id, entry.unit_type, entry.faction_id, entry.target_x, entry.target_y,
                entry.type == ConstructionQueueEntry::Type::BUILDING, entry.structure_type, entry.graded_structure});
            if (is_unit && slots != state_.unit_slots.end()) --slots->second;
            line.queue.pop(); // no reference to the popped entry may survive
            ++state_.construction_count;
        }
    }
}

void ProductionManager::update_all() {
    update_extractors();
    update_construction_queues();
    update_transports();
}

bool ProductionManager::find_or_create_extractor(Fixed x, Fixed y, EntityId& extractor_id, EntityId& node_id) {
    for (const auto& [eid, ext] : state_.extractors) {
        if (motion::within(ext.x - x, ext.y - y, kExtractorTolerance)) {
            extractor_id = eid;
            node_id = ext.resource_node_id;
            return true;
        }
    }

    // Create new extractor
    if (state_.resource_nodes.empty()) {
        return false;
    }

    // Find nearest node; of two equally near, the lower id.
    Fixed best_dx, best_dy;
    EntityId nearest_node = INVALID_ENTITY;
    for (const auto& [nid, node] : state_.resource_nodes) {
        const Fixed dx = node.x - x, dy = node.y - y;
        if (nearest_node == INVALID_ENTITY || motion::squared_less(dx, dy, best_dx, best_dy)) {
            best_dx = dx;
            best_dy = dy;
            nearest_node = nid;
        }
    }
    // A harvest order must target a real field site; do not let a click
    // anywhere on the map silently bind to the nearest resource node.
    if (nearest_node == INVALID_ENTITY || !motion::within(best_dx, best_dy, kClaimRadius)) return false;

    const auto new_id = state_.next_extractor_id++;
    const auto& node = state_.resource_nodes.at(nearest_node);
    state_.extractors[new_id] = {node.x, node.y, nearest_node, Amount::one(), 0u, true, INVALID_ENTITY};
    extractor_id = new_id;
    node_id = nearest_node;
    return true;
}

EntityId ProductionManager::fuel_depot_at(Fixed x, Fixed y) const {
    // The nearest depot within the claim radius; of two equally near, the lower id.
    EntityId nearest = INVALID_ENTITY;
    Fixed best_dx, best_dy;
    for (const auto& [node_id, node] : state_.resource_nodes) {
        if (node.type != ResourceNode::Type::ENERGY) continue;
        const Fixed dx = node.x - x, dy = node.y - y;
        if (!motion::within(dx, dy, kClaimRadius)) continue;
        if (nearest == INVALID_ENTITY || motion::squared_less(dx, dy, best_dx, best_dy)) {
            best_dx = dx;
            best_dy = dy;
            nearest = node_id;
        }
    }
    return nearest;
}

EntityId ProductionManager::fuel_depot_holder(EntityId depot_id) const {
    for (const auto& [id, extractor] : state_.extractors) {
        if (extractor.resource_node_id == depot_id) return extractor.storage_id;
    }
    return INVALID_ENTITY;
}

void ProductionManager::assign_fuel_depot(EntityId depot_id, EntityId storage_id, bool drawing) {
    const auto depot = state_.resource_nodes.find(depot_id);
    if (depot == state_.resource_nodes.end()) return;
    for (auto& [id, extractor] : state_.extractors) {
        if (extractor.resource_node_id != depot_id) continue;
        extractor.storage_id = storage_id;
        extractor.active = drawing;
        return;
    }
    const auto new_id = state_.next_extractor_id++;
    state_.extractors[new_id] = {depot->second.x, depot->second.y, depot_id, kFuelDepotDrawPerTick, 0u, drawing, storage_id};
}

EntityId ProductionManager::resource_site_at(Fixed x, Fixed y) const {
    // The nearest site within the claim radius; of two equally near, the higher id.
    EntityId nearest_node = INVALID_ENTITY;
    Fixed best_dx, best_dy;
    for (const auto& [node_id, node] : state_.resource_nodes) {
        const Fixed dx = node.x - x, dy = node.y - y;
        if (!motion::within(dx, dy, kClaimRadius)) continue;
        if (nearest_node == INVALID_ENTITY || !motion::squared_less(best_dx, best_dy, dx, dy)) {
            best_dx = dx;
            best_dy = dy;
            nearest_node = node_id;
        }
    }
    return nearest_node;
}

bool ProductionManager::destroy_resource_site(Fixed x, Fixed y) {
    const EntityId nearest_node = resource_site_at(x, y);
    if (nearest_node == INVALID_ENTITY) return false;
    for (auto it = state_.extractors.begin(); it != state_.extractors.end();) {
        if (it->second.resource_node_id == nearest_node) it = state_.extractors.erase(it);
        else ++it;
    }
    state_.resource_nodes.erase(nearest_node);
    return true;
}

bool ProductionManager::verify_queue_length(EntityId production_line_id, int expected_length) {
    auto it = state_.production_lines.find(production_line_id);
    if (it == state_.production_lines.end()) {
        return false;
    }
    return static_cast<int>(it->second.queue.size()) == expected_length;
}

void ProductionManager::reset() {
    state_.resource_nodes.clear();
    state_.extractors.clear();
    state_.next_extractor_id = 1000000;
    state_.storages.clear();
    state_.production_lines.clear();
    state_.transports.clear();
    state_.extraction_count = 0;
    state_.construction_count = 0;
    state_.transport_count = 0;
    state_.faction_production_lines.clear();
    state_.completed_constructions.clear();
}


void ProductionManager::add_faction_production_line(FactionId faction_id, EntityId line_id) {
    state_.faction_production_lines[faction_id] = line_id;
}

bool ProductionManager::can_produce_unit(FactionId faction_id, UnitType unit_type) {
    const auto& prototypes = get_unit_prototypes();
    auto it = prototypes.find(unit_type);
    if (it == prototypes.end()) {
        return false;
    }
    
    if (it->second.faction != faction_id) {
        return false;
    }
    
    // Research prerequisites are strategic-authorization metadata. Until that
    // system exists, they must not block tactical content acquisition.
    return true;
}

Amount ProductionManager::get_unit_metal_cost(FactionId faction_id, UnitType unit_type) const {
    const auto& prototypes = get_unit_prototypes();
    auto it = prototypes.find(unit_type);
    if (it == prototypes.end()) {
        return Amount::zero();
    }
    
    return discounted_price(faction_id, it->second);
}

bool ProductionManager::deduct_faction_resources(FactionId faction, Amount metal, Amount energy) {
    auto line_it = state_.production_lines.find(faction_line(faction));
    if (line_it == state_.production_lines.end()) return false;
    
    auto storage_it = state_.storages.find(line_it->second.storage_id);
    if (storage_it == state_.storages.end()) return false;
    
    auto& funds = storage_it->second;
    if (funds.tactical.materials.current < metal) return false;
    funds.tactical.materials.current -= metal;
    funds.metal_storage = funds.tactical.materials.current;
    (void)energy; // temporary signature bridge; Power is not spent.
    return true;
}

std::uint32_t ProductionManager::get_build_ticks(UnitType unit_type) const {
    const auto found = get_unit_prototypes().find(unit_type);
    return found == get_unit_prototypes().end() ? 0u : unit_build_ticks(found->second);
}


EntityId ProductionManager::faction_line(FactionId faction) const {
    auto it = state_.faction_production_lines.find(faction);
    return it == state_.faction_production_lines.end() ? INVALID_ENTITY : it->second;
}
EntityId ProductionManager::faction_storage(FactionId faction) const {
    const auto line = state_.production_lines.find(faction_line(faction));
    return line == state_.production_lines.end() ? INVALID_ENTITY : line->second.storage_id;
}

bool ProductionManager::can_queue_unit(EntityId line_id, FactionId faction, UnitType type) const {
    auto line = state_.production_lines.find(line_id);
    auto proto = get_unit_prototypes().find(type);
    if (faction_line(faction) != line_id || line == state_.production_lines.end() ||
        proto == get_unit_prototypes().end() || proto->second.faction != faction || proto->second.cargo_transport ||
        line->second.queue.size() >= static_cast<size_t>(line->second.max_jobs)) return false;
    // Strategic authorization is a later migration. Tactical acquisition must
    // not use Research-project completion as a currency-like availability gate.
    auto storage = state_.storages.find(line->second.storage_id);
    if (storage == state_.storages.end()) return false;
    const auto& funds = storage->second;
    return funds.tactical.materials.current >= order_price(proto->second);
}
bool ProductionManager::queue_unit(EntityId line_id, FactionId faction, UnitType type, Fixed x, Fixed y) {
    if (!can_queue_unit(line_id, faction, type)) return false;
    const auto& p = get_unit_prototypes().at(type);
    auto& line = state_.production_lines.at(line_id);
    auto& funds = state_.storages.at(line.storage_id);
    // Reserve full build costs once.
    funds.tactical.materials.current -= order_price(p);
    funds.metal_storage = funds.tactical.materials.current;
    ConstructionQueueEntry entry{};
    entry.type = ConstructionQueueEntry::Type::UNIT;
    entry.unit_type = type; entry.faction_id = faction;
    entry.total_cost_metal = order_price(p);
    entry.total_ticks = unit_build_ticks(p);
    entry.target_x = x; entry.target_y = y;
    line.queue.push(entry);
    return true;
}
bool ProductionManager::can_queue_structure(EntityId line_id, FactionId faction, uint8_t structure_type,
    Amount earthworks_material, Amount earthworks_fuel, int earthworks_jobs) const {
    if (structure_type > 3 || faction_line(faction) != line_id) return false;
    auto line = state_.production_lines.find(line_id);
    if (line == state_.production_lines.end() ||
        line->second.queue.size() + static_cast<size_t>(earthworks_jobs) >= static_cast<size_t>(line->second.max_jobs)) return false;
    auto storage = state_.storages.find(line->second.storage_id);
    if (storage == state_.storages.end()) return false;
    const Amount metal = structure_metal_cost(structure_type) + earthworks_material;
    const auto& funds = storage->second;
    return funds.tactical.materials.current >= metal && funds.tactical.fuel.current >= earthworks_fuel;
}
void ProductionManager::queue_earthworks(EntityId line_id, FactionId faction, uint8_t graded_structure, Fixed x, Fixed y,
    Amount material, Amount fuel, legacy::Single seconds) {
    auto& line = state_.production_lines.at(line_id);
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
bool ProductionManager::queue_structure(EntityId line_id, FactionId faction, uint8_t structure_type, Fixed x, Fixed y) {
    if (!can_queue_structure(line_id, faction, structure_type)) return false;
    auto& line = state_.production_lines.at(line_id);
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
bool ProductionManager::can_queue_requisition(EntityId line_id, FactionId faction, UnitType type, Fixed x, Fixed y) const {
    (void)x; (void)y;
    if (faction_line(faction) != line_id) return false;
    auto line = state_.production_lines.find(line_id);
    if (line == state_.production_lines.end() || line->second.queue.size() >= static_cast<size_t>(line->second.max_jobs)) return false;
    auto proto = get_unit_prototypes().find(type);
    if (proto == get_unit_prototypes().end() || proto->second.faction != faction) return false;
    auto storage = state_.storages.find(line->second.storage_id);
    if (storage == state_.storages.end()) return false;
    const auto& funds = storage->second;
    return funds.tactical.materials.current >= order_price(proto->second);
}
bool ProductionManager::queue_requisition(EntityId line_id, FactionId faction, UnitType type, Fixed x, Fixed y) {
    if (!can_queue_requisition(line_id, faction, type, x, y)) return false;
    auto& line = state_.production_lines.at(line_id);
    auto& funds = state_.storages.at(line.storage_id);
    const auto& p = get_unit_prototypes().at(type);
    funds.tactical.materials.current -= order_price(p);
    funds.metal_storage = funds.tactical.materials.current;
    ConstructionQueueEntry entry{};
    entry.type = ConstructionQueueEntry::Type::UNIT;
    entry.unit_type = type;
    entry.faction_id = faction;
    entry.total_cost_metal = order_price(p);
    entry.total_ticks = unit_build_ticks(p);
    entry.target_x = x;
    entry.target_y = y;
    line.queue.push(entry);
    return true;
}

} // namespace rts
