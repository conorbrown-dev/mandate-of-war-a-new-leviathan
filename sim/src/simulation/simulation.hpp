#pragma once
#include <optional>
#include <span>
#include <string>

#include <array>
#include <deque>
#include <functional>
#include <utility>
#include <map>
#include <vector>

#include "spatial/spatial_grid.hpp"
#include "ecs/entity.hpp"
#include "ecs/component_manager.hpp"
#include "pathfinding/pathfinding.hpp"
#include "logistics/logistics.hpp"
#include "combat/fire_pass.hpp"
#include "production/production.hpp"
#include "mow/sim/bytes.hpp"
#include "simulation/number_types.hpp"
#include "simulation/legacy_float.hpp"
#include "simulation/scenario_definition.hpp"
#include "simulation/order_state.hpp"
#include "simulation/schedule.hpp"
#include "simulation/world.hpp"
#include "fog_of_war/sight.hpp"
#include "simulation/presentation_events.hpp"
#include "movement/movement_orders.hpp"
#include "logistics/flight_orders.hpp"
#include "production/construction_sites.hpp"
#include "environment/road_system.hpp"
#include "units/unit_roster.hpp"
#include "units/unit_removal.hpp"
#include "fog_of_war/vision_refresh_system.hpp"
#include "match/match_digest.hpp"
#include "economy/site_orders.hpp"
#include "economy/fuel_orders.hpp"
#include "transport/transport_rules.hpp"
#include "transport/delivery_orders.hpp"
#include "transport/carrier_launch.hpp"
#include "transport/delivery_system.hpp"
#include "environment/power_orders.hpp"
#include "terrain.hpp"
#include "structure_sites.hpp"
#include "airfield_approach.hpp"
#include "road_network.hpp"
#include "power_grid.hpp"
#include "ports.hpp"
#include "off_road.hpp"
#include "simulation/transport_timing.hpp"
#include "ecs/components/off_road.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/harvester.hpp"
#include "ecs/components/territorial_control.hpp"
#include "command_manager.hpp"
#include "control_point_battle.hpp"
#include "reinforcement_delivery.hpp"
#include "fuel_supply.hpp"
#include "vision_map.hpp"
#include "sighting_log.hpp"
#include "radio_events.hpp"
#include "ai/ai_manager.hpp"
#include "ai/ai_player.hpp"
#include "simulation/simulation_ai_player.hpp"
#include "simulation/match_record.hpp"
#include "production/requisition_system.hpp"

namespace rts {

// Every entity with a place, in ascending id order. Places and velocities (metres, and metres a
// second) are movement's own.
struct SimulationState {
    uint32_t tick_number = 0;
    std::vector<EntityId> entity_ids;
    std::vector<Fixed> positions_x;
    std::vector<Fixed> positions_y;
    std::vector<Fixed> velocities_x;
    std::vector<Fixed> velocities_y;
    std::vector<Amount> health_current;
    std::vector<Amount> health_max;
    std::vector<uint8_t> is_dead;
};

class WorldSetup;

// A facade over one match: it holds the world (MatchWorld, world.hpp: the components and every
// resource) and the managers bound to it, applies commands (command_application.cpp), runs the tick's schedule
// (simulation.cpp, run_system) and answers queries. The rules are in the modules' files; a
// system or an order there takes a struct naming what it reads and writes (world_access.cpp
// fills them in).
class Simulation {
public:
    Simulation();
    ~Simulation();
    Simulation(const Simulation&) = delete;
    Simulation& operator=(const Simulation&) = delete;

    void start();
    void stop();
    void reset();
    // Advances the world by exactly one tick, then tells the tick observer. Does nothing before
    // start() or after stop(). Real time, game speed and the catch-up cap are not here: they are
    // the frame clock's (src/bridge/frame_clock.hpp), which calls this once per tick it owes.
    void step();
    bool is_running() const { return world_.run.running; }
    // A tick has run in this world: the set-up path (world_setup.hpp) is closed to it.
    bool match_has_started() const { return world_.run.tick > 0; }
    // And it can still run: no other world may take its place until it is stopped.
    bool match_under_way() const { return world_.run.running && world_.run.tick > 0; }


    SimulationState get_state() const;
    static constexpr size_t MAX_COMBAT_EVENTS = presentation::kMaxCombatEvents;
    uint64_t combat_event_cursor() const { return world_.events.combat_sequence; }
    uint64_t combat_event_cursor(FactionId viewer) const {
        const auto index = static_cast<unsigned>(viewer);
        return index < 3 ? world_.events.combat_viewer_sequences[index] : 0;
    }
    std::vector<CombatPresentationEvent> combat_events_after(uint64_t cursor, FactionId viewer) const;
    // Command-network reports for one side (see radio_events.hpp). Reading
    // never consumes or changes anything.
    static constexpr size_t MAX_RADIO_EVENTS = presentation::kMaxRadioEvents;
    uint64_t radio_event_cursor(FactionId listener) const {
        const auto index = static_cast<unsigned>(listener);
        return index < 3 ? world_.events.radio_sequences[index] : 0;
    }
    std::vector<RadioEvent> radio_events_after(uint64_t cursor, FactionId listener) const;


