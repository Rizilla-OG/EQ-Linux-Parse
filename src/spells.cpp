// spells.cpp -- reads spells_us.txt and spells_us_str.txt, see spells.h.
//
// spells_us.txt is ~35 MB, so lines are split by hand and only the fields
// we use are kept. Every spell is kept for its class mask; only ones that
// last go into the landing and fading lookups.

#include "spells.h"
#include "files.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace
{
// pointers to the first `want` '^' separated fields of line (cut in place)
int Split (char *line, char **fields, int want)
{
	int n = 0;
	fields[n++] = line;
	for (char *p = line; *p && n < want; p++)
	{
		if (*p == '^')
		{
			*p = 0;
			fields[n++] = p + 1;
		}
	}
	return n;
}

void TrimEnd (char *s)
{
	size_t len = strlen(s);
	while (len && (s[len - 1] == '\n' || s[len - 1] == '\r'))
		s[--len] = 0;
}

constexpr int CHARM_EFFECT = 22;

// does the last field ("1|22|16|0|100|51$2|10|...") have this effect? tail = the line from some field on
bool HasEffect (const char *tail, int effect)
{
	const char *slot = strrchr(tail, '^');
	while (slot)
	{
		slot = strchr(slot + 1, '|');  // past the slot's number
		if (slot && atoi(slot + 1) == effect)
			return true;
		slot = slot ? strchr(slot, '$') : nullptr;
	}
	return false;
}

// duration in seconds from formula and its tick cap. Formula 50 and up
// (and 3600 / 3800 style specials) last until removed.
int Seconds (int formula, int ticks)
{
	if (formula == 0 && ticks == 0)
		return 0;
	if (formula >= 50 && ticks == 0)
		return -1;
	return ticks * 6;
}
}

std::string Spells_EqDirFromLog (const std::string &log_path)
{
	size_t slash = log_path.rfind('/');
	if (slash == std::string::npos)
		return ".";
	std::string dir = log_path.substr(0, slash);  // .../Logs
	slash = dir.rfind('/');
	return slash == std::string::npos ? "." : dir.substr(0, slash);
}

bool Spells_Load (spell_db_t *db, const std::string &eq_dir)
{
	*db = spell_db_t();

	FILE *file = fopen((eq_dir + "/spells_us.txt").c_str(), "r");
	if (!file)
		return false;

	std::unordered_map<int, int> index_of;  // spell id -> index in spells
	static char line[8192];
	char *field[52];
	while (fgets(line, sizeof(line), file))
	{
		if (Split(line, field, 52) < 52)
			continue;
		int seconds = Seconds(atoi(field[11]), atoi(field[12]));
		uint16_t mask = 0;
		for (int c = 0; c < 16; c++)
		{
			if (atoi(field[36 + c]) < 255)
				mask |= 1 << c;
		}
		// instant spells are kept only for class guessing: no duration, no texts
		spell_info_t spell;
		spell.id = atoi(field[0]);
		spell.name = field[1];
		spell.seconds = seconds;
		spell.beneficial = atoi(field[28]) != 0;
		spell.self_only = atoi(field[30]) == 6;
		spell.resist = (uint8_t)std::min(std::max(atoi(field[29]) + 1, 1), 10);  // resist_type_t
		spell.recast_ms = atoi(field[10]);
		spell.cast_ms = atoi(field[8]);
		spell.charm = HasEffect(field[51], CHARM_EFFECT);
		spell.class_mask = mask;
		index_of[spell.id] = (int)db->spells.size();
		db->spells.push_back(std::move(spell));
	}
	fclose(file);

	file = fopen((eq_dir + "/spells_us_str.txt").c_str(), "r");
	if (file)
	{
		while (fgets(line, sizeof(line), file))
		{
			TrimEnd(line);
			if (line[0] == '#' || Split(line, field, 6) < 6)
				continue;
			auto it = index_of.find(atoi(field[0]));
			if (it == index_of.end())
				continue;
			spell_info_t &spell = db->spells[it->second];
			spell.land_you = field[3];
			spell.land_other = field[4];
			char *end = strchr(field[5], '^');  // the last field keeps a trailing '^'
			if (end)
				*end = 0;
			spell.fade = field[5];
		}
		fclose(file);
	}

	for (int i = 0; i < (int)db->spells.size(); i++)
	{
		const spell_info_t &spell = db->spells[i];
		if (spell.seconds != 0 && !spell.land_you.empty())
			db->by_land[spell.land_you].push_back(i);
		if (spell.seconds != 0 && !spell.fade.empty())
			db->by_fade[spell.fade].push_back(i);
		db->by_name[Str_Lower(spell.name)].push_back(i);
	}
	return true;
}
