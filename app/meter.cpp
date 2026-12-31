// meter.cpp -- picks the fight a view shows and ranks people in it.

#include "app.h"
#include "pulls.h"
#include "seconds.h"

bool View_Stale (const session_t *session, const view_t *view, const std::string &key, view_cache_t *cache)
{
	uint64_t now_ms = SDL_GetTicks();
	size_t records = session->log.records.events.size();
	bool reopened = cache->opens != session->opens;
	bool shows_new = key != cache->key;
	bool live_lines = view->built_live && records != cache->records;
	bool throttled = view->built_live && !cache->key.empty() && now_ms - cache->at_ms < 1000;
	if (!reopened && (!(shows_new || live_lines) || throttled))
		return false;
	cache->key = key;
	cache->at_ms = now_ms;
	cache->opens = session->opens;
	cache->records = records;
	return true;
}

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <numeric>

int64_t Meter_PlayerTotal (const fight_t &fight)
{
	return std::accumulate(fight.people.begin(), fight.people.end(), int64_t(0), [] (int64_t total, const auto &entry)
		{ return total + (entry.second.is_npc ? 0 : fight_t::DamageOut(entry.second)); });
}

// what the live fight and the last pull are made of: 0 = the old way, else by pull (its gap, small fights left out or not)
static int Meter_PullRule ()
{
	return cfg.by_pull ? 1 + cfg.pull_gap * 2 + (cfg.hide_small_fights ? 1 : 0) : 0;
}

const fight_t &Meter_LiveFight (const session_t *session, bool *is_open)
{
	// merged once per change to the session
	static const session_t *cached_session;
	static int cached_version = -1;
	static fight_t cached;
	static bool cached_open;
	static int cached_rule;

	if (cached_session != session || cached_version != session->version || cached_rule != Meter_PullRule())
	{
		const fight_log_t &log = session->log;
		std::vector<const fight_t *> parts;
		if (cfg.by_pull)
		{
			// the same pull as the fight list's: mobs that died earlier in it stay in
			parts = Pulls_Newest(log, cfg.pull_gap, [] (const fight_t &fight)
				{ return !cfg.hide_small_fights || Meter_PlayerTotal(fight) >= SMALL_FIGHT_DAMAGE; });
		}
		else if (!log.open.empty())
		{
			std::transform(log.open.begin(), log.open.end(), std::back_inserter(parts), [] (const fight_t &fight)
				{ return &fight; });
		}
		else if (!log.done.empty())
		{
			// the last pull: every fight that ended near the newest end
			time_t last_end = std::accumulate(log.done.begin(), log.done.end(), time_t(0),
				[] (time_t latest, const fight_t &fight)
				{ return std::max(latest, fight.end); });
			for (const fight_t &fight : log.done)
			{
				if (fight.end >= last_end - FIGHT_IDLE_SECONDS)
					parts.push_back(&fight);
			}
		}
		cached = Fight_Merge(parts);
		cached_open = !log.open.empty();
		cached_session = session;
		cached_version = session->version;
		cached_rule = Meter_PullRule();
	}
	if (is_open)
		*is_open = cached_open;
	return cached;
}

const std::vector<fight_t> &View_Fights (const view_t *view, const session_t *session)
{
	return view->day.empty() ? session->log.done : History_Day(view->day);
}

// a fight's index in list by its start and NPC, -1 when gone
int FindFight (const std::vector<fight_t> &list, const std::pair<time_t, std::string> &id)
{
	auto found = std::find_if(list.begin(), list.end(),
		[&id] (const fight_t &fight)
		{ return fight.start == id.first && fight.name == id.second; });
	return found == list.end() ? -1 : static_cast<int>(found - list.begin());
}

