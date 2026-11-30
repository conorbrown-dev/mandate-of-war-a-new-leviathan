#pragma once
// The set-up path: how a host puts a world together before a match runs.
//
// The bridge, content, mods, the runner and replays build and adjust a world through this class
// (or through Simulation::build_world, which it calls). Once a tick has run, every change here is
// refused and changes nothing: during a match the only way to change the world is a command. A
// different world is a new match, which build and new_world start only when no match is under way
// (stop or reset the old one first).
//
// Simulation's own mutators stay public for the simulation's tests, which stage worlds directly.
// A host does not call them.

#include <string>
#include <utility>
#include <vector>

#include "simulation/simulation.hpp"

namespace rts {

class WorldSetup {
public:
    explicit WorldSetup(Simulation& simulation) : simulation_(simulation) {}

    // No tick has run in this world, so it may still be changed.
    bool open() const { return !simulation_.match_has_started(); }

    // A whole match's world from a scenario (Simulation::build_world). Empty, or why not.
    std::string build(const ScenarioDefinition& scenario, const WorldBuildOptions& options = {}) {
        return simulation_.build_world(scenario, options);
    }

    // For a world put together by hand: an empty world at tick 0, after loading the terrain if one
    // is named (which throws if it cannot be read). False, and nothing changes, while a match is
    // under way. The theatre's size and navigation are what they were.
    bool new_world(const std::string& terrain_path = {}) {
        if (simulation_.match_under_way()) return false;
        if (!terrain_path.empty()) simulation_.world_.terrain.load_from_file(terrain_path);
        simulation_.start();
        return true;
    }

    // One navigation cell: ground for vehicles, or else water for ships.
    bool set_ground(int grid_x, int grid_y, bool ground) {
        if (!open()) return false;
        simulation_.world_.grids.ground.set_cell(grid_x, grid_y, ground);
        simulation_.world_.grids.naval.set_cell(grid_x, grid_y, !ground);
        return true;
    }
    // Only ground set as land counts as land.
    bool enable_theater_water_rules() {
        if (!open()) return false;
        simulation_.world_.theater.water_rules = true;
        return true;
    }
    // The side whose last-known record of the enemy the tick keeps.
    bool track_player_intelligence(FactionId observer) {
        if (!open()) return false;
        simulation_.track_player_intelligence(observer, true);
        return true;
    }
    // Every human side of a match, each keeping its own records (track_players_intelligence).
    bool track_players_intelligence(uint8_t sides) { return open() && simulation_.track_players_intelligence(sides); }
    bool add_resource_node(EntityId id, const ResourceNode& node) {
        if (!open()) return false;
        simulation_.production_manager_.add_resource_node(id, node);
        return true;
    }
    // INVALID_ENTITY when refused.
    EntityId create_faction_base(FactionId faction, Fixed x, Fixed y) {
        return open() ? simulation_.create_faction_base(faction, x, y) : INVALID_ENTITY;
    }
    // -1 when refused, or when the side is at its unit cap.
    int create_unit(Fixed x, Fixed y, UnitType type, FactionId faction) {
        return open() ? simulation_.create_unit_with_type(x, y, type, faction) : -1;
    }
    // A unit with no type's figures yet, for a mod to fill in. Invalid when refused.
    Entity create_blank_unit(Fixed x, Fixed y) { return open() ? simulation_.create_unit(x, y) : Entity{}; }
    // The unit starts the match with no order.
    bool hold_position(EntityId unit) {
        if (!open()) return false;
        simulation_.stop_unit(unit);
        return true;
    }
    bool add_airbase(EntityId base, const Airbase& airbase) {
        if (!open()) return false;
        simulation_.logistics_manager_.add_airbase(base, airbase);
        return true;
    }
    bool add_naval_base(EntityId base, Fixed x, Fixed y, Fixed radius) {
        if (!open()) return false;
        simulation_.logistics_manager_.add_naval_base(base, x, y, radius);
        return true;
    }
    // The aircraft's tank holds this much and starts full.
    bool set_aircraft_tank(EntityId aircraft, Amount fuel) {
        Aircraft* found = open() ? simulation_.world_.components.get_component<Aircraft>(aircraft) : nullptr;
        if (!found) return false;
        found->fuel = found->max_fuel = fuel;
        return true;
    }
    // The side the AI plays and the place it is to take.
    bool set_ai_player(FactionId faction, Fixed objective_x, Fixed objective_y) {
        if (!open()) return false;
        simulation_.ai_manager_->set_faction_id(faction);
        simulation_.ai_manager_->set_objective(objective_x, objective_y);
        return true;
    }
    // A match in which no AI orders anything, as when every order comes from a recording.
    bool disable_ai() {
        if (!open()) return false;
        simulation_.enable_ai(false);
        return true;
    }
    // Recorded orders, to be fed back at the ticks they ran on.
    bool play_recording(std::vector<InputCommand> commands) {
        if (!open()) return false;
        simulation_.play_back_commands(std::move(commands));
        return true;
    }

private:
    Simulation& simulation_;
};

}  // namespace rts
