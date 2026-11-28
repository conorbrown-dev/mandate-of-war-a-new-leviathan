#pragma once
#include <optional>
#include <span>
#include <string>

#include <array>
#include <deque>
#include <functional>
#include <map>
#include <vector>

#include "spatial/spatial_grid.hpp"
#include "ecs/entity.hpp"
#include "ecs/component_manager.hpp"
#include "network/portable_snapshot.hpp"
#include "pathfinding/pathfinding.hpp"
#include "logistics/logistics.hpp"
#include "combat/combat_manager.hpp"
#include "production/production_manager.hpp"
#include "mow/sim/bytes.hpp"
#include "simulation/number_types.hpp"
#include "simulation/legacy_float.hpp"
#include "simulation/scenario_definition.hpp"
#include "simulation/order_state.hpp"
#include "simulation/schedule.hpp"
#include "network_port.hpp"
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
#include "simulation/match_record.hpp"
#include "production/requisition_manager.hpp"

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
    bool is_running() const { return running_; }
    // A tick has run in this world: the set-up path (world_setup.hpp) is closed to it.
    bool match_has_started() const { return tick_ > 0; }
    // And it can still run: no other world may take its place until it is stopped.
    bool match_under_way() const { return running_ && tick_ > 0; }


    SimulationState get_state() const;
    static constexpr size_t MAX_COMBAT_EVENTS = 2048;
    uint64_t combat_event_cursor() const { return combat_event_sequence_; }
    uint64_t combat_event_cursor(FactionId viewer) const {
        const auto index = static_cast<unsigned>(viewer);
        return index < 3 ? combat_event_viewer_sequences_[index] : 0;
    }
    std::vector<CombatPresentationEvent> combat_events_after(uint64_t cursor, FactionId viewer) const;
    // Command-network reports for one side (see radio_events.hpp). Reading
    // never consumes or changes anything.
    static constexpr size_t MAX_RADIO_EVENTS = 64;
    uint64_t radio_event_cursor(FactionId listener) const {
        const auto index = static_cast<unsigned>(listener);
        return index < 3 ? radio_event_sequences_[index] : 0;
    }
    std::vector<RadioEvent> radio_events_after(uint64_t cursor, FactionId listener) const;


    // Orders and spawns take Fixed. A host with floating-point numbers converts them at its edge
    // (src/edge/numbers.hpp), which refuses one that is no number.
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
    // Most waypoints one unit may hold, counting its current destination.
    static constexpr std::size_t MAX_MOVE_WAYPOINTS = 32;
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
    // `tolerance` metres inexact. An occupied spot is refused, never moved. A free spot that can
    // be built on is taken as it is. Otherwise the nearest of 16 directions on 4 rings out to
    // the tolerance, nearest ring first, that is free and can be built on; the moved place is on
    // a 1/256 m step, which a host's single-precision numbers hold exactly. Empty: refused. A
    // read-only query, for the preview and for giving the order.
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

    size_t entity_count() const { return entity_manager_.entity_count(); }
    // Changes whenever an entity is created or destroyed (ids are never reused in a match), and
    // otherwise stays put. A cheap token for presentation caches; it is not saved or hashed.
    uint64_t entity_epoch() const {
        return (static_cast<uint64_t>(entity_manager_.next_id()) << 32) | static_cast<uint64_t>(entity_manager_.entity_count());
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
    // and its arrival point) in order. It mirrors update_movement (straight while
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
    // Whole ticks since the record of this contact was last refreshed; -1 with no record.
    int intelligence_age_ticks(EntityId entity);
    // A record more than this many ticks old is stale. No record is not stale.
    static constexpr uint32_t STALE_INTELLIGENCE_TICKS = 100;
    bool is_intelligence_stale(EntityId entity);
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
    bool get_unit_is_dead(EntityId entity);
    bool apply_damage(EntityId entity, Amount damage);
    bool get_unit_faction_id(EntityId entity, FactionId& faction_id);

    Pathfinding& pathfinding() { return pathfinding_; }
    Pathfinding& naval_pathfinding() { return naval_pathfinding_; }
    Pathfinding& navigation_for(EntityId entity);
    const Pathfinding& navigation_for(EntityId entity) const;
     LogisticsManager& logistics_manager() { return logistics_manager_; }
     CombatManager& combat_manager() { return combat_manager_; }
     SpatialGrid& spatial_grid() { return spatial_grid_; }
     const SpatialGrid& spatial_grid() const { return spatial_grid_; }
     ProductionManager& production_manager() { return production_manager_; }
     RequisitionManager& requisition_manager() { return requisition_manager_; }
     // The transport is owned outside the simulation (see network_port.hpp). Null means a local match.
     void set_network_port(NetworkPort* port) { network_ = port; }
     NetworkPort* network_port() const { return network_; }
     bool is_multiplayer_session() const { return network_ && network_->is_multiplayer_session(); }
     CommandManager& command_manager() { return command_manager_; }
     ComponentManager& component_manager() { return component_manager_; }
     AIManager& ai_manager() { return *ai_manager_; }
     Terrain& terrain() { return terrain_; }
     const Terrain& terrain() const { return terrain_; }
     TerritorialControlManager& territorial_control() { return territorial_control_; }
     const TerritorialControlManager& territorial_control() const { return territorial_control_; }

     // A caller with a finer position than this rounds it down, so it never crosses into another cell.
     bool is_position_visible_to(FactionId faction, Fixed x, Fixed y) const;
     bool is_visible_to(FactionId faction, EntityId target) const;
     EntityId find_nearest_visible_enemy(FactionId faction, Fixed x, Fixed y, Fixed max_range = Fixed::from_int(100)) const;
     bool validate_command(const InputCommand& cmd, uint32_t execution_tick) const;
     size_t submit_commands(const std::vector<InputCommand>& commands);
     size_t issue_commands(const std::vector<EntityId>& entities, FactionId player,
                           CommandType type, Fixed x = Fixed(), Fixed y = Fixed(), uint32_t extra = 0);
    TerritorialControlManager& territorial_control_manager() { return territorial_control_; }


    // Called after every tick step() runs, with the clock already advanced.
    // This is how a replay recorder (src/replay/replay_recorder.hpp) watches a
    // match without the simulation owning a file. One observer; null clears it.
    void set_tick_observer(std::function<void(Simulation&)> observer) { tick_observer_ = std::move(observer); }
    // Called with each system id just before it runs, in schedule order. For
    // profilers, tick tracing and tests; it must not change the simulation.
    void set_system_observer(std::function<void(SystemId)> observer) { system_observer_ = std::move(observer); }

    // Scenario setup may select a larger theater before a match starts. Keep
    // the default 320x320 world for existing simulations and tests.
    // Ignored unless both sides are at least a metre.
    void configure_world_size(Fixed width, Fixed height);
    void configure_theater_landmasses(
        Fixed first_center_x, Fixed first_center_y, Fixed first_width, Fixed first_height,
        Fixed second_center_x, Fixed second_center_y, Fixed second_width, Fixed second_height);
    // A caller with a finer position than this rounds it down, so it never crosses a cell edge.
    bool is_land_position(Fixed x, Fixed y) const;
    // Closes the ground within `radius` of a point on land. A negative radius closes nothing.
    void block_civilian_area(Fixed x, Fixed y, Fixed radius);
    bool validate_structure_placement(uint8_t structure_type, Fixed x, Fixed y) const;
    bool structure_site_claimed(uint8_t structure_type, Fixed x, Fixed y) const;
    StructureSite assess_structure_site(uint8_t structure_type, Fixed x, Fixed y, bool check_command_post = true, bool check_site_claims = true) const;
    // Queues the structure, with an earthworks job first when the ground needs it.
    bool queue_structure(EntityId line, FactionId faction, uint8_t structure_type, Fixed x, Fixed y);
    bool validate_engineer_placement(Fixed x, Fixed y) const;
    bool validate_road_placement(Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y) const;
    bool queue_road(EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y);
    // A finished public road, drawn and driven on from the start. It must lie
    // wholly on walkable land and be 50 m to 20 km long.
    bool add_public_road(Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y);
    const RoadNetwork& road_network() const { return road_network_; }

    // Faction initialization
    EntityId create_faction_base(FactionId faction, Fixed x, Fixed y);
    void initialize_faction(FactionId faction_id, Fixed x, Fixed y);
    // Returns -1 without creating anything when the faction is at its unit cap.
    int create_unit_with_type(Fixed x, Fixed y, UnitType unit_type, FactionId faction_id);
    int unit_count(FactionId faction_id) const;
    int unit_cap_per_player() const { return unit_cap_override_ ? *unit_cap_override_ : balance_rules().economy.unit_cap_per_player; }
    // Benchmarks raise this to probe beyond the gameplay limit.
    void set_unit_cap_per_player(int cap) { unit_cap_override_ = cap; }
    bool at_unit_cap(FactionId faction_id) const { return unit_count(faction_id) >= unit_cap_per_player(); }
    void set_unit_faction(EntityId entity, FactionId faction_id);

    
    uint32_t simulation_tick() const { return tick_; }
    void enable_ai(bool enabled) { ai_enabled_ = enabled; }
    // The observing side's last-known record of enemy units. While tracking is on, a
    // system in the tick schedule keeps it: a contact in sight refreshes its last-known
    // position, and one that leaves sight becomes a stale record. It used to be done by
    // whoever polled the bridge, so it depended on how often the presentation asked.
    void track_player_intelligence(FactionId observer, bool enabled) { intelligence_tracking_ = enabled; intelligence_observer_ = observer; }
    bool tracking_player_intelligence() const { return intelligence_tracking_; }
    // Builds a match's initial world from a scenario, in one fixed order (world_builder.cpp).
    // Returns empty on success, or why it could not. This replaces main.gd's set-up calls.
    // It starts a new match, and refuses while one is under way (see world_setup.hpp).
    std::string build_world(const ScenarioDefinition& scenario, const WorldBuildOptions& options = {});
    // What the layout generator made: the civilian buildings in the order they were placed.
    const LayoutState& layout() const { return layout_; }
    const WorldSummary& world_summary() const { return world_summary_; }
    // What the world builder (or a test that builds the same world by hand) reports it made.
    void record_world_summary(const WorldSummary& summary) { world_summary_ = summary; }
    bool ai_enabled() const { return ai_enabled_; }

    // Match recording. begin_match starts a record; it closes when the match ends.
    MatchRecord& match_record() { return match_record_; }
    const MatchRecord& match_record() const { return match_record_; }
    // A presentation-layer call that changed the match outside the command queue.
    void record_external_action(std::string name, std::vector<std::optional<Amount>> args);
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
    const OrderState& order_state() const { return orders_; }
    OrderState& order_state() { return orders_; }
    uint64_t full_state_hash() const;
    // Feeds recorded orders back in at the tick each one originally ran.
    // Turn the AI off first: its orders are already in the recording.
    void play_back_commands(std::vector<InputCommand> commands);
    bool playing_back() const { return playback_cursor_ < playback_.size(); }
    const std::vector<InputCommand>& command_log() const { return command_log_; }

    bool begin_control_point_battle(const std::vector<ControlPointDefinition>& points,
                                    FactionId player, FactionId enemy, uint32_t hold_duration_ticks);
    template <std::floating_point Time>
    bool begin_control_point_battle(const std::vector<ControlPointDefinition>&, FactionId, FactionId, Time) = delete;
    const ControlPointBattle& control_point_battle() const { return control_point_battle_; }
    bool configure_reinforcement_delivery(Fixed x, Fixed y, Fixed radius, FactionId owner);
    bool select_reinforcement_delivery_zone(FactionId player, Fixed x, Fixed y);
    bool request_reinforcement_delivery(FactionId player);
    void set_reinforcement_resources(FactionId faction, Amount material, Amount energy);
    const ReinforcementDelivery& reinforcement_delivery() const { return reinforcement_delivery_; }
    const DeliveryRule& delivery_rule() const { return delivery_rule_; }
    // Declares which side's delivery opens when its first airfield completes (build_world does
    // this from the scenario; a test that builds the same world by hand does it directly).
    void set_delivery_rule(const DeliveryRule& rule) { delivery_rule_ = rule; }

    // Forces arrive by transport. With this on, ground units are not built in
    // the theatre: an order pays for the unit, waits out its build and flight
    // time, then lands at the faction's airfield (or, for a side that has none
    // yet, its landing zone). Aircraft and boats keep their own arrival.
    struct InboundForce {
        FactionId faction;
        UnitType type;
        uint32_t arrive_tick;
        // A paratroop drop lands at its drop point instead of the landing site.
        bool airdrop = false;
        Fixed drop_x{};
        Fixed drop_y{};
        // Orders the drop count from, so each paratrooper lands on its own spot.
        uint32_t drop_sequence = 0;
        // A stick jumps together from one aircraft: units still to land, and
        // how many are already down (always 1 and 0 for anything but a drop).
        int count = 1;
        int dropped = 0;
        // A drop flies in on a cargo aircraft once its unit is ready. It is
        // released over the zone; if the aircraft is shot down first it is lost.
        uint32_t launch_tick = 0;
        EntityId transport = INVALID_ENTITY;
        bool released = false;
        // AIR is the original airfield delivery. ROAD and RAIL use authored
        // ground corridors and unload at their respective terminal.
        uint8_t route_mode = 0;
        uint32_t order_id = 0;
        // SEA: the port the cargo ship is bound for.
        uint32_t port_id = 0;
        // A warship ordered at a port: it is launched at the berth, not shipped.
        bool naval_build = false;
    };
    enum class GroundTransport : uint8_t { AIR = 0, ROAD = 1, RAIL = 2, SEA = 3 };
    struct TransportRoute {
        bool enabled = false;
        Fixed entry_x, entry_y;
        Fixed terminal_x, terminal_y;
    };
    // The timings are in transport_timing.hpp; the figures (flight times, the most forces a side
    // may have in the air, paradrop and sea-lane reaches, ship capacity) are balance.json's.
    void set_forces_by_transport(bool enabled) { forces_by_transport_ = enabled; }
    // Ground vehicles draw fuel from their side's store as they drive, at the
    // unit data's fuel_per_km. A vehicle whose side cannot pay for the next
    // step does not move; it can still turn its gun and fire.
    void set_ground_fuel_burn(bool enabled) { ground_fuel_burn_ = enabled; }
    bool ground_fuel_burn() const { return ground_fuel_burn_; }
    // Ground vehicles of this side held still last tick for want of fuel.
    int fuel_starved_units(FactionId faction) const { return fuel_starved_[static_cast<size_t>(faction)]; }
    bool forces_by_transport() const { return forces_by_transport_; }
    bool set_landing_zone(FactionId faction, Fixed x, Fixed y);
    // Where a faction's ground forces land, if anywhere.
    bool landing_site(FactionId faction, Fixed& x, Fixed& y) const;
    bool needs_delivery(UnitType type) const;
    // Empty when the faction can order this unit now, else why not.
    std::string delivery_refusal(FactionId faction, UnitType type) const;
    // Orders a unit the way a faction normally gets one: delivered when the
    // transport rule is on for ground units, otherwise built by its line.
    bool order_unit(FactionId faction, UnitType type, Fixed x, Fixed y);
    bool order_delivery(FactionId faction, UnitType type);
    bool configure_transport_route(FactionId faction, GroundTransport mode,
                                   Fixed entry_x, Fixed entry_y, Fixed terminal_x, Fixed terminal_y);
    TransportRoute transport_route(FactionId faction, GroundTransport mode) const;
    std::string delivery_refusal_via(FactionId faction, UnitType type, GroundTransport mode) const;
    bool order_delivery_via(FactionId faction, UnitType type, GroundTransport mode);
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
    int paradrops_lost(FactionId faction) const { return paradrops_lost_[static_cast<size_t>(faction)]; }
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
    bool order_paradrop(FactionId faction, UnitType type, Fixed x, Fixed y, int count = 1);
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
    bool add_port(uint32_t id, Fixed x, Fixed y, Fixed berth_x, Fixed berth_y, Fixed entry_x, Fixed entry_y, int owner);
    PortNetwork& port_network() { return port_network_; }
    const PortNetwork& port_network() const { return port_network_; }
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
    bool order_sea_delivery(FactionId faction, UnitType type, uint32_t port_id);
    size_t issue_sea_delivery_command(FactionId faction, UnitType type, uint32_t port_id);
    // Warships are not shipped in: they are built at a port the side holds and
    // launched at its berth after their build time.
    bool is_warship(UnitType type) const;
    std::string naval_order_refusal(FactionId faction, UnitType type) const;
    bool order_naval_unit(FactionId faction, UnitType type);
    size_t issue_naval_command(FactionId faction, UnitType type);
    // Cargo ships shot down on their way, since the match began.
    int ships_lost(FactionId faction) const { return ships_lost_[static_cast<size_t>(faction)]; }
    // A cargo ship carries up to balance.json's ship_capacity orders for the same port. Orders
    // placed within the convoy window of its departure share its hold.
    const std::vector<InboundForce>& inbound_forces() const { return inbound_forces_; }

    // Arms the win condition: a side loses when its command post is destroyed.
    void begin_match(EntityId player_post, EntityId enemy_post);
    bool configure_key_site_victory(const std::vector<EntityId>& sites, int required, uint32_t hold_ticks);
    int match_result() const { return match_result_; } // -1 playing, 0 player won, 1 enemy won, 2 draw
    int match_victory_reason() const { return match_victory_reason_; } // 0 command post, 1 key sites
    int key_sites_required() const { return key_sites_required_; }
    uint32_t key_site_hold_ticks_required() const { return key_site_hold_ticks_required_; }
    int key_sites_held(FactionId faction) const {
        const auto index = static_cast<size_t>(faction);
        return index < key_sites_held_.size() ? key_sites_held_[index] : 0;
    }
    uint32_t key_site_hold_ticks(FactionId faction) const {
        const auto index = static_cast<size_t>(faction);
        return index < key_site_hold_ticks_.size() ? key_site_hold_ticks_[index] : 0;
    }
    uint32_t match_ticks() const { return tick_ - match_start_tick_; }

    const VisionMap& vision_map() const { return vision_map_; }
    const std::vector<std::array<Fixed, 2>>& radar_contacts(FactionId faction) const {
        static const std::vector<std::array<Fixed, 2>> empty;
        const auto index = static_cast<size_t>(faction);
        return index < radar_contacts_.size() ? radar_contacts_[index] : empty;
    }
    uint32_t vision_revision() const { return vision_revision_; }
    // Positions are rounded down by a caller that holds them finer, as for is_position_visible_to.
    bool can_see(FactionId faction, Fixed x, Fixed y) const { return vision_map_.visible(faction, x, y); }
    bool can_see_sky(FactionId faction, Fixed x, Fixed y) const { return vision_map_.visible_in_sky(faction, x, y); }
    bool vision_active() const { return vision_active_; }
    const SightingLog& last_known(FactionId faction) const { return sightings_[static_cast<size_t>(faction)]; }
    int recon_flights_in_air(FactionId faction) const;
    bool on_recon_flight(EntityId entity) const { return orders_.recon_flights.contains(entity); }
    std::vector<EntityId> seen_enemies(FactionId faction) const;

    bool request_fuel_shipment(FactionId player);
    // The same load by cargo ship to a port the side holds (needs no airfield).
    bool request_sea_fuel_shipment(FactionId player);
    const FuelShipment* fuel_shipment(FactionId faction) const;
    const std::string& fuel_supply_reason(FactionId faction) const;
    // The HUD text for a side's last fuel order. Presentation only: never read by a rule.
    void note_fuel_supply_reason(FactionId faction, std::string text) { fuel_supply_reasons_[static_cast<size_t>(faction)] = std::move(text); }
    bool assign_fuel_depot(EntityId depot, FactionId holder);
    // Scenario setup: a Materials site that starts the match in a side's hands.
    bool assign_material_site(EntityId site, FactionId holder);
    std::vector<FuelDepotStatus> fuel_depots() const;
    // Every Materials site, its holder and whether a unit is on its way to take it.
    std::vector<MaterialSiteStatus> material_sites() const;

    // The power grid. A scenario adds its stations, loads and lines before the
    // match; from then on each side's Power state is what the grid delivers.
    PowerGrid& power_grid() { return power_grid_; }
    const PowerGrid& power_grid() const { return power_grid_; }
    // Work on the grid is a HARVEST command with this bit, the kind of work
    // and the station or line id in `extra`, so it is recorded and plays back.
    // The unit drives to the target and acts when it arrives.
    static constexpr uint32_t POWER_ORDER_FLAG = 0x40000000u;
    enum class PowerOrder : uint8_t { CAPTURE_STATION = 1, CAPTURE_LINE = 2, SEVER_LINE = 3, REPAIR_LINE = 4 };
    static constexpr uint32_t power_order_extra(PowerOrder order, uint32_t target) {
        return POWER_ORDER_FLAG | (static_cast<uint32_t>(order) << 16) | (target & 0xFFFFu);
    }
    // Empty when the unit can be sent to do this now, else why not.
    std::string power_order_refusal(EntityId unit, PowerOrder order, uint32_t target) const;
    size_t issue_power_command(EntityId unit, FactionId faction, PowerOrder order, uint32_t target);
    struct PowerTask {
        EntityId unit = INVALID_ENTITY;
        PowerOrder order = PowerOrder::CAPTURE_LINE;
        uint32_t target = 0;
        Fixed x;
        Fixed y;
    };
    const std::vector<PowerTask>& power_tasks() const { return power_tasks_; }
    // The last thing that went wrong with a side's grid work, for its HUD.
    const std::string& power_notice(FactionId faction) const { return power_notices_[static_cast<size_t>(faction)]; }

private:
    friend class WorldSetup;
    // Empties the world's entities, as part of start().
    void clear_entities();
    // The orders queued on this host and those from the network, as systems of the tick.
    void process_commands();
    void process_network_commands();
    void process_command_internal(const InputCommand& cmd);
    void record_combat_event(CombatEventKind kind, EntityId entity, Fixed vx = Fixed(), Fixed vy = Fixed());
    uint64_t combat_event_sequence_ = 0; // Monotonic even across match resets.
    std::array<uint64_t, 3> combat_event_viewer_sequences_{};
    std::deque<CombatPresentationEvent> combat_events_;
    void record_radio_event(RadioEventKind kind, FactionId listener, Fixed x, Fixed y,
                            int count = 1, EntityId subject = INVALID_ENTITY);
    void update_air_threat_reports();
    std::array<uint64_t, 3> radio_event_sequences_{}; // Monotonic across resets.
    std::array<std::deque<RadioEvent>, 3> radio_events_;
    struct AirThreat { bool active = false; uint32_t last_seen_tick = 0; };
    std::array<AirThreat, 3> air_threats_{};
    void refresh_unit_counts();
    static constexpr size_t FACTION_COUNT = 3;
    // Recounted every economy phase so deaths free slots; creation increments.
    std::array<int, FACTION_COUNT> unit_counts_{};
    // Unset until a host sets one (or a saved state is read): the cap is then the data's. The data
    // is not read here, because a Simulation may be made before the data folder is known.
    std::optional<int> unit_cap_override_;

    bool running_{false};
    LayoutState layout_;
    WorldSummary world_summary_;
    DeliveryRule delivery_rule_;
    std::string load_error_;   // diagnostic of the last read_full_state; not state
    bool read_state_fields(mow::sim::ByteReader& in);
    bool intelligence_tracking_ = false;
    FactionId intelligence_observer_ = FactionId::ELITE_PRECISION;
    bool ai_enabled_ = true;
    std::vector<InputCommand> command_log_;
    uint32_t tick_{0};
    // Steps to the metre in a command's positions: kFineCommandScale in a theatre of 327 m or less,
    // which a 16-bit count of hundredths spans, and 1 in a larger one.
    static constexpr int32_t kFineCommandScale = 100;
    int32_t command_position_scale_{kFineCommandScale};
    // A position or spacing as a command's whole steps; false if 16 bits do not hold it. The product
    // with the scale is rounded to single precision and then to a step, halves away from zero, as
    // it always has been: what an order puts on the wire has not changed.
    bool encode_command_steps(Fixed metres, int16_t& steps) const;
    // A command's steps read back: over the scale, to the nearest 1/65536, which is where the
    // order then sends the unit.
    Fixed command_metres(int64_t steps) const { return Fixed::from_ratio(steps, command_position_scale_); }
    bool theater_water_rules_enabled_{false};

    EntityManager entity_manager_{false}; // Match references never alias a later spawn.
    ComponentManager component_manager_;
    SpatialGrid spatial_grid_{Fixed::from_int(100)};
    Pathfinding pathfinding_{320, 320, Fixed::one(), Fixed::from_int(-160), Fixed::from_int(-160)};
    Pathfinding naval_pathfinding_{320, 320, Fixed::one(), Fixed::from_int(-160), Fixed::from_int(-160)};
    Pathfinding air_pathfinding_{320, 320, Fixed::one(), Fixed::from_int(-160), Fixed::from_int(-160)};
    LogisticsManager logistics_manager_;
    CombatManager combat_manager_;
    ProductionManager production_manager_;
    NetworkPort* network_ = nullptr;
    CommandManager command_manager_;
    std::function<void(Simulation&)> tick_observer_;
    // Every standing movement order and flight plan: a world resource, not private memory.
    OrderState orders_;
    bool assign_move_target(EntityId entity, Fixed x, Fixed y, Fixed route_x, Fixed route_y);
    bool trace_route_leg(EntityId entity, Fixed from_x, Fixed from_y, const MoveTarget& target,
                         std::vector<std::pair<Fixed, Fixed>>& route) const;
    Terrain terrain_;
    // Ground a queued or finished structure stands on. x and y are exactly the queued job's target,
    // which is how finished earthworks find the pad to level.
    struct SiteClaim {
        Fixed x, y, half_x, half_y, pad_height;
    };
    bool site_claimed(Fixed x, Fixed y, Fixed half_x, Fixed half_y) const;
    bool command_post_site_claimed(Fixed x, Fixed y, Fixed half_x, Fixed half_y) const;
    std::vector<SiteClaim> site_claims_;
    void refresh_contact_grid();
    bool near_enemy(Fixed x, Fixed y, FactionId faction) const;
    std::array<uint8_t, 128 * 128> contact_grid_{};
    void update_match_result();
    void refresh_vision();
    void update_sightings(FactionId faction);
    bool is_airborne(EntityId entity) const;
    bool is_watched(FactionId faction, EntityId entity, Fixed x, Fixed y) const;   // at a unit's own place
    bool has_unit_near(FactionId faction, Fixed x, Fixed y, Fixed radius) const;
    // Sizes both sight grids to the world, and takes their ground heights from the terrain.
    void configure_sight_grids();
    void sample_sight_terrain();
    void update_recon_flights();
    // A player order takes a recon plane off its flight plan and under normal
    // aircraft rules (endurance, return to an airfield, orbiting when idle).
    void release_recon_flight(EntityId entity);
    void update_ferry_flights();
    void update_air_discipline();
    bool orbit_eligible(EntityId entity) const;
    bool nearest_friendly_airfield(FactionId faction, Fixed x, Fixed y, Fixed& ax, Fixed& ay) const;
    bool begin_airfield_return(EntityId entity);
    struct VisionSource { FactionId faction; Fixed x, y, radius, eye_height; };
    // A plain move re-plots a recon flight; any other order ends it (release_recon_flight).
    bool retasks_recon_flight(const InputCommand& cmd) const;
    bool retask_recon_flight(const InputCommand& cmd);
    FactionSightings sightings_{};
    uint32_t vision_terrain_revision_ = 0;
    std::vector<VisionSource> vision_sources_;
    // No-fog combat uses per-faction observer lists built once for the combat
    // phase. Sight still reads live positions and health for each candidate.
    std::array<std::vector<EntityId>, FACTION_COUNT> combat_observers_{};
    bool combat_observers_active_ = false;
    VisionMap vision_map_;
    VisionMap intel_map_;
    std::array<std::vector<std::array<Fixed, 2>>, 3> radar_contacts_;
    bool vision_active_ = false;
    uint32_t vision_revision_ = 0;
    Fixed world_width_;
    Fixed world_height_;
    MatchRecord match_record_;
    std::vector<InputCommand> playback_;
    size_t playback_cursor_ = 0;
    void feed_playback();
    void record_match_tick();
    MatchSample sample_factions() const;
    EntityId match_player_post_ = INVALID_ENTITY;
    EntityId match_enemy_post_ = INVALID_ENTITY;
    int match_result_ = -1;
    int match_victory_reason_ = 0;
    FactionId match_player_faction_ = FactionId::ELITE_PRECISION;
    FactionId match_enemy_faction_ = FactionId::MASS_WARFARE;
    std::vector<EntityId> key_site_victory_sites_;
    int key_sites_required_ = 0;
    uint32_t key_site_hold_ticks_required_ = 0;
    std::array<int, FACTION_COUNT> key_sites_held_{};
    std::array<uint32_t, FACTION_COUNT> key_site_hold_ticks_{};
    uint32_t match_start_tick_ = 0;
    void update_fuel_supply();
    std::vector<FuelCapture> fuel_captures_;
    std::vector<SiteCapture> site_captures_;
    void update_site_captures();
    std::vector<FuelShipment> fuel_shipments_;
    std::array<std::string, FACTION_COUNT> fuel_supply_reasons_{};
    RoadNetwork road_network_;
    PowerGrid power_grid_;
    std::vector<PowerTask> power_tasks_;
    std::array<std::string, FACTION_COUNT> power_notices_{};
    bool power_work_point(EntityId unit, PowerOrder order, uint32_t target, Fixed& x, Fixed& y) const;
    void order_power_work(EntityId unit, uint32_t extra);
    void update_power_grid();
    TerritorialControlManager territorial_control_;
     ControlPointBattle control_point_battle_;
     ReinforcementDelivery reinforcement_delivery_;
     bool forces_by_transport_ = false;
     bool ground_fuel_burn_ = false;
     std::array<int, FACTION_COUNT> fuel_starved_{};
     std::array<bool, FACTION_COUNT> has_landing_zone_{};
     std::array<std::array<Fixed, 2>, FACTION_COUNT> landing_zones_{};
     std::vector<InboundForce> inbound_forces_;
     std::array<std::array<TransportRoute, 2>, FACTION_COUNT> transport_routes_{};
     uint32_t next_transport_order_id_ = 1;
     uint32_t paradrop_sequence_ = 0;
    PortNetwork port_network_;
    std::array<int, FACTION_COUNT> ships_lost_{};
    EntityId launch_cargo_ship(FactionId faction, const Port& port);
    bool unload_at_port(const InboundForce& force, const Port& port);
    // Where transports come in from: one cell west of the westmost cell's centre, in single
    // precision.
    legacy::Single transport_entry_x() const;
    // The paradrop's schedule from the order, in ticks (transport_timing.hpp).
    transport::Schedule paradrop_schedule(const UnitPrototype& prototype, Fixed drop_x) const;
    // The port of these nearest the side's command post's store, the first listed of any as near;
    // the first listed if the side has no store. 0 for none.
    uint32_t nearest_port_to_post(FactionId faction, const std::vector<uint32_t>& ids) const;
    void update_ports();
    void sync_port_facilities();
    void repair_ports();
     std::array<int, FACTION_COUNT> paradrops_lost_{};
     // Puts a side's cargo aircraft in the air at the west map edge, level with
     // its destination, flying straight there. INVALID_ENTITY if it cannot.
     EntityId launch_cargo_aircraft(FactionId faction, Fixed x, Fixed y);
     void deliver_inbound_forces();
     bool land_paradrop(const InboundForce& force);
     RequisitionManager requisition_manager_;
    
    std::unique_ptr<AIManager> ai_manager_;

    // One system of the tick schedule (schedule.hpp). step() walks the schedule.
    void run_system(SystemId id);
    std::function<void(SystemId)> system_observer_;
    void prediction_phase();
    // Stops a unit at the end of its current leg and starts its next queued leg.
    void complete_move(EntityId entity);
    // Pushes overlapping ground units apart and ends moves whose destination
    // is already occupied. Runs at the end of prediction_phase.
    void separate_ground_units();
    void combat_phase();
    void update_roads();
    void update_control_points();
    void update_reinforcements();
    void refresh_vision_when_due();
    void update_engineer_builds();
    // Whether a structure here would overlap one of these builds. `slack` shrinks the distance
    // that counts as overlapping.
    bool overlaps_builds(const std::deque<PendingBuild>& builds, uint8_t structure_type, Fixed x, Fixed y, Fixed slack) const;
    // The engineer's builds as they will be once the build orders queued for it have run.
    std::deque<PendingBuild> waiting_builds(EntityId engineer) const;
    // An engineer given a move, stop, attack or similar order gives up its builds.
    void drop_builds_on_new_order(const InputCommand& cmd);
    void order_engineer_build(EntityId engineer, uint16_t build_type, Fixed x, Fixed y, bool queued);
    // Starts the front build of an engineer: works out where it stands and sends it there.
    // False (and the build is dropped) if there is nowhere to send it.
    bool start_engineer_build(EntityId engineer, PendingBuild& build);
    void update_player_intelligence();
    void generate_layout(const ScenarioDefinition& scenario);
    void logistics_phase();
    void economy_phase();
    void update_harvesters();
    void apply_completed_road(const RoadSegment& segment);
    // Ground units caught inside a finished structure step out to the nearest
    // walkable ground beyond its footprint, so a builder is never sealed in.
    void evict_ground_units(Fixed x, Fixed y, Fixed half_x, Fixed half_y);
};

Simulation* runtime_simulation();

} // namespace rts
