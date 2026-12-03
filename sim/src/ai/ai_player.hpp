#pragma once
// AI: everything an AI player may ask about a match and everything it may do in it.
//
// This is the whole of what AIManager is given. Everything it asks through here is read only (the
// compiler holds it to that), and the only way it changes a match is by giving the orders a player
// gives, which are queued as commands and judged like anyone's.
//
// What it may KNOW is the player's too, but this interface does not enforce all of that: the
// components and the unit list hold every side's units, and it is AIManager that asks about an
// enemy only once seen_enemies() (or what the side last saw there) names it. Keep it so.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ecs/component_manager.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/territorial_control.hpp"
#include "ecs/entity.hpp"
#include "network/types.hpp"
#include "pathfinding/pathfinding.hpp"
#include "production/build_grid.hpp"
#include "production/production.hpp"
#include "simulation/fuel_supply.hpp"
#include "simulation/number_types.hpp"
#include "simulation/ports.hpp"
#include "simulation/sighting_log.hpp"
#include "simulation/structure_sites.hpp"

namespace rts {

class AiPlayer {
public:
    virtual ~AiPlayer() = default;

    // The clock, the match's rules and the units.
    virtual uint32_t simulation_tick() const = 0;
    virtual bool forces_by_transport() const = 0;
    virtual bool ground_fuel_burn() const = 0;
    virtual const ComponentManager& component_manager() const = 0;
    virtual std::vector<EntityId> get_entity_list() const = 0;
    virtual Fixed get_unit_x(EntityId entity) const = 0;
    virtual Fixed get_unit_y(EntityId entity) const = 0;
    virtual bool get_unit_is_dead(EntityId entity) const = 0;
    virtual bool has_move_target(EntityId entity) const = 0;
    virtual bool on_recon_flight(EntityId entity) const = 0;
    virtual bool is_construction_unit(EntityId entity) const = 0;

    // What the side sees and remembers.
    virtual bool vision_active() const = 0;
    virtual bool can_see(FactionId faction, Fixed x, Fixed y) const = 0;
    virtual std::vector<EntityId> seen_enemies(FactionId faction) const = 0;
    virtual const SightingLog& last_known(FactionId faction) const = 0;
    virtual const std::vector<std::array<Fixed, 2>>& radar_contacts(FactionId faction) const = 0;

    // The ground, the economy, the ports and what is standing.
    virtual const Pathfinding& pathfinding() const = 0;
    virtual bool is_land_position(Fixed x, Fixed y) const = 0;
    virtual const ProductionState& production() const = 0;
    virtual const PortNetwork& port_network() const = 0;
    virtual bool has_active_installation(FactionId faction, InstallationType type) const = 0;
    virtual bool structure_queued(FactionId faction, uint8_t structure_type) const = 0;
    virtual StructureSite assess_structure_site(uint8_t structure_type, Fixed x, Fixed y) const = 0;
    // A structure of this kind snapped to the build grid from a point, as an order for it would be.
    virtual construction::GridFootprint snap_structure_site(uint8_t structure_type, Fixed x, Fixed y) const = 0;

    // Whether an order would be taken now.
    virtual bool needs_delivery(UnitType type) const = 0;
    virtual std::string delivery_refusal(FactionId faction, UnitType type) const = 0;
    virtual std::string sea_delivery_refusal(FactionId faction, UnitType type, uint32_t port_id) const = 0;
    virtual std::string paradrop_refusal(FactionId faction, UnitType type, Fixed x, Fixed y, int count) const = 0;
    virtual int inbound_count(FactionId faction) const = 0;
    virtual uint32_t choose_port(FactionId faction) const = 0;
    virtual const FuelShipment* fuel_shipment(FactionId faction) const = 0;

    // Orders. Each returns how many commands were queued.
    virtual std::size_t issue_commands(const std::vector<EntityId>& entities, FactionId player, CommandType type,
                                       Fixed x = Fixed(), Fixed y = Fixed(), uint32_t extra = 0) = 0;
    virtual std::size_t issue_stop_commands(const std::vector<EntityId>& entities, FactionId player) = 0;
    virtual std::size_t issue_attack_commands(const std::vector<EntityId>& entities, FactionId player, EntityId target) = 0;
    virtual std::size_t issue_build_commands(const std::vector<EntityId>& entities, FactionId player, Fixed x, Fixed y,
                                             int64_t unit_type) = 0;
    virtual std::size_t issue_harvest_commands(const std::vector<EntityId>& entities, FactionId player, Fixed x, Fixed y) = 0;
    virtual std::size_t issue_structure_command(EntityId engineer, FactionId faction, uint8_t structure_type, Fixed x,
                                                Fixed y) = 0;
    virtual std::size_t issue_fuel_shipment_command(FactionId faction, bool by_sea) = 0;
    virtual std::size_t issue_paradrop_command(FactionId faction, UnitType type, Fixed x, Fixed y, int count) = 0;
    virtual std::size_t issue_sea_delivery_command(FactionId faction, UnitType type, uint32_t port_id) = 0;
};

}  // namespace rts
