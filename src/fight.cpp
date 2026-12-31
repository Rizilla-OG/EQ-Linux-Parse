// fight.cpp -- fight splitting and per-person totals, see fight.h.

#include "fight.h"
#include "damage_kind.h"
#include "files.h"
#include "names.h"

#include <algorithm>
#include <numeric>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <unordered_set>

namespace
{
bool IsDamage (event_type_t type)
{
	return type == EV_MELEE || type == EV_NUKE || type == EV_DOT || type == EV_DS;
}

void AddAbility (std::unordered_map<std::string, ability_stats_t> &map, const std::string &what, int amount, bool crit)
{
	ability_stats_t &ability = map[what.empty() ? "unknown" : what];
	ability.total += amount;
	ability.count++;
	if (crit)
		ability.crits++;
	if (amount > ability.max)
		ability.max = amount;
}

// a swing of their own (hit or miss): counts toward their melee time
void MarkSwing (combatant_t &person, time_t when)
{
	if (person.last_swing && when >= person.last_swing && when - person.last_swing <= MELEE_GAP)
		person.melee_seconds += (int32_t)(when - person.last_swing);
	else if (when != person.last_swing)
		person.melee_seconds += 1;
	person.last_swing = when;
}

void MarkActive (combatant_t &person, time_t when)
{
	if (!person.first_active)
		person.first_active = when;
	person.last_active = when;
}

combatant_t &Person (fight_t &fight, const std::string &name)
{
	combatant_t &person = fight.people[name];
	// a warder or a charmed mob is on its owner's side
	person.is_npc = !Fight_IsPlayerName(name.c_str()) && !Fight_IsPlayerName(Fight_OwnerOf(name.c_str()).c_str());
	return person;
}

bool IsCorpse (const std::string &name)
{
	static const char suffix[] = "'s corpse";
	return name.size() > sizeof(suffix) && name.compare(name.size() - sizeof(suffix) + 1, std::string::npos, suffix) == 0;
}

// eqlp: "by Xerkizh The Creator's corpse": a DoT still ticking after its caster died counts for the caster
std::string WithoutCorpse (const std::string &name)
{
	return IsCorpse(name) ? name.substr(0, name.size() - 9) : name;
}

// a pet row's outgoing side (damage, heals) goes to its owner; what it took stays on its own row
void SplitPet (const combatant_t &pet, combatant_t *out, combatant_t *in)
{
	*out = pet;
	out->taken_melee = out->taken_spell = 0;
	out->hits_taken = out->resisted = out->deaths = 0;
	out->heal_in = 0;
	out->melee_seconds = out->too_far = out->no_sight = 0;  // the owner's own swinging, not the pet's
	std::fill(std::begin(out->avoided), std::end(out->avoided), 0);
	*in = combatant_t();
	in->taken_melee = pet.taken_melee;
	in->taken_spell = pet.taken_spell;
	in->hits_taken = pet.hits_taken;
	in->resisted = pet.resisted;
	in->deaths = pet.deaths;
	in->heal_in = pet.heal_in;
	std::copy(std::begin(pet.avoided), std::end(pet.avoided), std::begin(in->avoided));
}

// keeps one event, counted in the fight with this serial
void Record (fight_log_t *log, uint32_t serial, const log_event_t *event, const std::string &source, const std::string &target)
{
	record_store_t &store = log->records;
	event_record_t record;
	record.when = event->when;
	record.fight = serial;
	record.source = store.Id(source);
	record.target = store.Id(target);
	record.spell = store.Id(event->spell);
	record.amount = event->amount;
	record.full = event->full;
	record.type = event->type;
	record.miss = event->miss;
	record.flags = event->flags;
	record.resist = event->resist;
	store.events.push_back(record);
}

// the open fight for this NPC, opened when there is none
fight_t &OpenFor (fight_log_t *log, const std::string &npc, time_t when)
{
	for (size_t i = 0; i < log->open.size(); i++)
	{
		if (log->open[i].name == npc)
		{
			log->last_active = (int)i;
			return log->open[i];
		}
	}
	fight_t fight;
	fight.name = npc;
	fight.serial = log->next_serial++;
	fight.start = when;
	fight.end = when;
	// eqlp: mez breaks on this mob from just before it was hit
	const time_t MEZ_BREAK_WAIT = 6;
	auto &pending = log->pending_mez_breaks;
	for (auto mez = pending.begin(); mez != pending.end();)
	{
		if (mez->mob == npc && when - mez->when <= MEZ_BREAK_WAIT)
		{
			Person(fight, mez->breaker).mez_breaks++;
			mez = pending.erase(mez);
		}
		else
			++mez;
	}
	log->open.push_back(std::move(fight));
	log->last_active = (int)log->open.size() - 1;
	return log->open.back();
}

void CloseAt (fight_log_t *log, size_t i)
{
	log->done.push_back(std::move(log->open[i]));
	log->open.erase(log->open.begin() + i);
	if (log->last_active == (int)i)
		log->last_active = -1;
	else if (log->last_active > (int)i)
		log->last_active--;
}

// the fight heals, unknown-source DoTs and player deaths go to
fight_t *LastActive (fight_log_t *log)
{
	if (log->last_active >= 0 && log->last_active < (int)log->open.size())
		return &log->open[log->last_active];
	return log->open.empty() ? nullptr : &log->open.back();
}

void AddDamage (fight_t &fight, const log_event_t *event, const std::string &source, const std::string &target)
{
	bool crit = (event->flags & HIT_CRIT) != 0;

	if (!source.empty())
	{
		combatant_t &s = Person(fight, source);
		switch (event->type)
		{
		case EV_MELEE:
			s.dmg_melee += event->amount;
			s.hits++;
			break;
		case EV_NUKE:
			s.dmg_nuke += event->amount;
			break;
		case EV_DOT:
			s.dmg_dot += event->amount;
			break;
		case EV_DS:
			s.dmg_ds += event->amount;
			break;
		default:
			break;
		}
		if (crit)
			s.crits++;
		if (event->amount > s.max_hit)
		{
			s.max_hit = event->amount;
			s.max_hit_with = event->spell;
		}
		// eqlp: DS rows group as one "damage shield"; reverse DS keeps its own text
		bool plain_ds = event->type == EV_DS && event->miss == DMG_DS;
		std::string what = plain_ds ? "damage shield" : event->spell[0] ? event->spell
																		: "unknown";
		AddAbility(s.damage_by, Damage_AbilityKey(what, (damage_kind_t)event->miss), event->amount, crit);
		MarkActive(s, event->when);
		// eqlp: hits by tag; a riposte the other side struck through isn't a riposte (EQLogParser's rule)
		uint16_t tags = event->flags;
		if (tags & HIT_STRIKETHRU)
			tags &= ~HIT_RIPOSTE;
		for (int bit = 0; bit < NUM_HIT_TAGS; bit++)
		{
			if (tags & (1 << bit))
			{
				s.tag_hits[bit]++;
				s.tag_damage[bit] += event->amount;
			}
		}
		// eqlp: a Harm Touch, Mana Burn or Life Burn nuke landed (EQLogParser's specials, "Harm Touch XII" too)
		if (event->type == EV_NUKE)
		{
			for (int special = 0; special < NUM_SPECIALS; special++)
			{
				if (strstr(event->spell, Fight_SpecialName(special)))
					s.specials[special]++;
			}
		}
		if (!s.first_damage)
			s.first_damage = event->when;
		s.last_damage = std::max(s.last_damage, event->when);
	}

	combatant_t &t = Person(fight, target);
	if (event->type == EV_MELEE)
	{
		t.taken_melee += event->amount;
		t.hits_taken++;
	}
	else
		t.taken_spell += event->amount;
}

void AddMap (std::unordered_map<std::string, ability_stats_t> &dst, const std::unordered_map<std::string, ability_stats_t> &src)
{
	for (auto &[what, ability] : src)
	{
		ability_stats_t &d = dst[what];
		d.total += ability.total;
		d.count += ability.count;
		d.crits += ability.crits;
		if (ability.max > d.max)
			d.max = ability.max;
	}
}

// a damage stretch into a sorted list, joined with any it comes within 6 s of
const int DAMAGE_GAP = 6;
void AddSpan (std::vector<std::pair<time_t, time_t>> &spans, time_t first, time_t last)
{
	spans.push_back({ first, last });
	std::sort(spans.begin(), spans.end());
	std::vector<std::pair<time_t, time_t>> joined;
	for (const auto &span : spans)
	{
		if (!joined.empty() && span.first <= joined.back().second + DAMAGE_GAP)
			joined.back().second = std::max(joined.back().second, span.second);
		else
			joined.push_back(span);
	}
	spans.swap(joined);
}

// adds every number in src into dst; `tag` marks the source in ability names
void AddCombatant (combatant_t &dst, const combatant_t &src, const std::string &tag)
{
	// eqlp: damage stretches: what dst had (one fight's first..last if it was never combined), then src's
	if (dst.damage_spans.empty() && dst.first_damage)
		dst.damage_spans.push_back({ dst.first_damage, dst.last_damage });
	if (!src.damage_spans.empty())
	{
		for (const auto &span : src.damage_spans)
			AddSpan(dst.damage_spans, span.first, span.second);
	}
	else if (src.first_damage)
		AddSpan(dst.damage_spans, src.first_damage, src.last_damage);
	if (src.first_damage && (!dst.first_damage || src.first_damage < dst.first_damage))
		dst.first_damage = src.first_damage;
	dst.last_damage = std::max(dst.last_damage, src.last_damage);
	for (int special = 0; special < NUM_SPECIALS; special++)
		dst.specials[special] += src.specials[special];
	for (int bit = 0; bit < NUM_HIT_TAGS; bit++)
	{
		dst.tag_hits[bit] += src.tag_hits[bit];
		dst.tag_damage[bit] += src.tag_damage[bit];
	}

	if (src.first_active && (!dst.first_active || src.first_active < dst.first_active))
		dst.first_active = src.first_active;
	if (src.last_active > dst.last_active)
		dst.last_active = src.last_active;

	dst.dmg_melee += src.dmg_melee;
	dst.dmg_nuke += src.dmg_nuke;
	dst.dmg_dot += src.dmg_dot;
	dst.dmg_ds += src.dmg_ds;
	dst.hits += src.hits;
	dst.swings_missed += src.swings_missed;
	dst.melee_seconds += src.melee_seconds;
	dst.too_far += src.too_far;
	dst.feign_fails += src.feign_fails;
	dst.mez_breaks += src.mez_breaks;
	dst.no_sight += src.no_sight;
	dst.crits += src.crits;
	if (src.max_hit > dst.max_hit)
	{
		dst.max_hit = src.max_hit;
		dst.max_hit_with = tag + src.max_hit_with;
	}

	dst.taken_melee += src.taken_melee;
	dst.taken_spell += src.taken_spell;
	dst.hits_taken += src.hits_taken;
	dst.resisted += src.resisted;
	for (int i = 0; i <= MISS_ABSORB; i++)
		dst.avoided[i] += src.avoided[i];

	dst.heal_out += src.heal_out;
	dst.overheal_out += src.overheal_out;
	dst.heal_in += src.heal_in;
	dst.deaths += src.deaths;

	// pet abilities show as "pet: punch" under the owner
	std::unordered_map<std::string, ability_stats_t> tagged;
	for (auto &[what, ability] : src.damage_by)
		tagged[tag + what] = ability;
	AddMap(dst.damage_by, tagged);
	tagged.clear();
	for (auto &[what, ability] : src.heals_by)
		tagged[tag + what] = ability;
	AddMap(dst.heals_by, tagged);
}
}

