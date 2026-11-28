#include "logistics/logistics_system.hpp"

#include <algorithm>

#include "data/balance_rules.hpp"
#include "ecs/components/intelligence.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "logistics/flight_deck.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::air {

void aircraft_endurance(const LogisticsSystemWorld& w, EntityId aircraft_id) {
    auto* aircraft = w.components.get_component<Aircraft>(aircraft_id);
    if (!aircraft) {
        return;
    }

    if (!is_in_powered_flight(aircraft->status)) {
        return;
    }

    aircraft->fuel -= mow::sim::per_tick(aircraft->fuel_consumption_rate);
    aircraft->material -= mow::sim::per_tick(aircraft->material_consumption_rate);
    ++aircraft->airborne_ticks;

    const bool energy_exhausted = aircraft->fuel <= Amount::zero();
    const bool material_exhausted = aircraft->material_consumption_rate > Amount::zero() &&
                                    aircraft->material <= Amount::zero();
    const bool time_exhausted = aircraft->max_airborne_ticks > 0 &&
                                aircraft->airborne_ticks >= aircraft->max_airborne_ticks;
    aircraft->fuel = mow::sim::max(Amount::zero(), aircraft->fuel);
    aircraft->material = mow::sim::max(Amount::zero(), aircraft->material);
    if (energy_exhausted || material_exhausted || time_exhausted) {
        aircraft->status = Aircraft::Status::CRASHED;
        aircraft->safe_return = false;
        ++w.state.crashed_aircraft_count;
    }
}

void naval_endurance(const LogisticsSystemWorld& w, EntityId vessel_id) {
    auto* vessel = w.components.get_component<NavalVessel>(vessel_id);
    if (!vessel) {
        return;
    }

    vessel->fuel -= mow::sim::per_tick(vessel->fuel_consumption_rate);

    if (vessel->fuel <= Amount::zero()) {
        vessel->fuel = Amount::zero();
        vessel->is_stranded = true;
    }
}

namespace {

void service_recovering_aircraft(const LogisticsSystemWorld& w, EntityId facility_id, FlightDeckOperations& operations) {
    auto* flight_deck = flight_deck_of(w.components, facility_id);
    if (!flight_deck) {
        return;
    }

    auto recovered_end = std::remove_if(
        operations.recovering.begin(),
        operations.recovering.end(),
        [&](EntityId aircraft_id) {
            auto* aircraft = w.components.get_component<Aircraft>(aircraft_id);
            if (!aircraft || aircraft->status == Aircraft::Status::CRASHED) {
                return true;
            }

            const auto a_tick_of = [](int per_second) { return mow::sim::per_tick(Amount::from_int(std::max(0, per_second))); };
            const Amount fuel_transfer = mow::sim::min(
                mow::sim::max(Amount::zero(), aircraft->max_fuel - aircraft->fuel),
                mow::sim::min(a_tick_of(flight_deck->refuel_rate), mow::sim::max(Amount::zero(), flight_deck->current_fuel)));
            aircraft->fuel += fuel_transfer;
            flight_deck->current_fuel -= fuel_transfer;

            Amount rearm_budget = a_tick_of(flight_deck->rearm_rate);
            const Amount material_transfer = mow::sim::min(
                mow::sim::max(Amount::zero(), aircraft->max_material - aircraft->material),
                mow::sim::min(rearm_budget, mow::sim::max(Amount::zero(), flight_deck->current_munitions)));
            aircraft->material += material_transfer;
            flight_deck->current_munitions -= material_transfer;
            rearm_budget -= material_transfer;

            const Amount ammunition_transfer = mow::sim::min(
                mow::sim::max(Amount::zero(), aircraft->max_ammunition - aircraft->ammunition),
                mow::sim::min(rearm_budget, mow::sim::max(Amount::zero(), flight_deck->current_munitions)));
            aircraft->ammunition += ammunition_transfer;
            flight_deck->current_munitions -= ammunition_transfer;

            const bool serviced = aircraft->fuel >= aircraft->max_fuel &&
                                    aircraft->material >= aircraft->max_material &&
                                    aircraft->ammunition >= aircraft->max_ammunition;
            if (serviced) {
                aircraft->status = Aircraft::Status::ON_GROUND;
                aircraft->queue_slot = -1;
            } else {
                aircraft->status = Aircraft::Status::RECOVERING;
            }
            return serviced;
        }
    );
    operations.recovering.erase(recovered_end, operations.recovering.end());
}

}  // namespace

