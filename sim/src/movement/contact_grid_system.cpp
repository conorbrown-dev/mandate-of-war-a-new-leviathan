#include "movement/contact_grid_system.hpp"

#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/movement_tuning.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::movement {

// Whether any other side has something within two cells of the place.
bool near_enemy(const ContactGrid& contacts, Fixed x, Fixed y, FactionId faction) {
    const int cell_metres = movement::tuning().contact_cell_meters;
    const int cell_x = static_cast<int>(motion::grid_cell(x, cell_metres));
    const int cell_y = static_cast<int>(motion::grid_cell(y, cell_metres));
    const uint8_t own = static_cast<uint8_t>(1u << static_cast<int>(faction));
    for (int row = cell_y - 2; row <= cell_y + 2; ++row) {
        for (int column = cell_x - 2; column <= cell_x + 2; ++column) {
            const int index = (row & (movement::kContactGridCells - 1)) * movement::kContactGridCells +
                (column & (movement::kContactGridCells - 1));
            if (contacts.cells[static_cast<size_t>(index)] & ~own) return true;
        }
    }
    return false;
}

void contact_grid_system(ContactGrid& contacts, const ComponentManager& components, const EntityManager& entities,
                         uint32_t tick) {
    if (tick % movement::tuning().contact_refresh_ticks != 1) return;
    contacts.cells.fill(0);
    for (const auto entity : components.entities_with<Position, Faction>(entities.get_entities())) {
        const auto* position = components.get_component<Position>(entity);
        const auto* faction = components.get_component<Faction>(entity);
        const auto* health = components.get_component<Health>(entity);
        if (health && health->is_dead) continue;
        const int cell_metres = movement::tuning().contact_cell_meters;
        const int cell_x = static_cast<int>(motion::grid_cell(position->x, cell_metres) &
                                            (movement::kContactGridCells - 1));
        const int cell_y = static_cast<int>(motion::grid_cell(position->y, cell_metres) &
                                            (movement::kContactGridCells - 1));
        contacts.cells[static_cast<size_t>(cell_y * movement::kContactGridCells + cell_x)] |= static_cast<uint8_t>(1u << static_cast<int>(faction->faction_id));
    }
}

}  // namespace rts::movement
