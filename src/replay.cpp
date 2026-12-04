// replay.cpp -- one fight, second by second. See replay.h.

#include "replay.h"
#include "damage_kind.h"
#include "eq_log.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace
{
bool IsDamage (uint8_t type)
{
	return type == EV_MELEE || type == EV_NUKE || type == EV_DOT || type == EV_DS;
}
}

void Replay_Build (const record_store_t &store, const replay_fight_t &fight,
	const std::function<std::string (const std::string &)> &owner_of,
	const std::function<bool (const std::string &)> &is_player, replay_t *replay)
{
	*replay = replay_t();
	replay->fight = fight.name;
	replay->start = fight.start;
	replay->seconds = std::max(1, (int)(fight.end - fight.start) + 1);
	std::unordered_set<uint32_t>			in_fight(fight.serials.begin(), fight.serials.end());
	std::unordered_map<std::string, int>	player_index;
	// per mode, per player: amount landed in each second (summed into running totals at the end)
	std::vector<std::vector<int64_t>>		per_second[NUM_REPLAY_MODES];

	auto	player = [&](const std::string &name) -> int
	{
		auto	found = player_index.find(name);
		if (found != player_index.end())
			return found->second;
		int	index = (int)replay->players.size();
		player_index[name] = index;
		replay->players.push_back(name);
		replay->doing.push_back(std::vector<uint8_t>(replay->seconds, 0));
		for (int mode = 0; mode < NUM_REPLAY_MODES; mode++)
		{
			if (!Replay_BySpell(mode))
				per_second[mode].push_back(std::vector<int64_t>(replay->seconds, 0));
		}
		return index;
	};
	// a by-spell row: the player's spell, made on first use
	std::unordered_map<std::string, int>	spell_row_index[NUM_REPLAY_MODES];
	auto	spell_row = [&](int mode, int player_at, const std::string &spell) -> int
	{
		std::string	key = std::to_string(player_at) + '\t' + spell;
		auto		found = spell_row_index[mode].find(key);
		if (found != spell_row_index[mode].end())
			return found->second;
		int	index = (int)replay->spell_rows[mode].size();
		spell_row_index[mode][key] = index;
		replay->spell_rows[mode].push_back({ player_at, spell });
		per_second[mode].push_back(std::vector<int64_t>(replay->seconds, 0));
		return index;
	};
	// the spell's name; a pet's own ability is marked as the pet's
	auto	spell_of = [&](const event_record_t &record, const std::string &owner) -> std::string
	{
		std::string	spell = record.spell ? store.Name(record.spell) : std::string("(unnamed)");
		if (record.source && store.Name(record.source) != owner)
			spell += " (pet)";
		return spell;
	};

	for (size_t index = store.First(fight.start); index < store.events.size(); index++)
	{
		const event_record_t	&record = store.events[index];
		if (record_store_t::Past(record, fight.end))
			break;
		if (record.when < fight.start || record.when > fight.end)
			continue;
		int			second = (int)(record.when - fight.start);
		std::string	source = record.source ? owner_of(store.Name(record.source)) : std::string();
		std::string	target = record.target ? owner_of(store.Name(record.target)) : std::string();

		// deaths and the mob's casts belong to the fight by time (they aren't aimed at it)
		if (record.type == EV_DEATH && is_player(target))
		{
			replay->marks.push_back({ second, MARK_DEATH, target + " died" });
			replay->events.push_back({ second, (uint32_t)index });
			continue;
		}
		if (record.type == EV_CAST && source == fight.name)
		{
			replay->marks.push_back({ second, MARK_MOB_CAST, store.Name(record.spell) });
			replay->events.push_back({ second, (uint32_t)index });
			continue;
		}

		// what each player did this second: hits and heals by the fight,
		// swings at the mob, and casts by time (a cast names no target)
		if (!source.empty() && is_player(source))
		{
			bool	by_pet = store.Name(record.source) != source;
			bool	ours = in_fight.count(record.fight) > 0;
			int		kind = -1;
			if (record.type == EV_MELEE && ours)
				kind = by_pet ? ACT_PET : ACT_MELEE;
			else if (record.type == EV_NUKE && ours)
				kind = by_pet ? ACT_PET : ACT_NUKE;
			else if (record.type == EV_MISS && !by_pet && (ours || target == fight.name))
				kind = ACT_MISS;
			else if (record.type == EV_CAST && !by_pet)
				kind = ACT_CAST;
			else if (record.type == EV_HEAL && ours && record.amount > 0)
				kind = ACT_HEAL;
			else if (record.type == EV_DOT && ours)
				kind = ACT_DOT;
			if (kind >= 0)
			{
				int	who = player(source);
				replay->acts.push_back({ second, who, kind, (uint32_t)index });
				static const uint8_t	bits[] = { DID_MELEE, DID_MELEE, DID_SPELL, DID_SPELL, DID_HEAL, DID_PET, DID_DOT };
				replay->doing[who][second] |= bits[kind];
			}
		}
		if (!in_fight.count(record.fight))
			continue;
		if (IsDamage(record.type) && record.amount > 0)
		{
			if (is_player(source))
			{
				int	who = player(source);
				per_second[REPLAY_DAMAGE][who][second] += record.amount;
				// eqlp: "Punch (Melee)", "Thorns (Damage Shield)" -- melee isn't a spell
				damage_kind_t	kind = Damage_Resolve((damage_kind_t)record.miss, store.Name(record.spell), true);
				std::string		row_name = Damage_RowLabel(record.spell ? store.Name(record.spell) : std::string("(unnamed)"), kind, true);
				if (record.source && store.Name(record.source) != source)
					row_name += " (pet)";
				per_second[REPLAY_DAMAGE_SPELLS][spell_row(REPLAY_DAMAGE_SPELLS, who, row_name)][second] += record.amount;
			}
			if (is_player(target))
				per_second[REPLAY_TAKEN][player(target)][second] += record.amount;
			replay->events.push_back({ second, (uint32_t)index });
		}
		else if (record.type == EV_HEAL && record.amount > 0 && is_player(source))
		{
			int	who = player(source);
			per_second[REPLAY_HEALING][who][second] += record.amount;
			per_second[REPLAY_HEALING_SPELLS][spell_row(REPLAY_HEALING_SPELLS, who, spell_of(record, source))][second] += record.amount;
			replay->events.push_back({ second, (uint32_t)index });
		}
	}

	for (int mode = 0; mode < NUM_REPLAY_MODES; mode++)
	{
		replay->totals[mode] = per_second[mode];
		for (std::vector<int64_t> &running : replay->totals[mode])
		{
			for (int second = 1; second < replay->seconds; second++)
				running[second] += running[second - 1];
		}
	}
}

