// buffs.cpp -- timers for buffs (and debuffs) on you, from EQ's spell data.
//
// When a log line is exactly a spell's "lands on you" text, that spell's
// timer starts; when it is the spell's "wears off" text, it ends. Shortly
// before a timer runs out, "<buff> fading" is said and shown; bars on the
// alerts window are an option. Many
// spells share one text, so a spell someone began casting in the last
// 15 s wins; otherwise the longest lasting candidate. A bar that ran its
// course teaches the real length on you (focus items and AAs stretch
// buffs), kept in buffs.txt with the per-buff choices.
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

std::vector<active_buff_t>	active_buffs;
std::vector<target_timer_t>	target_timers;

namespace
{
const int	CAST_MEMORY = 15;		// seconds a "begins casting" line can explain a landing
const int	MIN_BAR = 60;			// shorter buffs get no bar by default (songs, procs)
const int	MIN_SPOKEN = 600;		// buffs this long or longer warn by voice by default

spell_db_t		db;
bool			db_loaded;
time_t			frozen_checked;		// log time timers were last moved along (zones that stop buffs)
bool			was_frozen;
std::string		buffs_zone;			// where you are, from Buffs_SetZone
std::string		db_dir;
bool			dirty;
std::map<std::string, buff_pref_t>	prefs;	// spell name -> choices and learned length
std::map<std::string, worn_pref_t>	worn;	// your spells wearing off others -> alert or not
bool								worn_dirty;

struct recent_cast_t
{
	std::string	spell;		// lowercase
	time_t		when;
	std::string	caster;		// who began casting it
};

// how long a buff really lasts depends on who cast it (their level, focus
// items, AAs): learned per caster, "spell|caster" lower-case -> seconds
std::map<std::string, int>	caster_lengths;
bool						caster_dirty;

std::string CasterKey (const std::string &spell, const std::string &caster)
{
	return Str_Lower(spell) + "|" + Str_Lower(caster);
}

// how long your spells really last on others (your focus items and AAs
// stretch them): the longest believable run seen, per character and spell,
// "caster|spell" lower-case -> seconds. Longest, because a mez broken by
// damage or a slow dispelled ends early.
std::map<std::string, int>	my_lengths;
bool						my_lengths_dirty;

std::string MyKey (const std::string &spell)
{
	return Str_Lower(Log_Player()) + "|" + Str_Lower(spell);
}

int MyLength (const spell_info_t &spell)
{
	auto	known = my_lengths.find(MyKey(spell.name));
	return known != my_lengths.end() && known->second > 0 ? known->second : spell.seconds;
}

// a spell of yours wore off someone: learn from how long it ran
void LearnMyLength (const target_timer_t &timer, time_t worn_at)
{
	auto	found = db.by_name.find(Str_Lower(timer.spell));
	if (found == db.by_name.end())
		return;
	int	data = 0;
	for (int index : found->second)
		data = std::max(data, db.spells[index].seconds);
	int	lasted = (int)(worn_at - timer.start);
	// under half the data: broken early; over 2.5x: not this cast's fade
	if (data <= 0 || lasted < data / 2 || lasted > data * 5 / 2)
		return;
	int	&known = my_lengths[MyKey(timer.spell)];
	if (lasted > known)
	{
		known = lasted;
		my_lengths_dirty = true;
	}
}
std::deque<recent_cast_t>	recent_casts;

// your last cast, waiting to see whom it lands on
struct my_cast_t
{
	int		spell = -1;		// index in db.spells
	time_t	when = 0;
	time_t	landed = 0;		// first landing; an AE lands on everyone in that same second
};
my_cast_t	my_cast;
const int	LAND_WINDOW = 12;		// seconds from "You begin casting" to the landing line

std::map<std::string, target_pref_t>	target_prefs;
bool									target_dirty;

std::string FilePath ()	{ return Cfg_Dir() + "/buffs.txt"; }
std::string TargetPath ()	{ return Cfg_Dir() + "/spells_on_others.txt"; }
std::string WornPath ()	{ return Cfg_Dir() + "/worn_off.txt"; }
std::string CasterPath ()	{ return Cfg_Dir() + "/buff_casters.txt"; }
std::string MyLengthsPath ()	{ return Cfg_Dir() + "/my_spell_lengths.txt"; }		// how long your spells last on others		// how long each caster's buffs last

// "Your Spirit of Wolf spell has worn off of Fennick." -> spell, target
bool ParseWornOff (const std::string &body, std::string *spell, std::string *target)
{
	static const char	head[] = "Your ";
	static const char	mid[] = " spell has worn off of ";
	if (body.compare(0, sizeof(head) - 1, head) != 0 || body.back() != '.')
		return false;
	size_t	at = body.find(mid);
	if (at == std::string::npos)
		return false;
	*spell = body.substr(sizeof(head) - 1, at - (sizeof(head) - 1));
	*target = body.substr(at + sizeof(mid) - 1, body.size() - 1 - (at + sizeof(mid) - 1));
	return !spell->empty() && !target->empty();
}


buff_pref_t &Pref (const spell_info_t &spell)
{
	buff_pref_t	&pref = prefs[spell.name];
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

// which of the spells sharing a landing text this is, and who cast it
// ("" when no cast of it was seen just before)
int PickSpell (const std::vector<int> &candidates, time_t when, std::string *caster)
{
	caster->clear();
	// a matching cast just before wins, newest first
	for (auto it = recent_casts.rbegin(); it != recent_casts.rend(); ++it)
	{
		if (when - it->when > CAST_MEMORY)
			break;
		for (int i : candidates)
		{
			if (Str_Lower(db.spells[i].name) == it->spell)
			{
				*caster = it->caster;
				return i;
			}
		}
	}
	// else the longest lasting one that isn't an NPC-only copy
	int	best = -1;
	for (int i : candidates)
	{
		const spell_info_t	&spell = db.spells[i];
		if (!strncmp(spell.name.c_str(), "NPC ", 4))
			continue;
		if (best < 0 || spell.seconds > db.spells[best].seconds)
			best = i;
	}
	return best >= 0 ? best : candidates[0];
}

// the caster's own learned length; caster unknown: the shortest anyone's
// lasted (an early warning beats a late one); then any learned, then the data
int Length (const spell_info_t &spell, const std::string &caster)
{
	if (!caster.empty())
	{
		auto	mine = caster_lengths.find(CasterKey(spell.name, caster));
		if (mine != caster_lengths.end())
			return mine->second;
	}
	std::string	prefix = Str_Lower(spell.name) + "|";
	int			shortest = 0;
	for (auto it = caster_lengths.lower_bound(prefix); it != caster_lengths.end() && !it->first.compare(0, prefix.size(), prefix); ++it)
	{
		if (!shortest || it->second < shortest)
			shortest = it->second;
	}
	if (shortest)
		return shortest;
	auto	it = prefs.find(spell.name);
	if (it != prefs.end() && it->second.learned > 0)
		return it->second.learned;
	return spell.seconds;
}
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
	target_timers.clear();
	frozen_checked = 0;
	was_frozen = false;
	my_cast = my_cast_t();		// its spell index may not exist in reloaded data

	std::string	dir = Spells_EqDirFromLog(log_path);
	if (!db_loaded || dir != db_dir)
	{
		db_loaded = Spells_Load(&db, dir);
		db_dir = dir;
		if (!db_loaded)
			fprintf(stderr, "buffs: no spells_us.txt in %s\n", dir.c_str());

		// eqlp: procs = harmful spells no class can cast (weapon, item, AA procs).
		// A name some class can cast (a clicky copy of a real spell) is not one.
		std::unordered_set<std::string>	no_class, some_class;
		for (const spell_info_t &spell : db.spells)
		{
			std::string	name = Str_Lower(spell.name);
			if (spell.class_mask)
				some_class.insert(name);
			else if (!spell.beneficial)
				no_class.insert(name);
		}
		for (const std::string &name : some_class)
			no_class.erase(name);
		Damage_SetProcSpells(std::move(no_class));
	}

	static bool	prefs_loaded;
	if (prefs_loaded)
		return;
	prefs_loaded = true;

	// spells_on_others.txt: spell \t bar \t warn
	if (FILE *tf = fopen(TargetPath().c_str(), "r"))
	{
		char	line[512];
		while (fgets(line, sizeof(line), tf))
		{
			line[strcspn(line, "\r\n")] = 0;
			char	*a = strchr(line, '\t');
			char	*b = a ? strchr(a + 1, '\t') : nullptr;
			if (!b)
				continue;
			*a = *b = 0;
			target_pref_t	&pref = target_prefs[line];
			pref.bar = atoi(a + 1) != 0;
			pref.warn = atoi(b + 1) != 0;
		}
		fclose(tf);
	}

	// worn_off.txt: spell \t alert
	if (FILE *wf = fopen(WornPath().c_str(), "r"))
	{
		char	line[512];
		while (fgets(line, sizeof(line), wf))
		{
			line[strcspn(line, "\r\n")] = 0;
			char	*tab = strchr(line, '\t');
			if (!tab)
				continue;
			*tab = 0;
			worn[line].alert = atoi(tab + 1) != 0;
		}
		fclose(wf);
	}

	// character \t spell \t seconds
	FILE	*mine = fopen(MyLengthsPath().c_str(), "r");
	if (mine)
	{
		char	text[512];
		while (fgets(text, sizeof(text), mine))
		{
			text[strcspn(text, "\r\n")] = 0;
			char	*first_tab = strchr(text, '\t');
			char	*second_tab = first_tab ? strchr(first_tab + 1, '\t') : nullptr;
			if (!second_tab)
				continue;
			*first_tab = *second_tab = 0;
			int	seconds = atoi(second_tab + 1);
			if (seconds > 0)
				my_lengths[Str_Lower(text) + "|" + Str_Lower(first_tab + 1)] = seconds;
		}
		fclose(mine);
	}

	// spell \t caster \t seconds
	FILE	*lengths = fopen(CasterPath().c_str(), "r");
	if (lengths)
	{
		char	text[512];
		while (fgets(text, sizeof(text), lengths))
		{
			text[strcspn(text, "\r\n")] = 0;
			char	*first_tab = strchr(text, '\t');
			char	*second_tab = first_tab ? strchr(first_tab + 1, '\t') : nullptr;
			if (!second_tab)
				continue;
			*first_tab = *second_tab = 0;
			int	seconds = atoi(second_tab + 1);
			if (seconds > 0)
				caster_lengths[CasterKey(text, first_tab + 1)] = seconds;
		}
		fclose(lengths);
	}

	// name \t bar \t speak \t learned seconds
	FILE	*file = fopen(FilePath().c_str(), "r");
	if (!file)
		return;
	char	line[512];
	while (fgets(line, sizeof(line), file))
	{
		line[strcspn(line, "\r\n")] = 0;
		char	*field[4] = { line };
		int		n = 1;
		for (char *p = line; *p && n < 4; p++)
		{
			if (*p == '\t')
			{
				*p = 0;
				field[n++] = p + 1;
			}
		}
		if (n < 4)
			continue;
		buff_pref_t	&pref = prefs[field[0]];
		pref.known = true;
		pref.bar = atoi(field[1]) != 0;
		pref.speak = atoi(field[2]) != 0;
		pref.learned = atoi(field[3]);
	}
	fclose(file);
}

void Buffs_Save ()
{
	if (target_dirty && File_WriteAtomic(TargetPath(), [](FILE *file)
		{
			for (auto &[spell, pref] : target_prefs)
				fprintf(file, "%s\t%d\t%d\n", spell.c_str(), pref.bar ? 1 : 0, pref.warn ? 1 : 0);
		}))
		target_dirty = false;
	if (worn_dirty && File_WriteAtomic(WornPath(), [](FILE *file)
		{
			for (auto &[spell, pref] : worn)
				fprintf(file, "%s\t%d\n", spell.c_str(), pref.alert ? 1 : 0);
		}))
		worn_dirty = false;
	if (my_lengths_dirty && File_WriteAtomic(MyLengthsPath(), [](FILE *file)
		{
			for (auto &[key, seconds] : my_lengths)
			{
				size_t	bar = key.find('|');
				fprintf(file, "%s\t%s\t%d\n", key.substr(0, bar).c_str(), key.substr(bar + 1).c_str(), seconds);
			}
		}))
		my_lengths_dirty = false;
	if (caster_dirty && File_WriteAtomic(CasterPath(), [](FILE *file)
		{
			for (auto &[key, seconds] : caster_lengths)
			{
				size_t	bar = key.find('|');
				fprintf(file, "%s\t%s\t%d\n", key.substr(0, bar).c_str(), key.substr(bar + 1).c_str(), seconds);
			}
		}))
		caster_dirty = false;
	if (dirty && File_WriteAtomic(FilePath(), [](FILE *file)
		{
			for (auto &[name, pref] : prefs)
				fprintf(file, "%s\t%d\t%d\t%d\n", name.c_str(), pref.bar ? 1 : 0, pref.speak ? 1 : 0, pref.learned);
		}))
		dirty = false;
}

// after new gear: forget learned lengths so they're learned again
int Buffs_LearnedOnYou ()
{
	int	count = (int)caster_lengths.size();
	for (auto &[name, pref] : prefs)
		count += pref.learned > 0;
	return count;
}

void Buffs_ResetOnYou ()
{
	caster_lengths.clear();
	caster_dirty = true;
	for (auto &[name, pref] : prefs)
	{
		if (pref.learned)
		{
			pref.learned = 0;
			dirty = true;
		}
	}
}

// your spells on others: only the logging character's
int Buffs_LearnedMine ()
{
	std::string	prefix = Str_Lower(Log_Player()) + "|";
	int			count = 0;
	for (auto &[key, seconds] : my_lengths)
		count += !key.compare(0, prefix.size(), prefix);
	return count;
}

void Buffs_ResetMine ()
{
	std::string	prefix = Str_Lower(Log_Player()) + "|";
	for (auto it = my_lengths.begin(); it != my_lengths.end();)
		it = it->first.compare(0, prefix.size(), prefix) ? std::next(it) : my_lengths.erase(it);
	my_lengths_dirty = true;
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
	auto	it = db.by_name.find(Str_Lower(name));
	return it != db.by_name.end() && db.spells[it->second[0]].beneficial;
}

int Buffs_DataLength (const std::string &name)
{
	auto	it = db.by_name.find(Str_Lower(name));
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
	std::string	lower = Str_Lower(zone);
	size_t		start = 0;
	while (!lower.empty() && start < cfg.frozen_zones.size())
	{
		size_t		semicolon = cfg.frozen_zones.find(';', start);
		std::string	one = Str_Lower(cfg.frozen_zones.substr(start, semicolon == std::string::npos ? std::string::npos : semicolon - start));
		size_t		first = one.find_first_not_of(' '), last = one.find_last_not_of(' ');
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
		time_t	held = now - frozen_checked;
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
		int	body_len = len;
		while (body_len > 0 && (line[body_len - 1] == '\n' || line[body_len - 1] == '\r'))
			body_len--;
		std::string	spell, target;
		if (body_len > 27 && ParseWornOff(std::string(line + 27, body_len - 27), &spell, &target))
		{
			// first time: on when it was a buff on a player, off on a mob (procs, roots)
			auto	it = worn.find(spell);
			if (it == worn.end())
			{
				it = worn.emplace(spell, worn_pref_t()).first;
				it->second.alert = Fight_IsPlayerName(target.c_str());
				worn_dirty = true;
			}
			it->second.seen++;
			for (const target_timer_t &timer : target_timers)
			{
				if (timer.spell == spell && timer.target == target)
					LearnMyLength(timer, event.when);
			}
			target_timers.erase(std::remove_if(target_timers.begin(), target_timers.end(),
				[&](const target_timer_t &t) { return t.spell == spell && t.target == target; }), target_timers.end());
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
		auto	it = db.by_name.find(Str_Lower(event.spell));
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
		std::string	who = event.target;
		target_timers.erase(std::remove_if(target_timers.begin(), target_timers.end(),
			[&](const target_timer_t &t) { return t.target == who; }), target_timers.end());
		return;
	}

	// the text after the stamp, without line ends
	while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
		len--;
	if (len <= 27)
		return;
	std::string	body(line + 27, len - 27);

	// your spell failed: nothing will land
	if (body == "Your spell is interrupted." || body == "Your spell fizzles!"
		|| (!body.compare(0, 25, "Your target resisted the ") && body.size() > 25))
	{
		my_cast.spell = -1;
		return;
	}

	// your spell landing on someone: "an imperial guard has been mesmerized."
	if (my_cast.spell >= 0 && my_cast.spell < (int)db.spells.size() && event.when >= my_cast.when
		&& event.when - my_cast.when <= LAND_WINDOW && (!my_cast.landed || event.when == my_cast.landed))
	{
		const spell_info_t	&spell = db.spells[my_cast.spell];
		const std::string	&tail = spell.land_other;
		if (tail.size() > 1 && body.size() > tail.size() && spell.seconds > 0
			&& body.compare(body.size() - tail.size(), tail.size(), tail) == 0)
		{
			std::string		target = body.substr(0, body.size() - tail.size());
			if (!target.empty() && (target[0] == 'A') && (target.compare(0, 2, "A ") == 0 || target.compare(0, 3, "An ") == 0))
				target[0] = 'a';		// same mob as mid-sentence
			bool			npc = !Fight_IsPlayerName(target.c_str());
			target_pref_t	&pref = target_prefs[spell.name];
			if (!pref.seen)
			{
				// mez, slow and roots on mobs warn by voice; buffs on players just get bars
				pref.warn = npc && !spell.beneficial;
				target_dirty = true;
			}
			pref.seen++;
			target_timers.erase(std::remove_if(target_timers.begin(), target_timers.end(),
				[&](const target_timer_t &t) { return t.spell == spell.name && t.target == target; }), target_timers.end());
			target_timers.push_back({ spell.name, target, event.when, event.when + MyLength(spell), false, npc });
			my_cast.landed = event.when;
			return;
		}
	}

	auto	land = db.by_land.find(body);
	if (land != db.by_land.end())
	{
		std::string			caster;
		const spell_info_t	&spell = db.spells[PickSpell(land->second, event.when, &caster)];
		Pref(spell);
		int	length = Length(spell, caster);
		active_buffs.erase(std::remove_if(active_buffs.begin(), active_buffs.end(),
			[&](const active_buff_t &b) { return b.name == spell.name; }), active_buffs.end());
		active_buffs.push_back({ spell.name, spell.fade, event.when, length > 0 ? event.when + length : 0, false, caster });
		return;
	}

	auto	fade = db.by_fade.find(body);
	if (fade != db.by_fade.end())
	{
		for (size_t i = 0; i < active_buffs.size(); i++)
		{
			active_buff_t	&b = active_buffs[i];
			if (b.fade != body)
				continue;
			// it ran its course: remember how long it really lasts on you
			int			lasted = (int)(event.when - b.start);
			int			expected = b.end ? (int)(b.end - b.start) : 0;
			buff_pref_t	&pref = prefs[b.name];
			// focus effects stretch buffs well under 2.5x; longer means a
			// song or proc kept landing again and the fade came much later
			const int	data = Buffs_DataLength(b.name);
			bool		believable = lasted > 0 && expected > 0 && lasted >= expected / 2 && (data <= 0 || lasted <= data * 5 / 2);
			if (believable && !b.caster.empty())
			{
				int	&known = caster_lengths[CasterKey(b.name, b.caster)];
				if (known != lasted)
				{
					known = lasted;
					caster_dirty = true;
				}
			}
			else if (believable && lasted != pref.learned)
			{
				pref.learned = lasted;
				dirty = true;
			}
			active_buffs.erase(active_buffs.begin() + i);
			break;
		}
	}
}

void Buffs_Tick (bool speak)
{
	time_t	now = Buffs_Now();
	Buffs_ZoneTime(now);
	for (size_t i = 0; i < target_timers.size();)
	{
		target_timer_t	&t = target_timers[i];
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
		active_buff_t	&b = active_buffs[i];
		if (b.end && now >= b.end + 5)		// a little slack for the fade line to arrive
		{
			active_buffs.erase(active_buffs.begin() + i);
			continue;
		}
		const buff_pref_t	&pref = prefs[b.name];
		if (b.end && !b.warned && now < b.end && b.end - now <= cfg.buff_warn_seconds)
		{
			b.warned = true;
			if (speak && cfg.buff_alerts && pref.speak)
				Alerts_Test(b.name + " fading", b.name + " fading", "", 3);
		}
		i++;
	}
}
