#include <map>
#include "simulation/number_types.hpp"
#include "ai/ai_manager.hpp"
#include "data/balance_rules.hpp"
#include "simulation/simulation.hpp"
#include "simulation/legacy_single.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/transport_timing.hpp"
#include "ecs/components/faction.hpp"
#include <algorithm>
#include <limits>
#include <optional>

namespace rts {

namespace {
// The AI's thresholds, alike for every style and difficulty: data/balance.json (ai).
const AIThresholds& thresholds() { return balance_rules().ai; }

// Where a unit is; every distance the AI compares is the exact distance between two such places.
motion::PlanarPoint place_of(const Simulation& simulation, EntityId unit) {
    return {simulation.get_unit_x(unit), simulation.get_unit_y(unit)};
}

// The nearest of the places offered, the first of equals; nothing until one is offered.
struct Nearest {
    bool found = false;
    Fixed dx, dy;
    bool closer(Fixed x, Fixed y) const { return !found || motion::squared_less(x, y, dx, dy); }
    void take(Fixed x, Fixed y) { found = true; dx = x; dy = y; }
};

// How close the AI brings a unit before it opens fire: a share (four fifths, as shipped) of the
// shorter of its weapon's range and its sight, rounded as single precision rounds that product,
// which is where the boundary has always been.
Fixed closing_range(Fixed weapon_range, Fixed view_range) {
    const Amount share = thresholds().closing_range_share;
    return (legacy::Single::from_fixed(mow::sim::min(weapon_range, view_range)) *
            legacy::Single::from_ratio(share.raw(), Amount::kOneRaw)).to_fixed();
}

bool is_recon_plane(const UnitPrototype& prototype) { return prototype.recon_loiter_ticks > 0; }

// A unit that does nothing but recon, unlike a boat or engineer that also can.
bool is_scout(const UnitPrototype& prototype) {
    return !prototype.is_aircraft && !prototype.is_naval && prototype.capabilities.size() == 1 &&
           prototype.capabilities.front() == SeizureCapability::RECON;
}

// Infantry formations (companies, brigades, divisions) are not part of the AI's
// vehicle line yet: it buys, ships and groups tanks. Ordering them is the
// player's for now (docs/STATUS.md, "Infantry formations").
bool is_infantry_formation(const UnitPrototype& prototype) { return prototype.soldiers > 0; }
} // namespace

UnitType AIManager::preferred_scout(std::optional<UnitType> held, UnitType candidate) {
    return held && *held < candidate ? *held : candidate;
}

// A new manager has no style, and takes none until it is asked for one: a Simulation can exist
// before the data folder is configured, as it does when the native skirmish loads. start()
// restores the data's defaults, and so does the first use of a manager nobody gave a style.
void AIManager::restore_default_doctrine() {
    set_doctrine(default_ai_doctrine());
    set_difficulty(default_ai_difficulty());
}

void AIManager::take_default_style_if_none() {
    if (state_.doctrine.key.empty()) set_doctrine(default_ai_doctrine());
    if (state_.difficulty.key.empty()) set_difficulty(default_ai_difficulty());
}

const AIDoctrine& AIManager::doctrine() const {
    return state_.doctrine.key.empty() ? default_ai_doctrine() : state_.doctrine;
}

const AIDifficulty& AIManager::difficulty() const {
    return state_.difficulty.key.empty() ? default_ai_difficulty() : state_.difficulty;
}

void AIManager::set_doctrine(const AIDoctrine& doctrine) {
    state_.doctrine = doctrine;
    state_.home_guard.clear();
    apply_wave_plan();
}

void AIManager::set_difficulty(const AIDifficulty& difficulty) {
    state_.difficulty = difficulty;
    state_.decision_interval_ticks = std::max(difficulty.decision_ticks, 1u);
}

// A style with its own wave numbers replaces the briefing's. Waves already
// sent keep counting; only the size of the next one changes.
void AIManager::apply_wave_plan() {
    const bool own = state_.doctrine.first_wave > 0;
    const int first = own ? state_.doctrine.first_wave : state_.scenario_first_wave;
    state_.wave_growth = own ? state_.doctrine.wave_growth : state_.scenario_wave_growth;
    state_.max_wave = own ? state_.doctrine.max_wave : state_.scenario_max_wave;
    if (first <= 0) return;
    state_.next_wave_size = first;
    for (int wave = 0; wave < state_.waves_launched; ++wave) state_.next_wave_size = std::min(state_.max_wave, state_.next_wave_size + state_.wave_growth);
}

void AIManager::set_simulation(Simulation* sim) {
    reset();
    simulation_ = sim;
}

void AIManager::set_faction_id(FactionId faction_id) {
    if (faction_id != FactionId::ELITE_PRECISION &&
        faction_id != FactionId::MASS_WARFARE &&
        faction_id != FactionId::INDUSTRIAL_EXPERIMENTAL) return;
    reset();
    state_.faction_id = faction_id;
}

bool AIManager::set_faction_index(int faction_index) {
    if (faction_index < 0 || faction_index > static_cast<int>(FactionId::INDUSTRIAL_EXPERIMENTAL)) return false;
    set_faction_id(static_cast<FactionId>(faction_index));
    return true;
}

void AIManager::update() {
    if (!simulation_) {
        return;
    }
    take_default_style_if_none();
    
    ++state_.ticks_since_decision;
    
    if (state_.ticks_since_decision >= state_.decision_interval_ticks) {
        state_.ticks_since_decision %= state_.decision_interval_ticks;
        update_visibility();
        update_sectors();
        gather_resources();
        order_paradrop(simulation_->production_manager().faction_line(state_.faction_id));
        produce_units();
        plan_expansion();
        update_scouts();
        update_waves();
        update_port_squad();
        update_port_repair();
        update_sweep();
        update_operational_plan();
        defend_base();
        
        if (!state_.visible_units.empty()) {
            attack_enemy();
        }
    }
}

void AIManager::reset() {
    state_.visible_units.clear();
    state_.enemy_units.clear();
    state_.army_groups.clear();
    state_.focus_target = INVALID_ENTITY;
    state_.expansion_target = INVALID_ENTITY;
    state_.front_x = state_.front_y = state_.staging_x = state_.staging_y = Fixed::zero();
    state_.ticks_since_decision = 0;
    state_.objective_set = false;
    state_.assault_active = false;
    state_.next_wave_size = state_.wave_growth = state_.max_wave = state_.waves_launched = 0;
    state_.expansion_unit = INVALID_ENTITY;
    state_.committed.clear();
    state_.sectors.clear();
    state_.scout_tasks.clear();
    state_.next_sweep_tick = state_.next_flight_tick = 0;
    state_.sweep_tasks.clear();
    state_.scenario_first_wave = state_.scenario_wave_growth = state_.scenario_max_wave = 0;
    state_.home_guard.clear();
    state_.port_squad.clear();
    state_.port_target = 0;
    state_.port_repair_target = 0;
    state_.next_repair_order_tick = 0;
    state_.port_repair_orders = 0;
    state_.first_seen.clear();
    state_.order_cursor = state_.mixed_cursor = 0;
    state_.scouts_on_order = 0;
    state_.arrived_scouts.clear();
    state_.recon_flights_ordered = 0;
    state_.airfield_orders = 0;
    state_.next_airfield_tick = 0;
    state_.fuel_shipments_ordered = 0;
    state_.next_fuel_order_tick = 0;
    state_.next_paradrop_tick = 0;
    state_.paradrops_ordered = 0;
    state_.sites_surveyed = false;
    state_.unknown_sites.clear();
    state_.enemy_sites.clear();
}

void AIManager::configure_assault(Fixed min_x, Fixed min_y, Fixed max_x, Fixed max_y, int first_wave, int wave_growth, int max_wave) {
    if (max_x <= min_x || max_y <= min_y || first_wave <= 0 || wave_growth < 0 || max_wave < first_wave) return;
    take_default_style_if_none();
    state_.area_min_x = min_x;
    state_.area_min_y = min_y;
    state_.area_max_x = max_x;
    state_.area_max_y = max_y;
    state_.sectors.clear();
    state_.scout_tasks.clear();
    state_.sweep_tasks.clear();
    // The middle of the area is the objective, and where the first sweep heads.
    state_.objective_x = state_.sweep_x = (state_.area_min_x + state_.area_max_x) / Fixed::from_int(2);
    state_.objective_y = state_.sweep_y = (state_.area_min_y + state_.area_max_y) / Fixed::from_int(2);
    state_.objective_set = true;
    state_.assault_active = true;
    // A first flight would otherwise leave on the opening tick, before the AI
    // has spent anything on the units that have to act on what it finds.
    state_.next_flight_tick = (simulation_ ? simulation_->simulation_tick() : 0) + state_.doctrine.first_recon_flight_ticks;
    state_.scenario_first_wave = first_wave;
    state_.scenario_wave_growth = wave_growth;
    state_.scenario_max_wave = max_wave;
    state_.waves_launched = 0;
    apply_wave_plan();
    state_.committed.clear();
    state_.home_guard.clear();
    state_.port_squad.clear();
    state_.port_target = 0;
    state_.port_repair_target = 0;
    state_.next_repair_order_tick = 0;
    state_.port_repair_orders = 0;
}

bool AIManager::is_recon_asset(EntityId unit) const {
    const auto* data = simulation_->component_manager().get_component<UnitData>(unit);
    if (!data) return false;
    const auto prototype = get_unit_prototypes().find(static_cast<UnitType>(data->unit_type));
    return prototype != get_unit_prototypes().end() && (is_scout(prototype->second) || is_recon_plane(prototype->second));
}

int AIManager::scout_count() const {
    if (!simulation_) return 0;
    int scouts = 0;
    for (EntityId unit : state_.visible_units) {
        const auto* data = simulation_->component_manager().get_component<UnitData>(unit);
        const auto prototype = data ? get_unit_prototypes().find(static_cast<UnitType>(data->unit_type)) : get_unit_prototypes().end();
        if (prototype != get_unit_prototypes().end() && is_scout(prototype->second)) ++scouts;
    }
    return scouts;
}

void AIManager::update_sectors() {
    if (!state_.assault_active) return;
    if (state_.sectors.empty()) {
        const Fixed sector_size = thresholds().sector_size;
        const Fixed two = Fixed::from_int(2), half_sector = sector_size / two;
        for (Fixed y = state_.area_min_y + half_sector; y < state_.area_max_y; y += sector_size) {
            for (Fixed x = state_.area_min_x + half_sector; x < state_.area_max_x; x += sector_size) {
                if (simulation_->is_land_position(x, y)) state_.sectors.push_back({x, y});
            }
        }
        if (state_.sectors.empty()) {
            state_.sectors.push_back({(state_.area_min_x + state_.area_max_x) / two, (state_.area_min_y + state_.area_max_y) / two});
        }
    }
    const uint32_t tick = simulation_->simulation_tick();
    for (auto& sector : state_.sectors) {
        if (simulation_->can_see(state_.faction_id, sector.x, sector.y)) sector.last_seen_tick = tick;
    }
}

// The patch nobody has looked at for longest, nearest first, leaving out any
// another scout is already heading for.
size_t AIManager::stalest_sector(Fixed x, Fixed y, EntityId scout, EntityId group) const {
    size_t best = 0;
    uint32_t best_age = std::numeric_limits<uint32_t>::max();
    Nearest nearest;
    for (size_t index = 0; index < state_.sectors.size(); ++index) {
        const bool taken = std::any_of(state_.scout_tasks.begin(), state_.scout_tasks.end(), [&](const auto& task) {
            return task.first != scout && task.second.sector == index;
        }) || std::any_of(state_.sweep_tasks.begin(), state_.sweep_tasks.end(), [&](const auto& task) {
            return task.first != group && task.second.sector == index;
        });
        if (taken && state_.sectors.size() > state_.scout_tasks.size() + state_.sweep_tasks.size()) continue;
        const auto& sector = state_.sectors[index];
        const uint32_t age = std::max(sector.last_seen_tick, sector.last_tasked_tick);
        const Fixed dx = sector.x - x, dy = sector.y - y;
        if (age < best_age || (age == best_age && nearest.closer(dx, dy))) {
            best = index;
            best_age = age;
            nearest.take(dx, dy);
        }
    }
    return best;
}

// A plane sees everything along its route in from the west edge, not only its
// destination, so a flight is scored on all the stale ground that route crosses.
// Equal routes go to the one nearest home, which favours nothing about the enemy.
size_t AIManager::plot_recon_flight(Fixed view_range, Fixed base_x, Fixed base_y) {
    const uint32_t tick = simulation_->simulation_tick();
    const auto stale = [&](const AiSector& sector) {
        const uint32_t looked = std::max(sector.last_seen_tick, sector.last_tasked_tick);
        return looked == 0 || tick - looked > thresholds().sector_stale_ticks;
    };
    const auto on_route = [&](const AiSector& destination, const AiSector& sector) {
        return mow::sim::abs(sector.y - destination.y) <= view_range && sector.x <= destination.x + view_range;
    };
    size_t best = 0;
    int best_score = -1;
    Nearest nearest_home;
    for (size_t index = 0; index < state_.sectors.size(); ++index) {
        int score = 0;
        for (const auto& sector : state_.sectors) {
            if (stale(sector) && on_route(state_.sectors[index], sector)) ++score;
        }
        const Fixed dx = state_.sectors[index].x - base_x, dy = state_.sectors[index].y - base_y;
        if (score > best_score || (score == best_score && nearest_home.closer(dx, dy))) {
            best = index;
            best_score = score;
            nearest_home.take(dx, dy);
        }
    }
    // The next flight leaves before this one arrives, so claim its ground now.
    const AiSector destination = state_.sectors[best];
    for (auto& sector : state_.sectors) {
        if (on_route(destination, sector)) sector.last_tasked_tick = tick;
    }
    return best;
}

void AIManager::update_scouts() {
    if (!state_.assault_active || state_.sectors.empty()) return;
    const uint32_t tick = simulation_->simulation_tick();
    for (auto task = state_.scout_tasks.begin(); task != state_.scout_tasks.end();) {
        const bool lost = std::find(state_.visible_units.begin(), state_.visible_units.end(), task->first) == state_.visible_units.end();
        task = lost ? state_.scout_tasks.erase(task) : std::next(task);
    }
    for (EntityId unit : state_.visible_units) {
        const auto* data = simulation_->component_manager().get_component<UnitData>(unit);
        if (!data || !is_recon_asset(unit) || simulation_->on_recon_flight(unit)) continue;
        const auto task = state_.scout_tasks.find(unit);
        const bool reached = task != state_.scout_tasks.end() && state_.sectors[task->second.sector].last_seen_tick > task->second.tasked_tick;
        const bool overdue = task != state_.scout_tasks.end() && tick - task->second.tasked_tick > state_.difficulty.scout_retask_ticks;
        if (task != state_.scout_tasks.end() && !reached && !overdue) continue;
        const auto at = place_of(*simulation_, unit);
        const size_t next = stalest_sector(at.x, at.y, unit);
        state_.sectors[next].last_tasked_tick = tick;
        state_.scout_tasks[unit] = {next, tick};
        simulation_->issue_commands({unit}, state_.faction_id, CommandType::MOVE, state_.sectors[next].x,
                                    state_.sectors[next].y);
    }
}

// With no contact, a wave searches in small groups, each on ground nobody else
// is watching or heading for, so the wave covers the search area side by side.
void AIManager::update_sweep() {
    if (!state_.assault_active || state_.sectors.empty() || state_.committed.empty()) return;
    const uint32_t tick = simulation_->simulation_tick();
    struct Group { Fixed x, y; int count = 0; };
    std::map<EntityId, Group> groups;
    for (EntityId unit : state_.visible_units) {
        if (!state_.committed.contains(unit) || is_recon_asset(unit)) continue;
        auto& group = groups[sweep_group(unit)];
        const auto at = place_of(*simulation_, unit);
        group.x += at.x;
        group.y += at.y;
        ++group.count;
    }
    std::erase_if(state_.sweep_tasks, [&](const auto& task) { return !groups.contains(task.first); });
    for (const auto& [key, group] : groups) {
        const auto task = state_.sweep_tasks.find(key);
        const bool reached = task != state_.sweep_tasks.end() && state_.sectors[task->second.sector].last_seen_tick > task->second.tasked_tick;
        const bool overdue = task != state_.sweep_tasks.end() && tick - task->second.tasked_tick >
            thresholds().sweep_leg_ticks * static_cast<uint32_t>(thresholds().sweep_overdue_legs);
        if (task != state_.sweep_tasks.end() && !reached && !overdue) continue;
        const Fixed count = Fixed::from_int(group.count);
        const size_t next = stalest_sector(group.x / count, group.y / count, INVALID_ENTITY, key);
        state_.sectors[next].last_tasked_tick = tick;
        state_.sweep_tasks[key] = {next, tick};
    }
}

bool AIManager::sweep_target(EntityId unit, Fixed& x, Fixed& y) const {
    const auto task = state_.sweep_tasks.find(sweep_group(unit));
    if (task == state_.sweep_tasks.end() || task->second.sector >= state_.sectors.size()) return false;
    x = state_.sectors[task->second.sector].x;
    y = state_.sectors[task->second.sector].y;
    return true;
}

bool AIManager::nearest_contact(Fixed x, Fixed y, Fixed& contact_x, Fixed& contact_y) const {
    Nearest best;
    const auto offer = [&](Fixed at_x, Fixed at_y) {
        if (!best.closer(at_x - x, at_y - y)) return;
        best.take(at_x - x, at_y - y);
        contact_x = at_x;
        contact_y = at_y;
    };
    for (const auto& [id, sighting] : simulation_->last_known(state_.faction_id)) {
        (void)id;
        offer(sighting.x, sighting.y);
    }
    for (const auto& contact : simulation_->radar_contacts(state_.faction_id)) {
        offer(contact[0], contact[1]);
    }
    return best.found;
}

// The AI's engineer rebuilds a damaged or ruined port of its own, once the
// opening is over (two minutes in, after the airfield), and only while the
// engineer has nothing else to do. It drives to the quay and stays; the work itself is
// the simulation's repair rule (an engineer of the owner at the quay).
void AIManager::update_port_repair() {
    state_.port_repair_target = 0;
    if (!state_.assault_active || !simulation_->port_network().active()) return;
    EntityId engineer = INVALID_ENTITY;
    for (EntityId unit : state_.visible_units) {
        if (simulation_->is_construction_unit(unit)) {
            engineer = unit;
            break;
        }
    }
    if (engineer == INVALID_ENTITY) return;
    const auto at = place_of(*simulation_, engineer);
    std::optional<Fixed> best;
    for (const auto& [id, port] : simulation_->port_network().ports()) {
        if (port.owner != static_cast<int>(state_.faction_id)) continue;
        // A port that is merely scratched is left alone; a ruin or a battered one is worth the trip.
        if (!port.destroyed &&
            port.hp > mow::sim::product(balance_rules().ports.max_health, thresholds().port_repair_below_share)) continue;
        const Fixed distance = motion::length(port.x - at.x, port.y - at.y);
        if (!best || distance < *best) {
            best = distance;
            state_.port_repair_target = id;
        }
    }
    if (state_.port_repair_target == 0) return;
    const Port& port = *simulation_->port_network().port(state_.port_repair_target);
    // The opening belongs to the airfield, which the same engineer builds; the
    // money for the repair is held from the start, the trip waits.
    if (simulation_->simulation_tick() < thresholds().port_opening_ticks) return;
    if (*best <= mow::sim::mul_div(balance_rules().ports.capture_radius, thresholds().port_repair_arrive_share.raw(),
                                   Amount::kOneRaw)) return; // already there, repairing
    // Someone else is using the engineer: wait until it is free.
    if (simulation_->has_move_target(engineer)) return;
    const uint32_t tick = simulation_->simulation_tick();
    if (tick < state_.next_repair_order_tick) return;
    state_.next_repair_order_tick = tick + thresholds().repair_order_spacing_ticks;
    if (simulation_->issue_commands({engineer}, state_.faction_id, CommandType::MOVE, port.x, port.y) > 0) {
        ++state_.port_repair_orders;
    }
}

// A small squad drives to the nearest port the AI does not hold and stays until
// it is taken, so the AI can ship forces in and deny the enemy a landing point.
// Ports are public coastal sites, so their positions are not hidden knowledge.
void AIManager::update_port_squad() {
    state_.port_target = 0;
    // The opening is spent on the first wave; ports come after it has gone.
    if (!state_.assault_active || state_.waves_launched < 1 || !simulation_->port_network().active()) return;
    const auto base = simulation_->production_manager().faction_line(state_.faction_id);
    if (base == INVALID_ENTITY) return;
    for (auto member = state_.port_squad.begin(); member != state_.port_squad.end();) {
        const bool lost = !std::binary_search(state_.visible_units.begin(), state_.visible_units.end(), *member);
        member = lost ? state_.port_squad.erase(member) : std::next(member);
    }
    const auto home = place_of(*simulation_, base);
    std::optional<Fixed> best_score;
    for (const auto& [id, port] : simulation_->port_network().ports()) {
        if (port.owner == static_cast<int>(state_.faction_id)) continue;
        // Neutral ports first: taking one costs nobody a fight.
        const Fixed score = motion::length(port.x - home.x, port.y - home.y) +
                            (port.owner >= 0 ? thresholds().held_port_penalty : Fixed::zero());
        if (!best_score || score < *best_score) {
            best_score = score;
            state_.port_target = id;
        }
    }
    if (state_.port_target == 0) {
        state_.port_squad.clear();
        return;
    }
    const Port& target = *simulation_->port_network().port(state_.port_target);
    // Top the squad up from idle fighting units, once there is an army to spare.
    std::vector<EntityId> idle;
    for (EntityId unit : state_.visible_units) {
        if (unit == base || unit == state_.expansion_unit || state_.committed.contains(unit) || state_.home_guard.contains(unit) ||
            state_.port_squad.contains(unit) || is_recon_asset(unit)) continue;
        const auto* data = simulation_->component_manager().get_component<UnitData>(unit);
        if (!data || data->speed <= Fixed::zero() || !simulation_->component_manager().get_component<Weapon>(unit)) continue;
        const auto prototype = get_unit_prototypes().find(static_cast<UnitType>(data->unit_type));
        if (prototype != get_unit_prototypes().end() && (prototype->second.is_naval || prototype->second.is_aircraft)) continue;
        idle.push_back(unit);
    }
    if (idle.size() >= static_cast<size_t>(thresholds().port_squad_spare_army)) {
        while (state_.port_squad.size() < static_cast<size_t>(thresholds().port_squad_size) && !idle.empty()) {
            state_.port_squad.insert(idle.back());
            idle.pop_back();
        }
    }
    for (EntityId unit : state_.port_squad) {
        const auto at = place_of(*simulation_, unit);
        if (!motion::within(at.x - target.x, at.y - target.y, thresholds().port_squad_reach)) {
            simulation_->issue_commands({unit}, state_.faction_id, CommandType::MOVE, target.x, target.y);
        }
    }
}

void AIManager::update_waves() {
    if (!state_.assault_active) return;
    const auto base = simulation_->production_manager().faction_line(state_.faction_id);
    if (base == INVALID_ENTITY) return;
    // The home guard is filled first and refilled as it takes losses.
    for (auto guard = state_.home_guard.begin(); guard != state_.home_guard.end();) {
        const bool lost = !std::binary_search(state_.visible_units.begin(), state_.visible_units.end(), *guard);
        guard = lost ? state_.home_guard.erase(guard) : std::next(guard);
    }
    std::vector<EntityId> ready;
    for (EntityId unit : state_.visible_units) {
        if (unit == base || unit == state_.expansion_unit || state_.committed.contains(unit) || state_.home_guard.contains(unit) || state_.port_squad.contains(unit) || is_recon_asset(unit)) continue;
        const auto* data = simulation_->component_manager().get_component<UnitData>(unit);
        if (!data || data->speed <= Fixed::zero() || !simulation_->component_manager().get_component<Weapon>(unit)) continue;
        if (static_cast<int>(state_.home_guard.size()) < state_.doctrine.home_guard) state_.home_guard.insert(unit);
        else ready.push_back(unit);
    }
    if (static_cast<int>(ready.size()) < state_.next_wave_size) return;
    // A cautious style does not march out blind.
    if (state_.doctrine.attack_only_known_enemy && state_.enemy_units.empty() && simulation_->last_known(state_.faction_id).empty() && simulation_->radar_contacts(state_.faction_id).empty()) return;
    state_.committed.insert(ready.begin(), ready.end());
    ++state_.waves_launched;
    state_.next_wave_size = std::min(state_.max_wave, state_.next_wave_size + state_.wave_growth);
}

bool AIManager::home_threatened(EntityId base) const {
    const auto home = place_of(*simulation_, base);
    return std::any_of(state_.enemy_units.begin(), state_.enemy_units.end(), [&](EntityId enemy) {
        const auto at = place_of(*simulation_, enemy);
        return motion::within(at.x - home.x, at.y - home.y, state_.doctrine.defence_radius);
    });
}

void AIManager::update_visibility() {
    state_.visible_units.clear();
    state_.enemy_units.clear();
    
    auto& components = simulation_->component_manager();
    const auto alive = [&components](EntityId id) {
        const auto* health = components.get_component<Health>(id);
        return health && !health->is_dead && health->current > Amount::zero();
    };
    // The legacy visible_units API denotes owned, controllable units.
    for (EntityId id : simulation_->get_entity_list()) {
        const auto* faction = components.get_component<Faction>(id);
        // A cargo aircraft flies its own route and takes no orders.
        const auto* data = components.get_component<UnitData>(id);
        const auto prototype = data ? get_unit_prototypes().find(static_cast<UnitType>(data->unit_type)) : get_unit_prototypes().end();
        if (prototype != get_unit_prototypes().end() && prototype->second.cargo_transport) continue;
        if (faction && faction->faction_id == state_.faction_id && alive(id)) {
            state_.visible_units.push_back(id);
        }
    }
    std::sort(state_.visible_units.begin(), state_.visible_units.end());   // total-order: entity ids are distinct

    // In a match the AI reads the same fog map as the player, sight lines included.
    if (simulation_->vision_active()) {
        state_.enemy_units = simulation_->seen_enemies(state_.faction_id);
        apply_reaction_delay();
        return;
    }

    // Per-faction current vision. Global remembered Intelligence records have
    // no observer faction, so they cannot authorize access to enemy state.
    struct Sensor {
        Fixed x, y, range;
    };
    std::vector<Sensor> sensors;
    sensors.reserve(state_.visible_units.size());
    for (EntityId observer : state_.visible_units) {
        const auto* position = components.get_component<Position>(observer);
        const auto* unit = components.get_component<UnitData>(observer);
        if (!position || !unit || unit->view_range <= Fixed::zero()) continue;
        sensors.push_back({position->x, position->y, unit->view_range});
    }
    // Each enemy stops at the first sensor that sees it, so a large battle does
    // not pay for every observer and enemy pair on a decision tick.
    for (EntityId candidate : simulation_->get_entity_list()) {
        const auto* faction = components.get_component<Faction>(candidate);
        const auto* position = components.get_component<Position>(candidate);
        if (!faction || faction->faction_id == state_.faction_id || !position || !alive(candidate)) continue;
        const Fixed at_x = position->x, at_y = position->y;
        for (const auto& sensor : sensors) {
            if (motion::within(at_x - sensor.x, at_y - sensor.y, sensor.range)) {
                state_.enemy_units.push_back(candidate);
                break;
            }
        }
    }
    std::sort(state_.enemy_units.begin(), state_.enemy_units.end());   // total-order: entity ids are distinct
    apply_reaction_delay();
}

// A slower commander needs a moment to take in a new contact. Anything that
// drops out of sight starts the clock again when it reappears.
void AIManager::apply_reaction_delay() {
    const uint32_t tick = simulation_->simulation_tick();
    for (auto seen = state_.first_seen.begin(); seen != state_.first_seen.end();) {
        const bool gone = !std::binary_search(state_.enemy_units.begin(), state_.enemy_units.end(), seen->first);
        seen = gone ? state_.first_seen.erase(seen) : std::next(seen);
    }
    for (EntityId enemy : state_.enemy_units) state_.first_seen.try_emplace(enemy, tick);
    const uint32_t delay = state_.difficulty.reaction_ticks;
    if (delay == 0) return;
    std::erase_if(state_.enemy_units, [&](EntityId enemy) { return tick - state_.first_seen.at(enemy) < delay; });
}

std::vector<EntityId> AIManager::get_visible_units() const {
    return state_.visible_units;
}

std::vector<EntityId> AIManager::get_enemy_units() const {
    return state_.enemy_units;
}

void AIManager::set_objective(Fixed x, Fixed y) {
    state_.objective_x = x; state_.objective_y = y; state_.objective_set = true;
}

void AIManager::gather_resources() {
    // Owned extractors run in the shared fixed-tick production phase.
}

void AIManager::produce_units() {
    if (!simulation_) return;
    auto& production = simulation_->production_manager();
    const auto base = production.faction_line(state_.faction_id);
    if (base == INVALID_ENTITY) return;
    build_airfield(base);
    order_fuel(base);
    if (state_.assault_active) {
        produce_for_assault(base);
        return;
    }
    // Recon units belong to the assault planner; this path only buys fighters.
    std::vector<UnitType> candidates;
    for (const auto& [type, prototype] : get_unit_prototypes())
        if (!is_scout(prototype) && !is_recon_plane(prototype) && !is_infantry_formation(prototype) &&
            production.can_queue_unit(base, state_.faction_id, type) && can_receive(type))
            candidates.push_back(type);
    std::sort(candidates.begin(), candidates.end(), [](UnitType a, UnitType b) {   // total-order: price, then type
        const auto& prototypes = get_unit_prototypes();
        const Amount ca = prototypes.at(a).material_cost, cb = prototypes.at(b).material_cost;
        return ca != cb ? ca < cb : a < b;
    });
    if (!candidates.empty() && !holding_for_fuel(production.get_unit_metal_cost(state_.faction_id, candidates.front())))
        simulation_->issue_build_commands({base}, state_.faction_id, Fixed::zero(), Fixed::zero(),
                                          static_cast<int>(candidates.front()));
}

// Everything here is an ordinary order through the production line, at the
// ordinary price. Scouts first, then a recon flight while nothing is known, and
// the fighting line with what is left.
void AIManager::produce_for_assault(EntityId base) {
    auto& production = simulation_->production_manager();
    const uint32_t tick = simulation_->simulation_tick();
    const auto [base_x, base_y] = place_of(*simulation_, base);
    std::vector<UnitType> fighters;
    std::optional<UnitType> scout, plane;
    Amount flight_price;
    Fixed flight_view;
    // With several recon planes on the roster, fly the cheapest; ties go to the
    // lowest id so the choice never depends on map iteration order.
    std::optional<UnitType> cheapest_plane;
    for (const auto& [type, prototype] : get_unit_prototypes()) {
        if (prototype.faction != state_.faction_id || !is_recon_plane(prototype)) continue;
        const Amount price = prototype.material_cost + prototype.operational_material;
        if (!cheapest_plane || price < flight_price ||
            (price == flight_price && static_cast<int>(type) < static_cast<int>(*cheapest_plane))) {
            cheapest_plane = type;
            flight_price = price;
            flight_view = prototype.view_range;
        }
    }
    for (const auto& [type, prototype] : get_unit_prototypes()) {
        if (prototype.faction != state_.faction_id) continue;
        if (!production.can_queue_unit(base, state_.faction_id, type) || !can_receive(type)) continue;
        if (is_scout(prototype)) scout = preferred_scout(scout, type);
        else if (is_recon_plane(prototype)) { if (type == cheapest_plane) plane = type; }
        else if (!prototype.is_aircraft && !prototype.is_naval && !prototype.construction_unit && !is_infantry_formation(prototype)) fighters.push_back(type);
    }
    // Fighters wait while scouts are short, or a scout sits behind them in the queue.
    for (EntityId unit : state_.visible_units) {
        const auto* data = simulation_->component_manager().get_component<UnitData>(unit);
        const auto prototype = data ? get_unit_prototypes().find(static_cast<UnitType>(data->unit_type)) : get_unit_prototypes().end();
        if (prototype != get_unit_prototypes().end() && is_scout(prototype->second) && state_.arrived_scouts.insert(unit).second) {
            state_.scouts_on_order = std::max(0, state_.scouts_on_order - 1);
        }
    }
    if (scout && scout_count() + state_.scouts_on_order < state_.doctrine.scouts_wanted &&
        !holding_for_fuel(production.get_unit_metal_cost(state_.faction_id, *scout))) {
        simulation_->issue_build_commands({base}, state_.faction_id, base_x, base_y, static_cast<int>(*scout));
        ++state_.scouts_on_order;
        return;
    }
    const bool enemy_unknown = simulation_->last_known(state_.faction_id).empty();
    if (plane && !state_.sectors.empty() && enemy_unknown && tick >= state_.next_flight_tick && !holding_for_fuel(flight_price)) {
        const size_t target = plot_recon_flight(flight_view, base_x, base_y);
        simulation_->issue_build_commands({base}, state_.faction_id, state_.sectors[target].x,
                                          state_.sectors[target].y, static_cast<int>(*plane));
        ++state_.recon_flights_ordered;
        state_.next_flight_tick = tick + state_.doctrine.recon_flight_interval_ticks;
        return;
    }
    std::sort(fighters.begin(), fighters.end(), [](UnitType a, UnitType b) {   // total-order: price, then type
        const auto& prototypes = get_unit_prototypes();
        const Amount ca = prototypes.at(a).material_cost, cb = prototypes.at(b).material_cost;
        return ca != cb ? ca < cb : a < b;
    });
    // The line builds one job at a time, so a short queue loses no output and
    // leaves room for a scout or flight that is suddenly needed.
    const auto line = production.production_lines().find(base);
    if (line == production.production_lines().end() || fighters.empty() ||
        line->second.queue.size() >= static_cast<size_t>(state_.doctrine.queue_depth)) return;
    UnitType choice = fighters.front();
    switch (state_.doctrine.unit_preference) {
        case AIDoctrine::UnitPreference::CHEAPEST: break;
        case AIDoctrine::UnitPreference::STRONGEST: choice = fighters.back(); break;
        case AIDoctrine::UnitPreference::MIXED: choice = fighters[state_.mixed_cursor % fighters.size()]; break;
    }
    // Tanks are no use without something to aim them at, so while the enemy is
    // unknown the price of the next flight stays in the bank.
    const auto storage = production.storages().find(line->second.storage_id);
    const Amount price = get_unit_prototypes().at(choice).material_cost;
    if (holding_for_fuel(production.get_unit_metal_cost(state_.faction_id, choice)) || holding_for_repair(production.get_unit_metal_cost(state_.faction_id, choice))) return;
    if (state_.doctrine.save_for_recon_flight && enemy_unknown && storage != production.storages().end() &&
        storage->second.tactical.materials.current - price < flight_price) return;
    // A ship takes minutes where an airlift takes seconds, so the sea is the
    // fallback for a side with no prospect of an airfield, and the overflow when
    // the air route is nearly full.
    if (simulation_->needs_delivery(choice) && simulation_->sea_delivery_refusal(state_.faction_id, choice, 0).empty()) {
        const bool air_open = simulation_->delivery_refusal(state_.faction_id, choice).empty();
        const int air_queue_before_sea =
            balance_rules().transport.max_inbound_forces - thresholds().air_queue_headroom;
        if ((!air_open && !airfield_expected()) || simulation_->inbound_count(state_.faction_id) >= air_queue_before_sea) {
            if (simulation_->issue_sea_delivery_command(state_.faction_id, choice, 0) > 0) {
                ++state_.sea_orders;
                ++state_.mixed_cursor;
                return;
            }
        }
    }
    if (simulation_->issue_build_commands({base}, state_.faction_id, base_x, base_y, static_cast<int>(choice)) > 0) ++state_.mixed_cursor;
}

Amount AIManager::own_fuel() const {
    const auto& storages = simulation_->production_manager().storages();
    const auto store = storages.find(simulation_->production_manager().faction_storage(state_.faction_id));
    return store == storages.end() ? Amount::zero() : store->second.tactical.fuel.current;
}

// Drop scouts near a contact the AI can see now, as many as its style wants in
// one stick. It tries the full stick and steps down while the ordinary refusal
// rules (Materials, the unit cap) say no, so it never gets more than a player
// would. The command checks the landing point again when applied, including
// sight, terrain and payment.
void AIManager::order_paradrop(EntityId base) {
    if (!state_.assault_active || !simulation_->forces_by_transport() || base == INVALID_ENTITY || state_.enemy_units.empty() ||
        simulation_->simulation_tick() < state_.next_paradrop_tick) return;
    std::optional<UnitType> scout;
    for (const auto& [type, prototype] : get_unit_prototypes()) {
        if (prototype.faction == state_.faction_id && prototype.airdrop && is_scout(prototype)) scout = preferred_scout(scout, type);
    }
    if (!scout || holding_for_fuel(simulation_->production_manager().get_unit_metal_cost(state_.faction_id, *scout))) return;
    const Fixed drop_offset = thresholds().paradrop_offset;
    const Fixed minimum_advance = thresholds().paradrop_minimum_advance;
    const auto home = place_of(*simulation_, base);
    for (EntityId enemy : state_.enemy_units) {
        const auto at = place_of(*simulation_, enemy);
        if (motion::closer_than(at.x - home.x, at.y - home.y, minimum_advance)) continue;
        for (int side = 0; side < 8; ++side) {
            const motion::Angle bearing = motion::turn_fraction(static_cast<std::uint32_t>(side), 8);
            // A command rounds its position to single precision on the way to whole steps, so the place
            // asked about is rounded so too.
            const Fixed x = transport::single_rounded(at.x + mow::sim::cos(bearing) * drop_offset);
            const Fixed y = transport::single_rounded(at.y + mow::sim::sin(bearing) * drop_offset);
            const Amount price = simulation_->production_manager().get_unit_metal_cost(state_.faction_id, *scout);
            for (int stick = std::min(state_.doctrine.paradrop_stick, balance_rules().transport.max_paradrop_stick); stick >= 1; --stick) {
                // A bigger stick must not eat the money a fuel shipment is waiting for.
                if (stick > 1 && holding_for_fuel(price * stick)) continue;
                if (!simulation_->paradrop_refusal(state_.faction_id, *scout, x, y, stick).empty()) continue;
                if (simulation_->issue_paradrop_command(state_.faction_id, *scout, x, y, stick) == 0) return;
                ++state_.paradrops_ordered;
                state_.next_paradrop_tick = simulation_->simulation_tick() + thresholds().paradrop_spacing_ticks;
                return;
            }
        }
    }
}

// A shipment, at the player's price and through the player's rules: it needs
// an airfield, one at a time, and room in the store.
void AIManager::order_fuel(EntityId base) {
    (void)base;
    const uint32_t tick = simulation_->simulation_tick();
    const bool by_air = simulation_->territorial_control_manager().has_active_installation(state_.faction_id, InstallationType::AIRFIELD);
    // With no prospect of an airfield, fuel comes by sea through a port it holds.
    const bool by_sea = !by_air && !airfield_expected() && simulation_->choose_port(state_.faction_id) != 0;
    if (tick < state_.next_fuel_order_tick || own_fuel() >= thresholds().low_fuel || simulation_->fuel_shipment(state_.faction_id) || (!by_air && !by_sea)) return;
    const auto& storages = simulation_->production_manager().storages();
    const auto store = storages.find(simulation_->production_manager().faction_storage(state_.faction_id));
    if (store == storages.end() || store->second.tactical.materials.current < balance_rules().fuel.shipment_material_cost) return;
    state_.next_fuel_order_tick = tick + thresholds().fuel_order_spacing_ticks;
    if (simulation_->issue_fuel_shipment_command(state_.faction_id, by_sea) > 0) ++state_.fuel_shipments_ordered;
}

// Short of fuel with no shipment coming, the price of one is not spent on units.
bool AIManager::holding_for_fuel(Amount price) const {
    if (!simulation_->ground_fuel_burn() || own_fuel() >= thresholds().low_fuel || simulation_->fuel_shipment(state_.faction_id)) return false;
    const auto& storages = simulation_->production_manager().storages();
    const auto store = storages.find(simulation_->production_manager().faction_storage(state_.faction_id));
    return store == storages.end() || store->second.tactical.materials.current - price < balance_rules().fuel.shipment_material_cost;
}

// While its engineer is rebuilding a port, the price of the work stays in the
// bank: a ruin is worth more than the next unit.
bool AIManager::holding_for_repair(Amount price) const {
    if (state_.port_repair_target == 0) return false;
    const Port* port = simulation_->port_network().port(state_.port_repair_target);
    if (!port) return false;
    const Amount needed = mow::sim::product(balance_rules().ports.max_health - port->hp, balance_rules().ports.repair_material_per_health);
    const auto& storages = simulation_->production_manager().storages();
    const auto store = storages.find(simulation_->production_manager().faction_storage(state_.faction_id));
    return store == storages.end() || store->second.tactical.materials.current - price < needed;
}

bool AIManager::can_receive(UnitType type) const {
    return !simulation_->needs_delivery(type) || simulation_->delivery_refusal(state_.faction_id, type).empty() ||
        (!airfield_expected() && simulation_->sea_delivery_refusal(state_.faction_id, type, 0).empty());
}

// True while the AI has an airfield, is building one, or has an engineer that
// can. Only a side with no prospect of one falls back on the sea alone; a ship
// takes minutes where an airlift takes seconds, so money is not spent on ships
// while an airfield is about to open.
bool AIManager::airfield_expected() const {
    constexpr uint8_t kAirfield = 2;
    if (simulation_->territorial_control_manager().has_active_installation(state_.faction_id, InstallationType::AIRFIELD) ||
        simulation_->structure_queued(state_.faction_id, kAirfield)) return true;
    return std::any_of(state_.visible_units.begin(), state_.visible_units.end(), [this](EntityId unit) {
        return simulation_->is_construction_unit(unit);
    });
}

// Under the transport rule ground forces land only at an airfield. The AI
// builds one the way the player does: its Field Engineer orders it, the line
// builds it at the ordinary price, and with no engineer alive it cannot.
void AIManager::build_airfield(EntityId base) {
    if (!simulation_->forces_by_transport()) return;
    constexpr uint8_t kAirfield = 2;
    if (simulation_->territorial_control_manager().has_active_installation(state_.faction_id, InstallationType::AIRFIELD) ||
        simulation_->structure_queued(state_.faction_id, kAirfield)) return;
    const uint32_t tick = simulation_->simulation_tick();
    if (tick < state_.next_airfield_tick) return;
    EntityId engineer = INVALID_ENTITY;
    for (EntityId unit : state_.visible_units) {
        if (simulation_->is_construction_unit(unit)) {
            engineer = unit;
            break;
        }
    }
    if (engineer == INVALID_ENTITY) return;
    Fixed site_x, site_y;
    // Look again a little later if nothing fits or the order did not take,
    // for example because the site's earthworks cost more than is in store.
    state_.next_airfield_tick = tick + thresholds().airfield_retry_ticks;
    if (!find_airfield_site(base, site_x, site_y)) return;
    if (simulation_->issue_structure_command(engineer, state_.faction_id, kAirfield, site_x, site_y) > 0) {
        ++state_.airfield_orders;
    }
}

// The nearest open ground to the command post that takes a runway, preferring
// ground that needs no earthworks. Only terrain and the AI's own funds are
// read, both of which the player knows too.
bool AIManager::find_airfield_site(EntityId base, Fixed& site_x, Fixed& site_y) const {
    constexpr uint8_t kAirfield = 2;
    const Fixed ring_step = thresholds().airfield_ring_step, farthest_ring = thresholds().airfield_farthest_ring;
    const auto home = place_of(*simulation_, base);
    const auto& production = simulation_->production_manager();
    const auto& navigation = simulation_->pathfinding();
    const StructureSiteRules rules = structure_site_rules(kAirfield);
    const Fixed two = Fixed::from_int(2);
    const Fixed half_x = rules.footprint_x / two, half_y = rules.footprint_y / two;
    // Clear of the command post and the units parked around it.
    const Fixed minimum = motion::length(half_x, half_y) + thresholds().airfield_post_clearance;
    bool found = false;
    Amount best_cost = Amount::max();
    for (Fixed ring = minimum; ring <= farthest_ring && !found; ring += ring_step) {
        // One try for each ring step's length round the ring (2 pi is 411775 / 65536), twelve at least.
        const Fixed round = ring * Fixed::from_raw(411775);
        const int steps = std::max(12, static_cast<int>((round.raw() + ring_step.raw() - 1) / ring_step.raw()));
        for (int step = 0; step < steps; ++step) {
            const motion::Angle bearing = motion::turn_fraction(static_cast<std::uint32_t>(step), static_cast<std::uint32_t>(steps));
            // A command rounds its position to single precision on the way to whole steps, so the site
            // assessed is rounded so too.
            const Fixed x = transport::single_rounded(home.x + mow::sim::cos(bearing) * ring);
            const Fixed y = transport::single_rounded(home.y + mow::sim::sin(bearing) * ring);
            const StructureSite site = simulation_->assess_structure_site(kAirfield, x, y);
            if (!site.buildable ||
                !production.can_queue_structure(base, state_.faction_id, kAirfield, site.material, site.fuel, site.earthworks ? 1 : 0)) continue;
            // A runway cannot go over blocked ground: buildings, other structures.
            bool open = true;
            for (int row = 0; row < 5 && open; ++row) {
                for (int column = 0; column < 5 && open; ++column) {
                    const Fixed sample_x = x - half_x + mow::sim::mul_div(rules.footprint_x, column, 4);
                    const Fixed sample_y = y - half_y + mow::sim::mul_div(rules.footprint_y, row, 4);
                    open = navigation.is_walkable(navigation.to_grid_x(sample_x), navigation.to_grid_y(sample_y));
                }
            }
            if (!open) continue;
            const Amount cost = site.earthworks ? site.material + site.fuel : Amount::zero();
            if (cost < best_cost) {
                best_cost = cost;
                site_x = x;
                site_y = y;
            }
        }
        // Take the nearest ring with any site; a level one there beats a nearer dig.
        found = best_cost < Amount::max();
    }
    return found;
}

void AIManager::plan_expansion() {
    if (!simulation_) return;
    const auto base = simulation_->production_manager().faction_line(state_.faction_id);
    if (base == INVALID_ENTITY) return;
    std::vector<EntityId> mobile;
    for (EntityId unit : state_.visible_units) {
        if (unit == base || is_recon_asset(unit)) continue;
        const auto* data = simulation_->component_manager().get_component<UnitData>(unit);
        if (data && data->speed > Fixed::zero()) mobile.push_back(unit);
    }
    if (mobile.empty()) return;
    std::sort(mobile.begin(), mobile.end());   // total-order: entity ids are distinct
    state_.expansion_unit = mobile.front();
    const auto own_storage = simulation_->production_manager().faction_storage(state_.faction_id);
    std::vector<EntityId> nodes;
    for (const auto& [id, node] : simulation_->production_manager().resource_nodes()) {
        if (!node.depleted && node.amount > Amount::zero()) nodes.push_back(id);
    }
    std::sort(nodes.begin(), nodes.end());   // total-order: map keys are distinct
    const bool short_of_fuel = simulation_->ground_fuel_burn() && own_fuel() < thresholds().low_fuel;
    EntityId selected = INVALID_ENTITY;
    Amount selected_amount = -Amount::one();
    for (EntityId id : nodes) {
        bool own = false, foreign = false;
        for (const auto& [extractor_id, extractor] : simulation_->production_manager().extractors()) {
            (void)extractor_id;
            if (extractor.resource_node_id != id || (!extractor.active && extractor.storage_id == INVALID_ENTITY)) continue;
            (state_.assault_active && extractor.storage_id != own_storage ? foreign : own) = true;
        }
        const auto& node = simulation_->production_manager().resource_nodes().at(id);
        const bool depot = node.type == ResourceNode::Type::ENERGY;
        if (depot) {
            const EntityId holder = simulation_->production_manager().fuel_depot_holder(id);
            if (holder == own_storage) own = true;
            else if (holder != INVALID_ENTITY && state_.assault_active) foreign = true;
        }
        if (state_.assault_active) {
            // Sites held by the enemy at the start are as hidden from the AI as
            // its depots are from the player. After that it knows only what it
            // has seen, so it can still walk up to a site the enemy took.
            if (!state_.sites_surveyed && foreign) state_.unknown_sites.insert(id);
            if (simulation_->can_see(state_.faction_id, node.x, node.y)) {
                state_.unknown_sites.erase(id);
                if (foreign) state_.enemy_sites.insert(id);
                else state_.enemy_sites.erase(id);
            }
            if (state_.unknown_sites.contains(id) || state_.enemy_sites.contains(id)) continue;
        }
        // Short of fuel, any depot comes before any Materials site.
        const Amount priority = node.amount + (depot && short_of_fuel ? Amount::from_int(1000000000) : Amount::zero());
        if (!own && (priority > selected_amount || (priority == selected_amount && id < selected))) {
            selected = id;
            selected_amount = priority;
        }
    }
    state_.sites_surveyed = true;
    state_.expansion_target = selected;
    if (selected != INVALID_ENTITY) {
        const auto& node = simulation_->production_manager().resource_nodes().at(selected);
        simulation_->issue_harvest_commands({mobile.front()}, state_.faction_id, node.x, node.y);
    }
}

void AIManager::attack_enemy() {
    if (!simulation_) return;
    const auto base = simulation_->production_manager().faction_line(state_.faction_id);
    // Scenario objectives are public map positions, never hidden enemy queries.
    if (base == INVALID_ENTITY || simulation_->get_unit_is_dead(base)) return;
    update_visibility(); // Refresh once per decision, not once per unit/target pair.
    state_.focus_target = select_focus_target(base);
    const bool defending_home = state_.assault_active && home_threatened(base);
    // A slower commander gets through only so many units each decision. The
    // starting point turns over so every unit is reached in time.
    const size_t budget = state_.difficulty.orders_per_decision > 0 ? static_cast<size_t>(state_.difficulty.orders_per_decision)
                                                              : std::numeric_limits<size_t>::max();
    std::vector<EntityId> units = state_.visible_units;
    if (!units.empty()) std::rotate(units.begin(), units.begin() + static_cast<std::ptrdiff_t>(state_.order_cursor % units.size()), units.end());
    size_t ordered = 0, considered = 0;
    for (auto unit : units) {
        if (ordered >= budget) break;
        ++considered;
        if (unit == base || is_recon_asset(unit)) continue;
        if (state_.assault_active && (unit == state_.expansion_unit || (!defending_home && !state_.committed.contains(unit)))) continue;
        const auto* position = simulation_->component_manager().get_component<Position>(unit);
        const auto* weapon = simulation_->component_manager().get_component<Weapon>(unit);
        const auto* sensor = simulation_->component_manager().get_component<UnitData>(unit);
        if (!position || !weapon || !sensor || sensor->speed <= Fixed::zero()) continue;
        ++ordered;
        const auto* health = simulation_->component_manager().get_component<Health>(unit);
        if (state_.difficulty.retreat_health > Amount::zero() && health && health->max > Amount::zero() &&
            health->current <= mow::sim::product(health->max, state_.difficulty.retreat_health)) {
            const auto retreat = place_of(*simulation_, base);
            simulation_->issue_commands({unit}, state_.faction_id, CommandType::MOVE, retreat.x, retreat.y);
            continue;
        }
        const Fixed unit_x = position->x, unit_y = position->y;
        if (state_.focus_target != INVALID_ENTITY) {
            const auto focus = place_of(*simulation_, state_.focus_target);
            if (!motion::within(focus.x - unit_x, focus.y - unit_y, closing_range(weapon->range, sensor->view_range))) {
                simulation_->issue_commands({unit}, state_.faction_id, CommandType::MOVE, focus.x, focus.y);
            } else {
                simulation_->issue_stop_commands({unit}, state_.faction_id);
                simulation_->issue_attack_commands({unit}, state_.faction_id, state_.focus_target);
            }
            continue;
        }
        EntityId target = INVALID_ENTITY;
        Nearest best;
        bool defending = false;
        const auto home = place_of(*simulation_, base);
        for (auto enemy : state_.enemy_units) {
            const auto at = place_of(*simulation_, enemy);
            const Fixed dx = at.x - unit_x, dy = at.y - unit_y;
            const bool threat = motion::within(at.x - home.x, at.y - home.y, thresholds().base_threat_radius);
            if ((threat && !defending) || (threat == defending && best.closer(dx, dy))) {
                best.take(dx, dy); target = enemy; defending = threat;
            }
        }
        if (target != INVALID_ENTITY) {
            if (!motion::within(best.dx, best.dy, closing_range(weapon->range, sensor->view_range))) {
                const auto at = place_of(*simulation_, target);
                simulation_->issue_commands({unit}, state_.faction_id, CommandType::MOVE, at.x, at.y);
            } else {
                simulation_->issue_stop_commands({unit}, state_.faction_id);
                simulation_->issue_attack_commands({unit}, state_.faction_id, target);
            }
        } else if (state_.assault_active) {
            // Nothing in sight: head for the last place the enemy was seen, or
            // keep searching. Never a hidden unit's real position.
            Fixed x = state_.sweep_x, y = state_.sweep_y;
            sweep_target(unit, x, y);
            nearest_contact(unit_x, unit_y, x, y);
            simulation_->issue_commands({unit}, state_.faction_id, CommandType::MOVE, x, y);
        } else if (state_.objective_set) {
            // Search a public, bounded objective perimeter when no enemy is
            // currently visible. This does not read hidden unit coordinates.
            const auto corner = (simulation_->simulation_tick()/thresholds().objective_corner_ticks + unit%4)%4;
            const Fixed offset = thresholds().objective_patrol_offset;
            const Fixed x = state_.objective_x + (corner<2 ? -offset : offset);
            const Fixed y = state_.objective_y + (corner%2 ? -offset : offset);
            simulation_->issue_commands({unit}, state_.faction_id, CommandType::MOVE, x, y);
        }
    }
    state_.order_cursor = units.empty() ? 0 : (state_.order_cursor + considered) % units.size();
}

EntityId AIManager::select_focus_target(EntityId base) const {
    EntityId selected = INVALID_ENTITY;
    Nearest nearest;
    bool selected_is_base_threat = false;
    const auto home = place_of(*simulation_, base);
    for (EntityId enemy : state_.enemy_units) {
        const auto at = place_of(*simulation_, enemy);
        const Fixed dx = at.x - home.x, dy = at.y - home.y;
        const bool is_base_threat = motion::within(dx, dy, thresholds().base_threat_radius);
        // Exactly as far: the lower id.
        const bool tie_won = nearest.found && !motion::squared_less(nearest.dx, nearest.dy, dx, dy) && enemy < selected;
        if ((is_base_threat && !selected_is_base_threat) ||
            (is_base_threat == selected_is_base_threat && (nearest.closer(dx, dy) || tie_won))) {
            selected = enemy;
            nearest.take(dx, dy);
            selected_is_base_threat = is_base_threat;
        }
    }
    return selected;
}

void AIManager::update_operational_plan() {
    state_.army_groups.clear();
    const auto base = simulation_->production_manager().faction_line(state_.faction_id);
    if (base == INVALID_ENTITY) return;
    std::vector<EntityId> mobile;
    for (EntityId unit : state_.visible_units) {
        if (unit == base) continue;
        const auto* data = simulation_->component_manager().get_component<UnitData>(unit);
        if (data && data->speed > Fixed::zero()) mobile.push_back(unit);
    }
    std::sort(mobile.begin(), mobile.end());   // total-order: entity ids are distinct
    const size_t group_size = static_cast<size_t>(thresholds().army_group_size);
    for (size_t offset = 0; offset < mobile.size(); offset += group_size) {
        state_.army_groups.emplace_back(mobile.begin() + static_cast<std::ptrdiff_t>(offset),
                                  mobile.begin() + static_cast<std::ptrdiff_t>(std::min(mobile.size(), offset + group_size)));
    }
    if (!state_.enemy_units.empty()) {
        const EntityId target = select_focus_target(base);
        const auto at = place_of(*simulation_, target);
        state_.front_x = at.x;
        state_.front_y = at.y;
    } else if (state_.objective_set) {
        state_.front_x = state_.objective_x;
        state_.front_y = state_.objective_y;
    } else {
        const auto at = place_of(*simulation_, base);
        state_.front_x = at.x;
        state_.front_y = at.y;
    }
    const auto home = place_of(*simulation_, base);
    state_.staging_x = (home.x + state_.front_x) / Fixed::from_int(2);
    state_.staging_y = (home.y + state_.front_y) / Fixed::from_int(2);
}

void AIManager::defend_base() {
    // Visible nearby threats take precedence over the public advance objective
    // in attack_enemy; no separate stop order overwrites those responses.
}

EntityId AIManager::sweep_group(EntityId unit) {
    return unit / static_cast<EntityId>(thresholds().sweep_group_size);
}

} // namespace rts
