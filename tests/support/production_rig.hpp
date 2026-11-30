#pragma once
// A TEST FIXTURE: production's and the economy's functions with the state they take kept beside
// them. It decides nothing; each member passes its state to the rule of the same name. One made by
// itself holds its own state; one made for a match works on the match's.

#include <map>
#include <memory>
#include <vector>

#include "production/production.hpp"
#include "production/production_system.hpp"

namespace rts {

class ProductionRig {
public:
    ProductionRig() : own_(std::make_unique<ProductionState>()), state_(own_.get()) {}
    explicit ProductionRig(ProductionState& state) : state_(&state) {}

    ProductionState& state() const { return *state_; }
    std::map<EntityId, ResourceNode>& resource_nodes() const { return state_->resource_nodes; }
    std::map<EntityId, Extractor>& extractors() const { return state_->extractors; }
    std::map<EntityId, Storage>& storages() const { return state_->storages; }
    std::map<EntityId, ProductionLine>& production_lines() const { return state_->production_lines; }
    std::vector<CompletedConstruction>& get_completed_constructions() const { return state_->completed_constructions; }
    void clear_completed_constructions() { state_->completed_constructions.clear(); }
    int get_extraction_count() const { return state_->extraction_count; }
    int get_construction_count() const { return state_->construction_count; }
    int get_transport_count() const { return state_->transport_count; }
    void set_unit_slots(FactionId faction, int slots) { state_->unit_slots[faction] = slots; }

    // One tick, as the production systems do it.
    void extract_resource(EntityId extractor) { construction::extract_resource(*state_, extractor); }
    void update_transports() { construction::count_transports(*state_); }
    void update_all() { construction::production_system(*state_); }

    void add_resource_node(EntityId id, const ResourceNode& node) { economy::add_resource_node(*state_, id, node); }
    void add_storage(EntityId id, const Storage& storage) { economy::add_storage(*state_, id, storage); }
    bool add_tactical_storage(EntityId id, const Storage& storage) {
        return economy::add_tactical_storage(*state_, id, storage);
    }
    TacticalResources* tactical_resources(EntityId id) const { return economy::tactical_resources(*state_, id); }
    bool set_tactical_power(EntityId id, Amount generation, Amount demand) {
        return economy::set_tactical_power(*state_, id, generation, demand);
    }
    void update_storage(EntityId id, Amount metal, Amount energy) {
        economy::update_storage(*state_, id, metal, energy);
    }
    void add_production_line(EntityId id, const ProductionLine& line) {
        economy::add_production_line(*state_, id, line);
    }
    void add_faction_production_line(FactionId faction, EntityId line) {
        economy::add_faction_production_line(*state_, faction, line);
    }
    void add_transport(EntityId id, const Transport& transport) { state_->transports[id] = transport; }

    void add_to_queue(EntityId line, const ConstructionQueueEntry& entry) {
        construction::add_to_queue(*state_, line, entry);
    }
    EntityId faction_line(FactionId faction) const { return construction::faction_line(*state_, faction); }
    EntityId faction_storage(FactionId faction) const { return construction::faction_storage(*state_, faction); }
    Amount get_unit_metal_cost(FactionId faction, UnitType type) const {
        return construction::unit_metal_cost(faction, type);
    }
    std::uint32_t get_build_ticks(UnitType type) const { return construction::unit_build_ticks(type); }
    bool deduct_faction_resources(FactionId faction, Amount metal, Amount energy) {
        return construction::deduct_faction_resources(*state_, faction, metal, energy);
    }
    bool can_queue_unit(EntityId line, FactionId faction, UnitType type) const {
        return construction::can_queue_unit(*state_, line, faction, type);
    }
    bool queue_unit(EntityId line, FactionId faction, UnitType type, Fixed x = Fixed(), Fixed y = Fixed()) {
        return construction::queue_unit(*state_, line, faction, type, x, y);
    }
    bool can_queue_structure(EntityId line, FactionId faction, std::uint8_t structure, Amount material = Amount(),
                             Amount fuel = Amount(), int jobs = 0) const {
        return construction::can_queue_structure(*state_, line, faction, structure, material, fuel, jobs);
    }
    void queue_earthworks(EntityId line, FactionId faction, std::uint8_t graded, Fixed x, Fixed y, Amount material,
                          Amount fuel, legacy::Single seconds) {
        construction::queue_earthworks(*state_, line, faction, graded, x, y, material, fuel, seconds);
    }
    bool queue_structure(EntityId line, FactionId faction, std::uint8_t structure, Fixed x = Fixed(),
                         Fixed y = Fixed()) {
        return construction::queue_structure(*state_, line, faction, structure, x, y);
    }
    bool can_queue_requisition(EntityId line, FactionId faction, UnitType type, Fixed x, Fixed y) const {
        return construction::can_queue_requisition(*state_, line, faction, type, x, y);
    }
    bool queue_requisition(EntityId line, FactionId faction, UnitType type, Fixed x, Fixed y) {
        return construction::queue_requisition(*state_, line, faction, type, x, y);
    }

    bool find_or_create_extractor(Fixed x, Fixed y, EntityId& extractor, EntityId& node) {
        return economy::find_or_create_extractor(*state_, x, y, extractor, node);
    }
    bool destroy_resource_site(Fixed x, Fixed y) { return economy::remove_resource_site(*state_, x, y); }
    EntityId resource_site_at(Fixed x, Fixed y) const { return economy::resource_site_at(*state_, x, y); }
    EntityId fuel_depot_at(Fixed x, Fixed y) const { return economy::fuel_depot_at(*state_, x, y); }
    EntityId fuel_depot_holder(EntityId depot) const { return economy::fuel_depot_holder(*state_, depot); }
    void assign_fuel_depot(EntityId depot, EntityId storage, bool drawing) {
        economy::connect_depot(*state_, depot, storage, drawing);
    }

    // Shorthands only tests use.
    void add_unit_to_queue(EntityId line, FactionId faction, UnitType type) {
        const auto found = get_unit_prototypes().find(type);
        if (found == get_unit_prototypes().end()) return;
        ConstructionQueueEntry entry{};
        entry.entity_id = NULL_ENTITY;
        entry.type = ConstructionQueueEntry::Type::UNIT;
        entry.unit_type = type;
        entry.faction_id = faction;
        entry.total_cost_metal = construction::unit_metal_cost(faction, type);
        entry.pays_as_built = true;
        entry.total_ticks = build_ticks(found->second.build_time_seconds);
        entry.completed = false;
        add_to_queue(line, entry);
    }
    void complete_construction(EntityId) { ++state_->construction_count; }
    bool verify_queue_length(EntityId line, int length) const {
        const auto found = state_->production_lines.find(line);
        return found != state_->production_lines.end() && static_cast<int>(found->second.queue.size()) == length;
    }
    bool can_produce_unit(FactionId faction, UnitType type) const {
        const auto found = get_unit_prototypes().find(type);
        return found != get_unit_prototypes().end() && found->second.faction == faction;
    }

private:
    std::unique_ptr<ProductionState> own_;
    ProductionState* state_;
};

}  // namespace rts
