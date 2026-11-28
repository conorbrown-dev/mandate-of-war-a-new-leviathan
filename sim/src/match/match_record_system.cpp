#include "match/match_record_system.hpp"


namespace rts::matchflow {

void match_record_system(MatchRecord& record, const SightState& sight, const MatchDigestView& digest) {
    if (!record.recording()) return;
    for (size_t faction = 0; faction < sight.sightings.size(); ++faction) {
        if (!sight.sightings[faction].empty()) record.note_first_contact(faction, digest.tick);
    }
    if (digest.tick % MatchRecord::kHashEveryTicks == 0) record.add_hash(digest.tick, match_state_hash(digest));
    if (digest.tick % MatchRecord::kSampleEveryTicks == 0) record.add_sample(sample_factions(digest));
    if (digest.match.result != -1) {
        record.add_hash(digest.tick, match_state_hash(digest));
        record.add_sample(sample_factions(digest));
        record.finish(digest.tick, digest.match.result, digest.tick - digest.match.start_tick);
    }
}

}  // namespace rts::matchflow
