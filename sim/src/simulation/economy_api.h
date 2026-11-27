#pragma once

#include "simulation/coord.hpp"

#ifdef __cplusplus
extern "C" {
#endif

void economy_add_resource_node(int node_id, rts::Coord x, rts::Coord y, rts::Coord amount, int type);
void economy_add_storage(int storage_id, rts::Coord x, rts::Coord y, rts::Coord metal_capacity, rts::Coord energy_capacity);
// Canonical tactical API. New callers must use this instead of the legacy
// metal/energy storage functions above.
void economy_add_tactical_storage(int storage_id, rts::Coord x, rts::Coord y,
                                  rts::Coord materials_capacity, rts::Coord fuel_capacity,
                                  rts::Coord power_generation_mw, rts::Coord power_demand_mw);
void economy_add_production_line(int line_id, int storage_id, rts::Coord build_speed_metal, rts::Coord build_speed_energy, int max_jobs);
int economy_get_resource_node_count();
bool economy_get_storage_info(int storage_id, rts::Coord* out_metal_storage, rts::Coord* out_energy_storage,
                              rts::Coord* out_metal_capacity, rts::Coord* out_energy_capacity);
bool economy_get_tactical_resources(int storage_id,
                                    rts::Coord* out_materials, rts::Coord* out_materials_capacity,
                                    rts::Coord* out_fuel, rts::Coord* out_fuel_capacity,
                                    rts::Coord* out_power_generation_mw, rts::Coord* out_power_demand_mw,
                                    rts::Coord* out_power_reserve_mw);
int economy_get_queue_size(int line_id);
int economy_get_completed_build_count();

#ifdef __cplusplus
}
#endif
