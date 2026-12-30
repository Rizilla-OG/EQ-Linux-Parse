// cast_count.cpp -- see cast_count.h.

#include "cast_count.h"

#include <algorithm>
#include <cctype>

namespace
{
// "Myconid reaver" and "myconid reaver" are one mob (a sentence start capitalises it)
bool SameMob (const std::string &a, const std::string &b)
{
	return a.size() == b.size() && !a.empty() && tolower((unsigned char)a[0]) == tolower((unsigned char)b[0]) && a.compare(1, std::string::npos, b, 1, std::string::npos) == 0;
}

// names with the most casts first
std::vector<std::string> ByCount (const std::map<std::string, cast_count_t> &counts)
{
	std::vector<std::string> names;
	std::transform(counts.begin(), counts.end(), std::back_inserter(names), [] (const auto &entry)
		{ return entry.first; });
	std::stable_sort(names.begin(), names.end(), [&] (const std::string &a, const std::string &b)
		{ return counts.at(a).count > counts.at(b).count; });
	return names;
}
}

void cast_count_t::Add (const event_record_t &record)
{
	if (!first)
		first = record.when;
	last = record.when;
	if (record.type == EV_CAST_FAIL)
	{
		fizzled++;
		return;
	}
	count++;
	interrupted += (record.flags & CASTING_INTERRUPTED) != 0;
	kind = record.miss;
}

void Casts_Count (const record_store_t &store, const fight_t &fight, const std::vector<std::pair<time_t, time_t>> &spans,
	const pet_map_t &pets, cast_counts_t *counts)
{
	*counts = cast_counts_t();
	std::vector<std::string> npcs;
	for (const auto &[name, person] : fight.people)
	{
		if (person.is_npc)
			npcs.push_back(name);
	}
	for (size_t index = store.First(fight.start); index < store.events.size(); index++)
	{
		const event_record_t &record = store.events[index];
		if (record_store_t::Past(record, fight.end))
			break;
		if (record.type != EV_CAST && record.type != EV_CAST_FAIL)
			continue;
		if (!std::any_of(spans.begin(), spans.end(), [&] (const auto &span)
				{ return record.when >= span.first && record.when <= span.second; }))
			continue;
		std::string caster = store.Name(record.source);
		auto owner = pets.find(caster);
		if (owner != pets.end())
			caster = owner->second;
		const std::string &spell = store.Name(record.spell);
		if (!Fight_IsPlayerName(caster.c_str()))
		{
			auto mob = std::find_if(npcs.begin(), npcs.end(), [&] (const std::string &npc)
				{ return SameMob(npc, caster); });
			if (mob != npcs.end())
				counts->mobs[{ *mob, spell }].Add(record);
			continue;
		}
		counts->cells[{ spell, caster }].Add(record);
		counts->by_spell[spell].Add(record);
		counts->by_caster[caster].Add(record);
	}
	counts->casters = ByCount(counts->by_caster);
	counts->spells = ByCount(counts->by_spell);
}
