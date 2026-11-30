#pragma once
// Territory: installations (command posts, airfields, forward bases and the rest). A finished one
// is "active". Assembly of a forward base is system "territory".

#include <cstddef>
#include <optional>
#include <vector>

#include "ecs/components/territorial_control.hpp"
#include "simulation/number_types.hpp"

namespace rts::territory {

void add_installation(TerritoryState& state, Fixed x, Fixed y, InstallationType type, FactionId faction);
void remove_installation(TerritoryState& state, Fixed x, Fixed y, InstallationType type);
InstallationState installation_at(const TerritoryState& state, Fixed x, Fixed y);
bool has_active_installation(const TerritoryState& state, FactionId faction, InstallationType type);
bool active_installation_position(const TerritoryState& state, FactionId faction, InstallationType type, Fixed& x,
                                  Fixed& y);
std::size_t active_installation_count(const TerritoryState& state, FactionId faction, InstallationType type);
// The nearest finished one, no further than `max_distance` if there is one (it counts as
// reached; a negative one finds nothing). Of two equally near, the one added later.
bool active_installation_position_near(const TerritoryState& state, FactionId faction, InstallationType type,
                                       Fixed query_x, Fixed query_y, std::optional<Fixed> max_distance, Fixed& x,
                                       Fixed& y);
// Every finished installation, in the order they were added.
std::vector<ActiveInstallation> active_installations(const TerritoryState& state);

}  // namespace rts::territory
