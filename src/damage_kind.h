// damage_kind.h -- what kind of damage a line was, grouped the way
// EQLogParser (kauffman12) groups it: melee, direct damage, DoT tick, proc,
// bane, damage shield, reverse damage shield, other.
//
// The parser tags each damage event (log_event_t::miss holds the kind for
// EV_MELEE / EV_NUKE / EV_DOT / EV_DS). Procs can't be told from the line
// alone ("X hit Y ... by Strike of the Chosen" reads like any nuke), so a
// direct damage spell that no class can cast is shown as a proc once the
// app hands over EQ's spell data (Damage_SetProcSpells).

#pragma once

#include <cstdint>
#include <string>
#include <unordered_set>

enum damage_kind_t : uint8_t
{
	DMG_UNKNOWN,  // older records (history days written before kinds)
	DMG_MELEE,  // "X punches Y for N points of damage."
	DMG_DIRECT,  // "X hit Y for N points of fire damage by SPELL."
	DMG_DOT,  // "Y has taken N damage from SPELL by X."
	DMG_PROC,  // direct damage by a spell no class casts (weapon, item and AA procs)
	DMG_BANE,  // "Y has taken an extra N points of non-melee damage from X's SPELL spell."
	DMG_DS,  // "Y is pierced by X's thorns for N points of non-melee damage."
	DMG_REVERSE_DS,  // "Y was chilled to the bone for N points of non-melee damage."
	DMG_OTHER,  // "Y was hit by non-melee for N points of damage." (no source)
	DMG_NUM_KINDS
};

// "Melee", "Direct Damage", "DoT Tick" ... (EQLogParser's names)
const char *Damage_KindLabel (damage_kind_t kind);

// lowercase names of damage spells no class can cast; empty = no proc labels
void Damage_SetProcSpells (std::unordered_set<std::string> lowercase_names);
// spells some class can cast: a caster-less "has taken N damage by X" of one is a DoT, not Other
void Damage_SetPlayerSpells (std::unordered_set<std::string> lowercase_names);

// the kind to show: direct damage by a player with a proc spell -> DMG_PROC
damage_kind_t Damage_Resolve (damage_kind_t stored, const std::string &spell, bool by_player);

// best guess for an ability saved without a kind ("punch" -> melee)
damage_kind_t Damage_GuessKind (const std::string &ability);

// damage_by keys: "Envenomed Bolt" lands as a nuke and as a DoT, so the kind
// is part of the key: "Envenomed Bolt|3". Keys from older history files have
// no "|n" and split as DMG_UNKNOWN.
std::string Damage_AbilityKey (const std::string &ability, damage_kind_t kind);
void Damage_SplitKey (const std::string &key, std::string *ability, damage_kind_t *kind);

// "Melee", "DD", "DoT", "Proc", "Bane", "DS", "Rev DS", "Other": for narrow columns
const char *Damage_KindShort (damage_kind_t kind);

// "punch" + melee -> "Punch (Melee)"; short = true -> "Arc of Storms (DD)"
std::string Damage_RowLabel (const std::string &ability, damage_kind_t kind, bool short_kind = false);