    // Orders and spawns take Fixed. A host with floating-point numbers converts them at its edge
    // (src/edge/numbers.hpp), which refuses one that is no number.
    // Most waypoints one unit may hold, counting its current destination.
    static constexpr std::size_t MAX_MOVE_WAYPOINTS = movement::kMaxMoveWaypoints;
    // MOVE commands carry this bit in `extra` (beside the spacing) when the
    // order appends a waypoint instead of replacing the move order.
    static constexpr uint32_t MOVE_QUEUE_FLAG = 0x80000000u;
    // BUILD commands carry this bit in `extra` when they order a structure
    // (its type in the low byte) instead of a unit. The ordering entity must be
    // one of the faction's construction units, so a structure order is an
    // ordinary recorded command that plays back like any other.
    static constexpr uint32_t STRUCTURE_ORDER_FLAG = 0x40000000u;
    size_t issue_structure_command(EntityId engineer, FactionId faction, uint8_t structure_type, Fixed x, Fixed y);
    // Orders that used to reach the simulation as direct calls (S12). Each has a
    // read-only refusal (empty when the order would be accepted now) and an issuer
    // that checks it, then puts a command in the queue for the next tick. When the
    // command runs the same rules are applied again, because the world can change
    // in between. Positions travel as whole steps at the command scale (see encode_command_steps).
    std::string structure_order_refusal(FactionId faction, uint8_t structure_type, Fixed x, Fixed y) const;
    size_t issue_faction_structure_command(FactionId faction, uint8_t structure_type, Fixed x, Fixed y);
    std::string unit_order_refusal(FactionId faction, UnitType type) const;
    size_t issue_queue_unit_command(FactionId faction, UnitType type, Fixed x, Fixed y);
    std::string road_order_refusal(EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y) const;
    size_t issue_queue_road_command(EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y);
    std::string destroy_site_refusal(EntityId entity, Fixed x, Fixed y) const;
    size_t issue_destroy_site_command(EntityId entity, FactionId faction, Fixed x, Fixed y);
    std::string reinforcement_zone_refusal(FactionId player, Fixed x, Fixed y) const;
    size_t issue_reinforcement_zone_command(FactionId player, Fixed x, Fixed y);
    std::string reinforcement_request_refusal(FactionId player) const;
    size_t issue_reinforcement_request_command(FactionId player);
    std::string fuel_shipment_refusal(FactionId player, bool by_sea) const;
    // The one rule for where a structure order may be put, beside the ground itself: it may not
    // overlap another structure's claimed ground or the command post, nor a structure waiting in
    // the same engineer's builds (counting build orders queued for it that no tick has run yet).
    bool structure_site_occupied(EntityId engineer, uint8_t structure_type, Fixed x, Fixed y) const;
    // Where an order for this structure goes when the player points at (x, y) with a click that is
    // `tolerance` metres inexact. The point is snapped to the build grid first (snap_structure_site).
    // An occupied snapped site is refused, never moved. A free one that can be built on is taken.
    // Otherwise the build cells round it are tried ring by ring out to the tolerance, each ring by
    // row and then by column, and the first free one that can be built on is taken. Empty:
    // refused. `moved` is true when the site is not the one snapped from the point. A read-only
    // query, for the preview and for giving the order.
    struct SitePlace {
        Fixed x, y;
        bool moved = false;
    };
    std::optional<SitePlace> resolve_structure_site(EntityId engineer, uint8_t structure_type, Fixed x, Fixed y,
                                                    Fixed tolerance) const;
    // An engineer is told to build something at a site. The simulation walks it to a
    // spot just outside the footprint (10 m beyond it; 7 m from a unit site), and places
    // the order there, once it is within 4 m. `queued` adds to its list instead of
    // replacing it, so a row of buildings is done in order. A new move, stop or attack
    // order to the engineer drops its builds. (This was GDScript's job in main.gd.)
    static constexpr uint32_t ENGINEER_BUILD_QUEUE_FLAG = 0x10000u;
    std::string engineer_build_refusal(EntityId engineer, FactionId faction, uint16_t build_type, Fixed x, Fixed y) const;
    size_t issue_engineer_build_command(EntityId engineer, FactionId faction, uint16_t build_type, Fixed x, Fixed y, bool queued = false);
    bool is_construction_unit(EntityId entity) const;
    // True while the faction's line holds a job for this structure type,
    // counting the earthworks that level its site.
    bool structure_queued(FactionId faction, uint8_t structure_type) const;
    // The unit's current destination followed by its queued waypoints, in
    // the order it will drive them. Empty when the unit has no move order.
    std::vector<std::pair<Fixed, Fixed>> get_unit_waypoints(EntityId entity) const;
    std::size_t queued_waypoint_count(EntityId entity) const;
    
    size_t issue_move_commands(
        const std::vector<EntityId>& entities,
        FactionId player_id,
        Fixed center_x,
        Fixed center_y,
        Fixed spacing,
        bool queued = false
    );
    size_t issue_stop_commands(
        const std::vector<EntityId>& entities,
        FactionId player_id
    );
    size_t issue_attack_commands(
        const std::vector<EntityId>& entities,
        FactionId player_id,
        EntityId target_id
    );
    size_t issue_return_commands(
        const std::vector<EntityId>& entities,
        FactionId player_id
    );
    size_t issue_build_commands(
        const std::vector<EntityId>& entities,
        FactionId player_id,
        Fixed build_x,
        Fixed build_y,
        int64_t unit_type
    );
    size_t issue_harvest_commands(
        const std::vector<EntityId>& entities,
        FactionId player_id,
        Fixed harvest_x,
        Fixed harvest_y
    );
    size_t issue_defend_commands(
        const std::vector<EntityId>& entities,
        FactionId player_id,
        Fixed defend_x,
        Fixed defend_y
    );
    size_t issue_install_commands(
        const std::vector<EntityId>& entities,
        FactionId player_id,
        Fixed install_x,
        Fixed install_y,
        InstallationType installation_type
    );

    size_t entity_count() const { return world_.entities.entity_count(); }
    // Changes whenever an entity is created or destroyed (ids are never reused in a match), and
    // otherwise stays put. A cheap token for presentation caches; it is not saved or hashed.
    uint64_t entity_epoch() const {
        return (static_cast<uint64_t>(world_.entities.next_id()) << 32) | static_cast<uint64_t>(world_.entities.entity_count());
    }
    // Every unit and structure. A port's facility entity is not one: it exists
    // only so weapons can shoot at a held port.
    std::vector<EntityId> get_entity_list() const;

