// cast_count.h -- who cast what in a fight, how often, and how much of it came
// to nothing (interrupted, fizzled). The Casts tab and the web page report
// both show these counts.

#pragma once

#include "fight.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

struct cast_count_t
{
	int count = 0;  // started ("begins casting"), interrupted ones included
	int interrupted = 0;
	int fizzled = 0;  // never started, so not in count
	time_t first = 0;
	time_t last = 0;
	uint8_t kind = CAST_SPELL;  // cast_kind_t

	void Add (const event_record_t &record);
};

struct cast_counts_t
{
	std::vector<std::string> casters;  // players, busiest first
	std::vector<std::string> spells;  // theirs, most cast first
	std::map<std::pair<std::string, std::string>, cast_count_t> cells;  // (spell, player)
	std::map<std::string, cast_count_t> by_spell;
	std::map<std::string, cast_count_t> by_caster;
	std::map<std::pair<std::string, std::string>, cast_count_t> mobs;  // (mob, spell): the fight's NPCs
};

// A cast names no target, so casts are picked by time: those during `spans` (Fight_Spans). Players
// count wherever they were; mobs only when `fight` has them. Pets count for their owners.
void Casts_Count (const record_store_t &store, const fight_t &fight, const std::vector<std::pair<time_t, time_t>> &spans,
	const pet_map_t &pets, cast_counts_t *counts);
