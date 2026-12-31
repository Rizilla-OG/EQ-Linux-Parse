// records.h -- every combat event of the open log, kept compact, for the
// detail views (charts, hit and death logs, cast tables, who healed whom).
//
// Names and spells are stored once and referred to by number. Each record
// knows the fight it was counted in (fight_t::serial; 0 = none), so a view
// picks its fights' records by serial. History days keep only totals, so
// details are there for fights of the open log.

#pragma once

#include "eq_log.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// event_record_t::flags of an EV_CAST record (damage keeps HIT_* bits there)
enum
{
	CASTING_INTERRUPTED = 1 << 0,  // it was interrupted: started, but came to nothing
};

struct event_record_t
{
	time_t when;
	uint32_t fight;  // fight_t::serial, 0 = not in a fight
	uint32_t source;  // name ids (pets already folded only for "X`s warder")
	uint32_t target;
	uint32_t spell;  // spell, song or melee verb id
	int32_t amount;  // damage or heal landed
	int32_t full;  // heal before the overheal cut; == amount otherwise
	uint8_t type;  // event_type_t
	uint8_t miss;  // miss_kind_t for EV_MISS
	uint16_t flags;  // HIT_* bits; CASTING_* for EV_CAST
	uint8_t resist;  // resist_type_t a nuke line named (fits in the padding: no bigger)

	bool IsDamage () const { return type == EV_MELEE || type == EV_NUKE || type == EV_DOT || type == EV_DS; }
};

struct record_store_t
{
	std::vector<event_record_t> events;
	std::vector<std::string> names;  // id -> text
	std::unordered_map<std::string, uint32_t> ids;

	uint32_t Id (const std::string &text);
	// "" for an id from an older store (a view built before the log was reopened)
	const std::string &Name (uint32_t id) const
	{
		static const std::string none;
		return id < names.size() ? names[id] : none;
	}
	void Clear ();

	// Records come in log order, so a fight's are found by time. Clocks can
	// step back (daylight saving), so these keep an hour of slack.
	size_t First (time_t start) const;  // first record that could be at or after start
	static bool Past (const event_record_t &record, time_t end) { return record.when > end + 3600; }
};