    bool has_move_target(EntityId entity) const;
    // True while a ground unit is driving aside (or back) to give a neighbour
    // room. That is not an order: it ends by itself and any real order replaces it.
    bool is_making_room(EntityId entity) const;
    // Presentation-only read of the route the movement system will follow
    // from the unit's current position: the unit position, the turns it will
    // take, then its arrival point, then each queued waypoint's leg (its turns
    // and its arrival point) in order. It mirrors movement_system (straight while
    // the arrival point is in line of sight, otherwise the flow field toward
    // the strategic route) and keeps the cells where that walk changes
    // direction. A very long staircase stops at MAX_ROUTE_POINTS without its
    // arrival point. Returns false when the unit has no move order. Never
    // changes simulation state.
    static constexpr std::size_t MAX_ROUTE_POINTS = 128;
    bool get_unit_route(EntityId entity, std::vector<std::pair<Fixed, Fixed>>& route) const;
    // Whether this side may be shown the unit's orders (its route and waypoints): only a unit of
    // its own. An entity that is unknown or belongs to no side is nobody's.
    bool may_see_orders(FactionId viewer, EntityId entity) const;
    // One side's own records, in ascending id order. Never another side's.
    std::vector<Intelligence> intelligence_records(FactionId viewer) const;
    // Whole ticks since this side's record of the contact was last refreshed; -1 if it has none.
    int intelligence_age_ticks(FactionId viewer, EntityId entity) const;
    // A record more than this many ticks old is stale. No record is not stale.
    static constexpr uint32_t STALE_INTELLIGENCE_TICKS = 100;
    bool is_intelligence_stale(FactionId viewer, EntityId entity) const;
    // Zero for an entity with no place.
    Fixed get_unit_x(EntityId entity) const;
    Fixed get_unit_y(EntityId entity) const;
    // The way a unit faces: an aircraft on its approach as the approach has it, a ground unit as it
    // is steered, anything else the way it is moving, and zero (east) if it is not.
    mow::sim::Angle get_unit_heading(EntityId entity) const;
    bool get_unit_off_road_state(EntityId entity, Amount& wear, Fixed& distance, Fixed& speed_multiplier) const;
    bool get_unit_steering_state(EntityId entity, mow::sim::Angle& heading, mow::sim::Angle& desired_heading,
                                 Fixed& speed) const;
    // Pitch and bank are angles either side of zero.
    bool get_aircraft_approach_pose(EntityId entity, Fixed& altitude, mow::sim::Angle& pitch, mow::sim::Angle& bank) const;

    bool get_unit_health(EntityId entity, Amount& current, Amount& max) const;
    bool get_unit_is_dead(EntityId entity) const;
    bool get_unit_faction_id(EntityId entity, FactionId& faction_id) const;

    // The match's resources, to read. A host has no writable way in: what changes a running
    // match is a command.
    // What logistics remembers between ticks.
    const LogisticsState& logistics_state() const { return world_.logistics; }
    // Shells in flight.
    const std::vector<Projectile>& projectiles() const { return world_.projectiles.projectiles; }
    std::size_t shells_fired() const { return world_.projectiles.total_spawned; }
    const ProductionState& production() const { return world_.production; }
    const RequisitionState& requisitions() const { return world_.requisitions; }
    const CommandManager& command_manager() const { return world_.commands; }
    const ComponentManager& component_manager() const { return world_.components; }
    const AIManager& ai_manager() const { return *ai_manager_; }
    const TerritoryState& territory() const { return world_.territory; }
    const Pathfinding& pathfinding() const { return world_.grids.ground; }
    const Pathfinding& naval_pathfinding() const { return world_.grids.naval; }
    const Pathfinding& navigation_for(EntityId entity) const;
     const SpatialGrid& spatial_grid() const { return world_.spatial; }
     const Terrain& terrain() const { return world_.terrain; }

     // A caller with a finer position than this rounds it down, so it never crosses into another cell.
     bool is_position_visible_to(FactionId faction, Fixed x, Fixed y) const;
     bool is_visible_to(FactionId faction, EntityId target) const;
     EntityId find_nearest_visible_enemy(FactionId faction, Fixed x, Fixed y, Fixed max_range = Fixed::from_int(100)) const;
     // Whether the command would be accepted. A question: it changes nothing, so one machine of
     // a network match may ask it alone.
     bool validate_command(const InputCommand& cmd, uint32_t execution_tick) const;
     // Where the host's orders go instead of the command queue, while one is set: a network
    // match hands them to its lockstep session, and a view that only wants an order's commands
    // collects them (encode_orders). Every issuer comes through submit_commands, so no order
    // method can go round it. The orders a tick gives itself (the AI's) never go to the sink.
    // The sink answers whether it took the commands, all of them or none. Returns the sink
    // that was set before. A host setting: not match state, and a new match keeps it.
    using OrderSink = std::function<bool(const std::vector<InputCommand>&)>;
    OrderSink set_order_sink(OrderSink sink) { return std::exchange(order_sink_, std::move(sink)); }
    // Runs `issue` and returns the commands its orders would have put in the queue, putting
    // nothing there. They are judged as any order is, against the world as it is now; their
    // tick_id is the next tick, which whoever sends them on sets again.
    std::vector<InputCommand> encode_orders(const std::function<void()>& issue);
    size_t submit_commands(const std::vector<InputCommand>& commands);
    // Commands somebody has already issued, put in the queue for the next tick to apply, past the
    // order sink: the lockstep session's agreed orders, and a recording being checked. All of them
    // or none; false when the queue cannot hold them. Only net/ and the replay check call it
    // (tools/check_bridge_methods.py).
    bool queue_received_commands(const std::vector<InputCommand>& commands) {
        return world_.commands.inject_local_commands(commands);
    }
     size_t issue_commands(const std::vector<EntityId>& entities, FactionId player,
                           CommandType type, Fixed x = Fixed(), Fixed y = Fixed(), uint32_t extra = 0);


