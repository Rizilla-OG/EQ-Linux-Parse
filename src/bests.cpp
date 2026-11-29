// bests.cpp -- your best DPS on each named mob. See bests.h.

#include "bests.h"
#include "files.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

int Best_Kill (best_table_t *table, const std::string &name, double dps, int seconds, time_t when, double *old_best)
{
	if (seconds < BEST_MIN_SECONDS || dps <= 0 || name.empty())
		return 0;
	best_t	&best = table->bests[Str_Lower(name)];
	if (best.name.empty())
		best.name = name;
	if (best.last_when && when <= best.last_when)
		return 0;		// old lines read again
	*old_best = best.best;
	int		beaten = best.kills > 0 && dps > best.best ? 1 : 0;
	if (dps > best.best)
	{
		best.best = dps;
		best.best_when = when;
	}
	best.last = dps;
	best.last_when = when;
	best.kills++;
	table->dirty = true;
	return beaten;
}

const best_t *Best_Find (const best_table_t &table, const std::string &name)
{
	auto	found = table.bests.find(Str_Lower(name));
	return found == table.bests.end() ? nullptr : &found->second;
}

// bests.txt: name, best, best when, last, last when, kills; tab separated
bool Best_Load (best_table_t *table, const std::string &path)
{
	FILE	*file = fopen(path.c_str(), "r");
	if (!file)
		return false;
	char	line[512];
	while (fgets(line, sizeof(line), file))
	{
		line[strcspn(line, "\r\n")] = 0;
		char	name[256];
		double	best, last;
		long long	best_when, last_when;
		int		kills;
		if (sscanf(line, "%255[^\t]\t%lf\t%lld\t%lf\t%lld\t%d", name, &best, &best_when, &last, &last_when, &kills) != 6)
			continue;
		best_t	&entry = table->bests[Str_Lower(name)];
		entry = { name, best, (time_t)best_when, last, kills, (time_t)last_when };
	}
	fclose(file);
	table->dirty = false;
	return true;
}

bool Best_Save (best_table_t *table, const std::string &path)
{
	bool	ok = File_WriteAtomic(path, [&](FILE *file)
	{
		for (const auto &[key, best] : table->bests)
		{
			fprintf(file, "%s\t%.1f\t%lld\t%.1f\t%lld\t%d\n", best.name.c_str(), best.best, (long long)best.best_when,
				best.last, (long long)best.last_when, best.kills);
		}
	});
	if (ok)
		table->dirty = false;
	return ok;
}
