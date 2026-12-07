// buffs.cpp -- timers for your own buffs and disciplines, from EQ's spell data.
//
// When a log line is exactly a spell's "lands on you" text and the spell is
// yours (you began casting it just before, or it's self-only: disciplines,
// self buffs), its timer starts, as long as the spell file says; the spell's
// "wears off" text ends it. Shortly before a timer runs out, "<buff> fading"
// is said and shown; bars on the alerts window are an option. Buffs others
// put on you get no timer here: triggers time those. Choices per buff are
// kept in buffs.txt.
//
// Times here are on the log's clock (local time read as UTC, like the
// stamps), so buffs from before a restart come back with the right time left.

#include "app.h"
#include "damage_kind.h"
#include "files.h"
#include "spells.h"

#include <algorithm>
#include <unordered_set>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>

std::vector<active_buff_t> active_buffs;
std::vector<target_timer_t> target_timers;

namespace
{
const int CAST_MEMORY = 15;  // seconds a "begins casting" line can explain a landing
const int MIN_BAR = 60;  // shorter buffs get no bar by default (songs, procs)
const int MIN_SPOKEN = 600;  // buffs this long or longer warn by voice by default

spell_db_t db;
bool db_loaded;
time_t frozen_checked;  // log time timers were last moved along (zones that stop buffs)
bool was_frozen;
std::string buffs_zone;  // where you are, from Buffs_SetZone
std::string db_dir;
bool dirty;
std::map<std::string, buff_pref_t> prefs;  // spell name -> bar / voice choices
std::map<std::string, worn_pref_t> worn;  // your spells wearing off others -> alert or not
bool worn_dirty;

struct recent_cast_t
{
	std::string spell;  // lowercase
	time_t when = 0;
	std::string caster;  // who began casting it
};

std::deque<recent_cast_t> recent_casts;
std::vector<disc_mark_t> disc_marks;  // in log order
const size_t DISC_MARKS_MOST = 20000;

// your last cast, waiting to see whom it lands on
struct my_cast_t
{
	int spell = -1;  // index in db.spells
	time_t when = 0;
	time_t landed = 0;  // first landing; an AE lands on everyone in that same second
};
my_cast_t my_cast;
const int LAND_WINDOW = 12;  // seconds from "You begin casting" to the landing line

std::map<std::string, target_pref_t> target_prefs;
bool target_dirty;

std::string FilePath ()
{
	return Cfg_Dir() + "/buffs.txt";
}
std::string TargetPath ()
{
	return Cfg_Dir() + "/spells_on_others.txt";
}
std::string WornPath ()
{
	return Cfg_Dir() + "/worn_off.txt";
}

// "Your Spirit of Wolf spell has worn off of Fennick." -> spell, target
bool ParseWornOff (const std::string &body, std::string *spell, std::string *target)
{
	static const char head[] = "Your ";
	static const char mid[] = " spell has worn off of ";
	if (body.compare(0, sizeof(head) - 1, head) != 0 || body.back() != '.')
		return false;
	size_t at = body.find(mid);
	if (at == std::string::npos)
		return false;
	*spell = body.substr(sizeof(head) - 1, at - (sizeof(head) - 1));
	*target = body.substr(at + sizeof(mid) - 1, body.size() - 1 - (at + sizeof(mid) - 1));
	return !spell->empty() && !target->empty();
}

buff_pref_t &Pref (const spell_info_t &spell)
{
	buff_pref_t &pref = prefs[spell.name];
	if (!pref.known)
	{
		pref.known = true;
		// debuffs start off: the alert is for buffs worth recasting
		pref.bar = spell.beneficial && (spell.seconds >= MIN_BAR || spell.seconds < 0);
		pref.speak = spell.beneficial && spell.seconds >= MIN_SPOKEN;
		dirty = true;
	}
	return pref;
}

// eqlp: timers only for your own beneficial spells. Of the spells that
// land with this text: one you began casting just before wins; else, when
// all of them are self-only (disciplines, self AAs: no cast line, and nobody
// else can put them on you), the longest. Anything else may be someone
// else's: -1, no timer (a trigger can time it).
int PickOwnSpell (const std::vector<int> &candidates, time_t when)
{
	for (auto it = recent_casts.rbegin(); it != recent_casts.rend(); ++it)
	{
		if (when - it->when > CAST_MEMORY)
			break;
		if (it->caster != Log_Player())
			continue;
		auto cast = std::find_if(candidates.begin(), candidates.end(), [&] (int index)
			{ return db.spells[index].beneficial && Str_Lower(db.spells[index].name) == it->spell; });
		if (cast != candidates.end())
			return *cast;
	}
	// no cast line: only when every spell with this text is a self-only buff
	// ("You feel your life force drain away." is also a mob's lifetap)
	int best = -1;
	for (int index : candidates)
	{
		const spell_info_t &spell = db.spells[index];
		if (!spell.beneficial || !spell.self_only)
			return -1;
		if (best < 0 || spell.seconds > db.spells[best].seconds)
			best = index;
	}
	return best;
}
}

