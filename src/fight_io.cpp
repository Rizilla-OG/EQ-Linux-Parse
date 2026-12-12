// fight_io.cpp -- fights to and from text, see fight_io.h.

#include "fight_io.h"

#include <cstdlib>
#include <cstring>

namespace
{
void WriteAbilities (FILE *file, char kind, const std::string &who, const std::unordered_map<std::string, ability_stats_t> &abilities)
{
	for (auto &[ability_name, ability] : abilities)
	{
		fprintf(file, "%c\t%s\t%s\t%lld\t%d\t%d\t%d\n", kind, who.c_str(), ability_name.c_str(),
			(long long)ability.total, ability.count, ability.crits, ability.max);
	}
}

// splits line at tabs in place; returns how many fields
int SplitTabs (char *line, char **fields, int most)
{
	int field_count = 0;
	fields[field_count++] = line;
	for (char *cursor = line; *cursor && field_count < most; cursor++)
	{
		if (*cursor == '\t')
		{
			*cursor = 0;
			fields[field_count++] = cursor + 1;
		}
	}
	return field_count;
}

// fields one "P" line holds: tag, name, 16 numbers and words, the avoids, 4 more
const int PERSON_FIELDS = 18 + MISS_ABSORB + 1 + 4;

// one "P" line into its combatant; false when it's cut short
bool ReadPerson (char **fields, int field_count, fight_t *fight)
{
	if (field_count < PERSON_FIELDS)
		return false;
	combatant_t &person = fight->people[fields[1]];
	int at = 2;
	person.is_npc = atoi(fields[at++]) != 0;
	person.first_active = (time_t)atoll(fields[at++]);
	person.last_active = (time_t)atoll(fields[at++]);
	person.dmg_melee = atoll(fields[at++]);
	person.dmg_nuke = atoll(fields[at++]);
	person.dmg_dot = atoll(fields[at++]);
	person.dmg_ds = atoll(fields[at++]);
	person.hits = atoi(fields[at++]);
	person.swings_missed = atoi(fields[at++]);
	person.crits = atoi(fields[at++]);
	person.max_hit = atoi(fields[at++]);
	person.max_hit_with = fields[at++];
	person.taken_melee = atoll(fields[at++]);
	person.taken_spell = atoll(fields[at++]);
	person.hits_taken = atoi(fields[at++]);
	person.resisted = atoi(fields[at++]);
	for (int kind = 0; kind <= MISS_ABSORB; kind++)
		person.avoided[kind] = atoi(fields[at++]);
	person.heal_out = atoll(fields[at++]);
	person.overheal_out = atoll(fields[at++]);
	person.heal_in = atoll(fields[at++]);
	person.deaths = atoi(fields[at++]);
	// newer files: melee seconds, too far, can't see (older ones stop here)
	if (field_count >= PERSON_FIELDS + 3)
	{
		person.melee_seconds = atoi(fields[at++]);
		person.too_far = atoi(fields[at++]);
		person.no_sight = atoi(fields[at++]);
	}
	// newer still: first and last damage out
	if (field_count >= PERSON_FIELDS + 5)
	{
		person.first_damage = (time_t)atoll(fields[at++]);
		person.last_damage = (time_t)atoll(fields[at++]);
	}
	// and the Harm Touch / Mana Burn / Life Burn counts
	if (field_count >= PERSON_FIELDS + 5 + NUM_SPECIALS)
	{
		for (int special = 0; special < NUM_SPECIALS; special++)
			person.specials[special] = atoi(fields[at++]);
	}
	// and hits and damage by tag
	if (field_count >= PERSON_FIELDS + 5 + NUM_SPECIALS + 2 * NUM_HIT_TAGS)
	{
		for (int bit = 0; bit < NUM_HIT_TAGS; bit++)
		{
			person.tag_hits[bit] = atoi(fields[at++]);
			person.tag_damage[bit] = atoll(fields[at++]);
		}
	}
	// and failed feign deaths
	if (field_count >= PERSON_FIELDS + 5 + NUM_SPECIALS + 2 * NUM_HIT_TAGS + 1)
		person.feign_fails = atoi(fields[at++]);
	// and broken mezzes
	if (field_count >= PERSON_FIELDS + 5 + NUM_SPECIALS + 2 * NUM_HIT_TAGS + 2)
		person.mez_breaks = atoi(fields[at++]);
	return true;
}

// one "D" or "H" line into the combatant's damage or heal abilities
bool ReadAbility (char **fields, int field_count, fight_t *fight, bool heal)
{
	if (field_count < 7)
		return false;
	combatant_t &person = fight->people[fields[1]];
	ability_stats_t &ability = heal ? person.heals_by[fields[2]] : person.damage_by[fields[2]];
	ability.total = atoll(fields[3]);
	ability.count = atoi(fields[4]);
	ability.crits = atoi(fields[5]);
	ability.max = atoi(fields[6]);
	return true;
}
}

