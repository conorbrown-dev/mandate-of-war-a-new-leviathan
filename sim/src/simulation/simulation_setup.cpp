// World set-up, used before a match runs (hosts go through WorldSetup; tests call these directly).
#include "simulation/simulation.hpp"
#include "units/unit_groups.hpp"
#include <algorithm>
#include <bit>
#include "data/balance_rules.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/weapon.hpp"
#include "ecs/components/resources.hpp"
#include "mow/sim/trig.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/number_types.hpp"
#include "util/host_io.hpp"

namespace rts {

bool Simulation::track_players_intelligence(uint8_t sides) {
    const int count = std::popcount(sides);
    if (count < 1 || count > 2 || sides >= (1u << 3)) return false;
    const int first = std::countr_zero(sides);
    world_.run.intelligence_tracking = true;
    world_.run.intelligence_observer = static_cast<FactionId>(first);
    world_.run.second_observer = static_cast<uint8_t>(sides & ~(1u << first));
    return true;
}

Entity Simulation::create_unit(Fixed x, Fixed y) {
    if (world_.theater.water_rules && !is_land_position(x, y)) return Entity{};

    Entity entity = world_.entities.create_entity();
    air::clear_intelligence_memory(world_.logistics, entity.id);
    
    Position pos = {x, y, Fixed::zero()};
    Velocity vel{};
    const UntypedUnitRules& untyped = balance_rules().untyped_unit;
    Health hp = {untyped.health, untyped.health};
    
    Material mat = {balance_rules().economy.unit_supply_start, balance_rules().economy.unit_supply_capacity, Amount::zero()};
    
    Faction faction = {FactionId::ELITE_PRECISION};
    
    Weapon wep = {untyped.weapon_damage, untyped.weapon_range, untyped.weapon_reload_ticks,
                  untyped.weapon_projectile_speed, untyped.weapon_lead_bias, untyped.weapon_blast_radius, 0};
    
    world_.components.add_component(entity.id, pos);
    world_.components.add_component(entity.id, vel);
    world_.components.add_component(entity.id, hp);
    world_.components.add_component(entity.id, mat);
    world_.components.add_component(entity.id, faction);
    world_.components.add_component(entity.id, wep);
    
    world_.spatial.insert(entity.id, x, y);
    
    return entity;
}

bool Simulation::add_port(uint32_t id, Fixed x, Fixed y, Fixed berth_x, Fixed berth_y, Fixed entry_x, Fixed entry_y, int owner) {
    Port port;
    port.id = id;
    port.x = x;
    port.y = y;
    port.berth_x = berth_x;
    port.berth_y = berth_y;
    port.entry_x = entry_x;
    port.entry_y = entry_y;
    port.owner = owner;
    return world_.ports.add(port);
}

void Simulation::begin_match(EntityId player_post, EntityId enemy_post) {
    world_.match.player_post = player_post;
    world_.match.enemy_post = enemy_post;
    world_.match.result = -1;
    world_.match.victory_reason = 0;
    world_.match.key_sites.clear();
    world_.match.key_sites_required = 0;
    world_.match.key_site_hold_ticks_required = 0;
    world_.match.key_sites_held.fill(0);
    world_.match.key_site_hold_ticks.fill(0);
    if (const auto* owner = world_.components.get_component<Faction>(player_post)) world_.match.player_faction = owner->faction_id;
    if (const auto* owner = world_.components.get_component<Faction>(enemy_post)) world_.match.enemy_faction = owner->faction_id;
    world_.match.start_tick = world_.run.tick;
    world_.match_record.begin(world_.run.tick, Fixed::from_int(world_.run.command_position_scale));
    world_.match_record.set_info("ai_doctrine", ai_manager_->doctrine().key);
    world_.match_record.set_info("ai_difficulty", ai_manager_->difficulty().key);
    world_.match_record.set_info("player_post", std::to_string(player_post));
    world_.match_record.set_info("enemy_post", std::to_string(enemy_post));
    for (const EntityId post : {player_post, enemy_post}) {
        const auto* position = world_.components.get_component<Position>(post);
        const auto* faction = world_.components.get_component<Faction>(post);
        if (position && faction) world_.sight.sources.push_back({faction->faction_id, position->x, position->y,
                                                            balance_rules().structures.observers.command_post_view_range, balance_rules().structures.observers.command_post_eye_height});
    }
    configure_sight_grids();
    sample_sight_terrain();
    world_.sight.active = true;
    refresh_vision();
}

bool Simulation::configure_key_site_victory(const std::vector<EntityId>& sites, int required, uint32_t hold_ticks) {
    if (world_.match.player_post == INVALID_ENTITY || world_.match.result != -1 || sites.empty() ||
        required <= 0 || required > static_cast<int>(sites.size()) || hold_ticks == 0 ||
        world_.match.player_faction == world_.match.enemy_faction) return false;
    std::vector<EntityId> unique = sites;
    std::sort(unique.begin(), unique.end());   // total-order: plain ids, equal ones cannot be told apart
    if (std::adjacent_find(unique.begin(), unique.end()) != unique.end()) return false;
    for (const auto id : unique) {
        if (!world_.production.resource_nodes.contains(id)) return false;
    }
    world_.match.key_sites = std::move(unique);
    world_.match.key_sites_required = required;
    world_.match.key_site_hold_ticks_required = hold_ticks;
    world_.match.key_sites_held.fill(0);
    world_.match.key_site_hold_ticks.fill(0);
    world_.match_record.set_info("key_site_victory", std::to_string(required) + "/" +
        std::to_string(sites.size()) + " for " + std::to_string(hold_ticks) + " ticks");
    return true;
}

void Simulation::record_external_action(std::string name, std::vector<std::optional<Amount>> args) {
    world_.match_record.add_action(world_.run.tick, std::move(name), std::move(args));
}

void Simulation::play_back_commands(std::vector<InputCommand> commands) {
    std::stable_sort(commands.begin(), commands.end(), [](const InputCommand& a, const InputCommand& b) { return a.tick_id < b.tick_id; });
    world_.playback.orders = std::move(commands);
    world_.playback.cursor = 0;
}

bool Simulation::begin_control_point_battle(const std::vector<ControlPointDefinition>& points,
                                            FactionId player, FactionId enemy, uint32_t hold_duration_ticks) {
    return world_.control_points.begin(points, player, enemy, hold_duration_ticks);
}

void Simulation::set_reinforcement_resources(FactionId faction, Amount material, Amount energy) {
    const EntityId line = construction::faction_line(world_.production, faction);
    auto storage = world_.production.storages.find(line);
    if (storage == world_.production.storages.end()) return;
    storage->second.metal_storage = mow::sim::max(Amount::zero(), material);
    storage->second.energy_storage = mow::sim::max(Amount::zero(), energy);
    storage->second.tactical.materials.current = storage->second.metal_storage;
    storage->second.tactical.fuel.current = mow::sim::min(storage->second.energy_storage,
                                                          storage->second.tactical.fuel.capacity);
}

bool Simulation::apply_damage(EntityId entity, Amount damage) {
    auto* health = world_.components.get_component<Health>(entity);
    if (!health) return false;
    health->current -= damage;
    health->is_dead = health->current <= Amount::zero();
    return true;
}

void Simulation::configure_world_size(Fixed width, Fixed height) {
    if (width < Fixed::one() || height < Fixed::one()) return;
    world_.theater.width = width;
    world_.theater.height = height;

    world_.run.command_position_scale = std::max(width, height) > Fixed::from_int(327) ? 1 : kFineCommandScale;

    world_.terrain.set_world_bounds(width, height);
    // Navigation stays at the 320 cell strategic resolution of the authored heightmap.
    const Pathfinding grid = Pathfinding::over_theater(width, height);
    world_.grids.ground = grid;
    world_.grids.naval = grid;
    world_.grids.air = grid;
}

void Simulation::configure_theater_landmasses(
    Fixed first_center_x, Fixed first_center_y, Fixed first_width, Fixed first_height,
    Fixed second_center_x, Fixed second_center_y, Fixed second_width, Fixed second_height) {
    // Twice the offset against the whole side, so that no half is ever rounded. On the edge is inside.
    auto inside = [](Fixed x, Fixed y, Fixed cx, Fixed cy, Fixed width, Fixed height) {
        const Fixed dx = mow::sim::abs(x - cx), dy = mow::sim::abs(y - cy);
        return dx + dx <= width && dy + dy <= height;
    };
    for (int y = 0; y < 320; ++y) {
        for (int x = 0; x < 320; ++x) {
            const Fixed world_x = world_.grids.ground.to_world_x(x);
            const Fixed world_y = world_.grids.ground.to_world_y(y);
            const bool land = inside(world_x, world_y, first_center_x, first_center_y, first_width, first_height) ||
                inside(world_x, world_y, second_center_x, second_center_y, second_width, second_height);
            world_.grids.ground.set_cell(x, y, land);
            world_.grids.naval.set_cell(x, y, !land);
        }
    }
    world_.theater.water_rules = true;
}

void Simulation::block_civilian_area(Fixed x, Fixed y, Fixed radius) {
    if (!is_land_position(x, y) || radius < Fixed::zero()) return;
    world_.grids.ground.block_world_area(x, y, radius);
}

bool Simulation::add_public_road(Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y) {
    const Fixed length = motion::length(end_x - start_x, end_y - start_y);
    if (length < Fixed::from_int(50) || length > Fixed::from_int(20000)) return false;
    const std::int64_t count = std::max<std::int64_t>(1, environment::half_cell_steps(length, world_.grids.ground.cell_extent()));
    for (std::int64_t sample = 0; sample <= count; ++sample) {
        if (!is_land_position(motion::along(start_x, end_x, sample, count), motion::along(start_y, end_y, sample, count))) return false;
    }
    if (!world_.roads.add_completed(start_x, start_y, end_x, end_y, get_road_settings().width)) return false;
    environment::apply_completed_road(world_.grids.ground, world_.roads.segments().back());
    return true;
}

EntityId Simulation::create_faction_base(FactionId faction, Fixed x, Fixed y) {
    const auto data = get_faction_start_data().find(faction);
    if (data == get_faction_start_data().end() ||
        !world_.grids.ground.is_walkable(world_.grids.ground.to_grid_x(x), world_.grids.ground.to_grid_y(y)) ||
        construction::faction_line(world_.production, faction) != INVALID_ENTITY) return INVALID_ENTITY;
    const auto id = create_unit(x, y).id;
    set_unit_faction(id, faction);
    world_.components.remove_component<Weapon>(id);
    const EconomyRules& economy = balance_rules().economy;
    world_.components.add_component(id, UnitData{economy.command_post_speed, economy.command_post_sight});
    world_.components.add_component(id, Health{economy.command_post_health, economy.command_post_health});
    const auto& start = data->second;
    economy::add_storage(world_.production, id, Storage{x, y, start.start_material, start.start_energy,
        economy.storage_capacity, economy.storage_capacity});
    ProductionLine line{}; line.storage_id = id; line.max_jobs = economy.production_queue_jobs;
    economy::add_production_line(world_.production, id, line);
    economy::add_faction_production_line(world_.production, faction, id);
    // Starting commanders do not generate resources. Economy comes from
    // territory sites claimed with harvest/extraction commands.
    return id;
}

void Simulation::initialize_faction(FactionId faction_id, Fixed x, Fixed y) {
    // Get faction start data
    const auto& faction_data = get_faction_start_data();
    auto it = faction_data.find(faction_id);
    if (it == faction_data.end()) {
        log_message("Unknown faction ID: %d\n", static_cast<int>(faction_id));
        return;
    }
    
    const auto& start_data = it->second;
    
    // Create storage for the faction
    int storage_id = static_cast<int>(faction_id) * 10000;
    rts::Storage storage{};
    storage.x = x;
    storage.y = y;
    storage.metal_storage = start_data.start_material;
    storage.energy_storage = start_data.start_energy;
    storage.metal_capacity = balance_rules().economy.storage_capacity;
    storage.energy_capacity = balance_rules().economy.storage_capacity;
    
    economy::add_storage(world_.production, static_cast<EntityId>(storage_id), storage);
    
    // Create production line for the faction
    int line_id = static_cast<int>(faction_id) * 10000 + 1;
    rts::ProductionLine line{};
    line.storage_id = static_cast<EntityId>(storage_id);
    line.build_speed_metal = Amount::one();
    line.build_speed_energy = Amount::one();
    line.active_jobs = 0;
    line.max_jobs = balance_rules().economy.production_queue_jobs;
    
    economy::add_production_line(world_.production, static_cast<EntityId>(line_id), line);
    economy::add_faction_production_line(world_.production, faction_id, static_cast<EntityId>(line_id));
    
    
    // Spawn starting units: each one as an order would bring it, a ground vehicle with its group
    // (units/unit_groups.hpp).
    for (size_t i = 0; i < start_data.start_units.size(); ++i) {
        const Fixed offset_x = Fixed::from_int(static_cast<std::int64_t>((i * 7) % 20) - 10);
        const Fixed offset_y = Fixed::from_int(static_cast<std::int64_t>((i * 11) % 20) - 10);
        units::spawn_group(spawn_world(), x + offset_x, y + offset_y, start_data.start_units[i], faction_id);
    }
}

void Simulation::set_unit_faction(EntityId entity, FactionId faction_id) {
    auto* faction = world_.components.get_component<Faction>(entity);
    if (faction) {
        faction->faction_id = faction_id;
    }
}

}  // namespace rts
