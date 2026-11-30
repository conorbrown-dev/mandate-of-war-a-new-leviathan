// What each module is given of the world: which of Simulation's state each context struct holds.
#include "simulation/simulation.hpp"

namespace rts {

fog::SightView Simulation::sight_view() const {
    return {world_.sight, world_.observers, world_.entities, world_.components, world_.spatial};
}

presentation::CombatEventWorld Simulation::combat_event_world() { return {world_.events, sight_view(), world_.run.tick}; }

presentation::RadioEventWorld Simulation::radio_event_world() { return {world_.events, world_.components, world_.match, world_.run.tick}; }

air::LogisticsWorld Simulation::logistics_world() { return {world_.components, world_.logistics}; }

movement::MovementWorld Simulation::movement_world() {
    return {world_.components, world_.grids, logistics_world(), world_.territory};
}

construction::MapView Simulation::map_view() const { return {world_.grids, world_.terrain, world_.theater}; }

construction::SiteView Simulation::site_view() const {
    return {map_view(), world_.sites, world_.production, world_.entities, world_.components};
}

environment::RoadOrderWorld Simulation::road_order_world() {
    return {world_.entities, world_.components, map_view(), world_.production, world_.roads};
}

units::SpawnWorld Simulation::spawn_world() {
    return {world_.entities, world_.components, world_.spatial, world_.roster, map_view(), world_.territory};
}

units::UnitRemovalWorld Simulation::removal_world() {
    return {world_.entities, world_.components, world_.spatial, world_.production,
            logistics_world(), combat_event_world()};
}

environment::PowerOrderView Simulation::power_order_view() const {
    return {world_.components, map_view(), world_.power_grid, world_.production};
}

environment::PowerCommandWorld Simulation::power_command_world() {
    return {power_order_view(), movement_world(), world_.fuel, world_.sites, world_.power_work};
}

transport::TransportView Simulation::transport_view() const {
    return {world_.transport, world_.production, world_.roster, map_view(), world_.territory, world_.ports, sight_view()};
}

transport::TransportOrderWorld Simulation::transport_order_world() {
    return {world_.transport, world_.production, transport_view(), world_.run.tick};
}

transport::LaunchWorld Simulation::launch_world() { return {spawn_world(), movement_world()}; }

transport::DeliverySystemWorld Simulation::delivery_system_world() {
    return {world_.transport, launch_world(), removal_world(), transport_view(), world_.run.tick};
}

economy::HarvestOrderWorld Simulation::harvest_order_world() {
    return {world_.production, world_.components, world_.fuel, world_.sites, movement_world()};
}

economy::FuelOrderWorld Simulation::fuel_order_world() {
    return {world_.fuel, transport_view(), world_.production, launch_world()};
}

fog::VisionRefreshWorld Simulation::vision_refresh_world() {
    return {world_.sight, sight_view(), world_.terrain, world_.match, radio_event_world()};
}

matchflow::MatchDigestView Simulation::match_digest_view() const {
    return {world_.entities, world_.components, world_.production, world_.power_grid, world_.match, world_.run.tick};
}

}  // namespace rts
