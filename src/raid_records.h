// raid_records.h -- raid records on each named mob: the fastest kill, and
// the top DPS anyone did on it (who, how much, when).
//
// Learned from named kills of at least RECORD_MIN_SECONDS, in time order:
// a kill no later than the mob's last counted one is skipped, so the same
// fights read again (history, then the open log's backlog) never count
// twice. Kept in records.txt, one mob a line.

#pragma once

#include <ctime>
#include <map>
#include <string>

const int	RECORD_MIN_SECONDS = 15;

enum
{
	RECORD_FASTEST = 1,		// beat the old fastest kill
	RECORD_TOP_DPS = 2,		// beat the old top DPS
};

struct raid_record_t
{
	std::string	name;					// the mob
	int			kills = 0;
	int			fastest = 0;			// seconds
	time_t		fastest_when = 0;
	double		top_dps = 0;
	std::string	top_who;
	time_t		top_when = 0;
	time_t		last_when = 0;			// the last kill counted
};

struct raid_record_table_t
{
	std::map<std::string, raid_record_t>	records;		// lower-case name -> record
	bool									dirty = false;
};

// a kill of `seconds` ending at `when`, with its top damage dealer. Gives the
// RECORD_ bits it beat (never on a mob's first kill), and the record as it
// was before in *before
int		Record_Kill (raid_record_table_t *table, const std::string &mob, int seconds, time_t when,
			const std::string &top_who, double top_dps, raid_record_t *before);
const raid_record_t	*Record_Find (const raid_record_table_t &table, const std::string &mob);
bool	Record_Load (raid_record_table_t *table, const std::string &path);
bool	Record_Save (raid_record_table_t *table, const std::string &path);
