// The one judgement of a command, made when it is queued and again when the tick runs it. Only the
// tick's own judgement writes anything (check_applied_command).
#include "territory/installations.hpp"
#include "simulation/simulation.hpp"
#include "combat/air_domain.hpp"
#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/weapon.hpp"
#include "simulation/motion_math.hpp"
#include "util/host_io.hpp"

namespace rts {

bool Simulation::validate_command(const InputCommand& cmd, uint32_t execution_tick) const {
    return judge_command(cmd, execution_tick, nullptr);
}

bool Simulation::check_applied_command(const InputCommand& cmd) {
    const air::LogisticsWorld memory = logistics_world();
    return judge_command(cmd, world_.run.tick, &memory);
}

bool Simulation::judge_command(const InputCommand& cmd, uint32_t execution_tick,
                               const air::LogisticsWorld* remember) const {
    // A cargo aircraft flies straight to its destination and takes no orders.
    // A recon plane's flight plan is only its default: an order replaces it.
    if (const auto* cargo = world_.components.get_component<UnitData>(cmd.entity_id)) {
        const auto prototype = get_unit_prototypes().find(static_cast<UnitType>(cargo->unit_type));
        if (prototype != get_unit_prototypes().end() && prototype->second.cargo_transport) return false;
    }
    if (cmd.tick_id != execution_tick || cmd.player_id > 2 ||
        cmd.cmd_type > static_cast<uint8_t>(CommandType::ENGINEER_BUILD) ||
        cmd.cmd_type == RETIRED_RESEARCH_COMMAND) {
        log_message("VALIDATE_FAIL: tick_id mismatch or invalid player_id/cmd_type (entity=%u player=%u tick=%u exec=%u type=%u)\n", cmd.entity_id, cmd.player_id, cmd.tick_id, execution_tick, cmd.cmd_type);
        return false;
    }
    const auto* owner = world_.components.get_component<Faction>(cmd.entity_id);
    const auto* health = world_.components.get_component<Health>(cmd.entity_id);
    if (!owner) {
        log_message("VALIDATE_FAIL: no Faction component (entity=%u)\n", cmd.entity_id);
        return false;
    }
    if (static_cast<uint8_t>(owner->faction_id) != cmd.player_id) {
        log_message("VALIDATE_FAIL: faction mismatch (entity=%u faction=%u player=%u)\n", cmd.entity_id, static_cast<uint8_t>(owner->faction_id), cmd.player_id);
        return false;
    }
    if (!health || health->is_dead || health->current <= Amount::zero()) {
        log_message("VALIDATE_FAIL: no Health or dead (entity=%u current_millionths=%lld is_dead=%d)\n", cmd.entity_id,
                    static_cast<long long>(health ? health->current.raw() : -1), health ? health->is_dead : -1);
        return false;
    }
    if (cmd.cmd_type == static_cast<uint8_t>(CommandType::HARVEST)) {
        if ((cmd.extra & POWER_ORDER_FLAG) == 0) return cmd.extra == 0;
        return (cmd.extra & ~(POWER_ORDER_FLAG | 0x00FFFFFFu)) == 0 &&
            power_order_refusal(cmd.entity_id, static_cast<PowerOrder>((cmd.extra >> 16) & 0xFFu), cmd.extra & 0xFFFFu).empty();
    }
    const auto type = static_cast<CommandType>(cmd.cmd_type);
    // BUILD carries the player-selected rally/output target. It is not a
    // movement target, but it is authoritative production data and must reach
    // the queue unchanged.
    if (type != CommandType::MOVE && type != CommandType::PATROL && type != CommandType::DEFEND &&
        type != CommandType::BUILD && type != CommandType::INSTALL &&
        type != CommandType::QUEUE_UNIT && type != CommandType::QUEUE_ROAD && type != CommandType::DESTROY_SITE &&
        type != CommandType::SELECT_REINFORCEMENT_ZONE && type != CommandType::ENGINEER_BUILD &&
        (cmd.target_x != 0 || cmd.target_y != 0)) {
        log_message("VALIDATE_FAIL: invalid target for command type (entity=%u type=%u target=(%d,%d))\n", cmd.entity_id, cmd.cmd_type, cmd.target_x, cmd.target_y);
        return false;
    }
    if (type == CommandType::QUEUE_UNIT || type == CommandType::SELECT_REINFORCEMENT_ZONE ||
        type == CommandType::REQUEST_REINFORCEMENT) {
        // Faction orders come from the command post. Whether the order can be
        // carried out is decided when it runs, with the refusal rules.
        const bool from_post = construction::faction_line(world_.production, owner->faction_id) == static_cast<EntityId>(cmd.entity_id);
        const bool extra_ok = type == CommandType::QUEUE_UNIT ? cmd.extra <= 255 : cmd.extra == 0;
        const bool target_ok = type != CommandType::REQUEST_REINFORCEMENT || (cmd.target_x == 0 && cmd.target_y == 0);
        const bool ok = from_post && extra_ok && target_ok;
        if (!ok) log_message("VALIDATE_FAIL: faction order must come from the command post (entity=%u type=%u extra=%u)\n", cmd.entity_id, cmd.cmd_type, cmd.extra);
        return ok;
    }
    if (type == CommandType::ENGINEER_BUILD) {
        const uint32_t build_type = cmd.extra & 0xFFFFu;
        const bool known = build_type < 100 ? true : build_type - 100 <= 3;
        const bool ok = is_construction_unit(cmd.entity_id) && (cmd.extra & ~(0xFFFFu | ENGINEER_BUILD_QUEUE_FLAG)) == 0 && known && build_type <= 255 + 100;
        if (!ok) log_message("VALIDATE_FAIL: build order needs a construction unit and a known build (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
        return ok;
    }
    if (type == CommandType::QUEUE_ROAD) {
        const bool ok = world_.components.get_component<GroundSteering>(cmd.entity_id) != nullptr;
        if (!ok) log_message("VALIDATE_FAIL: road order needs a ground unit (entity=%u)\n", cmd.entity_id);
        return ok;
    }
    if (type == CommandType::DESTROY_SITE) return cmd.extra == 0;
    const auto* unit = world_.components.get_component<UnitData>(cmd.entity_id);
    if (type == CommandType::ATTACK) {
        const auto* target = world_.components.get_component<Faction>(cmd.extra);
        const auto* hp = world_.components.get_component<Health>(cmd.extra);
        // A weapon is only ordered onto what it can engage: no tank guns at jets.
        const auto* weapon = world_.components.get_component<Weapon>(cmd.entity_id);
        return target && hp && !hp->is_dead && hp->current > Amount::zero() && target->faction_id != owner->faction_id &&
               weapon && weapon_reaches(weapon->hits_ground, weapon->hits_air, is_air_target(world_.components, cmd.extra)) &&
               is_visible_to(owner->faction_id, cmd.extra);
    }
    if (type == CommandType::STOP) {
        if (cmd.extra != 0) {
            log_message("VALIDATE_FAIL: STOP extra != 0 (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
            return false;
        }
        return true;
    }
    if (type == CommandType::RETURN) {
        if (cmd.extra != 0) {
            log_message("VALIDATE_FAIL: RETURN extra != 0 (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
            return false;
        }
        if (const auto* vessel=world_.components.get_component<NavalVessel>(cmd.entity_id)) {
            const auto base=construction::faction_line(world_.production, owner->faction_id);
            const auto* base_hp=world_.components.get_component<Health>(base);
            const auto* position=world_.components.get_component<Position>(base);
            const auto funds=world_.production.storages.find(base);
            if(!base_hp || base_hp->is_dead || !position || funds==world_.production.storages.end()) {
                log_message("VALIDATE_FAIL: RETURN naval base check failed (entity=%u base=%u)\n", cmd.entity_id, base);
                return false;
            }
            constexpr auto kNavalBase = RecoveryFacility::Type::NAVAL_BASE;
            const EntityId naval_base = remember
                ? air::find_nearest_recovery_facility(*remember, vessel->x, vessel->y, kNavalBase, cmd.entity_id)
                : air::peek_nearest_recovery_facility(world_.components, world_.logistics, vessel->x, vessel->y,
                                                      kNavalBase, cmd.entity_id);
            const auto* facility=world_.components.get_component<RecoveryFacility>(naval_base);
            // The same reach test the order makes when it runs (return_unit).
            const Fixed dx=facility ? vessel->x-facility->x : Fixed::zero();
            const Fixed dy=facility ? vessel->y-facility->y : Fixed::zero();
            const Amount fuel_cost = mow::sim::max(Amount::zero(), vessel->max_fuel - vessel->fuel);
            const Amount material_cost = mow::sim::product(fuel_cost, balance_rules().economy.naval_resupply_material_per_fuel);
            bool ok = facility && motion::within(dx, dy, facility->max_recovery_distance) &&
                funds->second.energy_storage>=fuel_cost && funds->second.metal_storage>=material_cost;
            if (!ok) log_message("VALIDATE_FAIL: RETURN naval position/fuel check failed (entity=%u dist_m=%lld fuel_millionths=%lld)\n", cmd.entity_id,
                                 static_cast<long long>(facility ? motion::length(dx, dy).round_int() : -1),
                                 static_cast<long long>((funds->second.energy_storage - vessel->max_fuel + vessel->fuel).raw()));
            return ok;
        }

        const auto* aircraft = world_.components.get_component<Aircraft>(cmd.entity_id);
        bool ok = aircraft && aircraft->status != Aircraft::Status::CRASHED;
        if (!ok) log_message("VALIDATE_FAIL: RETURN aircraft check failed (entity=%u has_aircraft=%d status=%d)\n", cmd.entity_id, !!aircraft, aircraft ? (int)aircraft->status : -1);
        return ok;
    }
    if (type == CommandType::BUILD && (cmd.extra & STRUCTURE_ORDER_FLAG) != 0) {
        // A structure order: the low byte is the structure, and only a
        // construction unit or the command post may give it. The site is checked again when the
        // order runs, because the ground can change in between.
        const uint32_t structure = cmd.extra & ~STRUCTURE_ORDER_FLAG;
        const bool ok = structure <= 3 && (is_construction_unit(cmd.entity_id) ||
                                           construction::faction_line(world_.production, owner->faction_id) == static_cast<EntityId>(cmd.entity_id));
        if (!ok) log_message("VALIDATE_FAIL: structure order needs a construction unit (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
        return ok;
    }
    if (type == CommandType::BUILD && (cmd.extra == FUEL_SHIPMENT_ORDER_FLAG || cmd.extra == (FUEL_SHIPMENT_ORDER_FLAG | SEA_DELIVERY_ORDER_FLAG))) {
        const bool ok = construction::faction_line(world_.production, owner->faction_id) == static_cast<EntityId>(cmd.entity_id);
        if (!ok) log_message("VALIDATE_FAIL: fuel shipment order must come from the command post (entity=%u)\n", cmd.entity_id);
        return ok;
    }
    if (type == CommandType::BUILD && (cmd.extra & PARADROP_ORDER_FLAG) != 0) {
        // A paratroop drop is ordered from the command post. Whether it can
        // fly is decided when it runs, with the refusal rules above.
        const uint32_t stick = (cmd.extra >> PARADROP_COUNT_SHIFT) & 0xFFu;
        const bool ok = (cmd.extra & ~(PARADROP_ORDER_FLAG | (0xFFu << PARADROP_COUNT_SHIFT))) <= 255 &&
                        stick <= static_cast<uint32_t>(balance_rules().transport.max_paradrop_stick) &&
                        construction::faction_line(world_.production, owner->faction_id) == static_cast<EntityId>(cmd.entity_id);
        if (!ok) log_message("VALIDATE_FAIL: paradrop order must come from the command post (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
        return ok;
    }
    if (type == CommandType::BUILD && (cmd.extra & NAVAL_ORDER_FLAG) != 0) {
        const bool ok = (cmd.extra & ~(NAVAL_ORDER_FLAG | 0xFFu)) == 0 &&
            construction::faction_line(world_.production, owner->faction_id) == static_cast<EntityId>(cmd.entity_id) &&
            naval_order_refusal(owner->faction_id, static_cast<UnitType>(cmd.extra & 0xFFu)).empty();
        if (!ok) log_message("VALIDATE_FAIL: warship order refused (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
        return ok;
    }
    if (type == CommandType::BUILD && (cmd.extra & SEA_DELIVERY_ORDER_FLAG) != 0) {
        const bool ok = (cmd.extra & ~(SEA_DELIVERY_ORDER_FLAG | 0xFFFFu)) == 0 &&
            construction::faction_line(world_.production, owner->faction_id) == static_cast<EntityId>(cmd.entity_id) &&
            sea_delivery_refusal(owner->faction_id, static_cast<UnitType>(cmd.extra & 0xFFu), (cmd.extra >> 8) & 0xFFu).empty();
        if (!ok) log_message("VALIDATE_FAIL: sea delivery refused (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
        return ok;
    }
    if (type == CommandType::BUILD &&
        (cmd.extra & (ROAD_DELIVERY_ORDER_FLAG | RAIL_DELIVERY_ORDER_FLAG)) != 0) {
        const bool road = (cmd.extra & ROAD_DELIVERY_ORDER_FLAG) != 0;
        const uint32_t flag = road ? ROAD_DELIVERY_ORDER_FLAG : RAIL_DELIVERY_ORDER_FLAG;
        const auto mode = road ? GroundTransport::ROAD : GroundTransport::RAIL;
        return (cmd.extra & ~(flag | 0xFFu)) == 0 &&
            construction::faction_line(world_.production, owner->faction_id) == static_cast<EntityId>(cmd.entity_id) &&
            delivery_refusal_via(owner->faction_id, static_cast<UnitType>(cmd.extra & 0xFFu), mode).empty();
    }
    if (type == CommandType::BUILD) {
        bool ok = cmd.extra <= 255 && construction::can_queue_unit(world_.production, cmd.entity_id, owner->faction_id, static_cast<UnitType>(cmd.extra));
        const auto prototype = get_unit_prototypes().find(static_cast<UnitType>(cmd.extra));
        if (ok && prototype != get_unit_prototypes().end() && prototype->second.is_aircraft && prototype->second.requires_runway &&
            prototype->second.recon_loiter_ticks == 0)
            ok = territory::has_active_installation(world_.territory, owner->faction_id, InstallationType::AIRFIELD);
        if (!ok) log_message("VALIDATE_FAIL: BUILD check failed (entity=%u extra=%u type=%u)\n", cmd.entity_id, cmd.extra, static_cast<unsigned>(cmd.extra));
        return ok;
    }
    if (type == CommandType::INSTALL) {
        if (cmd.extra != static_cast<uint32_t>(InstallationType::FORWARD_OPERATING_BASE) ||
            !has_capability(world_.components, cmd.entity_id, SeizureCapability::CONSTRUCT_FOB)) {
            log_message("VALIDATE_FAIL: INSTALL requires FOB capability (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
            return false;
        }
        if (!is_land_position(command_metres(cmd.target_x), command_metres(cmd.target_y))) return false;
        return true;
    }
    if (unit && unit->speed <= Fixed::zero()) {
        log_message("VALIDATE_FAIL: unit speed <= 0 (entity=%u speed_raw=%lld)\n", cmd.entity_id,
                    static_cast<long long>(unit->speed.raw()));
        return false;
    }
    const auto& navigation = navigation_for(cmd.entity_id);
    const Fixed x = command_metres(cmd.target_x);
    const Fixed y = command_metres(cmd.target_y);
    if (type != CommandType::DEFEND && type != CommandType::HARVEST) {
        int gx = navigation.to_grid_x(x);
        int gy = navigation.to_grid_y(y);
        if (!navigation.is_walkable(gx, gy)) {
            return false;
        }
    }
    if (type == CommandType::MOVE) {
        if ((cmd.extra & MOVE_QUEUE_FLAG) != 0) {
            const auto* queue = world_.components.get_component<MoveQueue>(cmd.entity_id);
            const std::size_t held = (world_.components.get_component<MoveTarget>(cmd.entity_id) ? 1u : 0u) +
                (queue ? queue->legs.size() : 0u);
            if (held >= MAX_MOVE_WAYPOINTS) {
                log_message("VALIDATE_FAIL: MOVE queue full (entity=%u)\n", cmd.entity_id);
                return false;
            }
        }
        if ((cmd.extra & ~MOVE_QUEUE_FLAG) > 10000) {
            log_message("VALIDATE_FAIL: MOVE spacing > 10000 (entity=%u spacing=%u)\n", cmd.entity_id, cmd.extra);
            return false;
        }
        return true;
    }
    if (cmd.extra != 0) {
        log_message("VALIDATE_FAIL: non-MOVE command extra != 0 (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
        return false;
    }
    return true;
}

}  // namespace rts