int64_t Replay_Total (const replay_t &replay, int mode, int player, int second)
{
	if (mode < 0 || mode >= NUM_REPLAY_MODES || player < 0 || player >= (int)replay.totals[mode].size() || replay.seconds <= 0)
		return 0;
	second = std::max(0, std::min(second, replay.seconds - 1));
	return replay.totals[mode][player][second];
}

std::vector<int> Replay_Active (const replay_t &replay, const record_store_t &store, int second, int window,
	const std::function<std::string (const std::string &)> &owner_of)
{
	std::unordered_set<int>	active;
	auto	first = std::lower_bound(replay.events.begin(), replay.events.end(), second - window + 1,
		[](const replay_event_t &event, int at) { return event.second < at; });
	for (auto it = first; it != replay.events.end() && it->second <= second; ++it)
	{
		if (it->record >= store.events.size())
			continue;
		const event_record_t	&record = store.events[it->record];
		if (!(IsDamage(record.type) || record.type == EV_HEAL) || !record.source)
			continue;
		std::string	name = owner_of(store.Name(record.source));
		for (int player = 0; player < (int)replay.players.size(); player++)
		{
			if (replay.players[player] == name)
			{
				active.insert(player);
				break;
			}
		}
	}
	std::vector<int>	out(active.begin(), active.end());
	std::sort(out.begin(), out.end());
	return out;
}