const std::vector<disc_mark_t> &Buffs_DiscMarks ()
{
	return disc_marks;
}

const spell_db_t &Spells_Db ()
{
	return db;
}

time_t Buffs_Now ()
{
	return Log_Now();
}

void Buffs_Init (const std::string &log_path)
{
	active_buffs.clear();
	recent_casts.clear();
	disc_marks.clear();
	target_timers.clear();
	frozen_checked = 0;
	was_frozen = false;
	my_cast = my_cast_t();  // its spell index may not exist in reloaded data

	std::string dir = Spells_EqDirFromLog(log_path);
	if (!db_loaded || dir != db_dir)
	{
		db_loaded = Spells_Load(&db, dir);
		db_dir = dir;
		if (!db_loaded)
			fprintf(stderr, "buffs: no spells_us.txt in %s\n", dir.c_str());

		// eqlp: procs = harmful spells no class can cast (weapon, item, AA procs).
		// A name some class can cast (a clicky copy of a real spell) is not one.
		std::unordered_set<std::string> no_class, some_class;
		for (const spell_info_t &spell : db.spells)
		{
			std::string name = Str_Lower(spell.name);
			if (spell.class_mask)
				some_class.insert(name);
			else if (!spell.beneficial)
				no_class.insert(name);
		}
		for (const std::string &name : some_class)
			no_class.erase(name);
		Damage_SetProcSpells(std::move(no_class));
		Damage_SetPlayerSpells(std::move(some_class));
	}

	static bool prefs_loaded;
	if (prefs_loaded)
		return;
	prefs_loaded = true;

	// spells_on_others.txt: spell \t bar \t warn
	if (FILE *tf = fopen(TargetPath().c_str(), "r"))
	{
		char line[512];
		while (fgets(line, sizeof(line), tf))
		{
			line[strcspn(line, "\r\n")] = 0;
			char *a = strchr(line, '\t');
			char *b = a ? strchr(a + 1, '\t') : nullptr;
			if (!b)
				continue;
			*a = *b = 0;
			target_pref_t &pref = target_prefs[line];
			pref.bar = atoi(a + 1) != 0;
			pref.warn = atoi(b + 1) != 0;
		}
		fclose(tf);
	}

	// worn_off.txt: spell \t alert
	if (FILE *wf = fopen(WornPath().c_str(), "r"))
	{
		char line[512];
		while (fgets(line, sizeof(line), wf))
		{
			line[strcspn(line, "\r\n")] = 0;
			char *tab = strchr(line, '\t');
			if (!tab)
				continue;
			*tab = 0;
			worn[line].alert = atoi(tab + 1) != 0;
		}
		fclose(wf);
	}

	// name \t bar \t speak (a 4th field, the old learned length, is ignored)
	FILE *file = fopen(FilePath().c_str(), "r");
	if (!file)
		return;
	char line[512];
	while (fgets(line, sizeof(line), file))
	{
		line[strcspn(line, "\r\n")] = 0;
		char *field[4] = { line };
		int n = 1;
		for (char *p = line; *p && n < 4; p++)
		{
			if (*p == '\t')
			{
				*p = 0;
				field[n++] = p + 1;
			}
		}
		if (n < 3)
			continue;
		buff_pref_t &pref = prefs[field[0]];
		pref.known = true;
		pref.bar = atoi(field[1]) != 0;
		pref.speak = atoi(field[2]) != 0;
	}
	fclose(file);
}

void Buffs_Save ()
{
	if (target_dirty && File_WriteAtomic(TargetPath(), [] (FILE *file)
							{
			for (auto &[spell, pref] : target_prefs)
				fprintf(file, "%s\t%d\t%d\n", spell.c_str(), pref.bar ? 1 : 0, pref.warn ? 1 : 0); }))
		target_dirty = false;
	if (worn_dirty && File_WriteAtomic(WornPath(), [] (FILE *file)
						  {
			for (auto &[spell, pref] : worn)
				fprintf(file, "%s\t%d\n", spell.c_str(), pref.alert ? 1 : 0); }))
		worn_dirty = false;
	if (dirty && File_WriteAtomic(FilePath(), [] (FILE *file)
					 {
			for (auto &[name, pref] : prefs)
				fprintf(file, "%s\t%d\t%d\n", name.c_str(), pref.bar ? 1 : 0, pref.speak ? 1 : 0); }))
		dirty = false;
}

void Buffs_SetDirty ()
{
	dirty = true;
	worn_dirty = true;
	target_dirty = true;
}

