// What each module is given of the world: which of Simulation's state each context struct holds.
#include "simulation/simulation.hpp"

namespace rts {

fog::SightView Simulation::sight_view() const {
    return {sight_, observers_, entity_manager_, component_manager_, spatial_grid_};
}

presentation::CombatEventWorld Simulation::combat_event_world() { return {events_, sight_view(), tick_}; }

presentation::RadioEventWorld Simulation::radio_event_world() { return {events_, component_manager_, match_, tick_}; }

movement::MovementWorld Simulation::movement_world() {
    return {component_manager_, orders_, grids_, logistics_manager_, territorial_control_};
}

construction::MapView Simulation::map_view() const { return {grids_, terrain_, theater_}; }

construction::SiteView Simulation::site_view() const {
    return {map_view(), sites_, production_manager_, entity_manager_, component_manager_};
}

environment::RoadOrderWorld Simulation::road_order_world() {
    return {entity_manager_, component_manager_, map_view(), production_manager_, road_network_};
}

units::SpawnWorld Simulation::spawn_world() {
    return {entity_manager_, component_manager_, spatial_grid_, roster_, map_view(), territorial_control_};
}

units::UnitRemovalWorld Simulation::removal_world() {
    return {entity_manager_, component_manager_, spatial_grid_, orders_, production_manager_, combat_manager_,
            logistics_manager_, combat_event_world()};
}

environment::PowerOrderView Simulation::power_order_view() const {
    return {component_manager_, map_view(), power_grid_, production_manager_};
}

environment::PowerCommandWorld Simulation::power_command_world() {
    return {power_order_view(), movement_world(), fuel_, sites_, power_work_};
}

transport::TransportView Simulation::transport_view() const {
    return {transport_, production_manager_, roster_, map_view(), territorial_control_, port_network_, sight_view()};
}

transport::TransportOrderWorld Simulation::transport_order_world() {
    return {transport_, production_manager_, transport_view(), tick_};
}

transport::LaunchWorld Simulation::launch_world() { return {spawn_world(), movement_world()}; }

transport::DeliverySystemWorld Simulation::delivery_system_world() {
    return {transport_, launch_world(), removal_world(), transport_view(), tick_};
}

economy::HarvestOrderWorld Simulation::harvest_order_world() {
    return {production_manager_, component_manager_, fuel_, sites_, movement_world()};
}

economy::FuelOrderWorld Simulation::fuel_order_world() {
    return {{fuel_, transport_view()}, production_manager_, launch_world()};
}

fog::VisionRefreshWorld Simulation::vision_refresh_world() {
    return {sight_, sight_view(), terrain_, match_, radio_event_world()};
}

matchflow::MatchDigestView Simulation::match_digest_view() const {
    return {entity_manager_, component_manager_, production_manager_, power_grid_, match_, tick_};
}

}  // namespace rts
