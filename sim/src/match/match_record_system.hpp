#pragma once
// The match: system "match_record". The record of a match under way takes this tick's first
// contacts, hashes and samples, and closes when the match is decided. Nothing reads it back.
#include "match/match_digest.hpp"
#include "simulation/match_record.hpp"

namespace rts::matchflow {

void match_record_system(MatchRecord& record, const SightState& sight, const MatchDigestView& digest);

}  // namespace rts::matchflow