bool Fight_IsOurs (const fight_t &folded, const std::string &row)
{
	auto person = folded.people.find(row);
	return person != folded.people.end() && !person->second.is_npc;
}

std::string Fight_OwnRow (const fight_t &folded, const std::string &name)
{
	return Fight_IsOurs(folded, name) || !Fight_IsOurs(folded, name + " (pet)") ? name : name + " (pet)";
}

std::string Fight_DoerRow (const fight_t &folded, const pet_map_t &pets, const std::string &name)
{
	auto owner = pets.find(name);
	return owner != pets.end() ? owner->second : Fight_OwnRow(folded, Fight_OwnerOf(name.c_str()));
}

// the fight's own fields, not its people: folding rebuilds those
static fight_t WithoutPeople (const fight_t &fight)
{
	fight_t out;
	out.name = fight.name;
	out.start = fight.start;
	out.end = fight.end;
	out.killed = fight.killed;
	out.active_seconds = fight.active_seconds;
	out.serial = fight.serial;
	out.parts = fight.parts;
	return out;
}

fight_t Fight_FoldInto (const fight_t &fight, const std::function<std::string(const std::string &player)> &row_of)
{
	fight_t out = WithoutPeople(fight);
	for (const auto &[name, person] : fight.people)
	{
		if (!person.is_npc)
			AddCombatant(out.people[row_of(name)], person, "");
	}
	return out;
}

