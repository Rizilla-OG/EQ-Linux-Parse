// autocast.cpp -- automatic alerts for named mobs' spells, no trigger needed.
//
// Every "<named mob> begins casting <spell>." line teaches it how often that
// mob casts that spell: the gaps between casts (from the whole log, backlog
// included) give an interval, the lower quartile of the recent gaps so the
// bar runs out a little before the earliest likely cast. Live casts are
// shown and spoken, and when the spell comes at a steady pace a "next cast"
// bar starts with a warning 5 s before it runs out. Spells with no steady
// pace get no bar, and if they also come often they're shown but not spoken.
//
// "Named" means not "a"/"an" trash and not a player or pet. Lines one of the
// user's own triggers already fired on stay quiet here (but still teach).
// Mutes, fixed timers and the last learned timer are kept in mob_spells.txt.

#include "app.h"
#include "files.h"
#include "trigger.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>

std::vector<auto_timer_t>	auto_timers;

namespace
{
const int		MIN_GAP = 4;		// casts closer than this are two mobs, not one recast
const int		MAX_GAP = 300;		// longer means the fight paused or reset
const size_t	KEEP_GAPS = 12;
const float		WARN_SECONDS = 5;
const int		MIN_TIMER = 8;		// shorter regular spells get no bar
const int		QUIET_UNDER = 25;	// irregular spells cast this often are shown, not spoken

std::map<std::string, mob_spell_t>	mob_spells;		// "mob\tspell" -> what we know
bool								dirty;

std::string Key (const std::string &mob, const std::string &spell)	{ return mob + "\t" + spell; }
std::string FilePath ()	{ return Cfg_Dir() + "/mob_spells.txt"; }

// lower quartile of the gaps: the bar runs out a little before the
// earliest likely cast. 0 until the spell is regular (see Regular).
int Interval (const std::vector<int> &gaps);

// a spell is regular when its middle half of gaps sits close together:
// Seru's 45-52 s is, Asystole's 4-45 s isn't
bool Regular (const std::vector<int> &gaps, int *low, int *middle)
{
	if (gaps.size() < 3)
		return false;
	std::vector<int>	sorted = gaps;
	std::sort(sorted.begin(), sorted.end());
	int	lq = sorted[sorted.size() / 4];
	int	uq = sorted[(sorted.size() * 3) / 4];
	*low = lq;
	*middle = sorted[sorted.size() / 2];
	return lq >= MIN_TIMER && uq - lq <= std::max(4, (int)(lq * 0.35f));
}

int Interval (const std::vector<int> &gaps)
{
	int	low, middle;
	return Regular(gaps, &low, &middle) ? low : 0;
}

bool IsNamedMob (const char *name)
{
	if (!name[0] || Fight_IsPlayerName(name))
		return false;
	if (!strncmp(name, "a ", 2) || !strncmp(name, "an ", 3) || strstr(name, "`s "))
		return false;
	return true;
}
}

int MobSpell_Interval (const mob_spell_t &mob_spell)
{
	if (mob_spell.fixed_interval > 0)
		return mob_spell.fixed_interval;
	int	learned = Interval(mob_spell.gaps);
	return learned > 0 ? learned : mob_spell.saved_interval;
}

int MobSpell_Learned (const mob_spell_t &mob_spell)
{
	return Interval(mob_spell.gaps);
}

bool MobSpell_Irregular (const mob_spell_t &mob_spell)
{
	int	low, middle;
	return mob_spell.gaps.size() >= 3 && !Regular(mob_spell.gaps, &low, &middle);
}

std::map<std::string, mob_spell_t> &MobSpells ()
{
	return mob_spells;
}

