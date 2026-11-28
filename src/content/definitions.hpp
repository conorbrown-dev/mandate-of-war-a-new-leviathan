#pragma once

// The content layer's reading of the game's data files into the simulation's definition structs
// (data/definition_source.hpp). Files are read through the installed HostIo, and numbers from their
// decimal text in whole numbers (content/json/decimal.hpp). Every check on the data is made here:
// the parsing functions throw std::runtime_error, naming the fault, for data they refuse.

#include <string>

#include "data/definition_source.hpp"

namespace rts {

// Reads a file from the game data folder (data/, or RTS_DATA_ROOT). Throws when missing.
std::string read_game_data(const char* filename);

// Parse the contents of a data file. These throw on invalid content.
// A unit's figures the data leaves out are the balance figures' (unit_defaults, and the weapons'
// default ceiling); the second form reads balance.json for them.
UnitCatalog parse_unit_catalog(const std::string& json, const BalanceRules& balance);
UnitCatalog parse_unit_catalog(const std::string& json);
AIDoctrineCatalog parse_ai_doctrines(const std::string& json);
// Every figure must be there, of its kind and inside its limits, and nothing else but a version
// (1) and "notes" strings.
BalanceRules parse_balance_rules(const std::string& json);

}  // namespace rts

namespace rts::content {

// Makes the simulation take its definitions from the data files. install_file_host_io() does this
// too; a host with its own HostIo calls it directly.
void install_content_definitions();

// The other readers behind that source.
FactionStartCatalog parse_faction_start_data(const std::string& json);
// A missing research file means no research, with a warning; a bad one throws.
ResearchCatalog load_research_projects();
// The road and off-road files only change the built-in figures: a missing or unreadable file, or
// field, leaves them as they are, and what is given is held within its limits.
RoadSettings load_road_settings();
OffRoadSettings load_off_road_settings();

}  // namespace rts::content