    // Called after every tick step() runs, with the clock already advanced.
    // A host watches a match through this (a test or a tool hashing each tick). One observer; null clears it.
    void set_tick_observer(std::function<void(Simulation&)> observer) { tick_observer_ = std::move(observer); }
    // Called with each system id just before it runs, in schedule order. For
    // profilers, tick tracing and tests; it must not change the simulation.
    void set_system_observer(std::function<void(SystemId)> observer) { system_observer_ = std::move(observer); }

    // A caller with a finer position than this rounds it down, so it never crosses a cell edge.
    bool is_land_position(Fixed x, Fixed y) const;
    bool validate_structure_placement(uint8_t structure_type, Fixed x, Fixed y) const;
    bool structure_site_claimed(uint8_t structure_type, Fixed x, Fixed y) const;
    // The build grid, and a structure of this kind snapped to it from a point: the one snap every
    // order, the preview and the AI use (production/build_grid.hpp).
    construction::BuildGrid build_grid() const;
    construction::GridFootprint snap_structure_site(uint8_t structure_type, Fixed x, Fixed y) const;
    StructureSite assess_structure_site(uint8_t structure_type, Fixed x, Fixed y, bool check_command_post = true, bool check_site_claims = true) const;
    bool validate_engineer_placement(Fixed x, Fixed y) const;
    bool validate_road_placement(Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y) const;
    const RoadNetwork& road_network() const { return world_.roads; }

    int unit_count(FactionId faction_id) const;
    // The units given, with every living member of the viewer's groups among them added: what a
    // player selecting those units has selected (units/unit_groups.hpp). Ascending, each once.
    std::vector<EntityId> with_whole_groups(const std::vector<EntityId>& units, FactionId viewer) const;
    int unit_cap_per_player() const { return units::unit_cap(world_.roster); }
    bool at_unit_cap(FactionId faction_id) const { return unit_count(faction_id) >= unit_cap_per_player(); }

    
    uint32_t simulation_tick() const { return world_.run.tick; }
    // The sides observing, a bit for each; 0 while nothing is tracked.
    uint8_t intelligence_observers() const { return world_.run.intelligence_tracking ? world_.run.observer_mask() : 0; }
    bool tracking_player_intelligence() const { return world_.run.intelligence_tracking; }
    // Builds a match's initial world from a scenario, in one fixed order (world_builder.cpp).
    // Returns empty on success, or why it could not. This replaces main.gd's set-up calls.
    // It starts a new match, and refuses while one is under way (see world_setup.hpp).
    std::string build_world(const ScenarioDefinition& scenario, const WorldBuildOptions& options = {});
    // What the layout generator made: the civilian buildings in the order they were placed.
    const LayoutState& layout() const { return world_.layout; }
    const WorldSummary& world_summary() const { return world_.summary; }
    bool ai_enabled() const { return world_.run.ai_enabled; }

    // Match recording. begin_match starts a record; it closes when the match ends.
    const MatchRecord& match_record() const { return world_.match_record; }
    // A call a host made, noted in the record; it changes the record only, not the match.
    void record_external_action(std::string name, std::vector<std::optional<Amount>> args);
    // A note kept with the record ("what the host called this match"). The record is the match's
    // output: it is not part of the state, so not hashed or saved.
    void set_match_record_info(const std::string& key, const std::string& value) {
        world_.match_record.set_info(key, value);
    }
    // A hash of everything that decides the match. Two runs that agree on every
    // hash played out the same way.
    uint64_t state_hash() const;
    // The whole simulation state as bytes (little-endian, field by field, ids in
    // ascending order) and a hash of those bytes. Unlike state_hash(), which is a
    // fixed digest of the parts that decide a match (kept for the legacy golden
    // until S13 replaces it), this grows as each manager's state moves into a world
    // resource (S9) until nothing is left out.
    void write_full_state(mow::sim::ByteWriter& out) const;
    // The mirror of write_full_state: replaces the whole simulation from bytes, which must be
    // exactly one save. All or nothing: the bytes are first read into a scratch simulation, and
    // this one is touched only if that works. False when the buffer is short, has bytes left
    // over, names something that cannot exist or does not agree with itself; then nothing here
    // has changed and load_error() says where it stopped.
    // If `expected_hash` is given, what was read must hash to it too (checked in the trial), which
    // catches a reader that disagrees with its writer before this simulation is touched.
    bool read_full_state(std::span<const uint8_t> bytes, std::optional<uint64_t> expected_hash = std::nullopt);
    // Which part of the last read_full_state stopped it, or empty if it succeeded. Diagnostic only.
    const std::string& load_error() const { return load_error_; }
    // What engineers have handed to the production line, oldest first. (Standing orders are
    // components: component_manager().)
    const std::vector<PlacedBuild>& placed_builds() const { return world_.build_log.placed; }
    uint64_t full_state_hash() const;
    bool playing_back() const { return world_.playback.cursor < world_.playback.orders.size(); }
    const std::vector<InputCommand>& command_log() const { return world_.command_log; }

    const ControlPointBattle& control_point_battle() const { return world_.control_points; }
    const ReinforcementDelivery& reinforcement_delivery() const { return world_.reinforcement_delivery; }
    const DeliveryRule& delivery_rule() const { return world_.delivery_rule; }

