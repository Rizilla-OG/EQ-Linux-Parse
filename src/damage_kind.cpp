// damage_kind.cpp -- damage kind labels and the proc spell list.
// See damage_kind.h.

#include "damage_kind.h"
#include "eq_log.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <mutex>

namespace
{
const char *const kind_labels[DMG_NUM_KINDS] = {
	"Unknown",
	"Melee",
	"Direct Damage",
	"DoT Tick",
	"Proc",
	"Bane",
	"Damage Shield",
	"Reverse DS",
	"Other Damage",
};
const char *const kind_shorts[DMG_NUM_KINDS] = {
	"?",
	"Melee",
	"DD",
	"DoT",
	"Proc",
	"Bane",
	"DS",
	"Rev DS",
	"Other",
};

// eqlp: the app fills this once spells load; views read it every frame,
// the parse thread never touches it
std::unordered_set<std::string> proc_spells;
std::unordered_set<std::string> player_spells;  // some class can cast it
std::mutex proc_lock;

std::string Lower (const std::string &text)
{
	std::string lower = text;
	std::transform(lower.begin(), lower.end(), lower.begin(), [] (unsigned char c)
		{ return (char)tolower(c); });
	return lower;
}
}

const char *Damage_KindLabel (damage_kind_t kind)
{
	return kind < DMG_NUM_KINDS ? kind_labels[kind] : kind_labels[DMG_UNKNOWN];
}

void Damage_SetProcSpells (std::unordered_set<std::string> lowercase_names)
{
	std::lock_guard<std::mutex> hold(proc_lock);
	proc_spells = std::move(lowercase_names);
}

void Damage_SetPlayerSpells (std::unordered_set<std::string> lowercase_names)
{
	std::lock_guard<std::mutex> hold(proc_lock);
	player_spells = std::move(lowercase_names);
}

damage_kind_t Damage_Resolve (damage_kind_t stored, const std::string &spell, bool by_player)
{
	if (stored == DMG_UNKNOWN)
		stored = Damage_GuessKind(spell);
	// eqlp: "has taken N damage by SPELL" (no caster): a DoT when players can cast it (its caster died), as EQLogParser reads it
	if (stored == DMG_OTHER && !spell.empty())
	{
		std::lock_guard<std::mutex> hold(proc_lock);
		if (player_spells.count(Lower(spell)))
			return DMG_DOT;
	}
	if (stored != DMG_DIRECT || !by_player)
		return stored;

	// pet rows carry " (pet)" or a "pet: " tag; the spell is what's left
	std::string name = spell;
	if (name.rfind("pet: ", 0) == 0)
		name.erase(0, 5);
	const std::string pet_suffix = " (pet)";
	if (name.size() > pet_suffix.size() && name.compare(name.size() - pet_suffix.size(), pet_suffix.size(), pet_suffix) == 0)
		name.erase(name.size() - pet_suffix.size());

	std::lock_guard<std::mutex> hold(proc_lock);
	return proc_spells.count(Lower(name)) ? DMG_PROC : DMG_DIRECT;
}

damage_kind_t Damage_GuessKind (const std::string &ability)
{
	std::string name = ability;
	if (name.rfind("pet: ", 0) == 0)
		name.erase(0, 5);
	if (name == "damage shield")
		return DMG_DS;
	if (Log_IsMeleeVerb(name.c_str()))
		return DMG_MELEE;
	return DMG_DIRECT;
}

const char *Damage_KindShort (damage_kind_t kind)
{
	return kind < DMG_NUM_KINDS ? kind_shorts[kind] : kind_shorts[DMG_UNKNOWN];
}

std::string Damage_RowLabel (const std::string &ability, damage_kind_t kind, bool short_kind)
{
	std::string label = ability;
	// melee verbs and "damage shield" are lowercase; spells keep their case
	if (kind == DMG_MELEE || kind == DMG_DS || kind == DMG_REVERSE_DS || kind == DMG_OTHER)
	{
		size_t first = label.rfind("pet: ", 0) == 0 ? 5 : 0;
		if (first < label.size())
			label[first] = (char)toupper((unsigned char)label[first]);
	}
	// "damage shield" needs no "(Damage Shield)" after it
	if (Lower(label) == "damage shield" || Lower(label) == "pet: damage shield")
		return label;
	std::string kind_label = short_kind ? Damage_KindShort(kind) : Damage_KindLabel(kind);
	return label + " (" + kind_label + ")";
}

std::string Damage_AbilityKey (const std::string &ability, damage_kind_t kind)
{
	return ability + '|' + std::to_string((int)kind);
}

void Damage_SplitKey (const std::string &key, std::string *ability, damage_kind_t *kind)
{
	size_t bar = key.rfind('|');
	if (bar != std::string::npos && bar + 1 < key.size() && isdigit((unsigned char)key[bar + 1]))
	{
		int number = atoi(key.c_str() + bar + 1);
		*ability = key.substr(0, bar);
		*kind = number > 0 && number < DMG_NUM_KINDS ? (damage_kind_t)number : DMG_UNKNOWN;
		return;
	}
	*ability = key;
	*kind = DMG_UNKNOWN;
}
