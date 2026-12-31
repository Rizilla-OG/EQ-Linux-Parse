// buffs.cpp -- EQ's spell data, and the buffs and spells you've been seen using.
//
// eqlp: buff timers are triggers now, as in EQLogParser (src/buff_triggers.h
// makes them). This file loads the spell file, notes which buffs landed on
// you, which of your spells landed on others and which wore off them (the
// Buffs tab offers triggers for those), and marks your disciplines for the
// Replay tab. Choices made before triggers took over (buffs.txt,
// spells_on_others.txt, worn_off.txt) are read once, to make the first set.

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

namespace
{
const int CAST_MEMORY = 15;  // seconds a "begins casting" line can explain a landing
const int MIN_BAR = 60;  // shorter buffs got no bar by default (songs, procs)
const int MIN_SPOKEN = 600;  // buffs this long or longer warned by voice by default

spell_db_t db;
bool db_loaded;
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

void Buffs_Init (const std::string &log_path)
{
	recent_casts.clear();
	disc_marks.clear();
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
		Charm_SetSpells(db);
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

void Buffs_Line (const char *line, int len, const log_event_t &event)
{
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
	if (event.type == EV_DEATH)
		return;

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
	}
}

