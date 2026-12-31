// pulls.h -- fights that belong together: a boss and its adds, or mobs pulled one right after the other.
//
// Every mob is its own fight (fight.h); the fight list can show one row per pull instead.

#pragma once

#include "fight.h"

struct pull_t
{
	std::vector<int> fights;  // indexes into the list, in the order they started
	fight_t header;  // its name ("Overlord Vexxa +2"), times and kill; nobody in it
};

// the list's fights in `wanted` (indexes) put together into pulls, oldest first: a fight belongs to the pull before it
// when it started at most `gap` seconds after everything in that pull was over
std::vector<pull_t> Pulls_Find (const std::vector<fight_t> &list, std::vector<int> wanted, int gap);

// the newest pull in a log: what's being fought now with everything that already died in it, or the last one when it's
// quiet. `counts`: which closed fights to look at (the list may leave small ones out). Looks only as far back as it has to.
std::vector<const fight_t *> Pulls_Newest (const fight_log_t &log, int gap, const std::function<bool(const fight_t &)> &counts);
