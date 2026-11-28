#pragma once

#include "simulation/number_types.hpp"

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
    Amount generation_mw;
    Amount demand_mw;

    Amount reserve_mw() const { return generation_mw - demand_mw; }
    bool in_deficit() const { return reserve_mw() < Amount::zero(); }
};

struct TacticalResources {
    Material materials{};
    Fuel fuel{};
    Power power{};
};

} // namespace rts
