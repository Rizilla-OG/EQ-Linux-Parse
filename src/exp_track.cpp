// exp_track.cpp -- experience and AA rates from the log. See exp_track.h.

#include "exp_track.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace
{
bool StartsWith (const char *body, int len, const char *prefix)
{
	int	prefix_len = (int)strlen(prefix);
	return len >= prefix_len && !memcmp(body, prefix, prefix_len);
}

// "... (0.123%)" at the end of the line, else -1
float TrailingPercent (const char *body, int len)
{
	if (len < 4 || body[len - 1] != ')' || body[len - 2] != '%')
		return -1;
	const char	*open = static_cast<const char *>(memrchr(body, '(', len));
	return open ? (float)atof(open + 1) : -1;
}
}

void Exp_Reset (exp_tracker_t *tracker, time_t now)
{
	tracker->events.clear();
	tracker->session_start = now;
}

void Exp_Line (exp_tracker_t *tracker, const char *body, int len, time_t when)
{
	if (!when)
		return;
	if (!tracker->session_start || (tracker->last_line && when - tracker->last_line >= SESSION_GAP))
		Exp_Reset(tracker, when);		// back from time away: a new session
	tracker->last_line = std::max(tracker->last_line, when);

	// "You gain experience!", "You gain party experience (with a bonus)!", "You gained raid experience!"
	if ((StartsWith(body, len, "You gain ") || StartsWith(body, len, "You gained "))
		&& memmem(body, len, "experience", 10) && !memmem(body, len, "ability point", 13))
	{
		tracker->events.push_back({ when, EXP_GAIN, TrailingPercent(body, len) });
		return;
	}
	if (StartsWith(body, len, "You have gained an ability point!"))
	{
		tracker->events.push_back({ when, EXP_AA, -1 });
		const char	*now_have = static_cast<const char *>(memmem(body, len, "You now have ", 13));
		if (now_have)
			tracker->aa_banked = atoi(now_have + 13);
		return;
	}
	if (StartsWith(body, len, "You have gained a level!"))
		tracker->events.push_back({ when, EXP_LEVEL, -1 });
}

exp_stats_t Exp_Stats (const exp_tracker_t &tracker, time_t now)
{
	exp_stats_t	stats = {};
	// away (no lines for a while): the session ended at its last line
	stats.away = tracker.last_line && now - tracker.last_line >= SESSION_GAP;
	time_t		end = stats.away ? tracker.last_line : std::max(now, tracker.last_line);
	stats.hours = tracker.session_start ? std::max(1.0, (double)(end - tracker.session_start)) / 3600.0 : 0;
	time_t		first_aa = 0, last_aa = 0;
	for (const exp_event_t &event : tracker.events)
	{
		if (event.kind == EXP_GAIN)
		{
			stats.gains++;
			if (event.percent >= 0)
			{
				stats.percent += event.percent;
				stats.percent_shown++;
			}
		}
		else if (event.kind == EXP_AA)
		{
			if (!first_aa)
				first_aa = event.when;
			last_aa = event.when;
			stats.aa++;
		}
		else if (event.kind == EXP_LEVEL)
			stats.levels++;
	}
	if (stats.hours > 0)
	{
		stats.gains_per_hour = stats.gains / stats.hours;
		stats.aa_per_hour = stats.aa / stats.hours;
	}
	if (stats.aa >= 2)
	{
		stats.minutes_per_aa = (last_aa - first_aa) / 60.0 / (stats.aa - 1);
		stats.next_aa_in = (long)(last_aa + stats.minutes_per_aa * 60 - end);
	}
	return stats;
}
