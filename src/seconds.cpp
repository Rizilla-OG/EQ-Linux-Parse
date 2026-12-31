// seconds.cpp -- see seconds.h.

#include "seconds.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace
{
// the second being added up; records come in time order, so one at a time is enough
struct running_second_t
{
	time_t when = 0;
	int64_t amount = 0;

	void Add (time_t at, int64_t more, peak_second_t *best)
	{
		if (at != when)
			amount = 0;
		when = at;
		amount += more;
		if (amount > best->amount)
			*best = { amount, at };
	}
};

// the busy stretch going on, inside one span of the fight
struct running_stretch_t
{
	time_t last = 0;
	size_t span = 0;

	void Mark (time_t at, size_t in_span, int32_t *busy)
	{
		if (last && in_span == span && at >= last && at - last <= BUSY_GAP)
			*busy += (int32_t)(at - last);
		else
			*busy += 1;
		last = at;
		span = in_span;
	}
};

struct row_state_t
{
	combatant_t *row = nullptr;
	running_second_t damage, healing, taken;
	running_stretch_t busy_damage, busy_healing;
};
}

void Seconds_Measure (const record_store_t &store, const pet_map_t &pets, const std::vector<std::pair<time_t, time_t>> &spans,
	const fight_t &folded, const std::function<std::string(const std::string &player)> &row_of, fight_t *rows)
{
	std::unordered_map<std::string, row_state_t> states;
	for (auto &[name, person] : rows->people)
	{
		person.best_damage = person.best_healing = person.worst_taken = peak_second_t();
		person.busy_damage = person.busy_healing = 0;
		if (!person.is_npc)
			states[name].row = &person;
	}

	// name ids -> rows, looked up once each: nullptr = not one of ours
	auto find = [&] (std::unordered_map<uint32_t, row_state_t *> &known, uint32_t id, bool doer) -> row_state_t *
	{
		auto seen = known.find(id);
		if (seen != known.end())
			return seen->second;
		const std::string &name = store.Name(id);
		const std::string player = doer ? Fight_DoerRow(folded, pets, name) : Fight_OwnRow(folded, name);
		auto state = Fight_IsOurs(folded, player) ? states.find(row_of(player)) : states.end();
		return known[id] = state == states.end() ? nullptr : &state->second;
	};
	std::unordered_map<uint32_t, row_state_t *> doers, takers;

	const std::vector<uint32_t> serials = folded.Serials();
	std::unordered_set<uint32_t> wanted(serials.begin(), serials.end());
	wanted.erase(0);
	size_t span = 0;
	for (size_t index = store.First(folded.start); index < store.events.size(); index++)
	{
		const event_record_t &record = store.events[index];
		if (record_store_t::Past(record, folded.end))
			break;
		const bool damage = record.IsDamage();
		if ((!damage && record.type != EV_MISS && record.type != EV_HEAL) || !wanted.count(record.fight))
			continue;
		while (span + 1 < spans.size() && record.when > spans[span].second)
			span++;
		const bool on_clock = span < spans.size() && record.when >= spans[span].first && record.when <= spans[span].second;

		row_state_t *doer = find(doers, record.source, true);
		row_state_t *taker = find(takers, record.target, false);
		if (record.type == EV_HEAL)
		{
			if (!doer || !taker)
				continue;  // a mob healing itself isn't our healing
			doer->healing.Add(record.when, record.amount, &doer->row->best_healing);
			if (on_clock)
				doer->busy_healing.Mark(record.when, span, &doer->row->busy_healing);
			continue;
		}
		if (doer)
		{
			if (damage)
				doer->damage.Add(record.when, record.amount, &doer->row->best_damage);
			if (on_clock)
				doer->busy_damage.Mark(record.when, span, &doer->row->busy_damage);
		}
		if (damage && taker)
			taker->taken.Add(record.when, record.amount, &taker->row->worst_taken);
	}
}