void View_Update (view_t *view, const session_t *session)
{
	const std::vector<fight_t> &list = View_Fights(view, session);

	// the open log was read again (a new file, or the same one): old picks
	// point at other fights now
	if (view->day.empty() && view->built_opens != session->opens)
	{
		if (view->built_opens)  // the first open keeps --fight / --fights picks
		{
			view->pick = -1;
			view->picks.clear();
			view->pick_ids.clear();
		}
		view->built_opens = session->opens;
		view->has_fight = false;
	}

	// a history day re-read with more fights: its order can shift, so find
	// the picked fights again by start and NPC
	int day_version = view->day.empty() ? 0 : History_DayVersion(view->day);
	if (!view->day.empty() && view->day == view->built_day && day_version != view->built_day_version && !view->pick_ids.empty())
	{
		std::vector<int> found;
		for (size_t k = 0; k < view->pick_ids.size(); k++)
		{
			int index = FindFight(list, view->pick_ids[k]);
			if (index >= 0)
				found.push_back(index);
		}
		if (view->picks.empty())
			view->pick = found.empty() ? -1 : found[0];
		else
			view->picks = found;
	}

	if (view->pick >= (int)list.size())
		view->pick = -1;
	view->picks.erase(std::remove_if(view->picks.begin(), view->picks.end(),
						  [&] (int i)
						  { return i < 0 || i >= (int)list.size(); }),
		view->picks.end());

	// picked fights are finished and never change (only a newly learned pet
	// can change how they fold), so new log lines don't rebuild them: with
	// "all" picked that was a merge of thousands of fights every line
	bool picked = view->pick >= 0 || !view->picks.empty();
	bool same = view->has_fight && view->built_pulls == Meter_PullRule() && view->built_names == Fight_NamesVersion() && view->built_pick == view->pick && view->built_picks == view->picks && view->built_day == view->day && view->built_day_version == day_version && (picked ? view->built_pets == session->log.pets.size() : !view->day.empty() || view->built_version == session->version);
	if (same)
		return;
	// eqlp: the live fight changes with every line; a few rebuilds a second are plenty (folding pets copies every row)
	uint64_t now_ms = SDL_GetTicks();
	bool only_new_lines = !picked && view->built_pulls == Meter_PullRule() && view->built_names == Fight_NamesVersion() && view->day.empty() && view->has_fight && view->built_pick == view->pick && view->built_picks == view->picks && view->built_day == view->day && view->built_pets == session->log.pets.size() && view->built_version != session->version;
	if (only_new_lines && now_ms - view->built_ms < 250)
		return;
	view->built_ms = now_ms;
	view->build++;

	bool live = false;
	view->combined = 1;
	if (view->picks.size() >= 2)
	{
		// several picked: one fight made of them all
		std::vector<const fight_t *> parts;
		std::transform(view->picks.begin(), view->picks.end(), std::back_inserter(parts), [&list] (int i)
			{ return &list[i]; });
		view->fight = Fight_FoldPets(Fight_Merge(parts), session->log.pets);
		view->has_fight = true;
		view->combined = (int)parts.size();
	}
	else if (view->pick >= 0 || view->picks.size() == 1)
	{
		int i = view->picks.size() == 1 ? view->picks[0] : view->pick;
		view->fight = Fight_FoldPets(list[i], session->log.pets);
		view->has_fight = true;
	}
	else if (view->day.empty())
	{
		// -1 follows what's being fought now, or the last pull when it's quiet
		const fight_t &merged = Meter_LiveFight(session, &live);
		view->has_fight = !merged.people.empty();
		if (view->has_fight)
			view->fight = Fight_FoldPets(merged, session->log.pets);
	}
	else
		view->has_fight = false;

	view->built_version = session->version;
	view->built_pets = session->log.pets.size();
	view->built_names = Fight_NamesVersion();
	view->built_pick = view->pick;
	view->built_picks = view->picks;
	view->built_day = view->day;
	view->built_day_version = day_version;
	view->built_live = live;
	view->built_pulls = Meter_PullRule();

	// remember the picks by fight, not position
	view->pick_ids.clear();
	if (view->picks.empty() && view->pick >= 0)
		view->pick_ids.push_back({ list[view->pick].start, list[view->pick].name });
	for (int i : view->picks)
		view->pick_ids.push_back({ list[i].start, list[i].name });
}

void View_MeasureSeconds (view_t *view, const session_t *session)
{
	if (!view->has_fight || view->seconds_for_build == view->build)
		return;
	view->seconds_for_build = view->build;
	const std::vector<const fight_t *> parts = Fight_Parts(session->log, view->fight);
	view->has_seconds = view->day.empty() && !parts.empty();
	if (view->has_seconds)
		Seconds_Measure(session->log.records, session->log.pets, Fight_Spans(parts), view->fight, [] (const std::string &player)
			{ return player; }, &view->fight);
}

std::string Meter_LiveName (const fight_t &fight)
{
	std::string name;
	int64_t most = -1;
	for (auto &[who, person] : fight.people)
	{
		int64_t taken = person.taken_melee + person.taken_spell;
		if (person.is_npc && taken > most)
		{
			most = taken;
			name = who;
		}
	}
	return name;
}

void Meter_Rows (const fight_t &fight, meter_mode_t mode, std::vector<meter_row_t> *rows)
{
	rows->clear();
	double sum = 0;
	for (auto &[name, person] : fight.people)
	{
		if (person.is_npc)
			continue;
		int64_t value = 0;
		switch (mode)
		{
		case MODE_DAMAGE:
			value = fight.DamageOut(person);
			break;
		case MODE_HEALING:
			value = person.heal_out;
			break;
		case MODE_TANKING:
			value = person.taken_melee + person.taken_spell;
			break;
		default:
			break;
		}
		if (value <= 0)
			continue;
		meter_row_t row;
		row.name = name;
		row.total = value;
		row.per_second = (double)value / fight.Seconds();
		row.own_per_second = row.per_second;
		if (mode == MODE_DAMAGE)
		{
			// fights saved before hit times were kept have none: the whole fight then
			int own = Fight_DamageSeconds(person);
			row.own_seconds = own > 0 ? own : fight.Seconds();
			row.own_per_second = (double)value / row.own_seconds;
		}
		rows->push_back(row);
		sum += value;
	}

	std::sort(rows->begin(), rows->end(), [] (const meter_row_t &a, const meter_row_t &b)
		{ return a.total > b.total; });
	for (meter_row_t &row : *rows)
		row.share = sum > 0 ? row.total / sum : 0;
}

// rotates through a few buffers so several calls can sit in one printf
const char *Fmt_Num (double value)
{
	static char bufs[8][24];
	static int next;
	char *buf = bufs[next++ & 7];

	if (value >= 1e9)
		snprintf(buf, 24, "%.2fB", value / 1e9);
	else if (value >= 1e6)
		snprintf(buf, 24, "%.2fM", value / 1e6);
	else if (value >= 1e4)
		snprintf(buf, 24, "%.1fk", value / 1e3);
	else
		snprintf(buf, 24, "%.0f", value);
	return buf;
}
