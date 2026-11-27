#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void economy_add_resource_node(int node_id, float x, float y, float amount, int type);
void economy_add_storage(int storage_id, float x, float y, float metal_capacity, float energy_capacity);
// Canonical tactical API. New callers must use this instead of the legacy
// metal/energy storage functions above.
void economy_add_tactical_storage(int storage_id, float x, float y,
                                  float materials_capacity, float fuel_capacity,
                                  float power_generation_mw, float power_demand_mw);
void economy_add_production_line(int line_id, int storage_id, float build_speed_metal, float build_speed_energy, int max_jobs);
int economy_get_resource_node_count();
bool economy_get_storage_info(int storage_id, float* out_metal_storage, float* out_energy_storage,
                              float* out_metal_capacity, float* out_energy_capacity);
bool economy_get_tactical_resources(int storage_id,
                                    float* out_materials, float* out_materials_capacity,
                                    float* out_fuel, float* out_fuel_capacity,
                                    float* out_power_generation_mw, float* out_power_demand_mw,
                                    float* out_power_reserve_mw);
int economy_get_queue_size(int line_id);
int economy_get_completed_build_count();

#ifdef __cplusplus
}
#endif
