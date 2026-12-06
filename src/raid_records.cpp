// raid_records.cpp -- fastest kills and top DPS per named mob. See raid_records.h.

#include "raid_records.h"
#include "files.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

int Record_Kill (raid_record_table_t *table, const std::string &mob, int seconds, time_t when,
	const std::string &top_who, double top_dps, raid_record_t *before)
{
	if (seconds < RECORD_MIN_SECONDS || mob.empty())
		return 0;
	raid_record_t &record = table->records[Str_Lower(mob)];
	if (record.name.empty())
		record.name = mob;
	if (record.last_when && when <= record.last_when)
		return 0;  // read again: already counted
	*before = record;
	int beaten = 0;
	if (!record.fastest || seconds < record.fastest)
	{
		if (record.kills)
			beaten |= RECORD_FASTEST;
		record.fastest = seconds;
		record.fastest_when = when;
	}
	if (!top_who.empty() && top_dps > record.top_dps)
	{
		if (record.kills)
			beaten |= RECORD_TOP_DPS;
		record.top_dps = top_dps;
		record.top_who = top_who;
		record.top_when = when;
	}
	record.kills++;
	record.last_when = when;
	table->dirty = true;
	return beaten;
}

const raid_record_t *Record_Find (const raid_record_table_t &table, const std::string &mob)
{
	auto found = table.records.find(Str_Lower(mob));
	return found == table.records.end() ? nullptr : &found->second;
}

// records.txt: mob, kills, fastest, fastest when, top dps, top who, top when,
// last when; tab separated
bool Record_Load (raid_record_table_t *table, const std::string &path)
{
	FILE *file = fopen(path.c_str(), "r");
	if (!file)
		return false;
	char line[640];
	while (fgets(line, sizeof(line), file))
	{
		line[strcspn(line, "\r\n")] = 0;
		// eqlp: split on tabs by hand; sscanf's \t would skip an empty "top who"
		std::vector<std::string> fields;
		for (const char *at = line;;)
		{
			const char *tab = strchr(at, '\t');
			fields.push_back(tab ? std::string(at, tab - at) : std::string(at));
			if (!tab)
				break;
			at = tab + 1;
		}
		if (fields.size() != 8 || fields[0].empty())
			continue;
		raid_record_t &record = table->records[Str_Lower(fields[0])];
		record = { fields[0], atoi(fields[1].c_str()), atoi(fields[2].c_str()), (time_t)atoll(fields[3].c_str()),
			atof(fields[4].c_str()), fields[5], (time_t)atoll(fields[6].c_str()), (time_t)atoll(fields[7].c_str()) };
	}
	fclose(file);
	table->dirty = false;
	return true;
}

bool Record_Save (raid_record_table_t *table, const std::string &path)
{
	bool ok = File_WriteAtomic(path, [&] (FILE *file)
		{
		for (const auto &[key, record] : table->records)
		{
			fprintf(file, "%s\t%d\t%d\t%lld\t%.1f\t%s\t%lld\t%lld\n", record.name.c_str(), record.kills, record.fastest,
				(long long)record.fastest_when, record.top_dps, record.top_who.c_str(), (long long)record.top_when,
				(long long)record.last_when);
		} });
	if (ok)
		table->dirty = false;
	return ok;
}
