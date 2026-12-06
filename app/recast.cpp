// recast.cpp -- when your spells and disciplines are ready again.
//
// A spell you cast (or a discipline you activate) with a recast of at least
// RECAST_MIN_SECONDS, from EverQuest's spell file, gets a bar in the Alerts
// window until it can be used again, then a "ready" alert (spoken for
// recasts of a minute or more). A fizzle or an interrupt right after drops
// the bar. The backlog brings back timers still running after a restart.

#include "app.h"
#include "files.h"
#include "spells.h"
#include "trigger.h"

#include <algorithm>
#include <cstring>

namespace
{
const int RECAST_MIN_SECONDS = 10;
const int SPEAK_MIN_SECONDS = 60;

struct recast_t
{
	std::string name;
	time_t ready = 0;  // log time it can be used again
	int seconds = 0;  // its recast
	bool ability = false;  // a discipline: no fizzles
	time_t cast_at = 0;
};

std::vector<recast_t> recasts;

// the recast of a spell you cast: the version your class can cast, else the longest
int RecastOf (const std::string &name)
{
	const spell_db_t &db = Spells_Db();
	auto found = db.by_name.find(Str_Lower(name));
	if (found == db.by_name.end())
		return 0;
	int your_class = Class_Of(Log_Player());
	int yours = -1, longest = 0;
	for (int index : found->second)
	{
		const spell_info_t &spell = db.spells[index];
		longest = std::max(longest, spell.recast_ms);
		if (your_class >= 0 && (spell.class_mask & (1 << your_class)))
			yours = std::max(yours, spell.recast_ms);
	}
	return (yours >= 0 ? yours : longest) / 1000;
}

bool BodyIs (const char *line, int len, const char *text)
{
	int text_len = (int)strlen(text);
	return len >= 27 + text_len && !memcmp(line + 27, text, text_len);
}
}

void Recast_Line (const char *line, int len, const log_event_t &event)
{
	if (!cfg.recast_timers)
		return;
	// the last spell didn't go off
	if (BodyIs(line, len, "Your spell fizzles!") || BodyIs(line, len, "Your spell is interrupted."))
	{
		// the newest spell cast in the last 30 s is the one that failed
		auto failed = std::find_if(recasts.rbegin(), recasts.rend(),
			[&event] (const recast_t &recast)
			{ return !recast.ability && event.when - recast.cast_at <= 30; });
		if (failed != recasts.rend())
			recasts.erase(std::next(failed).base());
		return;
	}
	if (event.type != EV_CAST || strcmp(event.source, Log_Player()) != 0 || !event.spell[0])
		return;
	int seconds = RecastOf(event.spell);
	if (seconds < RECAST_MIN_SECONDS || event.when + seconds <= Log_Now())
		return;  // short, or already ready again (old lines)
	recasts.erase(std::remove_if(recasts.begin(), recasts.end(), [&] (const recast_t &recast)
					  { return recast.name == event.spell; }),
		recasts.end());
	recasts.push_back({ event.spell, event.when + seconds, seconds, event.miss == CAST_ABILITY, event.when });
}

void Recast_Frame ()
{
	time_t now = Log_Now();
	for (auto it = recasts.begin(); it != recasts.end();)
	{
		if (now < it->ready)
		{
			++it;
			continue;
		}
		std::string speak = cfg.recast_speak && it->seconds >= SPEAK_MIN_SECONDS ? it->name + " ready" : "";
		trigger_engine.alerts.push_back({ it->name + " ready", speak, "", 3, SDL_GetTicks(), "" });
		it = recasts.erase(it);
	}
}

void Recast_Clear ()
{
	recasts.clear();
}

std::vector<Multi_timer_t> Recast_Timers ()
{
	std::vector<Multi_timer_t> bars;
	time_t now = Log_Now();
	uint64_t now_ms = SDL_GetTicks();
	for (const recast_t &recast : recasts)
	{
		uint64_t end_ms = now_ms + (uint64_t)std::max<long>(0, (long)(recast.ready - now)) * 1000;
		bars.push_back({ "Ready in: " + recast.name, end_ms - (uint64_t)recast.seconds * 1000, end_ms, 0 });
	}
	std::sort(bars.begin(), bars.end(), [] (const Multi_timer_t &a, const Multi_timer_t &b)
		{ return a.end_ms < b.end_ms; });
	return bars;
}