fight_t Fight_FoldPets (const fight_t &fight, const pet_map_t &pets)
{
	fight_t out = WithoutPeople(fight);
	out.people.reserve(fight.people.size());
	std::unordered_set<std::string> pet_rows;
	for (auto &[name, person] : fight.people)
	{
		auto known = pets.find(name);
		std::string owner = known != pets.end() ? known->second : Fight_OwnerOf(name.c_str());
		if (owner == name && Fight_IsUnclaimedPet(name))
		{
			// eqlp: a summoned pet nobody asked "/pet who leader": its own row, marked, not a player
			std::string row = name + " (pet)";
			AddCombatant(out.people[row], person, "");
			pet_rows.insert(row);
			continue;
		}
		if (owner == name)
		{
			AddCombatant(out.people[name], person, "");
			continue;
		}
		// eqlp: the pet's damage and heals go to its owner ("pet: " abilities); what it took,
		// and its deaths, stay on its own row so the owner's tanking isn't inflated
		combatant_t outgoing, incoming;
		SplitPet(person, &outgoing, &incoming);
		AddCombatant(out.people[owner], outgoing, "pet: ");
		if (incoming.hits_taken || incoming.taken_melee || incoming.taken_spell || incoming.deaths || incoming.heal_in)
		{
			AddCombatant(out.people[name], incoming, "");
			pet_rows.insert(name);
		}
	}
	// players never seen in their own right keep their npc flag; pets are on our side
	for (auto &[name, person] : out.people)
		person.is_npc = !pet_rows.count(name) && !Fight_IsPlayerName(name.c_str());
	return out;
}

static bool ReadPets (pet_map_t *pets, const char *path)
{
	FILE *file = fopen(path, "r");
	if (!file)
		return false;
	// "pet name owner": owners are players (one word), pets may hold spaces
	// ("Thessa`s warder"), so split at the last space
	char line[2 * LOG_NAME_LEN + 4];
	while (fgets(line, sizeof(line), file))
	{
		int len = (int)strlen(line);
		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' '))
			line[--len] = 0;
		char *space = strrchr(line, ' ');
		if (!space || space == line)
			continue;
		*space = 0;
		(*pets)[line] = space + 1;
	}
	fclose(file);
	return true;
}

bool Fight_LoadPets (pet_map_t *pets, const char *path)
{
	pet_map_t all;
	if (!ReadPets(&all, path))
		return false;
	for (auto &[pet, owner] : all)
	{
		if (!Charm_IsMobName(pet))
			(*pets)[pet] = owner;
	}
	return true;
}

bool Fight_SavePets (const pet_map_t &pets, const char *path)
{
	// pet names never change, so the file only ever grows. Merge with what
	// is on disk (another run may have added some), sort for a stable file,
	// and write to a temp file first so a crash can't leave it half written.
	pet_map_t all;
	ReadPets(&all, path);
	for (auto &[pet, owner] : pets)
		all[pet] = owner;

	std::vector<std::pair<std::string, std::string>> sorted(all.begin(), all.end());
	std::sort(sorted.begin(), sorted.end());

	return File_WriteAtomic(path, [&] (FILE *file)
		{
		for (auto &[pet, owner] : sorted)
			fprintf(file, "%s %s\n", pet.c_str(), owner.c_str()); });
}

namespace
{
// names learned from the log: single word NPCs ("Bronus") look like players
std::unordered_set<std::string> known_npcs;
std::unordered_set<std::string> known_players;
std::unordered_set<std::string> known_pets;  // they cast pets' spells
std::unordered_map<std::string, name_kind_t> name_fixes;  // by hand
int names_version;
}

