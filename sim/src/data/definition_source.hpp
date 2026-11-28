#pragma once

// The definitions the rules work from, handed over as plain structs of the simulation's own types:
// whole numbers, Fixed, Amount and ticks. The simulation reads no data text. The content layer
// (src/content/) reads the data files, checks them and installs a source here; a test may install
// its own. Dependencies point this way only: nothing in the simulation knows who answers.

#include <string>

#include "ai/ai_doctrine.hpp"
#include "data/balance_rules.hpp"
#include "ecs/components/factions.hpp"
#include "simulation/off_road.hpp"
#include "simulation/road_network.hpp"
#include "simulation/terrain.hpp"

namespace rts {

// Each answer but a heightfield is asked for when a rule first needs it and then kept for the life of
// the process, so a source installed later does not change it. A source throws std::runtime_error,
// with a message naming the fault, for data it must refuse.
class DefinitionSource {
public:
    virtual ~DefinitionSource() = default;
    virtual BalanceRules balance() = 0;
    virtual UnitCatalog unit_catalog() = 0;
    virtual FactionStartCatalog faction_start_data() = 0;
    virtual ResearchCatalog research_projects() = 0;
    virtual RoadSettings road_settings() = 0;
    virtual OffRoadSettings off_road_settings() = 0;
    // Its default doctrine and difficulty must name ones it lists.
    virtual AIDoctrineCatalog ai_doctrines() = 0;
    // The heightfield a scenario or a host calls `name`.
    virtual HeightfieldDefinition heightfield(const std::string& name) = 0;
};

// Not owned. nullptr restores the built-in source, which has no data: balance figures, units, faction
// data, AI styles, roads, off-road figures and heightfields are refused as missing, and there is no
// research. A host without files installs a source of its own that gives them.
void set_definition_source(DefinitionSource* source);
DefinitionSource& definition_source();

}  // namespace rts
