// spawns.h -- mob respawn timers, learned from the log.
//
// Every kill of a tracked mob is noted with the zone it was in. The second
// kill of the same mob in the same zone gives a gap; the shortest gap seen
// (at least SPAWN_MIN_GAP, so two of a kind up at once don't count) is its
// respawn time, unless one was set by hand. A timer runs from the last kill.
// Times are log times (local time read as UTC, see Log_Now).

#pragma once

#include <ctime>
#include <map>
#include <string>
#include <vector>

const int	SPAWN_MIN_GAP = 120;			// seconds: shorter gaps are two mobs, not a respawn
const int	SPAWN_MAX_GAP = 3 * 24 * 3600;	// longer: not camped, just met again

struct spawn_t
{
	std::string	zone;
	std::string	name;
	int			respawn = 0;			// seconds, 0 = not known yet
	bool		by_hand = false;		// respawn was typed in: never learned over
	time_t		last_kill = 0;
	int			kills = 0;
};

struct spawn_table_t
{
	std::map<std::string, spawn_t>	spawns;		// "zone|name" lower-case -> spawn
	bool							dirty = false;	// changed since the last save
};

std::string	Spawn_Key (const std::string &zone, const std::string &name);

// a kill at `when`; returns the spawn (new or updated). A kill no later than
// the last one known is a re-read of old lines and changes nothing.
spawn_t		*Spawn_Kill (spawn_table_t *table, const std::string &zone, const std::string &name, time_t when);

// seconds until it's up (negative: up that long ago); only when respawn and last_kill are known
bool		Spawn_Left (const spawn_t &spawn, time_t now, long *left);

// "6:40", "18", "1:02:00", "90s" -> seconds (bare numbers are minutes); 0 when unreadable
int			Spawn_ParseTime (const std::string &text);
std::string	Spawn_FormatTime (long seconds);		// "6:40", "1:02:00"

bool		Spawn_Load (spawn_table_t *table, const std::string &path);
bool		Spawn_Save (spawn_table_t *table, const std::string &path);
