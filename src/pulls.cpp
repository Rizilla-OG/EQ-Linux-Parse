// pulls.cpp -- see pulls.h.

#include "pulls.h"

#include <algorithm>
#include <iterator>

std::vector<pull_t> Pulls_Find (const std::vector<fight_t> &list, std::vector<int> wanted, int gap)
{
	std::stable_sort(wanted.begin(), wanted.end(), [&list] (int a, int b)
		{ return list[a].start < list[b].start; });

	std::vector<pull_t> pulls;
	time_t over = 0;  // when the last mob of the newest pull was done
	for (int i : wanted)
	{
		if (pulls.empty() || list[i].start > over + gap)
		{
			pulls.emplace_back();
			over = list[i].end;
		}
		pulls.back().fights.push_back(i);
		over = std::max(over, list[i].end);
	}

	for (pull_t &pull : pulls)
	{
		std::vector<const fight_t *> parts;
		std::transform(pull.fights.begin(), pull.fights.end(), std::back_inserter(parts), [&list] (int i)
			{ return &list[i]; });
		pull.header = Fight_MergeHeader(parts);
	}
	return pulls;
}

std::vector<const fight_t *> Pulls_Newest (const fight_log_t &log, int gap, const std::function<bool(const fight_t &)> &counts)
{
	// fights are kept in the order they closed, and one closes this long after its end at most: so a fight's end is
	// never later than a newer one's by more
	const int CLOSE_DELAY = FIGHT_IDLE_SECONDS + 1;

	std::vector<const fight_t *> near;  // fights that may be in it
	std::transform(log.open.begin(), log.open.end(), std::back_inserter(near), [] (const fight_t &fight)
		{ return &fight; });
	auto by_end = [] (const fight_t *a, const fight_t *b)
	{ return a->end < b->end; };
	size_t oldest = log.done.size();  // looked at so far: done[oldest] and newer
	auto newest = std::max_element(near.begin(), near.end(), by_end);
	while (oldest > 0 && (newest == near.end() || log.done[oldest - 1].end + CLOSE_DELAY >= (*newest)->end))
	{
		if (counts(log.done[--oldest]))
			near.push_back(&log.done[oldest]);
		newest = std::max_element(near.begin(), near.end(), by_end);
	}
	std::vector<const fight_t *> pull;
	if (newest == near.end())
		return pull;

	// back from the newest one: each fight that joins can reach further back
	time_t from = (*newest)->start;
	for (bool grew = true; grew;)
	{
		grew = false;
		while (oldest > 0 && log.done[oldest - 1].end + CLOSE_DELAY + gap >= from)
		{
			if (counts(log.done[--oldest]))
				near.push_back(&log.done[oldest]);
		}
		auto apart = std::partition(near.begin(), near.end(), [&] (const fight_t *fight)
			{ return fight->end + gap < from; });
		for (auto joins = apart; joins != near.end(); ++joins)
		{
			grew = grew || (*joins)->start < from;
			from = std::min(from, (*joins)->start);
			pull.push_back(*joins);
		}
		near.erase(apart, near.end());
	}
	std::stable_sort(pull.begin(), pull.end(), [] (const fight_t *a, const fight_t *b)
		{ return a->start < b->start; });
	return pull;
}
