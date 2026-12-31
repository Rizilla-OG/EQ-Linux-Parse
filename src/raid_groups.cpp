// raid_groups.cpp -- see raid_groups.h.

#include "raid_groups.h"

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <string_view>

namespace
{
const time_t NIGHT_STARTS = 6 * 3600;  // a night runs 6 am to 6 am, as in the raid night report
const time_t SAME_LIST_SECONDS = 5;  // a list prints at once; its "Players in your raid:" line can land in the middle of it

time_t Night (time_t when)
{
	return (when - NIGHT_STARTS) / (24 * 3600);
}

// times the raid you were in ended or a new one began: a look can't be used across one
std::vector<time_t> RaidBreaks (const std::vector<roster_event_t> &events)
{
	std::vector<time_t> breaks;
	time_t away_since = 0;
	for (const roster_event_t &event : events)
	{
		if (event.kind == ROSTER_YOU_OUT)
		{
			breaks.push_back(event.when);
			away_since = 0;
		}
		else if (event.kind == ROSTER_YOU_AWAY)
			away_since = event.when;
		else if (event.kind == ROSTER_JOIN && event.you)
		{
			// back within minutes of a crash or a camp: the same raid goes on
			if (!away_since || event.when - away_since > ROSTER_REJOIN_SECONDS)
				breaks.push_back(event.when);
			away_since = 0;
		}
	}
	return breaks;
}
}

bool RaidGroups_Line (std::vector<raid_look_t> *looks, const char *body, int len, time_t when)
{
	static const std::string_view tag = "(Group: ";
	const std::string_view text(body, len);

	// "[60 Warder (Ranger)] Fennick (Group: 7)", " AFK [ANONYMOUS] Fennick  (Group: None)"
	size_t open = text.find('[');
	size_t close = text.find("] ");
	size_t group_at = text.rfind(tag);
	if (open == std::string_view::npos || open > 12 || close == std::string_view::npos || group_at == std::string_view::npos || group_at < close)
		return false;
	size_t name_at = text.find_first_not_of(' ', close + 1);
	size_t name_end = text.find(' ', name_at);
	const std::string name(text.substr(name_at, name_end - name_at));
	if (!Fight_IsPlayerName(name.c_str()))
		return false;
	if (looks->empty() || when - looks->back().when > SAME_LIST_SECONDS)
		looks->push_back({ when, {} });
	looks->back().groups[name] = atoi(std::string(text.substr(group_at + tag.size(), 3)).c_str());  // "None" reads as 0
	return true;
}

raid_group_map_t RaidGroups_At (const std::vector<raid_look_t> &looks, const std::vector<roster_event_t> &events, time_t when)
{
	const std::vector<time_t> breaks = RaidBreaks(events);
	std::vector<const raid_look_t *> usable;
	std::transform(looks.begin(), looks.end(), std::back_inserter(usable), [] (const raid_look_t &look)
		{ return &look; });
	usable.erase(std::remove_if(usable.begin(), usable.end(), [&] (const raid_look_t *look)
					 {
						 const time_t first = std::min(look->when, when), last = std::max(look->when, when);
						 const bool other_raid = std::any_of(breaks.begin(), breaks.end(), [&] (time_t at)
							 { return at > first && at <= last; });
						 return other_raid || Night(look->when) != Night(when); }),
		usable.end());
	std::stable_sort(usable.begin(), usable.end(), [when] (const raid_look_t *a, const raid_look_t *b)
		{ return std::llabs((long long)(a->when - when)) < std::llabs((long long)(b->when - when)); });

	raid_group_map_t groups;
	std::for_each(usable.begin(), usable.end(), [&groups] (const raid_look_t *look)
		{ groups.insert(look->groups.begin(), look->groups.end()); });  // the nearest look with them wins
	return groups;
}

std::string RaidGroups_Name (const raid_group_map_t &groups, const std::string &player)
{
	auto found = groups.find(player);
	return found == groups.end() || found->second <= 0 ? std::string("No group") : "Group " + std::to_string(found->second);
}

void RaidGroups_Count (const fight_t &fight, const raid_group_map_t &groups, int *players, int *different)
{
	std::vector<int> seen;
	*players = 0;
	for (const auto &[name, person] : fight.people)
	{
		auto found = groups.find(name);
		if (person.is_npc || found == groups.end() || found->second <= 0)
			continue;
		(*players)++;
		if (std::find(seen.begin(), seen.end(), found->second) == seen.end())
			seen.push_back(found->second);
	}
	*different = (int)seen.size();
}

fight_t RaidGroups_Fold (const fight_t &fight, const raid_group_map_t &groups)
{
	return Fight_FoldInto(fight, [&groups] (const std::string &player)
		{ return RaidGroups_Name(groups, player); });
}
