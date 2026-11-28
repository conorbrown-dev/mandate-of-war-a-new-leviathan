#pragma once

// One number for the content a match is played from, so that two peers can tell before the first
// tick that they hold the same rules (CLAUDE.md: "Peers compare a content hash on connect").
//
// It is the SHA-256 of the loaded definitions, not of the files: every field of every definition
// the simulation is handed, written one by one in a fixed order, little-endian, with ordered
// containers walked in order. Spacing, line endings and the order of an object's members change
// nothing; a figure the rules would read differently changes it. The same on every compiler.
//
// Covered: the balance figures, the units, each side's start data, research, roads, off-road
// figures, the AI's styles and difficulties, the scenario with its map (sites, ports, power grid,
// routes, layout) and its heightfield, and the units that loaded mods add. Not covered: where the
// files are, and anything the simulation is not handed (models, sounds, notes).
//
// A host puts match_content_hash() in mow::net::MatchIdentity::content_hash. It covers the map,
// so no separate map hash is needed. It says nothing about the program or the settings of a match:
// the identity's version fields and the starting state hash cover those.

#include <array>
#include <cstdint>
#include <string>

#include "data/definition_source.hpp"
#include "simulation/scenario_definition.hpp"

namespace rts {
class ModManager;
}

namespace rts::content {

using ContentHash = std::array<std::uint8_t, 32>;

// The definitions that are the same for every map.
struct GameDefinitions {
    BalanceRules balance;
    UnitCatalog units;
    FactionStartCatalog factions;
    ResearchCatalog research;
    RoadSettings roads;
    OffRoadSettings off_road;
    AIDoctrineCatalog ai;
};

// The ones the simulation holds, and so plays by (it keeps them for the life of the process).
GameDefinitions simulation_definitions();
// The ones a source gives now. Throws as the source does.
GameDefinitions read_definitions(DefinitionSource& source);

// `terrain` is the heightfield the scenario names, or null for a flat scenario. The scenario's
// path to it is not hashed. `mods` may be null.
ContentHash content_hash(const GameDefinitions& definitions, const ScenarioDefinition& scenario,
                         const HeightfieldDefinition* terrain, const ModManager* mods = nullptr);

// The hash a host declares for a match on this scenario: the simulation's definitions, the
// scenario as it will be built (map size and any overrides applied), its heightfield from the
// definition source, and the loaded mods. Throws when one of them cannot be had.
ContentHash match_content_hash(const ScenarioDefinition& scenario, const ModManager* mods = nullptr);

// 64 lowercase hexadecimal digits.
std::string to_hex(const ContentHash& hash);

}  // namespace rts::content