void flight_decks(const LogisticsSystemWorld& w) {
    for (const EntityId facility_id : w.components.view<FlightDeckOperations>()) {
        FlightDeckOperations& operations = *w.components.get_component<FlightDeckOperations>(facility_id);
        auto* flight_deck = flight_deck_of(w.components, facility_id);
        const bool is_carrier = w.components.get_component<Carrier>(facility_id) != nullptr;
        if (!flight_deck) {
            continue;
        }

        service_recovering_aircraft(w, facility_id, operations);

        for (auto& operation : operations.active) {
            if (operation.remaining_ticks > 0) --operation.remaining_ticks;
        }
        
        auto completed_end = std::remove_if(
            operations.active.begin(),
            operations.active.end(),
            [&](const RunwayOperation& operation) {
                if (operation.remaining_ticks > 0) {
                    return false;
                }
                 auto* aircraft = w.components.get_component<Aircraft>(operation.aircraft_id);
                 if (!aircraft || aircraft->status == Aircraft::Status::CRASHED) {
                     return true;
                 }
                 aircraft->queue_slot = -1;
                  if (operation.type == RunwayOperationType::TAKEOFF) {
                      aircraft->status = Aircraft::Status::AIRBORNE;
                     aircraft->mission = Aircraft::Mission::PATROL;
                    aircraft->target_base = INVALID_ENTITY;
                    if (is_carrier) {
                        std::erase(operations.stored_aircraft, operation.aircraft_id);
                        invalidate_facility_caches(w.components, w.state);
                     }
                  } else {
                      aircraft->status = Aircraft::Status::RECOVERING;
                      aircraft->x = flight_deck->x;
                      aircraft->y = flight_deck->y;
                     if (auto* position = w.components.get_component<Position>(operation.aircraft_id)) {
                         position->x = aircraft->x;
                         position->y = aircraft->y;
                     }
                     operations.recovering.push_back(operation.aircraft_id);
          if (is_carrier && std::find(
                 operations.stored_aircraft.begin(),
                 operations.stored_aircraft.end(),
                 operation.aircraft_id
             ) == operations.stored_aircraft.end()) {
             operations.stored_aircraft.push_back(operation.aircraft_id);
        }
                }
                return true;
            }
        );
        operations.active.erase(completed_end, operations.active.end());

        if (!flight_deck->runway_usable || flight_deck->runway_capacity <= 0) {
            update_queue_slots(w.components, operations);
            sync_carrier_diagnostics(w.components, facility_id, operations);
            continue;
        }

        while (operations.active.size() < static_cast<size_t>(flight_deck->runway_capacity)) {
            EntityId aircraft_id = INVALID_ENTITY;
            RunwayOperationType type = RunwayOperationType::TAKEOFF;
            if (!operations.landing_queue.empty()) {
                aircraft_id = operations.landing_queue.front();
                operations.landing_queue.pop_front();
                type = RunwayOperationType::LANDING;
            } else if (!operations.takeoff_queue.empty()) {
                aircraft_id = operations.takeoff_queue.front();
                operations.takeoff_queue.pop_front();
            } else {
                break;
            }

            auto* aircraft = w.components.get_component<Aircraft>(aircraft_id);
            if (!aircraft || aircraft->status == Aircraft::Status::CRASHED) {
                continue;
            }
            aircraft->status = type == RunwayOperationType::TAKEOFF
                ? Aircraft::Status::TAKING_OFF
                : Aircraft::Status::LANDING;
            aircraft->queue_slot = -1;
            operations.active.push_back({aircraft_id, type, balance_rules().air.runway_operation_ticks});
        }
        update_queue_slots(w.components, operations);
        sync_carrier_diagnostics(w.components, facility_id, operations);
    }
}

void fade_contacts(const LogisticsSystemWorld& w) {
    // A contact out of sight fades, one tick of its freshness each tick.
    for (const auto entity_id : w.components.view<Intelligence>()) {
        auto* intel = w.components.get_component<Intelligence>(entity_id);
        if (intel && !intel->currently_observed && intel->fresh_ticks_left > 0) --intel->fresh_ticks_left;
    }
    for (auto& [entity_id, intel] : w.state.intelligence_memory) {
        (void)entity_id;
        if (!intel.currently_observed && intel.fresh_ticks_left > 0) --intel.fresh_ticks_left;
    }
}

void logistics_system(const LogisticsSystemWorld& w) {
    for (const auto entity_id : w.components.view<Aircraft>()) aircraft_endurance(w, entity_id);
    flight_decks(w);
    for (const auto entity_id : w.components.view<NavalVessel>()) naval_endurance(w, entity_id);
    fade_contacts(w);
}

}  // namespace rts::air
