// spawns.cpp -- mob respawn timers, learned from the log. See spawns.h.

#include "spawns.h"
#include "files.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

std::string Spawn_Key (const std::string &zone, const std::string &name)
{
	return Str_Lower(zone) + "|" + Str_Lower(name);
}

spawn_t *Spawn_Kill (spawn_table_t *table, const std::string &zone, const std::string &name, time_t when)
{
	spawn_t	&spawn = table->spawns[Spawn_Key(zone, name)];
	if (spawn.name.empty())
	{
		spawn.zone = zone;
		spawn.name = name;
	}
	if (spawn.last_kill && when <= spawn.last_kill)
		return &spawn;		// old lines read again

	long	gap = spawn.last_kill ? (long)(when - spawn.last_kill) : 0;
	if (!spawn.by_hand && gap >= SPAWN_MIN_GAP && gap <= SPAWN_MAX_GAP)
	{
		// the shortest gap is closest to the true respawn: a kill always comes
		// some time after the spawn. Rounded down to 10 s.
		long	learned = gap / 10 * 10;
		if (!spawn.respawn || learned < spawn.respawn)
			spawn.respawn = (int)learned;
	}
	spawn.last_kill = when;
	spawn.kills++;
	table->dirty = true;
	return &spawn;
}

bool Spawn_Left (const spawn_t &spawn, time_t now, long *left)
{
	if (!spawn.respawn || !spawn.last_kill)
		return false;
	*left = (long)(spawn.last_kill + spawn.respawn - now);
	return true;
}

int Spawn_ParseTime (const std::string &text)
{
	int		parts[3] = { 0, 0, 0 }, count = 0;
	bool	seconds_only = false;
	for (const char *cursor = text.c_str(); *cursor && count < 3;)
	{
		if (*cursor == ' ')
		{
			cursor++;
			continue;
		}
		char	*end;
		long	value = strtol(cursor, &end, 10);
		if (end == cursor || value < 0)
			return 0;
		parts[count++] = (int)value;
		cursor = end;
		if (*cursor == 's' || *cursor == 'S')
		{
			seconds_only = count == 1;
			cursor++;
		}
		else if (*cursor == 'm' || *cursor == 'M')
			cursor++;
		if (*cursor == ':')
			cursor++;
		else if (*cursor && *cursor != ' ')
			return 0;
	}
	if (count == 1)
		return seconds_only ? parts[0] : parts[0] * 60;
	if (count == 2)
		return parts[0] * 60 + parts[1];
	return parts[0] * 3600 + parts[1] * 60 + parts[2];
}

std::string Spawn_FormatTime (long seconds)
{
	char	text[32];
	long	when = seconds < 0 ? -seconds : seconds;
	if (when >= 3600)
		snprintf(text, sizeof(text), "%ld:%02ld:%02ld", when / 3600, when / 60 % 60, when % 60);
	else
		snprintf(text, sizeof(text), "%ld:%02ld", when / 60, when % 60);
	return text;
}

// spawns.txt: one per line, tab separated: zone, name, respawn, by hand, last kill, kills
bool Spawn_Load (spawn_table_t *table, const std::string &path)
{
	FILE	*file = fopen(path.c_str(), "r");
	if (!file)
		return false;
	char	line[1024];
	while (fgets(line, sizeof(line), file))
	{
		line[strcspn(line, "\r\n")] = 0;
		char	*fields[6];
		int		count = 0;
		for (char *cursor = line; count < 6;)
		{
			fields[count++] = cursor;
			char	*tab = strchr(cursor, '\t');
			if (!tab)
				break;
			*tab = 0;
			cursor = tab + 1;
		}
		if (count < 6 || !fields[0][0] || !fields[1][0])
			continue;
		spawn_t	spawn;
		spawn.zone = fields[0];
		spawn.name = fields[1];
		spawn.respawn = atoi(fields[2]);
		spawn.by_hand = atoi(fields[3]) != 0;
		spawn.last_kill = (time_t)atoll(fields[4]);
		spawn.kills = atoi(fields[5]);
		table->spawns[Spawn_Key(spawn.zone, spawn.name)] = spawn;
	}
	fclose(file);
	table->dirty = false;
	return true;
}

bool Spawn_Save (spawn_table_t *table, const std::string &path)
{
	bool	ok = File_WriteAtomic(path, [&](FILE *file)
	{
		for (const auto &[key, spawn] : table->spawns)
		{
			fprintf(file, "%s\t%s\t%d\t%d\t%lld\t%d\n", spawn.zone.c_str(), spawn.name.c_str(), spawn.respawn,
				spawn.by_hand ? 1 : 0, (long long)spawn.last_kill, spawn.kills);
		}
	});
	if (ok)
		table->dirty = false;
	return ok;
}