    // Forces arrive by transport. With this on, ground units are not built in
    // the theatre: an order pays for the unit, waits out its build and flight
    // time, then lands at the faction's airfield (or, for a side that has none
    // yet, its landing zone). Aircraft and boats keep their own arrival.
    // The records of world_state.hpp, under the names hosts and tests have always used.
    using InboundForce = rts::InboundForce;
    using GroundTransport = rts::GroundTransport;
    using TransportRoute = rts::TransportRoute;
    // The timings are in transport_timing.hpp; the figures (flight times, the most forces a side
    // may have in the air, paradrop and sea-lane reaches, ship capacity) are balance.json's.
    bool ground_fuel_burn() const { return world_.fuel.ground_burn; }
    // Ground vehicles of this side held still last tick for want of fuel.
    int fuel_starved_units(FactionId faction) const { return world_.fuel.starved[static_cast<size_t>(faction)]; }
    bool forces_by_transport() const { return world_.transport.by_transport; }
    // Where a faction's ground forces land, if anywhere.
    bool landing_site(FactionId faction, Fixed& x, Fixed& y) const;
    bool needs_delivery(UnitType type) const;
    // Empty when the faction can order this unit now, else why not.
    std::string delivery_refusal(FactionId faction, UnitType type) const;
    TransportRoute transport_route(FactionId faction, GroundTransport mode) const;
    std::string delivery_refusal_via(FactionId faction, UnitType type, GroundTransport mode) const;
    size_t issue_ground_transport_command(FactionId faction, UnitType type, GroundTransport mode);

    // Paratroop drops. A transport flies in from the west map edge and drops
    // the unit by parachute onto ground the faction can see right now. It
    // needs no airfield, but pays the catalog price at once and counts against
    // the unit cap and the in-air limit like any delivery. Only units marked
    // `airdrop` in the unit data can be dropped. The order is a BUILD command
    // from the command post with PARADROP_ORDER_FLAG, so it is recorded.
    static constexpr uint32_t PARADROP_ORDER_FLAG = 0x20000000u;
    static constexpr uint32_t ROAD_DELIVERY_ORDER_FLAG = 0x08000000u;
    static constexpr uint32_t RAIL_DELIVERY_ORDER_FLAG = 0x04000000u;
    // A sea delivery: this bit, the port id (0 for the best one) in bits 8 to 15
    // and the unit type in the low byte.
    static constexpr uint32_t SEA_DELIVERY_ORDER_FLAG = 0x02000000u;
    // A warship ordered at a port: this bit and the unit type in the low byte.
    static constexpr uint32_t NAVAL_ORDER_FLAG = 0x01000000u;
    // A BUILD from the command post with this bit asks for a fuel shipment,
    // so a shipment order is recorded and plays back like any other order.
    static constexpr uint32_t FUEL_SHIPMENT_ORDER_FLAG = 0x10000000u;
    size_t issue_fuel_shipment_command(FactionId faction, bool by_sea = false);
    // Drops lost because their aircraft was shot down, since the match began.
    int paradrops_lost(FactionId faction) const { return world_.transport.paradrops_lost[static_cast<size_t>(faction)]; }
    // The side's unarmed cargo aircraft, which flies shipments and drops in.
    std::optional<UnitType> cargo_aircraft_type(FactionId faction) const;
    // A stick is up to balance.json's max_paradrop_stick of one unit in a single sortie. Each pays the
    // catalog price and holds a unit-cap slot from the order; the one aircraft
    // carries them all, so shooting it down loses the whole stick.
    // The stick size rides in bits 8 to 15 of a paradrop order, the unit type
    // in the low byte. Zero there means one unit, as orders recorded before
    // sticks existed read.
    static constexpr uint32_t PARADROP_COUNT_SHIFT = 8;
    // Empty when the faction can drop `count` of this unit at this point now, else why not.
    std::string paradrop_refusal(FactionId faction, UnitType type, Fixed x, Fixed y, int count = 1) const;
    size_t issue_paradrop_command(FactionId faction, UnitType type, Fixed x, Fixed y, int count = 1);
    // Ticks from the order until the unit is on the ground at a drop this far east, as first
    // estimated; 0 for an unknown unit.
    uint32_t paradrop_ticks(UnitType type, Fixed x) const;
    // Sorties and shipments in the air: what the in-air limit counts.
    int inbound_count(FactionId faction) const;
    // Units in the air: a stick of three counts three. What the unit cap counts.
    int inbound_unit_count(FactionId faction) const;

    // Ports and the sea lanes. A side ships in only through a port it holds;
    // an armed enemy ship it can see in the lane blocks the order. Cargo ships
    // are real unarmed vessels: shoot one down and its load is lost.
    const PortNetwork& port_network() const { return world_.ports; }
    std::optional<UnitType> cargo_ship_type(FactionId faction) const;
    // The held port with a clear lane nearest the side's command post, or 0.
    uint32_t choose_port(FactionId faction) const;
    bool sea_lane_contested(FactionId faction, uint32_t port_id) const;
    // The facility to attack for the enemy port whose quay is nearest (x, y) and
    // within `radius`, if this side can see it now and it is still standing.
    // INVALID_ENTITY otherwise. The result is an ordinary ATTACK target.
    EntityId port_attack_target(FactionId faction, Fixed x, Fixed y, Fixed radius = Fixed::from_int(220)) const;
    // Empty when the side can ship this unit in now (port 0 picks the best port).
    std::string sea_delivery_refusal(FactionId faction, UnitType type, uint32_t port_id) const;
    size_t issue_sea_delivery_command(FactionId faction, UnitType type, uint32_t port_id);
    // Warships are not shipped in: they are built at a port the side holds and
    // launched at its berth after their build time.
    bool is_warship(UnitType type) const;
    std::string naval_order_refusal(FactionId faction, UnitType type) const;
    size_t issue_naval_command(FactionId faction, UnitType type);
    // Cargo ships shot down on their way, since the match began.
    int ships_lost(FactionId faction) const { return world_.transport.ships_lost[static_cast<size_t>(faction)]; }
    // A cargo ship carries up to balance.json's ship_capacity orders for the same port. Orders
    // placed within the convoy window of its departure share its hold.
    const std::vector<InboundForce>& inbound_forces() const { return world_.transport.inbound; }

