// Nothing here decides anything: each member is the match's own question or order.
#include "territory/installations.hpp"
#include "simulation/simulation_ai_player.hpp"

#include "simulation/simulation.hpp"

namespace rts {

namespace {

class SimulationAiPlayer final : public AiPlayer {
public:
    explicit SimulationAiPlayer(Simulation& simulation) : match_(simulation) {}

    uint32_t simulation_tick() const override { return match_.simulation_tick(); }
    bool forces_by_transport() const override { return match_.forces_by_transport(); }
    bool ground_fuel_burn() const override { return match_.ground_fuel_burn(); }
    const ComponentManager& component_manager() const override { return match_.component_manager(); }
    std::vector<EntityId> get_entity_list() const override { return match_.get_entity_list(); }
    Fixed get_unit_x(EntityId entity) const override { return match_.get_unit_x(entity); }
    Fixed get_unit_y(EntityId entity) const override { return match_.get_unit_y(entity); }
    bool get_unit_is_dead(EntityId entity) const override { return match_.get_unit_is_dead(entity); }
    bool has_move_target(EntityId entity) const override { return match_.has_move_target(entity); }
    bool on_recon_flight(EntityId entity) const override { return match_.on_recon_flight(entity); }
    bool is_construction_unit(EntityId entity) const override { return match_.is_construction_unit(entity); }

    bool vision_active() const override { return match_.vision_active(); }
    bool can_see(FactionId faction, Fixed x, Fixed y) const override { return match_.can_see(faction, x, y); }
    std::vector<EntityId> seen_enemies(FactionId faction) const override { return match_.seen_enemies(faction); }
    const SightingLog& last_known(FactionId faction) const override { return match_.last_known(faction); }
    const std::vector<std::array<Fixed, 2>>& radar_contacts(FactionId faction) const override {
        return match_.radar_contacts(faction);
    }

    const Pathfinding& pathfinding() const override { return match_.pathfinding(); }
    bool is_land_position(Fixed x, Fixed y) const override { return match_.is_land_position(x, y); }
    const ProductionState& production() const override { return match_.production(); }
    const PortNetwork& port_network() const override { return match_.port_network(); }
    bool has_active_installation(FactionId faction, InstallationType type) const override {
        return territory::has_active_installation(match_.territory(), faction, type);
    }
    bool structure_queued(FactionId faction, uint8_t structure_type) const override {
        return match_.structure_queued(faction, structure_type);
    }
    StructureSite assess_structure_site(uint8_t structure_type, Fixed x, Fixed y) const override {
        return match_.assess_structure_site(structure_type, x, y);
    }
    construction::GridFootprint snap_structure_site(uint8_t structure_type, Fixed x, Fixed y) const override {
        return match_.snap_structure_site(structure_type, x, y);
    }

    bool needs_delivery(UnitType type) const override { return match_.needs_delivery(type); }
    std::string delivery_refusal(FactionId faction, UnitType type) const override {
        return match_.delivery_refusal(faction, type);
    }
    std::string sea_delivery_refusal(FactionId faction, UnitType type, uint32_t port_id) const override {
        return match_.sea_delivery_refusal(faction, type, port_id);
    }
    std::string paradrop_refusal(FactionId faction, UnitType type, Fixed x, Fixed y, int count) const override {
        return match_.paradrop_refusal(faction, type, x, y, count);
    }
    int inbound_count(FactionId faction) const override { return match_.inbound_count(faction); }
    uint32_t choose_port(FactionId faction) const override { return match_.choose_port(faction); }
    const FuelShipment* fuel_shipment(FactionId faction) const override { return match_.fuel_shipment(faction); }

    std::size_t issue_commands(const std::vector<EntityId>& entities, FactionId player, CommandType type, Fixed x,
                               Fixed y, uint32_t extra) override {
        return match_.issue_commands(entities, player, type, x, y, extra);
    }
    std::size_t issue_stop_commands(const std::vector<EntityId>& entities, FactionId player) override {
        return match_.issue_stop_commands(entities, player);
    }
    std::size_t issue_attack_commands(const std::vector<EntityId>& entities, FactionId player, EntityId target) override {
        return match_.issue_attack_commands(entities, player, target);
    }
    std::size_t issue_build_commands(const std::vector<EntityId>& entities, FactionId player, Fixed x, Fixed y,
                                     int64_t unit_type) override {
        return match_.issue_build_commands(entities, player, x, y, unit_type);
    }
    std::size_t issue_harvest_commands(const std::vector<EntityId>& entities, FactionId player, Fixed x,
                                       Fixed y) override {
        return match_.issue_harvest_commands(entities, player, x, y);
    }
    std::size_t issue_structure_command(EntityId engineer, FactionId faction, uint8_t structure_type, Fixed x,
                                        Fixed y) override {
        return match_.issue_structure_command(engineer, faction, structure_type, x, y);
    }
    std::size_t issue_fuel_shipment_command(FactionId faction, bool by_sea) override {
        return match_.issue_fuel_shipment_command(faction, by_sea);
    }
    std::size_t issue_paradrop_command(FactionId faction, UnitType type, Fixed x, Fixed y, int count) override {
        return match_.issue_paradrop_command(faction, type, x, y, count);
    }
    std::size_t issue_sea_delivery_command(FactionId faction, UnitType type, uint32_t port_id) override {
        return match_.issue_sea_delivery_command(faction, type, port_id);
    }

private:
    Simulation& match_;
};

}  // namespace

std::unique_ptr<AiPlayer> make_ai_player(Simulation& simulation) {
    return std::make_unique<SimulationAiPlayer>(simulation);
}

}  // namespace rts
