// bests.h -- your best DPS on each named mob.
//
// Every kill of a named mob that lasted at least BEST_MIN_SECONDS gives your
// DPS on it; the best is kept with its date, plus how many kills and your
// last DPS. Kept in bests.txt, one mob a line.

#pragma once

#include <ctime>
#include <map>
#include <string>

const int	BEST_MIN_SECONDS = 15;

struct best_t
{
	std::string	name;			// the mob
	double		best = 0;		// DPS
	time_t		best_when = 0;
	double		last = 0;
	int			kills = 0;
	time_t		last_when = 0;
};

struct best_table_t
{
	std::map<std::string, best_t>	bests;		// lower-case name -> best
	bool							dirty = false;
};

// a kill: your dps over a fight of `seconds` at `when`. Returns 1 for a new
// best that beat an old one, 0 otherwise (also for a first kill, or a kill
// already counted: no later than the last one).
int		Best_Kill (best_table_t *table, const std::string &name, double dps, int seconds, time_t when, double *old_best);
const best_t	*Best_Find (const best_table_t &table, const std::string &name);
bool	Best_Load (best_table_t *table, const std::string &path);
bool	Best_Save (best_table_t *table, const std::string &path);
