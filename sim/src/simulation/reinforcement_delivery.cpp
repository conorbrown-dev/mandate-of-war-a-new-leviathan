#include "simulation/reinforcement_delivery.hpp"

#include <cmath>

namespace rts {

bool ReinforcementDelivery::configure(float zone_x, float zone_y, float zone_radius, FactionId owner) {
    reset();
    if (!std::isfinite(zone_x) || !std::isfinite(zone_y) || !std::isfinite(zone_radius) || zone_radius <= 0.0f) {
        reason_ = "INVALID DELIVERY ZONE";
        state_ = ReinforcementDeliveryState::REJECTED;
        return false;
    }
    zone_x_ = zone_x; zone_y_ = zone_y; zone_radius_ = zone_radius; owner_ = owner;
    state_ = ReinforcementDeliveryState::READY;
    reason_ = "SELECT A FRIENDLY AIRFIELD";
    return true;
}

bool ReinforcementDelivery::select_airfield(float x, float y) {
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
    elapsed_ms_ = 0.0f;
    delivery_completed_ = false;
    reason_ = "TRANSPORT INBOUND";
    return true;
}

bool ReinforcementDelivery::update(float delta_ms) {
    if (state_ != ReinforcementDeliveryState::INCOMING || !std::isfinite(delta_ms) || delta_ms <= 0.0f) return false;
    elapsed_ms_ += delta_ms;
    if (elapsed_ms_ < package_.delivery_duration_ms) return false;
    elapsed_ms_ = package_.delivery_duration_ms;
    state_ = ReinforcementDeliveryState::COMPLETED;
    reason_ = "REINFORCEMENT DELIVERED";
    delivery_completed_ = true;
    return true;
}

void ReinforcementDelivery::reset() {
    state_ = ReinforcementDeliveryState::INACTIVE;
    elapsed_ms_ = 0.0f;
    delivery_completed_ = false;
    reason_.clear();
}

void ReinforcementDelivery::reject(const std::string& reason) {
    reset();
    state_ = ReinforcementDeliveryState::REJECTED;
    reason_ = reason;
}

} // namespace rts
