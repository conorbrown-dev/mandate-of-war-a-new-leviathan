#pragma once
// Production: system "production". One tick of the economy: every extractor draws from its site,
// and the job at the head of every production line is paid for and worked on, a finished one being
// left in ProductionState::completed_constructions for system "construction".

#include "ecs/entity.hpp"
#include "production/production_state.hpp"

namespace rts::construction {

// Extractors, then lines, then the transport counter, each in ascending id order.
void production_system(ProductionState& state);

// One tick of one extractor (system "harvest" also works the extractor a harvester stands at).
void extract_resource(ProductionState& state, EntityId extractor_id);
void run_extractors(ProductionState& state);
void run_production_lines(ProductionState& state);
void count_transports(ProductionState& state);

}  // namespace rts::construction