void Fight_ProvePlayer (const std::string &name)
{
	if (name.empty() || !known_players.insert(name).second)
		return;
	// only a name taken for something else until now changes what fights show
	if (known_npcs.erase(name) || known_pets.count(name) || Fight_IsSummonedPetName(name.c_str()))
		names_version++;
}

void Fight_MarkPet (const std::string &name)
{
	if (Fight_IsPlayerName(name.c_str()) && name != Log_Player() && known_pets.insert(name).second)
		names_version++;
}

bool Fight_IsUnclaimedPet (const std::string &name)
{
	const name_kind_t fix = Fight_NameFix(name);
	if (fix != NAME_AUTO)
		return fix == NAME_PET;
	return !Fight_IsKnownPlayer(name) && (known_pets.count(name) || Fight_IsSummonedPetName(name.c_str()));
}

void Fight_FixName (const std::string &name, name_kind_t kind)
{
	if (name.empty())
		return;
	if (kind == NAME_AUTO)
		name_fixes.erase(name);
	else
		name_fixes[name] = kind;
	known_npcs.erase(name);  // a guess the fix is there to correct
	names_version++;
}

name_kind_t Fight_NameFix (const std::string &name)
{
	auto fix = name_fixes.find(name);
	return fix == name_fixes.end() ? NAME_AUTO : fix->second;
}

const std::unordered_map<std::string, name_kind_t> &Fight_NameFixes ()
{
	return name_fixes;
}

void Fight_DropFixedPets (pet_map_t *pets)
{
	for (const auto &[name, kind] : name_fixes)
	{
		if (kind != NAME_PET)
			pets->erase(name);
	}
}

int Fight_NamesVersion ()
{
	return names_version;
}

void Fight_MarkPlayer (const std::string &name)
{
	if (!name.empty() && !known_npcs.count(name))
		known_players.insert(name);
}

void Fight_MarkNpc (const std::string &name)
{
	if (!name.empty() && !known_players.count(name) && name != Log_Player() && Fight_NameFix(name) == NAME_AUTO && known_npcs.insert(name).second)
		names_version++;
}

void Fight_ResetNames ()
{
	known_npcs.clear();
	known_players.clear();
	known_pets.clear();
	names_version++;
}

bool Fight_IsKnownPlayer (const std::string &name)
{
	const name_kind_t fix = Fight_NameFix(name);
	return name == Log_Player() || (fix == NAME_AUTO ? known_players.count(name) != 0 : fix == NAME_PLAYER);
}

bool Fight_IsPlayerName (const char *name)
{
	if (!isupper((unsigned char)name[0]))
		return false;
	if (!known_npcs.empty() && known_npcs.count(name))
		return false;
	if (!name_fixes.empty() && Fight_NameFix(name) == NAME_MOB)
		return false;
	for (const char *p = name; *p; p++)
	{
		if (*p == ' ' || *p == '`' || *p == '\'')
			return false;
	}
	return true;
}

// eqlp: does the name match the pattern EQ builds summoned pets' names from? First letter
// G J K L V X Z, then up to two middle parts, then an ending: Kebaner, Gartik, Xabartik, Zobobn
bool Fight_IsSummonedPetName (const char *name)
{
	static const char *const middle1[] = { "ab", "ar", "as", "eb", "en", "ib", "ob", "on" };
	static const char *const middle2[] = { "an", "ar", "ek", "ob" };
	static const char *const endings[] = { "er", "ab", "n", "tik" };
	if (!name[0] || !strchr("GJKLVXZ", name[0]))
		return false;
	// tries every way through: each middle part is optional
	auto ends_well = [] (const char *rest)
	{
		return std::any_of(std::begin(endings), std::end(endings), [rest] (const char *ending)
			{ return !strcmp(rest, ending); });
	};
	auto after_middle2 = [&] (const char *rest)
	{
		if (ends_well(rest))
			return true;
		for (const char *part : middle2)
		{
			size_t part_len = strlen(part);
			if (!strncmp(rest, part, part_len) && ends_well(rest + part_len))
				return true;
		}
		return false;
	};
	const char *rest = name + 1;
	if (after_middle2(rest))
		return true;
	for (const char *part : middle1)
	{
		size_t part_len = strlen(part);
		if (!strncmp(rest, part, part_len) && after_middle2(rest + part_len))
			return true;
	}
	return false;
}

std::string Fight_OwnerOf (const char *name)
{
	const char *tick = strstr(name, "`s ");
	if (!tick)
		return name;
	// eqlp: only these are pets; "Velketor`s Experiment Uzah" is an NPC (EQLogParser's list)
	bool pet = false;
	for (const char *kind : { "pet", "ward", "warder", "familiar", "mount" })
		pet |= !strcmp(tick + 3, kind);
	pet |= !strncmp(tick + 3, "charmed ", 8);  // our own name for them, see charm.h
	std::string owner(name, tick - name);
	return pet && Fight_IsPlayerName(owner.c_str()) ? owner : std::string(name);
}

void Fight_Init (fight_log_t *log)
{
	log->records.Clear();
	log->next_serial = 1;
	log->done.clear();
	log->open.clear();
	log->last_active = -1;
	log->lowercase_mobs.clear();
	log->charms = charm_watch_t();
}

void Fight_Tick (fight_log_t *log, time_t now, bool force)
{
	for (size_t i = 0; i < log->open.size();)
	{
		// eqlp: a killed fight stays open until a later second, so the killing blow's
		// same-second hits land in it instead of opening a 1-second leftover fight
		if (force || now - log->open[i].end > FIGHT_IDLE_SECONDS || (log->open[i].killed && now > log->open[i].end))
			CloseAt(log, i);
		else
			i++;
	}
}

