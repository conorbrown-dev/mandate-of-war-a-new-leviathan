#include "data/definition_source.hpp"

#include <stdexcept>

namespace rts {

namespace {

class NoDefinitions final : public DefinitionSource {
public:
    BalanceRules balance() override { throw missing("balance.json"); }
    UnitCatalog unit_catalog() override { throw missing("unit_faction_stats.json"); }
    FactionStartCatalog faction_start_data() override { throw missing("unit_faction_stats.json"); }
    ResearchCatalog research_projects() override { return {}; }
    RoadSettings road_settings() override { throw missing("road_network.json"); }
    OffRoadSettings off_road_settings() override { throw missing("off_road.json"); }
    AIDoctrineCatalog ai_doctrines() override { throw missing("ai_doctrines.json"); }
    HeightfieldDefinition heightfield(const std::string& name) override {
        throw std::runtime_error("Heightfield file unavailable: " + name);
    }

private:
    static std::runtime_error missing(const char* filename) {
        return std::runtime_error(std::string("Required game data is missing: ") + filename);
    }
};

NoDefinitions& no_definitions() {
    static NoDefinitions source;
    return source;
}

DefinitionSource* installed_source = nullptr;

}  // namespace

void set_definition_source(DefinitionSource* source) { installed_source = source; }

DefinitionSource& definition_source() { return installed_source ? *installed_source : no_definitions(); }

}  // namespace rts
