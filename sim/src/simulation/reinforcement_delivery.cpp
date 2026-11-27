#include "simulation/reinforcement_delivery.hpp"
#include "simulation/coord.hpp"


namespace rts {

bool ReinforcementDelivery::configure(Coord zone_x, Coord zone_y, Coord zone_radius, FactionId owner) {
    reset();
    if (!is_finite(zone_x) || !is_finite(zone_y) || !is_finite(zone_radius) || zone_radius <= 0.0f) {
        reason_ = "INVALID DELIVERY ZONE";
        state_ = ReinforcementDeliveryState::REJECTED;
        return false;
    }
    zone_x_ = zone_x; zone_y_ = zone_y; zone_radius_ = zone_radius; owner_ = owner;
    state_ = ReinforcementDeliveryState::READY;
    reason_ = "SELECT A FRIENDLY AIRFIELD";
    return true;
}

bool ReinforcementDelivery::select_airfield(Coord x, Coord y) {
    if (state_ != ReinforcementDeliveryState::READY && state_ != ReinforcementDeliveryState::SELECTED) return false;
    selected_x_ = x;
    selected_y_ = y;
    state_ = ReinforcementDeliveryState::SELECTED;
    reason_ = "AIRFIELD SELECTED";
    return true;
}

void ReinforcementDelivery::require_airfield_selection() {
    if (state_ == ReinforcementDeliveryState::READY || state_ == ReinforcementDeliveryState::SELECTED) {
        state_ = ReinforcementDeliveryState::READY;
        reason_ = "SELECT A FRIENDLY AIRFIELD";
    }
}

std::string ReinforcementDelivery::request_refusal(bool has_resources, bool has_unit_slot) const {
    if (state_ != ReinforcementDeliveryState::SELECTED) return "SELECT A FRIENDLY AIRFIELD FIRST";
    if (!has_resources) return "INSUFFICIENT MATERIALS OR ENERGY";
    if (!has_unit_slot) return "UNIT CAP REACHED";
    return {};
}

bool ReinforcementDelivery::request(bool has_resources, bool has_unit_slot) {
    if (const std::string refusal = request_refusal(has_resources, has_unit_slot); !refusal.empty()) {
        reason_ = refusal;
        return false;
    }
    state_ = ReinforcementDeliveryState::INCOMING;
    elapsed_ticks_ = 0;
    delivery_completed_ = false;
    reason_ = "TRANSPORT INBOUND";
    return true;
}

bool ReinforcementDelivery::update() {
    if (state_ != ReinforcementDeliveryState::INCOMING) return false;
    if (++elapsed_ticks_ < package_.delivery_ticks) return false;
    elapsed_ticks_ = package_.delivery_ticks;
    state_ = ReinforcementDeliveryState::COMPLETED;
    reason_ = "REINFORCEMENT DELIVERED";
    delivery_completed_ = true;
    return true;
}

void ReinforcementDelivery::reset() {
    state_ = ReinforcementDeliveryState::INACTIVE;
    elapsed_ticks_ = 0;
    delivery_completed_ = false;
    reason_.clear();
}

void ReinforcementDelivery::reject(const std::string& reason) {
    reset();
    state_ = ReinforcementDeliveryState::REJECTED;
    reason_ = reason;
}

} // namespace rts
