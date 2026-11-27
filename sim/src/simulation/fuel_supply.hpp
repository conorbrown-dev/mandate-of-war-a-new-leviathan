#pragma once

#include "simulation/coord.hpp"
#include <string>

#include "ecs/components/factions.hpp"
#include "ecs/entity.hpp"

namespace rts {

// Fuel is never produced in a match. It is shipped in through an airfield or
// taken from a depot, whose stock is finite and does not refill.
inline constexpr Coord kFuelDepotCaptureRadius = 40.0f;
inline constexpr Amount kFuelDepotDrawPerTick = Amount::from_raw(500000);   // 0.5

inline constexpr Amount kFuelShipmentLoad = Amount::from_int(2000);
inline constexpr Amount kFuelShipmentMaterialCost = Amount::from_int(300);
// Shipments fly in on the side's cargo aircraft from the west map edge and can
// be shot down on the way; this is only the HUD's fallback estimate.
inline constexpr Coord kFuelShipmentDurationMs = 45000.0f;
// The cargo aircraft delivers once it is this close to its airfield.
inline constexpr Coord kFuelShipmentLandingRadius = 200.0f;

struct FuelCapture {
    EntityId unit = INVALID_ENTITY;
    EntityId depot = INVALID_ENTITY;
};

// A Materials site changes hands the same way: when a unit ordered to it
// arrives, not when the order is given.
inline constexpr Fixed kSiteCaptureRadius = Fixed::from_int(40);

struct SiteCapture {
    EntityId unit = INVALID_ENTITY;
    EntityId node = INVALID_ENTITY;
    EntityId extractor = INVALID_ENTITY;
};

struct MaterialSiteStatus {
    EntityId id = INVALID_ENTITY;
    Coord x = 0.0f;
    Coord y = 0.0f;
    int owner = -1;
    bool capturing = false;
    // Which side is on its way to take it, so a view shows only its own.
    int capturing_faction = -1;
};

struct FuelShipment {
    FactionId faction = FactionId::ELITE_PRECISION;
    Coord x = 0.0f;
    Coord y = 0.0f;
    Coord remaining_ms = 0.0f;
    // The cargo aircraft carrying it. If it is destroyed the fuel is lost.
    EntityId transport = INVALID_ENTITY;
    Coord total_ms = 0.0f;
    // Non-zero for a shipment by sea: the port its cargo ship is bound for.
    uint32_t port_id = 0;
};

struct FuelDepotStatus {
    EntityId id = INVALID_ENTITY;
    Coord x = 0.0f;
    Coord y = 0.0f;
    Coord stock = 0.0f;
    Coord capacity = 0.0f;
    int owner = -1;
    bool capturing = false;
    int capturing_faction = -1;
};

} // namespace rts