// eqlp: one mob, one name. "Myconid reaver" at a sentence start is "myconid reaver" mid-sentence: the
// lower-case spelling is the real one (a capital there would mean a named mob, a player or a pet)
static void FoldSentenceCase (fight_log_t *log, std::string *name)
{
	if (name->size() < 2)
		return;
	unsigned char first = (unsigned char)(*name)[0];
	if (isupper(first))
	{
		if (log->lowercase_mobs.empty())
			return;
		static std::string lowered;  // kept between calls: no allocation per event
		lowered.assign(*name);
		lowered[0] = (char)tolower(first);
		if (log->lowercase_mobs.count(lowered))
			*name = lowered;
		return;
	}
	if (!islower(first) || !log->lowercase_mobs.insert(*name).second)
		return;
	std::string other = *name;
	// first time seen lower-case: open fights that met it capitalised get the real name, in their rows and records too
	other[0] = (char)toupper(first);
	if (!log->records.ids.count(other))
		return;  // never seen capitalised
	uint32_t old_id = log->records.Id(other);
	uint32_t new_id = log->records.Id(*name);
	for (fight_t &fight : log->open)
	{
		if (fight.name == other)
			fight.name = *name;
		auto row = fight.people.find(other);
		if (row != fight.people.end())
		{
			combatant_t moved = std::move(row->second);
			fight.people.erase(row);
			combatant_t &into = fight.people[*name];
			into.is_npc = moved.is_npc;
			AddCombatant(into, moved, "");
			into.damage_spans.clear();  // one fight: first..last damage is its stretch (spans are for combined fights)
		}
		for (size_t i = log->records.First(fight.start); i < log->records.events.size(); i++)
		{
			event_record_t &record = log->records.events[i];
			if (record.fight != fight.serial)
				continue;
			if (record.source == old_id)
				record.source = new_id;
			if (record.target == old_id)
				record.target = new_id;
		}
	}
}

// eqlp: "Bob's Root spell is interrupted.": marks the cast it stopped, the newest one with that caster and
// spell. Same-named mobs can cast at once: when the newest is marked already, only another cast from the
// same second is taken, so a repeated notice never spoils an older cast (EQLogParser's rule).
static void MarkInterrupted (fight_log_t *log, const std::string &caster, const log_event_t *event)
{
	const time_t LONGEST_CAST = 30;
	// "a sage's servant's Niv's Harmonic": compared whole, so where the name ends doesn't matter
	const std::string whole = caster + "'s " + event->spell;
	auto same = [&] (const std::string &name, const std::string &spell)
	{
		return whole.size() == name.size() + 3 + spell.size() && whole.compare(0, name.size(), name) == 0 && whole.compare(name.size(), 3, "'s ") == 0 && whole.compare(name.size() + 3, spell.size(), spell) == 0;
	};
	std::vector<event_record_t> &events = log->records.events;
	const event_record_t *newest = nullptr;
	for (size_t i = events.size(); i-- > 0;)
	{
		event_record_t &record = events[i];
		if (event->when - record.when > LONGEST_CAST || (newest && record.when != newest->when))
			return;
		if (record.type != EV_CAST || !same(log->records.Name(record.source), log->records.Name(record.spell)))
			continue;
		if (!(record.flags & CASTING_INTERRUPTED))
		{
			record.flags |= CASTING_INTERRUPTED;
			return;
		}
		if (!newest)
			newest = &record;
	}
}

static bool (*feign_counts)(const char *name) = nullptr;  // Fight_SetFeignFilter

void Fight_SetFeignFilter (bool (*counts)(const char *name))
{
	feign_counts = counts;
}

// eqlp: a charmed mob goes by its charmer's row ("Fennick`s charmed velium hunter") while it fights other mobs,
// which mobs don't do on their own. The same name hitting one of us, or hit by one of us, is another mob of
// that name, or its charm broke: that one stays a mob
static void NameCharmed (const fight_log_t *log, const log_event_t *event, std::string *source, std::string *target)
{
	const bool blow = IsDamage(event->type) || event->type == EV_MISS;
	if ((!blow && event->type != EV_HEAL) || source->empty() || target->empty() || *source == *target)
		return;
	auto ours = [] (const std::string &name)
	{ return Fight_IsPlayerName(Fight_OwnerOf(name.c_str()).c_str()); };
	const bool source_ours = ours(*source), target_ours = ours(*target);
	if (blow && !source_ours && !target_ours)
	{
		if (const std::string *owner = Charm_Owner(log->charms, *source, event->when))
			*source = Charm_RowName(*owner, *source);
		else if (const std::string *held_by = Charm_Owner(log->charms, *target, event->when))
			*target = Charm_RowName(*held_by, *target);
	}
	else if (event->type == EV_HEAL && source_ours && !target_ours)
	{
		if (const std::string *owner = Charm_Owner(log->charms, *target, event->when))
			*target = Charm_RowName(*owner, *target);
	}
}

