#include "simulation/schedule.hpp"

#include <array>

namespace rts {

namespace {

constexpr std::array<ScheduledSystem, 26> kSchedule{{
    {SystemId::AdvanceTick, "advance_tick"},
    {SystemId::ReceivePackets, "receive_packets"},
    {SystemId::FeedPlayback, "feed_playback"},
    {SystemId::ProcessNetworkCommands, "process_network_commands"},
    {SystemId::ProcessCommands, "process_commands"},
    {SystemId::Prediction, "prediction"},
    {SystemId::EngineerBuilds, "engineer_builds"},
    {SystemId::Combat, "combat"},
    {SystemId::Roads, "roads"},
    {SystemId::Territory, "territory"},
    {SystemId::ControlPoints, "control_points"},
    {SystemId::Reinforcements, "reinforcements"},
    {SystemId::FuelSupply, "fuel_supply"},
    {SystemId::PowerGrid, "power_grid"},
    {SystemId::Ports, "ports"},
    {SystemId::ReconFlights, "recon_flights"},
    {SystemId::FerryFlights, "ferry_flights"},
    {SystemId::AirDiscipline, "air_discipline"},
    {SystemId::MatchResult, "match_result"},
    {SystemId::VisionRefresh, "vision_refresh"},
    {SystemId::PlayerIntelligence, "player_intelligence"},
    {SystemId::Logistics, "logistics"},
    {SystemId::Economy, "economy"},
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
