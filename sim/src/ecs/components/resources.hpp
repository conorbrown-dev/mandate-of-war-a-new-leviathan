#pragma once

#include "simulation/coord.hpp"

namespace rts {

struct Material {
    Amount current;
    Amount max;
    Amount generation_rate;
};

// Authoritative tactical economy state introduced by the resource-model
// migration. Research is intentionally absent: it belongs to campaign-level
// technology authorization, not an in-battle wallet.
struct Fuel {
    Amount current;
    Amount capacity;
};

struct Power {
    Coord generation_mw = 0.0f;
    Coord demand_mw = 0.0f;

    Coord reserve_mw() const { return generation_mw - demand_mw; }
    bool in_deficit() const { return reserve_mw() < 0.0f; }
};

struct TacticalResources {
    Material materials{};
    Fuel fuel{};
    Power power{};
};

} // namespace rts
