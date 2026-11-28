#include "simulation/number_types.hpp"
#include "ecs/components/factions.hpp"
#include "combat/legacy_timing.hpp"
#include <string>
#include <optional>

#include "data/definition_source.hpp"

namespace rts {

std::string faction_name(FactionId faction) {
    const auto& factions = get_faction_start_data();
    const auto found = factions.find(faction);
    return found == factions.end() ? "Unknown" : found->second.name;
}

std::uint32_t countdown_ticks_of_data_seconds(Amount seconds) {
    return (combat::data_seconds(seconds) * legacy::Single::from_int(1000)).ticks_covering_ms();
}

const UnitCatalog& get_unit_prototypes() {
    static const UnitCatalog prototypes = definition_source().unit_catalog();
    return prototypes;
}

std::optional<UnitType> unit_type_from_key(const std::string& key) {
    for (const auto& [type, prototype] : get_unit_prototypes()) {
        if (prototype.key == key) return type;
    }
    return std::nullopt;
}

const ResearchCatalog& get_research_projects() {
    static const ResearchCatalog projects = definition_source().research_projects();
    return projects;
}

const FactionStartCatalog& get_faction_start_data() {
    static const FactionStartCatalog faction_data = definition_source().faction_start_data();
    return faction_data;
}

} // namespace rts