// mob_spells.txt: mob \t spell \t muted \t fixed seconds \t learned seconds.
// Gaps are not saved: the log is read again at start and they'd count twice.
void AutoCast_Load ()
{
	FILE	*file = fopen(FilePath().c_str(), "r");
	if (!file)
		return;
	char	line[1024];
	while (fgets(line, sizeof(line), file))
	{
		line[strcspn(line, "\r\n")] = 0;
		char	*field[5] = { line };
		int		n = 1;
		for (char *p = line; *p && n < 5; p++)
		{
			if (*p == '\t')
			{
				*p = 0;
				field[n++] = p + 1;
			}
		}
		if (n < 5)
			continue;
		mob_spell_t	&mob_spell = mob_spells[Key(field[0], field[1])];
		mob_spell.mob = field[0];
		mob_spell.spell = field[1];
		mob_spell.muted = atoi(field[2]) != 0;
		mob_spell.fixed_interval = atoi(field[3]);
		mob_spell.saved_interval = atoi(field[4]);
	}
	fclose(file);
}

void AutoCast_Save ()
{
	if (!dirty)
		return;
	bool	saved = File_WriteAtomic(FilePath(), [](FILE *file)
	{
		for (auto &[key, mob_spell] : mob_spells)
		{
			int	learned = Interval(mob_spell.gaps);
			fprintf(file, "%s\t%s\t%d\t%d\t%d\n", mob_spell.mob.c_str(), mob_spell.spell.c_str(), mob_spell.muted ? 1 : 0,
				mob_spell.fixed_interval, learned > 0 ? learned : mob_spell.saved_interval);
		}
	});
	if (saved)
		dirty = false;
}

void AutoCast_SetDirty ()
{
	dirty = true;
}

void AutoCast_Line (const log_event_t &event, bool live, bool trigger_fired, uint64_t now_ms)
{
	if (event.type != EV_CAST || !IsNamedMob(event.source))
		return;

	// learn the gap since this mob last started this spell
	mob_spell_t	&mob_spell = mob_spells[Key(event.source, event.spell)];
	if (mob_spell.mob.empty())
	{
		mob_spell.mob = event.source;
		mob_spell.spell = event.spell;
	}
	if (mob_spell.last_cast)
	{
		int	gap = (int)(event.when - mob_spell.last_cast);
		if (gap >= MIN_GAP && gap <= MAX_GAP)
		{
			mob_spell.gaps.push_back(gap);
			if (mob_spell.gaps.size() > KEEP_GAPS)
				mob_spell.gaps.erase(mob_spell.gaps.begin());
		}
	}
	mob_spell.last_cast = event.when;
	mob_spell.casts++;
	dirty = true;

	if (!live || !cfg.auto_cast || mob_spell.muted || trigger_fired)
		return;

	// irregular spells that come often are shown but not spoken
	int		low = 0, middle = 0;
	bool	regular = Regular(mob_spell.gaps, &low, &middle);
	bool	spammy = !regular && mob_spell.gaps.size() >= 3 && middle < QUIET_UNDER;
	Alerts_Test(mob_spell.mob + ": " + mob_spell.spell, spammy ? "" : mob_spell.spell, "", 3);

	int	interval = MobSpell_Interval(mob_spell);
	if (interval <= 0)
		return;
	std::string	name = mob_spell.mob + ": " + mob_spell.spell;
	auto_timers.erase(std::remove_if(auto_timers.begin(), auto_timers.end(),
		[&](const auto_timer_t &t) { return t.name == name; }), auto_timers.end());
	auto_timers.push_back({ name, mob_spell.spell, now_ms, now_ms + (uint64_t)interval * 1000, false });
}

void AutoCast_Tick (uint64_t now_ms)
{
	for (size_t i = 0; i < auto_timers.size();)
	{
		auto_timer_t	&t = auto_timers[i];
		if (!t.warned && now_ms + (uint64_t)(WARN_SECONDS * 1000) >= t.end_ms)
		{
			t.warned = true;
			Alerts_Test("", t.spell + " soon", "", 3);
		}
		if (now_ms >= t.end_ms)
		{
			auto_timers.erase(auto_timers.begin() + i);
			continue;
		}
		i++;
	}
}

float AutoCast_WarnSeconds ()
{
	return WARN_SECONDS;
}