    int match_result() const { return world_.match.result; } // -1 playing, 0 player won, 1 enemy won, 2 draw
    int match_victory_reason() const { return world_.match.victory_reason; } // 0 command post, 1 key sites
    int key_sites_required() const { return world_.match.key_sites_required; }
    uint32_t key_site_hold_ticks_required() const { return world_.match.key_site_hold_ticks_required; }
    int key_sites_held(FactionId faction) const {
        const auto index = static_cast<size_t>(faction);
        return index < world_.match.key_sites_held.size() ? world_.match.key_sites_held[index] : 0;
    }
    uint32_t key_site_hold_ticks(FactionId faction) const {
        const auto index = static_cast<size_t>(faction);
        return index < world_.match.key_site_hold_ticks.size() ? world_.match.key_site_hold_ticks[index] : 0;
    }
    uint32_t match_ticks() const { return world_.run.tick - world_.match.start_tick; }

    const VisionMap& vision_map() const { return world_.sight.vision; }
    const std::vector<std::array<Fixed, 2>>& radar_contacts(FactionId faction) const {
        static const std::vector<std::array<Fixed, 2>> empty;
        const auto index = static_cast<size_t>(faction);
        return index < world_.sight.radar_contacts.size() ? world_.sight.radar_contacts[index] : empty;
    }
    uint32_t vision_revision() const { return world_.sight.revision; }
    // Positions are rounded down by a caller that holds them finer, as for is_position_visible_to.
    bool can_see(FactionId faction, Fixed x, Fixed y) const { return world_.sight.vision.visible(faction, x, y); }
    bool can_see_sky(FactionId faction, Fixed x, Fixed y) const { return world_.sight.vision.visible_in_sky(faction, x, y); }
    bool vision_active() const { return world_.sight.active; }
    const SightingLog& last_known(FactionId faction) const { return world_.sight.sightings[static_cast<size_t>(faction)]; }
    int recon_flights_in_air(FactionId faction) const;
    bool on_recon_flight(EntityId entity) const { return world_.components.get_component<ReconFlight>(entity) != nullptr; }
    std::vector<EntityId> seen_enemies(FactionId faction) const;

    const FuelShipment* fuel_shipment(FactionId faction) const;
    const std::string& fuel_supply_reason(FactionId faction) const;
    // The HUD text for a side's last fuel order. Presentation only: never read by a rule.
    void note_fuel_supply_reason(FactionId faction, std::string text) { world_.fuel.reasons[static_cast<size_t>(faction)] = std::move(text); }
    std::vector<FuelDepotStatus> fuel_depots() const;
    // Every Materials site, its holder and whether a unit is on its way to take it.
    std::vector<MaterialSiteStatus> material_sites() const;

    // The power grid. A scenario adds its stations, loads and lines before the
    // match; from then on each side's Power state is what the grid delivers.
    const PowerGrid& power_grid() const { return world_.power_grid; }
    // Work on the grid is a HARVEST command with this bit, the kind of work
    // and the station or line id in `extra`, so it is recorded and plays back.
    // The unit drives to the target and acts when it arrives.
    static constexpr uint32_t POWER_ORDER_FLAG = 0x40000000u;
    using PowerOrder = rts::PowerOrder;
    static constexpr uint32_t power_order_extra(PowerOrder order, uint32_t target) {
        return POWER_ORDER_FLAG | (static_cast<uint32_t>(order) << 16) | (target & 0xFFFFu);
    }
    // Empty when the unit can be sent to do this now, else why not.
    std::string power_order_refusal(EntityId unit, PowerOrder order, uint32_t target) const;
    size_t issue_power_command(EntityId unit, FactionId faction, PowerOrder order, uint32_t target);
    using PowerTask = rts::PowerTask;
    const std::vector<PowerTask>& power_tasks() const { return world_.power_work.tasks; }
    // The last thing that went wrong with a side's grid work, for its HUD.
    const std::string& power_notice(FactionId faction) const { return world_.power_work.notices[static_cast<size_t>(faction)]; }

private:
    friend class WorldSetup;
    // The two other ways to write directly (neither is compiled into a host's code unless it
    // includes the header; tools/check_host_access.py says who may): the tests' seam
    // (tests/support/simulation_test_access.hpp) and the bridge's debug methods
    // (src/bridge/debug_access.hpp).
    friend struct SimulationTestAccess;
    friend struct SimulationDebugAccess;