std::map<std::string, target_pref_t> &Buffs_TargetPrefs ()
{
	return target_prefs;
}

std::map<std::string, worn_pref_t> &Buffs_WornPrefs ()
{
	return worn;
}

std::map<std::string, buff_pref_t> &Buffs_Prefs ()
{
	return prefs;
}

bool Buffs_IsBuff (const std::string &name)
{
	auto it = db.by_name.find(Str_Lower(name));
	return it != db.by_name.end() && db.spells[it->second[0]].beneficial;
}

int Buffs_DataLength (const std::string &name)
{
	auto it = db.by_name.find(Str_Lower(name));
	return it == db.by_name.end() ? 0 : db.spells[it->second[0]].seconds;
}

bool Buffs_Ready ()
{
	return db_loaded;
}

// Some zones (the Nexus, the Plane of Knowledge, the Bazaar, guild halls)
// stop buffs from counting down. While you're in one, every timer here is
// pushed later by the time spent there, so they hold still and resume when
// you leave; how long a buff "lasted" leaves that time out too.
bool Buffs_ZoneFreezes (const std::string &zone)
{
	std::string lower = Str_Lower(zone);
	size_t start = 0;
	while (!lower.empty() && start < cfg.frozen_zones.size())
	{
		size_t semicolon = cfg.frozen_zones.find(';', start);
		std::string one = Str_Lower(cfg.frozen_zones.substr(start, semicolon == std::string::npos ? std::string::npos : semicolon - start));
		size_t first = one.find_first_not_of(' '), last = one.find_last_not_of(' ');
		if (first != std::string::npos && lower.find(one.substr(first, last - first + 1)) != std::string::npos)
			return true;
		if (semicolon == std::string::npos)
			break;
		start = semicolon + 1;
	}
	return false;
}

// moves the timers along for time spent in a zone that stops them; called
// with each line's time and each frame's
void Buffs_ZoneTime (time_t now)
{
	if (was_frozen && frozen_checked && now > frozen_checked)
	{
		time_t held = now - frozen_checked;
		for (active_buff_t &buff : active_buffs)
		{
			buff.start += held;
			if (buff.end)
				buff.end += held;
		}
		for (target_timer_t &timer : target_timers)
		{
			timer.start += held;
			timer.end += held;
		}
	}
	if (now > frozen_checked)
		frozen_checked = now;
	was_frozen = Buffs_ZoneFreezes(buffs_zone);
}

void Buffs_SetZone (const std::string &zone)
{
	buffs_zone = zone;
}

