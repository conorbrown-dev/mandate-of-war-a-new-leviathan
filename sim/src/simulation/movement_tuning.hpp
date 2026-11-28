#pragma once

#include "data/balance_rules.hpp"

namespace rts::movement {

// Shared command-level constraints for deterministic ground movement and unit separation. The
// figures are data/balance.json's (movement; MovementRules says what each does). Chassis speed and
// steering values remain authored per unit in unit_faction_stats.json.
inline const MovementRules& tuning() { return balance_rules().movement; }

// The enemy-contact grid's cells each way: the size of its table, which wraps, so a power of two.
inline constexpr int kContactGridCells = 128;

}  // namespace rts::movement
