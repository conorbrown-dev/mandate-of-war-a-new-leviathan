#include "content/definitions.hpp"

#include <stdexcept>

#include "content/heightfield_text.hpp"
#include "util/host_io.hpp"

namespace rts {

std::string read_game_data(const char* filename) {
    const std::string data_path = host_io().data_path(filename);
    const auto contents = host_io().read_text(data_path);
    if (!contents) {
        throw std::runtime_error("Required game data is missing: " + data_path);
    }
    return *contents;
}

}  // namespace rts

namespace rts::content {

namespace {

class DataFileDefinitions final : public DefinitionSource {
public:
    BalanceRules balance() override { return parse_balance_rules(read_game_data("balance.json")); }
    UnitCatalog unit_catalog() override { return parse_unit_catalog(read_game_data("unit_faction_stats.json")); }
    FactionStartCatalog faction_start_data() override {
        return parse_faction_start_data(read_game_data("unit_faction_stats.json"));
    }
    ResearchCatalog research_projects() override { return load_research_projects(); }
    RoadSettings road_settings() override { return load_road_settings(); }
    OffRoadSettings off_road_settings() override { return load_off_road_settings(); }
    AIDoctrineCatalog ai_doctrines() override { return parse_ai_doctrines(read_game_data("ai_doctrines.json")); }
    HeightfieldDefinition heightfield(const std::string& name) override { return load_heightfield_definition(name); }
};

}  // namespace

void install_content_definitions() {
    static DataFileDefinitions definitions;
    set_definition_source(&definitions);
}

}  // namespace rts::content