void Fight_Write (FILE *file, const fight_t &fight)
{
	fprintf(file, "F\t%lld\t%lld\t%d\t%s\n", (long long)fight.start, (long long)fight.end, fight.killed ? 1 : 0, fight.name.c_str());
	for (auto &[name, person] : fight.people)
	{
		fprintf(file, "P\t%s\t%d\t%lld\t%lld\t%lld\t%lld\t%lld\t%lld\t%d\t%d\t%d\t%d\t%s\t%lld\t%lld\t%d\t%d",
			name.c_str(), person.is_npc ? 1 : 0, (long long)person.first_active, (long long)person.last_active,
			(long long)person.dmg_melee, (long long)person.dmg_nuke, (long long)person.dmg_dot, (long long)person.dmg_ds,
			person.hits, person.swings_missed, person.crits, person.max_hit, person.max_hit_with.c_str(),
			(long long)person.taken_melee, (long long)person.taken_spell, person.hits_taken, person.resisted);
		for (int kind = 0; kind <= MISS_ABSORB; kind++)
			fprintf(file, "\t%d", person.avoided[kind]);
		fprintf(file, "\t%lld\t%lld\t%lld\t%d\t%d\t%d\t%d\t%lld\t%lld", (long long)person.heal_out, (long long)person.overheal_out,
			(long long)person.heal_in, person.deaths, person.melee_seconds, person.too_far, person.no_sight,
			(long long)person.first_damage, (long long)person.last_damage);
		for (int special = 0; special < NUM_SPECIALS; special++)
			fprintf(file, "\t%d", person.specials[special]);
		for (int bit = 0; bit < NUM_HIT_TAGS; bit++)
			fprintf(file, "\t%d\t%lld", person.tag_hits[bit], (long long)person.tag_damage[bit]);
		fprintf(file, "\t%d\t%d\n", person.feign_fails, person.mez_breaks);
		WriteAbilities(file, 'D', name, person.damage_by);
		WriteAbilities(file, 'H', name, person.heals_by);
	}
	fprintf(file, "E\n");
}

// A block cut short (the app died mid-write) is skipped whole: a new "F"
// before the "E" starts over, and a damaged line drops the block up to
// its "E", so one bad fight never hides or mixes into the ones after it.
bool Fight_Read (FILE *file, fight_t *fight)
{
	*fight = fight_t();
	char line[2048];
	char *fields[80];
	bool started = false;  // inside a block
	bool broken = false;  // that block had a bad line
	while (fgets(line, sizeof(line), file))
	{
		line[strcspn(line, "\r\n")] = 0;
		int field_count = SplitTabs(line, fields, 80);
		switch (line[0])
		{
		case 'F':
			*fight = fight_t();
			started = field_count >= 5;
			broken = !started;
			if (started)
			{
				fight->start = (time_t)atoll(fields[1]);
				fight->end = (time_t)atoll(fields[2]);
				fight->killed = atoi(fields[3]) != 0;
				fight->name = fields[4];
			}
			break;

		case 'P':
			if (started && !broken && !ReadPerson(fields, field_count, fight))
				broken = true;
			break;

		case 'D':
		case 'H':
			if (started && !broken && !ReadAbility(fields, field_count, fight, line[0] == 'H'))
				broken = true;
			break;

		case 'E':
			if (started && !broken)
				return true;
			*fight = fight_t();
			started = broken = false;
			break;

		default:
			break;
		}
	}
	return false;
}
