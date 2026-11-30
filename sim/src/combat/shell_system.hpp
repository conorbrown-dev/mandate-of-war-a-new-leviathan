#pragma once
// Combat: shells in flight. The shells themselves are the world's (ProjectileState); these
// functions take them and what each of them reads and writes, and keep nothing.

#include <cstddef>
#include <cstdint>

#include "combat/presentation_event.hpp"
#include "combat/projectile_state.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/weapon.hpp"
#include "simulation/number_types.hpp"

namespace rts {

class SpatialGrid;
namespace presentation { struct CombatEventWorld; }

namespace combat {

// A shell leaving (x, y) toward (vel_x, vel_y) at `speed` metres a second, which expires on
// the `lifetime_ticks`-th tick of its flight. Nothing is launched while the state holds as many
// shells as it may.
void spawn_shell(ProjectileState& shells, Fixed x, Fixed y, Fixed vel_x, Fixed vel_y, Fixed speed,
                 Amount damage, Fixed aoe_radius, std::uint32_t lifetime_ticks, FactionId faction_id,
                 bool hits_ground = true, bool hits_air = false,
                 Fixed max_target_altitude = default_weapon_ceiling());

// One tick: every shell flies, strikes what it meets and damages it. Hits are reported to
// `report`, if one is given. `spatial` is only asked.
void shell_system(ProjectileState& shells, SpatialGrid& spatial, ComponentManager& components,
                  const presentation::CombatEventWorld* report = nullptr);

void clear_shells(ProjectileState& shells);
std::size_t active_shell_count(const ProjectileState& shells);

}  // namespace combat
}  // namespace rts
