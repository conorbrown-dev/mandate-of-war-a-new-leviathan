#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "simulation/number_types.hpp"

namespace rts {

// What the AI wants to do. Loaded from data/ai_doctrines.json.
struct AIDoctrine {
    enum class UnitPreference { CHEAPEST, STRONGEST, MIXED };

    std::string key = "balanced";
    std::string name = "Balanced";
    // Zero means the scenario's own wave numbers.
    int first_wave = 0;
    int wave_growth = 0;
    int max_wave = 0;
    // Fighting units that never leave home.
    int home_guard = 0;
    // Enemies seen this close to the command post pull uncommitted units back to fight.
    Fixed defence_radius = Fixed::from_int(1500);   // metres
    UnitPreference unit_preference = UnitPreference::CHEAPEST;
    int scouts_wanted = 2;
    // How many scouts one paratroop drop carries when the AI can afford them: it
    // tries this many and steps down only when the ordinary refusal rules say no.
    int paradrop_stick = 2;
    std::uint32_t first_recon_flight_ticks = 60 * 20;
    std::uint32_t recon_flight_interval_ticks = 120 * 20;
    int queue_depth = 2;
    // While nothing is known, keep the price of the next recon flight in the bank.
    bool save_for_recon_flight = true;
    // Waves wait until the enemy has been seen at least once.
    bool attack_only_known_enemy = false;
};

// How well the AI carries out its style. Never extra resources or vision.
struct AIDifficulty {
    std::string key = "normal";
    std::string name = "Normal";
    std::uint32_t decision_ticks = 20;
    // A new contact is ignored until it has been in sight this long.
    std::uint32_t reaction_ticks = 0;
    // Zero means no limit on unit orders per decision.
    int orders_per_decision = 0;
    // Units at or below this share of health head home. Zero never retreats.
    Amount retreat_health = Amount::from_raw(300000);   // 0.3
    std::uint32_t scout_retask_ticks = 60 * 20;
};

// A time the AI is given in seconds, as whole ticks: the nearest tick to the seconds as single
// precision holds them, halves up. The data files write seconds.
std::uint32_t ai_ticks(Amount seconds);

struct AIDoctrineCatalog {
    std::string default_doctrine;
    std::string default_difficulty;
    std::vector<AIDoctrine> doctrines;
    std::vector<AIDifficulty> difficulties;
};

AIDoctrineCatalog parse_ai_doctrines(const std::string& json);
const AIDoctrineCatalog& get_ai_doctrines();
const AIDoctrine* find_ai_doctrine(const std::string& key);
const AIDifficulty* find_ai_difficulty(const std::string& key);
const AIDoctrine& default_ai_doctrine();
const AIDifficulty& default_ai_difficulty();

} // namespace rts
