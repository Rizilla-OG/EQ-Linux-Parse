// seconds.h -- each row's best second and busy time in a fight, from its
// records.
//
// Best second: the most damage done (or healed, or taken) inside one second
// of the log, pets with their owner. Busy time: the seconds someone was doing
// damage (or healing), a missed swing or a heal that only overhealed
// included, with silences of up to BUSY_GAP between two actions counted as
// busy; only while the fight's clock runs, so it's never longer than the
// fight. Both are EQLogParser's rules.
//
// A raid group's best second is its players' together, not the sum of
// theirs, so rows are measured as shown: row_of names a player's row.

#pragma once

#include "fight.h"
#include "records.h"

#include <ctime>
#include <functional>
#include <string>
#include <utility>
#include <vector>

const int BUSY_GAP = 10;  // two actions this far apart are one busy stretch

// folded: the shown fight, pets folded in (Fight_FoldPets); spans: the time it covers (Fight_Spans).
// Fills peak_second_t and busy seconds of the people in *rows, which may be `folded` itself.
void Seconds_Measure (const record_store_t &store, const pet_map_t &pets, const std::vector<std::pair<time_t, time_t>> &spans,
	const fight_t &folded, const std::function<std::string(const std::string &player)> &row_of, fight_t *rows);