    // DIRECT WRITES, down to the next comment of this kind. They change the match outside the
    // command queue, so no host may call them: WorldSetup does before the first tick, the two
    // seams above do for tests and for debug runs, and the tick's own code does. A host orders
    // with the issue_* methods and submit_commands, above.
    // Where the combat system tells shots and hits to the view (CombatPass, fire_pass.hpp).
    // For a caller that runs a piece of combat by itself and wants it told.
    presentation::CombatEventWorld combat_event_world();
    Entity create_unit(Fixed x, Fixed y);
    void move_unit(EntityId entity, Fixed x, Fixed y);
    // Replaces the unit's move order and clears any queued waypoints.
    void move_unit_with_route(EntityId entity, Fixed x, Fixed y, Fixed route_x, Fixed route_y);
    // Appends a waypoint after the unit's current move order and any waypoints
    // already queued. With no current move order the unit starts on it now.
    // Returns false when the target is not walkable or the queue is full.
    bool queue_unit_move_with_route(EntityId entity, Fixed x, Fixed y, Fixed route_x, Fixed route_y);
    void move_units_formation(
        const std::vector<EntityId>& entities,
        Fixed center_x,
        Fixed center_y,
        Fixed spacing,
        bool queued = false
    );
    void stop_unit(EntityId entity);
    void attack_unit(EntityId entity, EntityId target_id);
    void destroy_unit(EntityId entity);
    void patrol_unit(EntityId entity, Fixed x, Fixed y);
    void return_unit(EntityId entity);
    void build_structure(EntityId entity, Fixed x, Fixed y, UnitType unit_type);
    void install_fob(EntityId entity, Fixed x, Fixed y, InstallationType installation_type);
    void requisition_unit(EntityId entity, Fixed x, Fixed y, UnitType unit_type);
    void harvest_resource(EntityId entity, Fixed x, Fixed y);
    bool destroy_resource_site(EntityId entity, Fixed x, Fixed y);
    void defend_area(EntityId entity, Fixed x, Fixed y);
    bool apply_damage(EntityId entity, Amount damage);
    // Scenario setup may select a larger theater before a match starts. Keep
    // the default 320x320 world for existing simulations and tests.
    // Ignored unless both sides are at least a metre.
    void configure_world_size(Fixed width, Fixed height);
    void configure_theater_landmasses(
        Fixed first_center_x, Fixed first_center_y, Fixed first_width, Fixed first_height,
        Fixed second_center_x, Fixed second_center_y, Fixed second_width, Fixed second_height);
    // Closes the ground within `radius` of a point on land. A negative radius closes nothing.
    void block_civilian_area(Fixed x, Fixed y, Fixed radius);
    // Queues the structure, with an earthworks job first when the ground needs it.
    bool queue_structure(EntityId line, FactionId faction, uint8_t structure_type, Fixed x, Fixed y);
    bool queue_road(EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y);
    // A finished public road, drawn and driven on from the start. It must lie
    // wholly on walkable land and be 50 m to 20 km long.
    bool add_public_road(Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y);
    // Faction initialization
    EntityId create_faction_base(FactionId faction, Fixed x, Fixed y);
    void initialize_faction(FactionId faction_id, Fixed x, Fixed y);
    // Returns -1 without creating anything when the faction is at its unit cap.
    int create_unit_with_type(Fixed x, Fixed y, UnitType unit_type, FactionId faction_id);
    // Benchmarks raise this to probe beyond the gameplay limit.
    void set_unit_cap_per_player(int cap) { world_.roster.cap_override = cap; }
    void set_unit_faction(EntityId entity, FactionId faction_id);
    void enable_ai(bool enabled) { world_.run.ai_enabled = enabled; }
    // The observing side's last-known record of enemy units. While tracking is on, a
    // system in the tick schedule keeps it: a contact in sight refreshes its last-known
    // position, and one that leaves sight becomes a stale record. It used to be done by
    // whoever polled the bridge, so it depended on how often the presentation asked.
    void track_player_intelligence(FactionId observer, bool enabled) {
        world_.run.intelligence_tracking = enabled;
        world_.run.intelligence_observer = observer;
        world_.run.second_observer = 0;
    }
    // The same for every human side of a match: each keeps its own records. `sides` has a bit
    // (1 << FactionId) for each, one or two of them (player_intelligence_system.hpp says why not
    // three). Which side a machine's player is must not come into it: this is match state, so
    // every peer is given the same. False, and nothing changes, for any other set.
    bool track_players_intelligence(uint8_t sides);
    // What the world builder (or a test that builds the same world by hand) reports it made.
    void record_world_summary(const WorldSummary& summary) { world_.summary = summary; }
    // Feeds recorded orders back in at the tick each one originally ran.
    // Turn the AI off first: its orders are already in the recording.
    void play_back_commands(std::vector<InputCommand> commands);
    bool begin_control_point_battle(const std::vector<ControlPointDefinition>& points,
                                    FactionId player, FactionId enemy, uint32_t hold_duration_ticks);
    template <std::floating_point Time>
    bool begin_control_point_battle(const std::vector<ControlPointDefinition>&, FactionId, FactionId, Time) = delete;
    bool configure_reinforcement_delivery(Fixed x, Fixed y, Fixed radius, FactionId owner);
    bool select_reinforcement_delivery_zone(FactionId player, Fixed x, Fixed y);
    bool request_reinforcement_delivery(FactionId player);
    void set_reinforcement_resources(FactionId faction, Amount material, Amount energy);
    // Declares which side's delivery opens when its first airfield completes (build_world does
    // this from the scenario; a test that builds the same world by hand does it directly).
    void set_delivery_rule(const DeliveryRule& rule) { world_.delivery_rule = rule; }
    void set_forces_by_transport(bool enabled) { world_.transport.by_transport = enabled; }
    // Ground vehicles draw fuel from their side's store as they drive, at the
    // unit data's fuel_per_km. A vehicle whose side cannot pay for the next
    // step does not move; it can still turn its gun and fire.
    void set_ground_fuel_burn(bool enabled) { world_.fuel.ground_burn = enabled; }
    bool set_landing_zone(FactionId faction, Fixed x, Fixed y);
    // Orders a unit the way a faction normally gets one: delivered when the
    // transport rule is on for ground units, otherwise built by its line.
    bool order_unit(FactionId faction, UnitType type, Fixed x, Fixed y);
    bool order_delivery(FactionId faction, UnitType type);
    bool configure_transport_route(FactionId faction, GroundTransport mode,
                                   Fixed entry_x, Fixed entry_y, Fixed terminal_x, Fixed terminal_y);
    bool order_delivery_via(FactionId faction, UnitType type, GroundTransport mode);
    bool order_paradrop(FactionId faction, UnitType type, Fixed x, Fixed y, int count = 1);
    bool add_port(uint32_t id, Fixed x, Fixed y, Fixed berth_x, Fixed berth_y, Fixed entry_x, Fixed entry_y, int owner);
    bool order_sea_delivery(FactionId faction, UnitType type, uint32_t port_id);
    bool order_naval_unit(FactionId faction, UnitType type);
    // Arms the win condition: a side loses when its command post is destroyed.
    void begin_match(EntityId player_post, EntityId enemy_post);
    bool configure_key_site_victory(const std::vector<EntityId>& sites, int required, uint32_t hold_ticks);
    bool request_fuel_shipment(FactionId player);
    // The same load by cargo ship to a port the side holds (needs no airfield).
    bool request_sea_fuel_shipment(FactionId player);
    bool assign_fuel_depot(EntityId depot, FactionId holder);
    // Scenario setup: a Materials site that starts the match in a side's hands.
    bool assign_material_site(EntityId site, FactionId holder);
    Pathfinding& navigation_for(EntityId entity);
    // MEMBERS AND INTERNALS.
    // Reaches the world to check the resource list (tests/test_world_resources.cpp defines it).
    friend struct WorldResourcesProbe;
    // And to check that a reused simulation starts clean (tests/test_world_reuse.cpp).
    friend struct WorldReuseProbe;
    // Everything a match is made of (world.hpp).
    MatchWorld world_;
    // Empties the world's entities, as part of start().
    void clear_entities();
    // The orders queued on this host and those from the network, as systems of the tick.
    void process_commands();
    // The tick's commands with every order to a grouped unit given to all of its group (units/
    // unit_groups.hpp).
    std::vector<InputCommand> expand_group_orders(const std::vector<InputCommand>& commands) const;
    void process_command_internal(const InputCommand& cmd);
    // The same judgement as the tick makes it while applying the command. A ship's RETURN looks up
    // its naval base, and the tick's lookup is remembered: state that every machine writes alike.
    bool check_applied_command(const InputCommand& cmd);
    // Both of the above: `remember` is where a lookup is remembered, or null to write nothing.
    bool judge_command(const InputCommand& cmd, uint32_t execution_tick, const air::LogisticsWorld* remember) const;
    std::string load_error_;   // diagnostic of the last read_full_state; not state
    // Scratch for full_state_hash, which a network match takes every second: kept so its megabytes
    // are not allocated and grown each time. Emptied before every use; not state.
    mutable mow::sim::ByteWriter hash_bytes_;
    bool read_state_fields(mow::sim::ByteReader& in);
    // A position or spacing as a command's whole steps; false if 16 bits do not hold it. The product
    // with the scale is rounded to single precision and then to a step, halves away from zero, as
    // it always has been: what an order puts on the wire has not changed.
    bool encode_command_steps(Fixed metres, int16_t& steps) const;
    // A command's steps read back: over the scale, to the nearest 1/65536, which is where the
    // order then sends the unit.
    Fixed command_metres(int64_t steps) const { return Fixed::from_ratio(steps, world_.run.command_position_scale); }

