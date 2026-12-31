// charm.h -- who a charmed mob is fighting for.
//
// The log says "a velium hunter has been charmed.", never by whom. But it also shows who began casting
// a charm just before, so when only one player's cast fits, the mob is theirs until the spell runs out
// (its length is in the spell file), they charm another, die, or the zone changes. A charmed mob's own
// "My leader is Fennick." settles it too.
//
// The log doesn't say when a charm breaks early either, and other mobs can have the same name. So each hit
// is judged by who it lands on (Fight_Feed): mobs don't fight mobs unless charmed, so a hit on a mob is the
// charmed one's, and a hit on one of us is a wild one's (or the charm broke).
// Finding the charmer by their cast is EQLogParser's idea.

#pragma once

#include "eq_log.h"

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct spell_db_t;

struct charm_t
{
	std::string owner;
	time_t until = 0;  // 0 = no time limit (Dire Charm)
};

struct charm_watch_t
{
	struct cast_t
	{
		std::string who;
		std::string spell;  // lowercase
		time_t when = 0;
	};
	std::vector<cast_t> casts;  // the last seconds' casts of charms, and of spells that read the same when they land
	std::unordered_map<std::string, charm_t> held;  // charmed mobs, by name with a small first letter
};

// the charm spells, how long they last and what they say when they land, from EQ's spell file.
// Without them only "My leader is ..." tells
void Charm_SetSpells (const spell_db_t &db);

// one log line (body = without its time), before its event goes to Fight_Feed
void Charm_Line (charm_watch_t *watch, std::string_view body, const log_event_t &event);

// who has this mob charmed at `when`; null = nobody known
const std::string *Charm_Owner (const charm_watch_t &watch, const std::string &mob, time_t when);

// the row a charmed mob fights on: "Fennick`s charmed velium hunter" (Fight_OwnerOf gives it to Fennick)
std::string Charm_RowName (const std::string &owner, const std::string &mob);

// a name that can only be a mob's: several words, and nobody's warder or pet
bool Charm_IsMobName (const std::string &name);
