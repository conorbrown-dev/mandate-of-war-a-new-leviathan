// A host without file access (this program installs no definition source) gets no figures from the
// simulation itself. Making a Simulation reads none, because a host makes one before it knows where
// its data is; anything that needs a figure refuses, naming what is missing, and no figure ever
// stands in as zero. A host without files installs a DefinitionSource of its own.

#include <cstdio>
#include <stdexcept>
#include <string>

#include "data/definition_source.hpp"
#include "simulation/simulation.hpp"

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

template <class Call>
std::string refusal(Call call) {
    try {
        call();
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return {};
}

// A source that forgets to fill the balance figures in.
class Forgetful final : public rts::DefinitionSource {
public:
    rts::BalanceRules balance() override { return {}; }
    rts::UnitCatalog unit_catalog() override { return {}; }
    rts::FactionStartCatalog faction_start_data() override { return {}; }
    rts::ResearchCatalog research_projects() override { return {}; }
    rts::RoadSettings road_settings() override { return {}; }
    rts::OffRoadSettings off_road_settings() override { return {}; }
    rts::AIDoctrineCatalog ai_doctrines() override { return {}; }
    rts::HeightfieldDefinition heightfield(const std::string&) override { return {}; }
};

}  // namespace

int main() {
    check(refusal([] { rts::Simulation simulation; }).empty(), "making a Simulation reads no data");
    check(refusal([] { rts::balance_rules(); }) == "Required game data is missing: balance.json", "no balance figures");
    check(refusal([] {
              rts::Simulation simulation;
              simulation.start();
          }).find("Required game data is missing: ") == 0,
          "a match cannot start without data");
    check(refusal([] { rts::get_road_settings(); }) == "Required game data is missing: road_network.json", "no roads");

    Forgetful forgetful;
    rts::set_definition_source(&forgetful);
    check(refusal([] { rts::balance_rules(); }).find("balance figure structures.forward_outpost.metal_cost is missing") == 0,
          "an unfilled set of figures is refused, by its first figure");
    rts::set_definition_source(nullptr);

    if (failures != 0) return 1;
    std::printf("Results: no-data host checks passed\n");
    return 0;
}
