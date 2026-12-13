// Simulation as a facade: each of these hands the part of the world a module needs to the module
// that holds the rule.
#include "simulation/simulation.hpp"
#include <set>
#include "ecs/components/unit_group.hpp"
#include "units/unit_groups.hpp"
#include "economy/site_status.hpp"
#include "ecs/components/faction.hpp"
#include "logistics/return_order.hpp"
#include "movement/unit_orders.hpp"
#include "production/requisition_order.hpp"
#include "territory/forward_base_order.hpp"
#include "transport/reinforcement_system.hpp"

namespace rts {

// Questions about sight (fog_of_war/sight.hpp) and what the view is told (presentation_events.hpp).
bool Simulation::is_visible_to(FactionId faction, EntityId target) const {
    return fog::is_visible_to(sight_view(), faction, target);
}

EntityId Simulation::find_nearest_visible_enemy(FactionId faction, Fixed x, Fixed y, Fixed max_range) const {
    return fog::find_nearest_visible_enemy(sight_view(), faction, x, y, max_range);
}

bool Simulation::is_position_visible_to(FactionId faction, Fixed x, Fixed y) const {
    return fog::is_position_visible_to(sight_view(), faction, x, y);
}

std::vector<EntityId> Simulation::seen_enemies(FactionId faction) const { return fog::seen_enemies(sight_view(), faction); }

std::vector<CombatPresentationEvent> Simulation::combat_events_after(uint64_t cursor, FactionId viewer) const {
    return presentation::combat_events_after(world_.events, cursor, viewer);
}

std::vector<RadioEvent> Simulation::radio_events_after(uint64_t cursor, FactionId listener) const {
    return presentation::radio_events_after(world_.events, cursor, listener);
}

// Where a unit finds its way, and the orders that move it (movement/movement_orders.hpp).
const Pathfinding& Simulation::navigation_for(EntityId entity) const {
    return movement::navigation_for(world_.components, world_.grids, entity);
}

Pathfinding& Simulation::navigation_for(EntityId entity) { return movement::navigation_for(world_.components, world_.grids, entity); }

void Simulation::move_unit(EntityId entity, Fixed x, Fixed y) { movement::move_unit(movement_world(), entity, x, y); }

void Simulation::move_unit_with_route(EntityId entity, Fixed x, Fixed y, Fixed route_x, Fixed route_y) {
    movement::move_unit_with_route(movement_world(), entity, x, y, route_x, route_y);
}

bool Simulation::queue_unit_move_with_route(EntityId entity, Fixed x, Fixed y, Fixed route_x, Fixed route_y) {
    return movement::queue_unit_move_with_route(movement_world(), entity, x, y, route_x, route_y);
}

void Simulation::move_units_formation(const std::vector<EntityId>& entities, Fixed center_x, Fixed center_y,
                                      Fixed spacing, bool queued) {
    movement::move_units_formation(movement_world(), entities, center_x, center_y, spacing, queued);
}

void Simulation::stop_unit(EntityId entity) { movement::stop_unit(world_.components, entity); }

// The other unit orders: patrol and defend (movement/unit_orders.hpp), attack, return
// (logistics/return_order.hpp), forward bases and requisitions.
void Simulation::attack_unit(EntityId entity, EntityId target_id) {
    air::abandon_vtol_return(world_.components, entity);
    combat::start_attack(world_.components, entity, target_id);
}

void Simulation::patrol_unit(EntityId entity, Fixed x, Fixed y) {
    movement::patrol_unit(movement_world(), entity, x, y);
}

void Simulation::defend_area(EntityId entity, Fixed x, Fixed y) {
    movement::defend_area({movement_world(), sight_view()}, entity, x, y);
}

void Simulation::return_unit(EntityId entity) {
    air::return_unit({movement_world(), world_.production}, entity);
}

void Simulation::build_structure(EntityId entity, Fixed x, Fixed y, UnitType unit_type) {
    if (const auto* faction = world_.components.get_component<Faction>(entity)) order_unit(faction->faction_id, unit_type, x, y);
}

void Simulation::install_fob(EntityId entity, Fixed x, Fixed y, InstallationType installation_type) {
    territory::install_forward_base(world_.components, world_.production, world_.territory, entity, x, y, installation_type);
}

void Simulation::requisition_unit(EntityId entity, Fixed x, Fixed y, UnitType unit_type) {
    construction::requisition_unit(world_.components, world_.production, entity, x, y, unit_type);
}

mow::sim::Angle Simulation::get_unit_heading(EntityId entity) const {
    return movement::unit_heading(world_.components, entity);
}

void Simulation::release_recon_flight(EntityId entity) { air::release_recon_flight(world_.components, entity); }

bool Simulation::begin_airfield_return(EntityId entity) { return air::begin_airfield_return(movement_world(), entity); }

// Units (units/).
void Simulation::destroy_unit(EntityId entity) { units::destroy_unit(removal_world(), entity); }

int Simulation::create_unit_with_type(Fixed x, Fixed y, UnitType unit_type, FactionId faction_id) {
    return units::create_unit_with_type(spawn_world(), x, y, unit_type, faction_id);
}

int Simulation::unit_count(FactionId faction_id) const { return units::unit_count(world_.roster, faction_id); }

std::vector<EntityId> Simulation::with_whole_groups(const std::vector<EntityId>& units, FactionId viewer) const {
    const auto owned = [&](EntityId unit) {
        const auto* faction = world_.components.get_component<Faction>(unit);
        const auto* health = world_.components.get_component<Health>(unit);
        return faction && faction->faction_id == viewer && health && !health->is_dead;
    };
    std::set<EntityId> chosen(units.begin(), units.end());
    std::set<EntityId> groups;
    for (const EntityId unit : units) {
        const EntityId group = units::group_of(world_.components, unit);
        if (group != INVALID_ENTITY && owned(unit)) groups.insert(group);
    }
    if (!groups.empty()) {
        for (const EntityId member : world_.components.view<UnitGroup>()) {
            if (groups.count(world_.components.get_component<UnitGroup>(member)->id) != 0 && owned(member)) chosen.insert(member);
        }
    }
    return {chosen.begin(), chosen.end()};
}

bool Simulation::is_construction_unit(EntityId entity) const {
    return units::is_construction_unit(world_.components, entity);
}

// Building ground (production/construction_sites.hpp) and roads (environment/road_system.hpp).
bool Simulation::is_land_position(Fixed x, Fixed y) const { return construction::is_land_position(map_view(), x, y); }

StructureSite Simulation::assess_structure_site(uint8_t structure_type, Fixed x, Fixed y, bool check_command_post,
                                                bool check_site_claims) const {
    return construction::assess_structure_site(site_view(), structure_type, x, y, check_command_post, check_site_claims);
}

bool Simulation::structure_site_claimed(uint8_t structure_type, Fixed x, Fixed y) const {
    return construction::structure_site_claimed(site_view(), structure_type, x, y);
}

construction::BuildGrid Simulation::build_grid() const { return construction::build_grid(world_.grids.ground); }

construction::GridFootprint Simulation::snap_structure_site(uint8_t structure_type, Fixed x, Fixed y) const {
    return construction::snap_structure(build_grid(), structure_type, x, y);
}

// A structure order entering the simulation: its site is snapped to the build grid here.
bool Simulation::queue_structure(EntityId line, FactionId faction, uint8_t structure_type, Fixed x, Fixed y) {
    const construction::GridFootprint site = snap_structure_site(structure_type, x, y);
    if (site.cells_x == 0) return false;
    return construction::queue_structure(world_.sites, world_.production, site_view(), line, faction, structure_type, site.x, site.y);
}

bool Simulation::validate_engineer_placement(Fixed x, Fixed y) const {
    return construction::validate_engineer_placement(map_view(), x, y);
}

bool Simulation::validate_road_placement(Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y) const {
    return environment::validate_road_placement(map_view(), start_x, start_y, end_x, end_y);
}

bool Simulation::queue_road(EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y) {
    return environment::queue_road(road_order_world(), engineer, owner, start_x, start_y, end_x, end_y);
}

// The reinforcement delivery's orders (transport/reinforcement_system.hpp). The zone's centre is one
// of the owner's airfields, never the place passed in.
bool Simulation::configure_reinforcement_delivery(Fixed /*x*/, Fixed /*y*/, Fixed radius, FactionId owner) {
    return transport::configure_reinforcement_delivery(world_.reinforcement_delivery, world_.territory, radius, owner);
}

bool Simulation::select_reinforcement_delivery_zone(FactionId player, Fixed x, Fixed y) {
    return transport::select_reinforcement_delivery_zone(world_.reinforcement_delivery, world_.territory, player, x, y);
}

bool Simulation::request_reinforcement_delivery(FactionId player) {
    return transport::request_reinforcement_delivery(world_.reinforcement_delivery, world_.production, world_.roster, player);
}

std::string Simulation::power_order_refusal(EntityId unit, PowerOrder order, uint32_t target) const {
    return environment::power_order_refusal(power_order_view(), unit, order, target);
}

// Forces by transport: the questions (transport/transport_rules.hpp) and the orders
// (transport/delivery_orders.hpp).
bool Simulation::needs_delivery(UnitType type) const { return transport::needs_delivery(world_.transport, type); }

int Simulation::inbound_count(FactionId faction) const { return transport::inbound_count(world_.transport, faction); }

int Simulation::inbound_unit_count(FactionId faction) const { return transport::inbound_unit_count(world_.transport, faction); }

bool Simulation::set_landing_zone(FactionId faction, Fixed x, Fixed y) {
    return transport::set_landing_zone(world_.transport, map_view(), faction, x, y);
}

bool Simulation::landing_site(FactionId faction, Fixed& x, Fixed& y) const {
    return transport::landing_site(transport_view(), faction, x, y);
}

std::string Simulation::delivery_refusal(FactionId faction, UnitType type) const {
    return transport::delivery_refusal(transport_view(), faction, type);
}

bool Simulation::configure_transport_route(FactionId faction, GroundTransport mode, Fixed entry_x, Fixed entry_y,
                                           Fixed terminal_x, Fixed terminal_y) {
    return transport::configure_transport_route(world_.transport, world_.grids.ground, map_view(), faction, mode, entry_x, entry_y,
                                                terminal_x, terminal_y);
}

Simulation::TransportRoute Simulation::transport_route(FactionId faction, GroundTransport mode) const {
    return transport::transport_route(world_.transport, faction, mode);
}

std::string Simulation::delivery_refusal_via(FactionId faction, UnitType type, GroundTransport mode) const {
    return transport::delivery_refusal_via(transport_view(), faction, type, mode);
}

std::optional<UnitType> Simulation::cargo_ship_type(FactionId faction) const { return transport::cargo_ship_type(faction); }

std::optional<UnitType> Simulation::cargo_aircraft_type(FactionId faction) const {
    return transport::cargo_aircraft_type(faction);
}

bool Simulation::sea_lane_contested(FactionId faction, uint32_t port_id) const {
    return transport::sea_lane_contested(transport_view(), faction, port_id);
}

EntityId Simulation::port_attack_target(FactionId faction, Fixed x, Fixed y, Fixed radius) const {
    return transport::port_attack_target(transport_view(), faction, x, y, radius);
}

uint32_t Simulation::choose_port(FactionId faction) const { return transport::choose_port(transport_view(), faction); }

std::string Simulation::sea_delivery_refusal(FactionId faction, UnitType type, uint32_t port_id) const {
    return transport::sea_delivery_refusal(transport_view(), faction, type, port_id);
}

bool Simulation::is_warship(UnitType type) const { return transport::is_warship(type); }

std::string Simulation::naval_order_refusal(FactionId faction, UnitType type) const {
    return transport::naval_order_refusal(transport_view(), faction, type);
}

std::string Simulation::paradrop_refusal(FactionId faction, UnitType type, Fixed x, Fixed y, int count) const {
    return transport::paradrop_refusal(transport_view(), faction, type, x, y, count);
}

uint32_t Simulation::paradrop_ticks(UnitType type, Fixed x) const {
    return transport::paradrop_ticks(world_.grids.ground, type, x);
}

bool Simulation::order_unit(FactionId faction, UnitType type, Fixed x, Fixed y) {
    return transport::order_unit(transport_order_world(), faction, type, x, y);
}

bool Simulation::order_delivery(FactionId faction, UnitType type) {
    return transport::order_delivery(transport_order_world(), faction, type);
}

bool Simulation::order_delivery_via(FactionId faction, UnitType type, GroundTransport mode) {
    return transport::order_delivery_via(transport_order_world(), faction, type, mode);
}

bool Simulation::order_sea_delivery(FactionId faction, UnitType type, uint32_t port_id) {
    return transport::order_sea_delivery(transport_order_world(), faction, type, port_id);
}

bool Simulation::order_naval_unit(FactionId faction, UnitType type) {
    return transport::order_naval_unit(transport_order_world(), faction, type);
}

bool Simulation::order_paradrop(FactionId faction, UnitType type, Fixed drop_x, Fixed drop_y, int count) {
    return transport::order_paradrop(transport_order_world(), faction, type, drop_x, drop_y, count);
}

// Economy: sites, depots and fuel (economy/).
void Simulation::harvest_resource(EntityId entity, Fixed x, Fixed y) {
    economy::harvest_resource(harvest_order_world(), entity, x, y);
}

bool Simulation::destroy_resource_site(EntityId entity, Fixed x, Fixed y) {
    return economy::destroy_resource_site(world_.production, world_.components, entity, x, y);
}

bool Simulation::assign_fuel_depot(EntityId depot, FactionId holder) {
    return economy::assign_fuel_depot(world_.production, depot, holder);
}

bool Simulation::assign_material_site(EntityId site, FactionId holder) {
    return economy::assign_material_site(world_.production, site, holder);
}

std::vector<MaterialSiteStatus> Simulation::material_sites() const {
    return economy::material_sites(world_.production, world_.sites, world_.components);
}

std::vector<FuelDepotStatus> Simulation::fuel_depots() const {
    return economy::fuel_depots(world_.production, world_.fuel, world_.components);
}

const FuelShipment* Simulation::fuel_shipment(FactionId faction) const { return economy::fuel_shipment(world_.fuel, faction); }

std::string Simulation::fuel_shipment_refusal(FactionId player, bool by_sea) const {
    return economy::fuel_shipment_refusal({world_.fuel, transport_view()}, player, by_sea);
}

bool Simulation::request_fuel_shipment(FactionId player) {
    return economy::request_fuel_shipment(fuel_order_world(), player);
}

bool Simulation::request_sea_fuel_shipment(FactionId player) {
    return economy::request_sea_fuel_shipment(fuel_order_world(), player);
}

// The match's older partial hash (match/match_digest.hpp).
uint64_t Simulation::state_hash() const { return matchflow::match_state_hash(match_digest_view()); }

// Sight, drawn at once (fog_of_war/vision_refresh_system.hpp).
void Simulation::configure_sight_grids() { fog::configure_sight_grids(world_.sight, world_.theater); }

void Simulation::sample_sight_terrain() { fog::sample_sight_terrain(world_.sight, world_.terrain); }

void Simulation::refresh_vision() { fog::refresh_vision(vision_refresh_world()); }

}  // namespace rts