void Fight_Feed (fight_log_t *log, const log_event_t *event)
{
	if (event->type == EV_NONE)
		return;

	// eqlp: only summoned pets cast these; a lifetap is seen when it heals them
	if ((event->type == EV_CAST || (event->type == EV_HEAL && !strcmp(event->source, event->target))) && Names_IsPetSpell(event->spell))
		Fight_MarkPet(event->source);

	// casts aren't stats, but the detail views list them
	if (event->type == EV_CAST)
	{
		const fight_t *fight = LastActive(log);
		std::string caster = Fight_OwnerOf(event->source);
		FoldSentenceCase(log, &caster);  // eqlp: a mob's casts go by the same name as its fight
		Record(log, fight ? fight->serial : 0, event, caster, "");
		return;
	}

	// eqlp: an interrupt marks its cast; a fizzle never had one, so it gets a record of its own
	if (event->type == EV_CAST_FAIL)
	{
		std::string caster = Fight_OwnerOf(event->source);
		FoldSentenceCase(log, &caster);
		if (event->miss == CAST_INTERRUPTED)
			MarkInterrupted(log, caster, event);
		else
		{
			// "a sage's servant's Root" came split at the first "'s ": the longest name seen before is the caster
			log_event_t fizzle = *event;
			const std::string whole = caster + "'s " + event->spell;
			for (size_t at = whole.rfind("'s "); at != std::string::npos && at > caster.size(); at = whole.rfind("'s ", at - 1))
			{
				if (!log->records.ids.count(whole.substr(0, at)))
					continue;
				caster = whole.substr(0, at);
				snprintf(fizzle.spell, sizeof(fizzle.spell), "%s", whole.c_str() + at + 3);
				break;
			}
			const fight_t *fight = LastActive(log);
			Record(log, fight ? fight->serial : 0, &fizzle, caster, "");
		}
		return;
	}

	// people talking on player channels are players
	if (event->type == EV_CHAT)
	{
		static const char *const player_channels[] = { "raid", "group", "guild", "you", "ooc", "auctions", "channel" };
		for (const char *c : player_channels)
		{
			if (!strcmp(event->spell, c))
				Fight_MarkPlayer(event->source);
		}
		return;
	}

	if (event->type == EV_PET_OWNER)
	{
		const name_kind_t fix = Fight_NameFix(event->source);
		if (fix == NAME_PLAYER || fix == NAME_MOB)
			return;
		// eqlp: a charmed mob has a leader for a while, not for good (Charm_Line keeps it); a mob's own pet isn't ours
		if (Charm_IsMobName(event->source) || Charm_IsMobName(event->target))
			return;
		// old lines (the backlog) may name an owner from before a rename;
		// pets.txt, written while playing, knows better
		bool known = log->pets.count(event->source) > 0;
		std::string &owner = log->pets[event->source];
		if (owner != event->target && !(known && log->reading_old))
		{
			owner = event->target;  // a new pet, or a new owner for one (a renamed character)
			log->pets_changed = true;
		}
		Fight_MarkPlayer(event->source);  // fights on our side
		Fight_MarkPlayer(event->target);
		return;
	}

	// a new play session always ends the old fights
	if (event->type == EV_LOGON)
	{
		Fight_Tick(log, event->when, true);
		return;
	}

	Fight_Tick(log, event->when, false);

	// pets keep their own rows here (Fight_FoldPets gives their damage to the owner when shown);
	// which side a name is on comes from the owner
	std::string source = WithoutCorpse(event->source);
	std::string target = event->target;
	FoldSentenceCase(log, &source);
	FoldSentenceCase(log, &target);
	if (!log->charms.held.empty())
		NameCharmed(log, event, &source, &target);
	std::string source_side = Fight_OwnerOf(source.c_str());
	std::string target_side = Fight_OwnerOf(target.c_str());

	// two player-looking names fighting: the one that isn't a known player
	// (or a known pet) is a single-word NPC like "Bronus"
	if ((IsDamage(event->type) || event->type == EV_MISS) && source_side != target_side && Fight_IsPlayerName(source_side.c_str()) && Fight_IsPlayerName(target_side.c_str()))
	{
		auto known = [log] (const std::string &name)
		{ return Fight_IsKnownPlayer(name) || log->pets.count(name) || Fight_NameFix(name) == NAME_PET; };
		const bool source_known = known(source_side), target_known = known(target_side);
		if (source_known && !target_known)
			Fight_MarkNpc(target_side);
		else if (target_known && !source_known)
			Fight_MarkNpc(source_side);
	}

	bool source_npc = !source_side.empty() && !Fight_IsPlayerName(source_side.c_str());
	bool target_npc = !target_side.empty() && !Fight_IsPlayerName(target_side.c_str());

	// couldn't swing: counted on the fight you were last in (none open: ignored)
	if (event->type == EV_ATTACK_FAIL)
	{
		fight_t *fight = LastActive(log);
		if (fight && event->miss == ATTACK_TOO_FAR)
			Person(*fight, source).too_far++;
		else if (fight && event->miss == ATTACK_NO_SIGHT)
			Person(*fight, source).no_sight++;
		return;
	}

	// eqlp: a feign death that failed, on the fight they were last in (none open: ignored)
	// A mob's mass feign (Wave of Death) drops everyone at once, and a monk caught in it gets the same
	// "has fallen" line: any within MASS_FEIGN_SECONDS of one, before or after, isn't their fail.
	if (event->type == EV_FEIGN_FAIL)
	{
		const time_t MASS_FEIGN_SECONDS = 3;
		auto &recent = log->recent_feigns;
		recent.erase(std::remove_if(recent.begin(), recent.end(), [&] (const fight_log_t::feign_t &feign)
						 { return event->when - feign.when > MASS_FEIGN_SECONDS; }),
			recent.end());
		if (event->miss == 1)
		{
			log->last_mass_feign = event->when;
			for (const fight_log_t::feign_t &feign : recent)
			{
				for (std::vector<fight_t> *list : { &log->open, &log->done })
				{
					for (fight_t &fight : *list)
					{
						auto person = fight.people.find(feign.who);
						if (fight.serial == feign.serial && person != fight.people.end() && person->second.feign_fails > 0)
							person->second.feign_fails--;
					}
				}
			}
			recent.clear();
			return;
		}
		if (log->last_mass_feign && event->when - log->last_mass_feign <= MASS_FEIGN_SECONDS)
			return;
		fight_t *fight = LastActive(log);
		if (fight && Fight_IsPlayerName(source.c_str()) && (!feign_counts || feign_counts(source.c_str())))
		{
			Person(*fight, source).feign_fails++;
			recent.push_back({ fight->serial, source, event->when });
		}
		return;
	}

	// eqlp: a broken mez counts on the woken mob's fight; not open yet: held until it opens
	if (event->type == EV_MEZ_BREAK)
	{
		const time_t MEZ_BREAK_KEEP = 6;
		auto &pending = log->pending_mez_breaks;
		pending.erase(std::remove_if(pending.begin(), pending.end(), [&] (const fight_log_t::mez_break_t &mez)
						  { return event->when - mez.when > MEZ_BREAK_KEEP; }),
			pending.end());
		auto open = std::find_if(log->open.begin(), log->open.end(), [&] (const fight_t &f)
			{ return f.name == target; });
		if (open != log->open.end())
			Person(*open, source).mez_breaks++;
		else
			pending.push_back({ target, source, event->when });
		return;
	}

	if (IsDamage(event->type) || event->type == EV_MISS)
	{
		// DoTs still ticking from (or landing on) a corpse aren't a fight
		if (source == target || IsCorpse(target))
			return;

		// each NPC has its own fight. Unknown-source DoTs (mob AEs:
		// "has taken N damage by Caustic Mist") go to the NPC hit, or when
		// a player took them, to the fight last active.
		fight_t *fight = nullptr;
		bool from_corpse = IsCorpse(event->source);  // eqlp: a dead caster's DoT: its own fight if still open, never a new one
		if (from_corpse && source_npc)
		{
			auto open = std::find_if(log->open.begin(), log->open.end(), [&] (const fight_t &f)
				{ return f.name == source; });
			fight = open != log->open.end() ? &*open : LastActive(log);
		}
		else if (source_npc != target_npc)
			fight = &OpenFor(log, source_npc ? source : target, event->when);
		else if (source.empty() && !target.empty())
			fight = target_npc ? &OpenFor(log, target, event->when) : LastActive(log);
		if (!fight)
			return;
		// eqlp: the fight's clock starts at the first hit (or swing) on the NPC, not when it first swung
		// at the puller (EQLogParser times fights from the lines aimed at the NPC too)
		if (!fight->hit_yet && target == fight->name)
		{
			fight->hit_yet = true;
			fight->start = event->when;
		}
		fight->end = event->when;
		Record(log, fight->serial, event, source, target);

		// own swings (not a pet's, which fold into the owner) time melee
		if ((event->type == EV_MELEE || event->type == EV_MISS) && source_side == source)
			MarkSwing(Person(*fight, source), event->when);
		if (event->type == EV_MISS)
		{
			Person(*fight, source).swings_missed++;
			Person(*fight, target).avoided[event->miss]++;
			return;
		}
		AddDamage(*fight, event, source, target);
		return;
	}

	if (event->type == EV_TAUNT)
	{
		auto taunted = std::find_if(log->open.begin(), log->open.end(), [&] (const fight_t &fight)
			{ return fight.name == target; });
		if (taunted != log->open.end())
			Record(log, taunted->serial, event, source, target);
		return;
	}

	if (event->type == EV_RESIST)
	{
		// counts in the fight with the NPC on the other side, if one is open
		const std::string &npc = source_npc ? source : target;
		auto fight = std::find_if(log->open.begin(), log->open.end(), [&] (const fight_t &open)
			{ return open.name == npc; });
		if (fight != log->open.end())
		{
			Record(log, fight->serial, event, source, target);
			Person(*fight, target).resisted++;
		}
		return;
	}

	if (event->type == EV_HEAL)
	{
		// heals count once, in the fight last active
		fight_t *fight = LastActive(log);
		if (!fight)
			return;
		Record(log, fight->serial, event, source, target);
		if (target_npc)
			return;  // eqlp: a mob healing itself or another mob isn't our healing (EQLogParser drops these too)
		if (source.empty())
			return;  // eqlp: "Bob has been healed over time ..." names no healer: kept for replay, not counted (as EQLogParser)
		combatant_t &s = Person(*fight, source);
		s.heal_out += event->amount;
		s.overheal_out += event->full - event->amount;
		AddAbility(s.heals_by, event->spell, event->amount, (event->flags & HIT_CRIT) != 0);
		MarkActive(s, event->when);
		Person(*fight, target).heal_in += event->amount;
		return;
	}

	if (event->type == EV_DEATH && !target.empty())
	{
		// an NPC's death ends its fight; a player's counts in the last active one
		if (target_npc)
		{
			for (size_t i = 0; i < log->open.size(); i++)
			{
				if (log->open[i].name != target)
					continue;
				Record(log, log->open[i].serial, event, source, target);
				Person(log->open[i], target).deaths++;
				log->open[i].killed = true;
				log->open[i].end = event->when;  // closes on the next later second (Fight_Tick)
				return;
			}
			return;
		}
		// eqlp: killed by an NPC being fought: that fight; else the one last active
		fight_t *fight = LastActive(log);
		if (source_npc)
		{
			auto killer = std::find_if(log->open.begin(), log->open.end(), [&] (const fight_t &open)
				{ return open.name == source; });
			if (killer != log->open.end())
				fight = &*killer;
		}
		Record(log, fight ? fight->serial : 0, event, source, target);
		if (fight)
			Person(*fight, target).deaths++;
	}
}

