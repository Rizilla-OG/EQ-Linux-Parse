// discs.cpp -- disciplines in the shown fight: who started which, how long it
// was up, and the damage they did while it was.
//
// "You activate Innerflame Discipline." / "Bob activates Thunderkick
// Discipline." are kept as casts (EV_CAST, CAST_ABILITY). How long each lasts
// comes from the game's spell file, so a disc started a little before the
// pull still counts for the part of it inside the fight.

#include "app.h"
#include "spells.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace
{
bool IsDamage (uint8_t type)
{
	return type == EV_MELEE || type == EV_NUKE || type == EV_DOT || type == EV_DS;
}

std::string OwnerOf (const std::string &name, const pet_map_t &pets)
{
	auto owner = pets.find(name);
	return owner == pets.end() ? Fight_OwnerOf(name.c_str()) : owner->second;
}

// how long an ability lasts, from the spell file (0 = instant or unknown)
int AbilitySeconds (const std::string &name)
{
	std::string lower = name;
	std::transform(lower.begin(), lower.end(), lower.begin(), [] (unsigned char c)
		{ return (char)tolower(c); });
	const spell_db_t &db = Spells_Db();
	auto found = db.by_name.find(lower);
	if (found == db.by_name.end())
		return 0;
	auto lasting = std::find_if(found->second.begin(), found->second.end(), [&] (int index)
		{ return db.spells[index].seconds > 0; });
	return lasting != found->second.end() ? db.spells[*lasting].seconds : 0;
}

const int LONGEST_LOOK_BACK = 600;  // a disc started up to this long before the fight can still be up in it

void Build (const session_t *session, const view_t *view, std::vector<disc_use_t> *uses)
{
	uses->clear();
	const record_store_t &store = session->log.records;
	const fight_t &fight = view->fight;
	std::vector<uint32_t> serials = fight.Serials();
	std::unordered_set<uint32_t> wanted(serials.begin(), serials.end());
	std::unordered_map<std::string, std::vector<size_t>> by_player;  // player -> indexes into uses

	for (size_t record_index = store.First(fight.start - LONGEST_LOOK_BACK); record_index < store.events.size(); record_index++)
	{
		const event_record_t &record = store.events[record_index];
		if (record_store_t::Past(record, fight.end))
			break;
		if (record.type == EV_CAST && record.miss == CAST_ABILITY)
		{
			std::string player = OwnerOf(store.Name(record.source), session->log.pets);
			if (!Fight_IsPlayerName(player.c_str()))
				continue;
			int seconds = AbilitySeconds(store.Name(record.spell));
			if (seconds <= 0 || record.when + seconds <= fight.start || record.when > fight.end)
				continue;
			disc_use_t use;
			use.player = player;
			use.disc = store.Name(record.spell);
			use.start = record.when;
			use.end = std::min(record.when + seconds - 1, fight.end);
			by_player[player].push_back(uses->size());
			uses->push_back(use);
			continue;
		}
		if (!IsDamage(record.type) || !wanted.count(record.fight))
			continue;
		auto mine = by_player.find(OwnerOf(store.Name(record.source), session->log.pets));
		if (mine == by_player.end())
			continue;
		for (size_t index : mine->second)
		{
			disc_use_t &use = (*uses)[index];
			if (record.when >= std::max(use.start, fight.start) && record.when <= use.end)
				use.damage += record.amount;
		}
	}
}
}

const std::vector<disc_use_t> &Discs_InFight (const session_t *session, const view_t *view)
{
	static std::vector<disc_use_t> uses;
	static view_cache_t cache;
	std::string key = view->fight.name + "|" + std::to_string(view->fight.start) + "|" + std::to_string(view->fight.end) + "|" + std::to_string(view->fight.Serials().size());
	if (View_Stale(session, view, key, &cache))
		Build(session, view, &uses);
	return uses;
}

int Discs_SecondsInFight (const disc_use_t &use, const fight_t &fight)
{
	time_t from = std::max(use.start, fight.start);
	return use.end >= from ? (int)(use.end - from) + 1 : 0;
}