    // Systems and managers. None of these holds any of a match's state: each manager is bound to
    // its resource in world_.
    combat::TargetIndex target_index_;   // scratch of the fire pass, rebuilt by every pass that fires: not state
    std::unique_ptr<AiPlayer> ai_player_;
    std::unique_ptr<AIManager> ai_manager_;
    // The host: not part of a match.
    OrderSink order_sink_;
    bool in_tick_ = false;   // while step() walks the schedule: orders given then are the tick's own
    std::function<void(Simulation&)> tick_observer_;
    bool trace_route_leg(EntityId entity, Fixed from_x, Fixed from_y, const MoveTarget& target,
                         std::vector<std::pair<Fixed, Fixed>>& route) const;
    void refresh_vision();
    // Sizes both sight grids to the world, and takes their ground heights from the terrain.
    void configure_sight_grids();
    void sample_sight_terrain();
    // A player order takes a recon plane off its flight plan and under normal
    // aircraft rules (endurance, return to an airfield, orbiting when idle).
    void release_recon_flight(EntityId entity);
    bool begin_airfield_return(EntityId entity);
    // A plain move re-plots a recon flight; any other order ends it (release_recon_flight).
    bool retasks_recon_flight(const InputCommand& cmd) const;
    bool retask_recon_flight(const InputCommand& cmd);
    // What each module is given of the world: each struct names what it reads and writes.
    air::LogisticsWorld logistics_world();
    movement::MovementWorld movement_world();
    fog::VisionRefreshWorld vision_refresh_world();
    matchflow::MatchDigestView match_digest_view() const;
    economy::HarvestOrderWorld harvest_order_world();
    economy::FuelOrderWorld fuel_order_world();
    transport::TransportView transport_view() const;
    transport::TransportOrderWorld transport_order_world();
    transport::LaunchWorld launch_world();
    transport::DeliverySystemWorld delivery_system_world();
    environment::PowerOrderView power_order_view() const;
    environment::PowerCommandWorld power_command_world();
    construction::MapView map_view() const;
    construction::SiteView site_view() const;
    environment::RoadOrderWorld road_order_world();
    units::SpawnWorld spawn_world();
    units::UnitRemovalWorld removal_world();
    fog::SightView sight_view() const;
    presentation::RadioEventWorld radio_event_world();

    // One system of the tick schedule (schedule.hpp). step() walks the schedule.
    void run_system(SystemId id);
    std::function<void(SystemId)> system_observer_;
    // The engineer's builds as they will be once the build orders queued for it have run.
    std::deque<PendingBuild> waiting_builds(EntityId engineer) const;
    void generate_layout(const ScenarioDefinition& scenario);
};

Simulation* runtime_simulation();

} // namespace rts