void Buffs_Line (const char *line, int len, const log_event_t &event, bool live)
{
	if (event.when)
		Buffs_ZoneTime(event.when);

	// your spells wearing off someone else (works without the spell files)
	if (len > 32 && !memcmp(line + 27, "Your ", 5))
	{
		int body_len = len;
		while (body_len > 0 && (line[body_len - 1] == '\n' || line[body_len - 1] == '\r'))
			body_len--;
		std::string spell, target;
		if (body_len > 27 && ParseWornOff(std::string(line + 27, body_len - 27), &spell, &target))
		{
			// first time: on when it was a buff on a player, off on a mob (procs, roots)
			auto it = worn.find(spell);
			if (it == worn.end())
			{
				it = worn.emplace(spell, worn_pref_t()).first;
				it->second.alert = Fight_IsPlayerName(target.c_str());
				worn_dirty = true;
			}
			it->second.seen++;
			target_timers.erase(std::remove_if(target_timers.begin(), target_timers.end(),
									[&] (const target_timer_t &t)
									{ return t.spell == spell && t.target == target; }),
				target_timers.end());
			if (live && cfg.buff_alerts && it->second.alert)
				Alerts_Test(spell + " worn off " + target, spell + " worn off " + target, "", 3);
			return;
		}
	}

	if (!db_loaded)
		return;

	// your own cast: wait for its landing line
	if (event.type == EV_CAST && !strcmp(event.source, Log_Player()))
	{
		auto it = db.by_name.find(Str_Lower(event.spell));
		my_cast.spell = it == db.by_name.end() ? -1 : it->second[0];
		my_cast.when = event.when;
		my_cast.landed = 0;
	}

	// remember casts, to tell apart spells that land with the same text
	if (event.type == EV_CAST)
	{
		recent_casts.push_back({ Str_Lower(event.spell), event.when, event.source });
		while (!recent_casts.empty() && event.when - recent_casts.front().when > CAST_MEMORY)
			recent_casts.pop_front();
		return;
	}
	// dying takes every buff; a target dying takes your spells on it
	if (event.type == EV_DEATH)
	{
		if (!strcmp(event.target, Log_Player()))
			active_buffs.clear();
		std::string who = event.target;
		target_timers.erase(std::remove_if(target_timers.begin(), target_timers.end(),
								[&] (const target_timer_t &t)
								{ return t.target == who; }),
			target_timers.end());
		return;
	}

	// the text after the stamp, without line ends
	while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
		len--;
	if (len <= 27)
		return;
	std::string body(line + 27, len - 27);

	// your spell failed: nothing will land
	std::string failed_spell;
	bool resisted = event.type == EV_RESIST && !strcmp(event.source, "You");  // "a mob resisted your Root!"
	if (Log_MySpellFailed(body.c_str(), (int)body.size(), &failed_spell) || resisted || (!body.compare(0, 25, "Your target resisted the ") && body.size() > 25))
	{
		my_cast.spell = -1;
		return;
	}

	// your spell landing on someone: "an imperial guard has been mesmerized."
	if (my_cast.spell >= 0 && my_cast.spell < (int)db.spells.size() && event.when >= my_cast.when && event.when - my_cast.when <= LAND_WINDOW && (!my_cast.landed || event.when == my_cast.landed))
	{
		const spell_info_t &spell = db.spells[my_cast.spell];
		const std::string &tail = spell.land_other;
		if (tail.size() > 1 && body.size() > tail.size() && spell.seconds > 0 && body.compare(body.size() - tail.size(), tail.size(), tail) == 0)
		{
			std::string target = body.substr(0, body.size() - tail.size());
			if (!target.empty() && (target[0] == 'A') && (target.compare(0, 2, "A ") == 0 || target.compare(0, 3, "An ") == 0))
				target[0] = 'a';  // same mob as mid-sentence
			bool npc = !Fight_IsPlayerName(target.c_str());
			target_pref_t &pref = target_prefs[spell.name];
			if (!pref.seen)
			{
				// mez, slow and roots on mobs warn by voice; buffs on players just get bars
				pref.warn = npc && !spell.beneficial;
				target_dirty = true;
			}
			pref.seen++;
			target_timers.erase(std::remove_if(target_timers.begin(), target_timers.end(),
									[&] (const target_timer_t &t)
									{ return t.spell == spell.name && t.target == target; }),
				target_timers.end());
			target_timers.push_back({ spell.name, target, event.when, event.when + spell.seconds, false, npc });
			my_cast.landed = event.when;
			return;
		}
	}

	auto land = db.by_land.find(body);
	if (land != db.by_land.end())
	{
		int picked = PickOwnSpell(land->second, event.when);
		if (picked < 0)
			return;
		const spell_info_t &spell = db.spells[picked];
		Pref(spell);
		if (spell.self_only)
		{
			if (disc_marks.size() >= DISC_MARKS_MOST)
				disc_marks.erase(disc_marks.begin(), disc_marks.begin() + DISC_MARKS_MOST / 4);
			disc_marks.push_back({ event.when, spell.name });
		}
		int length = spell.seconds;
		active_buffs.erase(std::remove_if(active_buffs.begin(), active_buffs.end(),
							   [&] (const active_buff_t &b)
							   { return b.name == spell.name; }),
			active_buffs.end());
		active_buffs.push_back({ spell.name, spell.fade, event.when, length > 0 ? event.when + length : 0, false, Log_Player() });
		return;
	}

	auto fade = db.by_fade.find(body);
	if (fade != db.by_fade.end())
	{
		for (size_t i = 0; i < active_buffs.size(); i++)
		{
			const active_buff_t &b = active_buffs[i];
			if (b.fade != body)
				continue;
			active_buffs.erase(active_buffs.begin() + i);
			break;
		}
	}
}

void Buffs_Tick (bool speak)
{
	time_t now = Buffs_Now();
	Buffs_ZoneTime(now);
	for (size_t i = 0; i < target_timers.size();)
	{
		target_timer_t &t = target_timers[i];
		if (now >= t.end + 5)
		{
			target_timers.erase(target_timers.begin() + i);
			continue;
		}
		if (!t.warned && now < t.end && t.end - now <= cfg.target_warn_seconds)
		{
			t.warned = true;
			if (speak && cfg.target_timers && target_prefs[t.spell].warn)
				Alerts_Test(t.spell + " fading on " + t.target, t.spell + " fading on " + t.target, "", 2);
		}
		i++;
	}

	for (size_t i = 0; i < active_buffs.size();)
	{
		active_buff_t &b = active_buffs[i];
		if (b.end && now >= b.end + 5)  // a little slack for the fade line to arrive
		{
			active_buffs.erase(active_buffs.begin() + i);
			continue;
		}
		const buff_pref_t &pref = prefs[b.name];
		if (b.end && !b.warned && now < b.end && b.end - now <= cfg.buff_warn_seconds)
		{
			b.warned = true;
			if (speak && cfg.buff_alerts && pref.speak)
				Alerts_Test(b.name + " fading", b.name + " fading", "", 3);
		}
		i++;
	}
}
