#include "simulation/schedule.hpp"

#include <array>

namespace rts {

namespace {

constexpr std::array<ScheduledSystem, 43> kSchedule{{
    {SystemId::AdvanceTick, "advance_tick"},
    {SystemId::ReceivePackets, "receive_packets"},
    {SystemId::FeedPlayback, "feed_playback"},
    {SystemId::ProcessNetworkCommands, "process_network_commands"},
    {SystemId::ProcessCommands, "process_commands"},
    {SystemId::ContactGrid, "contact_grid"},
    {SystemId::Movement, "movement"},
    {SystemId::Separation, "separation"},
    {SystemId::EngineerBuilds, "engineer_builds"},
    {SystemId::Combat, "combat"},
    {SystemId::Casualties, "casualties"},
    {SystemId::Roads, "roads"},
    {SystemId::Territory, "territory"},
    {SystemId::ControlPoints, "control_points"},
    {SystemId::Reinforcements, "reinforcements"},
    {SystemId::SiteCaptures, "site_captures"},
    {SystemId::FuelDepotCaptures, "fuel_depot_captures"},
    {SystemId::FuelShipments, "fuel_shipments"},
    {SystemId::PowerWork, "power_work"},
    {SystemId::PowerGrid, "power_grid"},
    {SystemId::PortControl, "port_control"},
    {SystemId::PortRepairs, "port_repairs"},
    {SystemId::PortFacilities, "port_facilities"},
    {SystemId::ReconFlights, "recon_flights"},
    {SystemId::FerryFlights, "ferry_flights"},
    {SystemId::AirDiscipline, "air_discipline"},
    {SystemId::MatchResult, "match_result"},
    {SystemId::VisionRefresh, "vision_refresh"},
    {SystemId::PlayerIntelligence, "player_intelligence"},
    {SystemId::ReturnLegs, "return_legs"},
    {SystemId::Logistics, "logistics"},
    {SystemId::SafeReturnCheck, "safe_return_check"},
    {SystemId::GroundedAircraft, "grounded_aircraft"},
    {SystemId::AircraftCrashes, "aircraft_crashes"},
    {SystemId::UnitSlots, "unit_slots"},
    {SystemId::Production, "production"},
    {SystemId::Requisition, "requisition"},
    {SystemId::Harvest, "harvest"},
    {SystemId::Construction, "construction"},
    {SystemId::Deliveries, "deliveries"},
    {SystemId::Ai, "ai"},
    {SystemId::MatchRecord, "match_record"},
    {SystemId::NetworkUpdate, "network_update"},
}};

}  // namespace

std::span<const ScheduledSystem> tick_schedule() { return kSchedule; }

const char* system_name(SystemId id) {
    for (const ScheduledSystem& system : kSchedule) {
        if (system.id == id) return system.name;
    }
    return "unknown";
}

}  // namespace rts
