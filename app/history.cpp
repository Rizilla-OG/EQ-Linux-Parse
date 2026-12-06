// history.cpp -- finished fights kept between runs, one text file per day.
//
// ~/.local/share/eq-linux-parse/history/2026-11-28.txt holds every fight
// that started that day (log clock), in fight_io's format. New fights are
// appended as they finish. A fight with the same NPC whose time overlaps one
// already saved is the same fight (a live read can split one the re-read
// doesn't), so reading the same log again never counts damage twice.
// Fights nobody on our side touched (no damage, no heals) aren't kept.

#include "app.h"
#include "fight_io.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <map>
#include <set>

namespace fs = std::filesystem;

namespace
{
// a fight already in a day's file: same NPC and overlapping time is the same
// fight, even when one read split it in two and another didn't
struct saved_span_t
{
	std::string	name;
	time_t		start = 0;
	time_t		end = 0;
};

std::map<std::string, std::vector<saved_span_t>>	saved_spans;	// day -> fights in its file
std::map<std::string, std::vector<fight_t>>			loaded_days;	// days read for viewing
std::map<std::string, int>							day_versions;	// bumps when a viewed day gains a fight
const session_t	*synced_session;
int				synced_opens = -1;
size_t			synced_count;
bool			days_stale = true;
std::vector<std::string>	days;

std::string Dir ()
{
	static std::string	dir;
	if (dir.empty())
	{
		dir = Cfg_DataDir() + "/history";
		std::error_code	ec;
		fs::create_directories(dir, ec);
	}
	return dir;
}

std::string DayOf (time_t when)
{
	tm		date;
	char	text[16];
	gmtime_r(&when, &date);		// the log clock is local time stored as UTC
	strftime(text, sizeof(text), "%Y-%m-%d", &date);
	return text;
}

bool WorthKeeping (const fight_t &fight)
{
	for (auto &[name, person] : fight.people)
	{
		if (!person.is_npc && (fight.DamageOut(person) > 0 || person.heal_out > 0))
			return true;
	}
	return false;
}

// the fights already in a day's file
std::vector<saved_span_t> &SavedFor (const std::string &day)
{
	auto	known = saved_spans.find(day);
	if (known != saved_spans.end())
		return known->second;
	std::vector<saved_span_t>	&spans = saved_spans[day];
	FILE	*file = fopen((Dir() + "/" + day + ".txt").c_str(), "r");
	if (file)
	{
		fight_t	fight;
		while (Fight_Read(file, &fight))
			spans.push_back({ fight.name, fight.start, fight.end });
		fclose(file);
	}
	return spans;
}

// the same fight already saved: same NPC and times that really overlap (a
// re-read can split one fight differently), or the very same span. Fights
// that only touch, the next starting the second the last one ended (back to
// back pulls of the same mob), are two fights.
bool AlreadySaved (const std::vector<saved_span_t> &spans, const fight_t &fight)
{
	return std::any_of(spans.begin(), spans.end(), [&fight](const saved_span_t &span)
	{
		if (span.name != fight.name)
			return false;
		bool	same_span = span.start == fight.start && span.end == fight.end;
		bool	overlap = span.start < fight.end && fight.start < span.end;
		return same_span || overlap;
	});
}
}

void History_Sync (const session_t *session)
{
	// a different log, or this one opened again: its fight list starts over
	if (session != synced_session || session->opens != synced_opens)
	{
		synced_session = session;
		synced_opens = session->opens;
		synced_count = 0;
	}
	if (synced_count >= session->log.done.size())
		return;

	// new fights by day, so each day's file is opened once
	std::map<std::string, std::vector<const fight_t *>>	by_day;
	for (; synced_count < session->log.done.size(); synced_count++)
	{
		const fight_t	&fight = session->log.done[synced_count];
		if (WorthKeeping(fight))
			by_day[DayOf(fight.start)].push_back(&fight);
	}

	for (auto &[day, fights] : by_day)
	{
		std::vector<saved_span_t>	&spans = SavedFor(day);
		FILE	*file = nullptr;
		for (const fight_t *fight : fights)
		{
			if (AlreadySaved(spans, *fight))
				continue;
			if (!file && !(file = fopen((Dir() + "/" + day + ".txt").c_str(), "a")))
				break;
			Fight_Write(file, *fight);
			spans.push_back({ fight->name, fight->start, fight->end });
		}
		if (!file)
			continue;
		fclose(file);
		if (loaded_days.erase(day))		// a viewed day re-reads with the new fights
			day_versions[day]++;
		days_stale = days_stale || std::find(days.begin(), days.end(), day) == days.end();
	}
}

int History_DayVersion (const std::string &day)
{
	auto	version = day_versions.find(day);
	return version == day_versions.end() ? 0 : version->second;
}

const std::vector<std::string> &History_Days ()
{
	if (days_stale)
	{
		days.clear();
		std::error_code	ec;
		for (auto &entry : fs::directory_iterator(Dir(), ec))
		{
			std::string	name = entry.path().filename().string();
			if (name.size() == 14 && name.compare(10, 4, ".txt") == 0)
				days.push_back(name.substr(0, 10));
		}
		std::sort(days.rbegin(), days.rend());		// newest first
		days_stale = false;
	}
	return days;
}

const std::vector<fight_t> &History_Day (const std::string &day)
{
	auto	loaded = loaded_days.find(day);
	if (loaded != loaded_days.end())
		return loaded->second;
	std::vector<fight_t>	&fights = loaded_days[day];
	FILE	*file = fopen((Dir() + "/" + day + ".txt").c_str(), "r");
	if (file)
	{
		// eqlp: a fresh fight each pass, so none is read into after being moved out
		for (;;)
		{
			fight_t	fight;
			if (!Fight_Read(file, &fight))
				break;
			fights.push_back(std::move(fight));
		}
		fclose(file);
	}
	std::sort(fights.begin(), fights.end(), [](const fight_t &a, const fight_t &b) { return a.end < b.end; });
	return fights;
}

std::string History_DayLabel (const std::string &day)
{
	tm	date = {};
	if (!strptime(day.c_str(), "%Y-%m-%d", &date))
		return day;
	char	text[32];
	strftime(text, sizeof(text), "%a %b %d", &date);
	return text;
}
