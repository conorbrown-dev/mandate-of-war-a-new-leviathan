#include "simulation/number_types.hpp"
#include "ai/ai_doctrine.hpp"

#include "combat/legacy_timing.hpp"
#include "data/definition_source.hpp"

namespace rts {

std::uint32_t ai_ticks(Amount seconds) {
    const std::int64_t ticks = (combat::data_seconds(seconds) * legacy::Single::from_int(20)).round_int();
    if (ticks <= 0) return 0;
    return ticks >= 0xFFFFFFFFll ? 0xFFFFFFFFu : static_cast<std::uint32_t>(ticks);
}

const AIDoctrineCatalog& get_ai_doctrines() {
    static const AIDoctrineCatalog catalog = definition_source().ai_doctrines();
    return catalog;
}

const AIDoctrine* find_ai_doctrine(const std::string& key) {
    for (const auto& doctrine : get_ai_doctrines().doctrines) {
        if (doctrine.key == key) return &doctrine;
    }
    return nullptr;
}

const AIDifficulty* find_ai_difficulty(const std::string& key) {
    for (const auto& difficulty : get_ai_doctrines().difficulties) {
        if (difficulty.key == key) return &difficulty;
    }
    return nullptr;
}

const AIDoctrine& default_ai_doctrine() { return *find_ai_doctrine(get_ai_doctrines().default_doctrine); }
const AIDifficulty& default_ai_difficulty() { return *find_ai_difficulty(get_ai_doctrines().default_difficulty); }

} // namespace rts