fight_t Fight_MergeHeader (const std::vector<const fight_t *> &fights)
{
	fight_t out;
	if (fights.empty())
		return out;

	out.start = fights[0]->start;
	out.end = fights[0]->end;
	int64_t most = -1;
	for (const fight_t *fight : fights)
	{
		for (uint32_t serial : fight->Serials())
		{
			if (serial)
				out.parts.push_back(serial);
		}
		out.start = std::min(out.start, fight->start);
		out.end = std::max(out.end, fight->end);
		auto npc = fight->people.find(fight->name);
		int64_t taken = npc == fight->people.end() ? 0 : npc->second.taken_melee + npc->second.taken_spell;
		if (taken > most)
		{
			most = taken;
			out.name = fight->name;
			out.killed = fight->killed;
		}
	}
	if (fights.size() > 1)
		out.name += " +" + std::to_string(fights.size() - 1);

	// time fighting: the union of the fights' [start, end] spans
	const std::vector<std::pair<time_t, time_t>> spans = Fight_Spans(fights);
	out.active_seconds = std::accumulate(spans.begin(), spans.end(), 0, [] (int seconds, const auto &span)
		{ return seconds + (int)(span.second - span.first) + 1; });
	return out;
}

fight_t Fight_Merge (const std::vector<const fight_t *> &fights)
{
	fight_t out = Fight_MergeHeader(fights);
	for (const fight_t *fight : fights)
	{
		for (auto &[name, person] : fight->people)
		{
			combatant_t &m = out.people[name];
			m.is_npc = person.is_npc;
			AddCombatant(m, person, "");
		}
	}
	return out;
}

