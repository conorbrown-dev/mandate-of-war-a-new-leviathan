#pragma once

#include <map>
#include <memory>
#include <vector>
#include <queue>

#include "ecs/entity.hpp"
#include "ecs/components/production.hpp"
#include "ecs/components/factions.hpp"
#include "production/production_state.hpp"
#include "simulation/number_types.hpp"
#include "simulation/legacy_single.hpp"

namespace rts {

class Simulation;

// How many ticks of work a job of this many seconds takes, as the old single-precision progress bar
// counted them: 0.05 / seconds added each tick until within 0.0001 of whole. For every time in the
// data that is exactly twenty ticks a second; for a computed or odd time it need not be (451.2
// ticks' worth is done in 452). 0 for a time that is not above nothing: such a job never advances.
// Above an hour the old sum is not reproduced, and the job takes the whole ticks in the time.
std::uint32_t build_ticks(legacy::Single seconds);

class ProductionManager {
public:
    ProductionManager() : own_(std::make_unique<ProductionState>()), state_(*own_) {}
    explicit ProductionManager(ProductionState& state) : state_(state) {}
    
    void add_resource_node(EntityId node_id, const ResourceNode& node);
    void extract_resource(EntityId extractor_id);   // one tick
    
    void add_storage(EntityId storage_id, const Storage& storage);
    // A store whose tactical block (materials, fuel, power) is kept as given; add_storage builds it
    // from the legacy metal and energy fields instead. Refused for a negative capacity.
    bool add_tactical_storage(EntityId storage_id, const Storage& storage);
    // Phase-1 canonical resource access.  This is the authoritative API for
    // new tactical systems; it has no research balance.
    const TacticalResources* tactical_resources(EntityId storage_id) const;
    TacticalResources* tactical_resources(EntityId storage_id);
    bool set_tactical_power(EntityId storage_id, Amount generation_mw, Amount demand_mw);
    void update_storage(EntityId storage_id, Amount metal, Amount energy);
    
    void add_to_queue(EntityId production_line_id, const ConstructionQueueEntry& entry);
    void complete_construction(EntityId entity_id);
    
    void add_production_line(EntityId line_id, const ProductionLine& line);
    
    // Add unit to production queue by type
    void add_unit_to_queue(EntityId production_line_id, FactionId faction_id, UnitType unit_type);
    // Remaining unit completions allowed for a faction this tick. A unit at the
    // head of a queue pauses, spending nothing, while its faction has no slots.
    // Factions with no recorded value are unlimited.
    void set_unit_slots(FactionId faction_id, int slots) { state_.unit_slots[faction_id] = slots; }
    
    void add_transport(EntityId transport_id, const Transport& transport);
    void update_transports();
    
    void update_all();   // one tick
    void reset();

    std::map<EntityId, ResourceNode>& resource_nodes() { return state_.resource_nodes; }
    const std::map<EntityId, ResourceNode>& resource_nodes() const { return state_.resource_nodes; }
    std::map<EntityId, Extractor>& extractors() { return state_.extractors; }
    const std::map<EntityId, Extractor>& extractors() const { return state_.extractors; }
    std::map<EntityId, Storage>& storages() { return state_.storages; }
    const std::map<EntityId, Storage>& storages() const { return state_.storages; }
    std::map<EntityId, ProductionLine>& production_lines() { return state_.production_lines; }
    const std::map<EntityId, ProductionLine>& production_lines() const { return state_.production_lines; }
    std::map<EntityId, Transport>& transports() { return state_.transports; }

    const ProductionState& state() const { return state_; }
    ProductionState& state() { return state_; }

    bool verify_queue_length(EntityId production_line_id, int expected_length);
    
    // Faction-specific methods
    void add_faction_production_line(FactionId faction_id, EntityId line_id);
    bool can_produce_unit(FactionId faction_id, UnitType unit_type);
    bool can_queue_unit(EntityId line, FactionId faction, UnitType type) const;
    bool queue_unit(EntityId line, FactionId faction, UnitType type, Fixed x = Fixed(), Fixed y = Fixed());
    bool can_queue_structure(EntityId line, FactionId faction, uint8_t structure_type,
        Amount earthworks_material = Amount(), Amount earthworks_fuel = Amount(), int earthworks_jobs = 0) const;
    void queue_earthworks(EntityId line, FactionId faction, uint8_t graded_structure, Fixed x, Fixed y,
        Amount material, Amount fuel, legacy::Single seconds);
    bool queue_structure(EntityId line, FactionId faction, uint8_t structure_type, Fixed x = Fixed(), Fixed y = Fixed());
    bool can_queue_requisition(EntityId line, FactionId faction, UnitType type, Fixed x, Fixed y) const;
    bool queue_requisition(EntityId line, FactionId faction, UnitType type, Fixed x, Fixed y);
    EntityId faction_line(FactionId faction) const;
    // The store a faction spends from. It need not share its line's id.
    EntityId faction_storage(FactionId faction) const;
    
    // Economy: deduct resources from faction's production line storage
    bool deduct_faction_resources(FactionId faction, Amount metal, Amount energy);
    Amount get_unit_metal_cost(FactionId faction_id, UnitType unit_type) const;
    std::uint32_t get_build_ticks(UnitType unit_type) const;   // 0 for an unknown or never-built type
    
    
    // Completed constructions since last update
    std::vector<CompletedConstruction>& get_completed_constructions() { return state_.completed_constructions; }
    void clear_completed_constructions() { state_.completed_constructions.clear(); }
    
    int get_extraction_count() const { return state_.extraction_count; }
    int get_construction_count() const { return state_.construction_count; }
    int get_transport_count() const { return state_.transport_count; }
    
    // Extractor lookup/creation for HARVEST command
    bool find_or_create_extractor(Fixed x, Fixed y, EntityId& extractor_id, EntityId& node_id);
    bool destroy_resource_site(Fixed x, Fixed y);
    // The resource site a click at (x, y) means, or INVALID_ENTITY: the nearest within the claim radius.
    EntityId resource_site_at(Fixed x, Fixed y) const;

    // Fuel depots are ENERGY nodes: finite stores, not ground to extract from.
    EntityId fuel_depot_at(Fixed x, Fixed y) const;
    EntityId fuel_depot_holder(EntityId depot_id) const;
    // A depot that is not drawing keeps its stock until someone captures it.
    void assign_fuel_depot(EntityId depot_id, EntityId storage_id, bool drawing);

private:
    // The manager is a system: it keeps no state of its own. It is bound to the world's; one made
    // by itself (as tests do) holds one for itself.
    std::unique_ptr<ProductionState> own_;
    ProductionState& state_;

    void update_extractors();
    void update_construction_queues();
};

} // namespace rts
