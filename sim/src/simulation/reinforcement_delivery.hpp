#pragma once

#include "simulation/number_types.hpp"
#include <cstdint>
#include <string>

#include "ecs/components/factions.hpp"
#include "mow/sim/ticks.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

enum class ReinforcementDeliveryState : uint8_t { INACTIVE = 0, READY = 1, SELECTED = 2, INCOMING = 3, COMPLETED = 4, REJECTED = 5 };

// What a delivery brings, what it costs and how long it takes: balance.json's (reinforcement),
// taken when the delivery is reset, as Simulation::start() does. Before that it is empty.
struct ReinforcementPackage {
    UnitType unit_type{};
    Amount material_cost;
    uint32_t delivery_ticks = 0;
};

class ReinforcementDelivery {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    void write(mow::sim::ByteWriter& out) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    bool read(mow::sim::ByteReader& in);

    bool configure(Fixed zone_x, Fixed zone_y, Fixed zone_radius, FactionId owner);
    bool select_airfield(Fixed x, Fixed y);
    void require_airfield_selection();
    bool request(bool has_resources, bool has_unit_slot = true);
    // Why request() would refuse right now, or empty. Changes nothing.
    std::string request_refusal(bool has_resources, bool has_unit_slot = true) const;
    // Whether an airfield can be selected in this state.
    bool can_select_airfield() const { return state_ == ReinforcementDeliveryState::READY || state_ == ReinforcementDeliveryState::SELECTED; }
    bool update();   // one tick; true on the tick the delivery arrives
    void reset();
    void reject(const std::string& reason);

    ReinforcementDeliveryState state() const { return state_; }
    const std::string& reason() const { return reason_; }
    Fixed zone_x() const { return zone_x_; }
    Fixed zone_y() const { return zone_y_; }
    Fixed zone_radius() const { return zone_radius_; }
    Fixed selected_x() const { return selected_x_; }
    Fixed selected_y() const { return selected_y_; }
    FactionId owner() const { return owner_; }
    const ReinforcementPackage& package() const { return package_; }
    uint32_t elapsed_ticks() const { return elapsed_ticks_; }
    bool delivery_completed() const { return delivery_completed_; }

private:
    ReinforcementDeliveryState state_ = ReinforcementDeliveryState::INACTIVE;
    FactionId owner_ = FactionId::ELITE_PRECISION;
    Fixed zone_x_, zone_y_, zone_radius_;
    Fixed selected_x_, selected_y_;
    uint32_t elapsed_ticks_ = 0;
    bool delivery_completed_ = false;
    std::string reason_;
    ReinforcementPackage package_;
};

} // namespace rts