std::vector<std::pair<time_t, time_t>> Fight_Spans (const std::vector<const fight_t *> &fights)
{
	std::vector<std::pair<time_t, time_t>> each, joined;
	std::transform(fights.begin(), fights.end(), std::back_inserter(each),
		[] (const fight_t *fight)
		{ return std::make_pair(fight->start, fight->end); });
	std::sort(each.begin(), each.end());
	for (const auto &span : each)
	{
		if (!joined.empty() && span.first <= joined.back().second + JOIN_GAP)
			joined.back().second = std::max(joined.back().second, span.second);
		else
			joined.push_back(span);
	}
	return joined;
}

std::vector<const fight_t *> Fight_Parts (const fight_log_t &log, const fight_t &fight)
{
	const std::vector<uint32_t> serials = fight.Serials();
	const std::unordered_set<uint32_t> wanted(serials.begin(), serials.end());
	std::vector<const fight_t *> parts;
	for (const std::vector<fight_t> *list : { &log.done, &log.open })
	{
		for (const fight_t &part : *list)
		{
			if (part.serial && wanted.count(part.serial))
				parts.push_back(&part);
		}
	}
	std::stable_sort(parts.begin(), parts.end(), [] (const fight_t *a, const fight_t *b)
		{ return a->start < b->start; });
	return parts;
}

int Fight_DamageSeconds (const combatant_t &person)
{
	if (person.damage_spans.empty())
		return person.first_damage ? (int)(person.last_damage - person.first_damage) + 1 : 0;
	return std::accumulate(person.damage_spans.begin(), person.damage_spans.end(), 0, [] (int seconds, const auto &span)
		{ return seconds + (int)(span.second - span.first) + 1; });
}

double Fight_RecentAverage (const fight_log_t &log, const std::string &who, int count, bool heals, int *fights_used)
{
	int64_t total = 0;
	int64_t seconds = 0;
	int used = 0;
	for (auto closed = log.done.rbegin(); closed != log.done.rend() && used < count; ++closed)
	{
		// eqlp: pets count as their owner, as in the meter; only fights with one of theirs pay for the fold
		bool theirs = false, their_pet = false;
		for (const auto &[name, person] : closed->people)
		{
			if (name == who)
				theirs = true;
			else
			{
				auto owner = log.pets.find(name);
				their_pet |= (owner != log.pets.end() ? owner->second : Fight_OwnerOf(name.c_str())) == who;  // "Bob`s warder" too
			}
		}
		if (!theirs && !their_pet)
			continue;
		fight_t folded;
		const fight_t *fight = &*closed;
		if (their_pet)
		{
			folded = Fight_FoldPets(*closed, log.pets);
			fight = &folded;
		}
		auto person = fight->people.find(who);
		if (person == fight->people.end())
			continue;
		int64_t amount = heals ? person->second.heal_out : fight_t::DamageOut(person->second);
		if (amount <= 0)
			continue;
		total += amount;
		seconds += heals ? fight->Seconds() : std::max(1, Fight_DamageSeconds(person->second));
		used++;
	}
	if (fights_used)
		*fights_used = used;
	return seconds > 0 ? (double)total / (double)seconds : 0.0;
}

const char *Fight_SpecialShort (int special)
{
	static const char *const shorts[NUM_SPECIALS] = { "HT", "MB", "LB" };
	return special >= 0 && special < NUM_SPECIALS ? shorts[special] : "";
}

const char *Fight_SpecialName (int special)
{
	static const char *const names[NUM_SPECIALS] = { "Harm Touch", "Mana Burn", "Life Burn" };
	return special >= 0 && special < NUM_SPECIALS ? names[special] : "";
}

const char *Fight_TagName (int bit)
{
	static const char *const names[NUM_HIT_TAGS] = { "Crit", "Riposte", "Flurry", "Rampage", "Lucky", "Twincast", "Finishing Blow",
		"Double Bow Shot", "Headshot", "Assassinate", "Slay", "Strikethrough", "Wild Rampage" };
	return bit >= 0 && bit < NUM_HIT_TAGS ? names[bit] : "";
}
