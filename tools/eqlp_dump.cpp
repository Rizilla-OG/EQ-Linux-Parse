// eqlp_dump.cpp -- parses a whole log and prints every fight, for testing.
//
// eqlp_dump <eqlog_Name_server.txt> [--min K]  (skip fights under K total damage, default 50000)
//         [--unparsed N]                     (print N damage-looking lines the parser missed)
//         [--player Name]                    (who "You" is, when the file name does not say)

#include "../src/eq_log.h"
#include "../src/fight.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>

namespace
{
void PrintFight (const fight_t &fight)
{
	int64_t	total = 0;
	for (auto &[name, person] : fight.people)
	{
		if (!person.is_npc)
			total += fight.DamageOut(person);
	}

	time_t	start = fight.start;
	char	when[32];
	tm		date;
	gmtime_r(&start, &date);
	strftime(when, sizeof(when), "%H:%M:%S", &date);
	printf("\n== %s%s  %s  %ds  %lld dmg  %.0f raid dps\n", fight.name.c_str(), fight.killed ? " (killed)" : "",
		when, fight.Seconds(), (long long)total, (double)total / fight.Seconds());

	std::vector<std::pair<std::string, const combatant_t *>>	players;
	for (auto &[name, person] : fight.people)
	{
		if (!person.is_npc)
			players.push_back({ name, &person });
	}

	// damage
	std::sort(players.begin(), players.end(), [&](const auto &a, const auto &b) { return fight.DamageOut(*a.second) > fight.DamageOut(*b.second); });
	printf("  %-16s %9s %6s %5s  %8s %8s %8s %7s  %5s %s\n", "DPS", "total", "dps", "%", "melee", "nuke", "dot", "ds", "crit", "max");
	for (int i = 0; i < (int)players.size() && i < 80; i++)
	{
		const combatant_t	&person = *players[i].second;
		int64_t				out = fight.DamageOut(person);
		if (!out)
			break;
		printf("  %-16s %9lld %6.0f %4.1f%%  %8lld %8lld %8lld %7lld  %5d %d (%s)\n", players[i].first.c_str(), (long long)out,
			(double)out / fight.Seconds(), 100.0 * out / (total ? total : 1), (long long)person.dmg_melee, (long long)person.dmg_nuke,
			(long long)person.dmg_dot, (long long)person.dmg_ds, person.crits, person.max_hit, person.max_hit_with.c_str());
	}

	// healing
	std::sort(players.begin(), players.end(), [](const auto &a, const auto &b) { return a.second->heal_out > b.second->heal_out; });
	if (!players.empty() && players[0].second->heal_out)
	{
		printf("  %-16s %9s %6s %9s\n", "HEALS", "total", "hps", "overheal");
		for (int i = 0; i < (int)players.size() && i < 6 && players[i].second->heal_out; i++)
		{
			const combatant_t	&person = *players[i].second;
			printf("  %-16s %9lld %6.0f %9lld\n", players[i].first.c_str(), (long long)person.heal_out,
				(double)person.heal_out / fight.Seconds(), (long long)person.overheal_out);
		}
	}

	// tanking
	std::sort(players.begin(), players.end(), [](const auto &a, const auto &b)
		{ return a.second->taken_melee + a.second->taken_spell > b.second->taken_melee + b.second->taken_spell; });
	printf("  %-16s %9s %8s %5s %5s %5s %5s %5s %5s %5s\n", "TANK", "taken", "melee", "hits", "miss", "parry", "dodge", "ripo", "block", "died");
	for (int i = 0; i < (int)players.size() && i < 5; i++)
	{
		const combatant_t	&person = *players[i].second;
		if (!person.taken_melee && !person.taken_spell)
			break;
		printf("  %-16s %9lld %8lld %5d %5d %5d %5d %5d %5d %5d\n", players[i].first.c_str(),
			(long long)(person.taken_melee + person.taken_spell), (long long)person.taken_melee, person.hits_taken, person.avoided[MISS_MISS],
			person.avoided[MISS_PARRY], person.avoided[MISS_DODGE], person.avoided[MISS_RIPOSTE], person.avoided[MISS_BLOCK], person.deaths);
	}
}
}

int main (int argc, char **argv)
{
	if (argc < 2)
	{
		fprintf(stderr, "usage: eqlp_dump <eqlog_Name_server.txt> [--min K] [--unparsed N]\n");
		return 1;
	}

	long	min_damage = 50000;
	int		show_unparsed = 0;
	char	player[LOG_NAME_LEN];
	if (Log_PlayerFromPath(argv[1], player, sizeof(player)))
		Log_SetPlayer(player);
	for (int i = 2; i + 1 < argc; i += 2)
	{
		if (!strcmp(argv[i], "--min"))
			min_damage = atol(argv[i + 1]);
		else if (!strcmp(argv[i], "--unparsed"))
			show_unparsed = atoi(argv[i + 1]);
		else if (!strcmp(argv[i], "--player"))
			Log_SetPlayer(argv[i + 1]);
	}

	FILE	*file = fopen(argv[1], "rb");
	if (!file)
	{
		perror(argv[1]);
		return 1;
	}

	fight_log_t	log;
	Fight_Init(&log);

	// pet owners the app has learned (read only: this tool never writes them)
	const char	*home = getenv("HOME");
	std::string	config_dir = std::string(home ? home : ".") + "/.config/eq-linux-parse";
	std::string	pets_path = config_dir + "/pets.txt";
	Fight_LoadPets(&log.pets, pets_path.c_str());

	char		line[1024];
	long		lines = 0, events = 0, missed = 0;
	log_event_t	event;
	while (fgets(line, sizeof(line), file))
	{
		lines++;
		if (!Log_ParseLine(line, (int)strlen(line), &event))
			continue;
		if (event.type != EV_NONE)
			events++;
		// damage words in a line we skipped means a shape we do not know yet
		else if (strstr(line, " damage") || strstr(line, " healed "))
		{
			if (missed++ < show_unparsed)
				printf("unparsed: %s", line);
		}
		Fight_Feed(&log, &event);
	}
	Fight_Tick(&log, 0, true);
	fclose(file);


	int	shown = 0;
	for (const fight_t &raw : log.done)
	{
		fight_t	fight = Fight_FoldPets(raw, log.pets);
		int64_t	total = 0;
		for (auto &[name, person] : fight.people)
		{
			if (!person.is_npc)
				total += fight.DamageOut(person);
		}
		if (total < min_damage)
			continue;
		PrintFight(fight);
		shown++;
	}

	printf("\n%ld lines, %ld events, %ld damage/heal lines unparsed, %zu fights (%d shown), %zu pets known\n",
		lines, events, missed, log.done.size(), shown, log.pets.size());
	return 0;
}
