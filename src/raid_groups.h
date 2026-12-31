// raid_groups.h -- who was in which raid group, and a fight added up by group.
//
// EverQuest tells the groups in two places: "/who raid" in the log
//   [60 Warder (Ranger)] Fennick (Group: 7)
// and the file /outputfile raidlist writes (raid_roster.h). Each is one look
// at the raid. For a fight, a player's group is the one in the look nearest
// in time that has them: the same night (6 am to 6 am) and the same raid,
// so groups from the raid you left don't stick to the next one.

#pragma once

#include "fight.h"
#include "raid_roster.h"

#include <ctime>
#include <map>
#include <string>
#include <vector>

using raid_group_map_t = std::map<std::string, int>;  // player -> group, 0 = in the raid but in no group

struct raid_look_t
{
	time_t when = 0;
	raid_group_map_t groups;
};

// a log line's text after the "[stamp] ": a "/who raid" line starts a look or adds to the last one; else false
bool RaidGroups_Line (std::vector<raid_look_t> *looks, const char *body, int len, time_t when);

// everyone's group at `when`; events: the log's raid lines, in time order
raid_group_map_t RaidGroups_At (const std::vector<raid_look_t> &looks, const std::vector<roster_event_t> &events, time_t when);

// "Group 3", or "No group" for 0 and for players no look has
std::string RaidGroups_Name (const raid_group_map_t &groups, const std::string &player);

// how many of the fight's players are in a known group, and in how many different ones
void RaidGroups_Count (const fight_t &fight, const raid_group_map_t &groups, int *players, int *different);

// the fight with one row per group in place of its players (pets folded first); NPCs are left out
fight_t RaidGroups_Fold (const fight_t &fight, const raid_group_map_t &groups);
