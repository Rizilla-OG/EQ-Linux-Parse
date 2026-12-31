// spells.h -- EverQuest's own spell data, for buff durations and messages.
//
// The game folder holds spells_us.txt (one spell a line, '^' separated:
// [0] id, [1] name, [8] cast time in ms, [10] recast in ms, [11] duration formula, [12] duration in 6 s ticks,
// [28] 1 = beneficial, [29] resist type (0 unresistable, 1 magic, 2 fire... 9 corruption), [30] target type (6 = self), [36..51] level per class, 255 = can't cast,
// last field: the effects, "slot|effect|..." with '$' between, effect 22 = charm) and
// spells_us_str.txt ([0] id, [3] text when it lands on you, [4] text when
// it lands on someone else, [5] text when it wears off). The duration used
// is the formula's cap, which is what a max level caster gets.

#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

struct spell_info_t
{
	int id = 0;
	std::string name;
	int seconds = 0;  // 0 = instant, -1 = lasts until removed
	bool beneficial = false;  // a buff; false for debuffs (Malo, roots, mob DoTs)
	bool self_only = false;  // target type self ([30] == 6): disciplines, self buffs
	int recast_ms = 0;  // time before it can be cast again (0 = none past the global)
	uint16_t class_mask = 0;  // bit per class (WAR CLR PAL ... BER) that can cast it
	uint8_t resist = 0;  // resist_type_t ([29] + 1)
	bool charm = false;  // one of its effects makes a mob fight for you
	int cast_ms = 0;  // time it takes to cast
	std::string land_you;  // "You feel an aura of vigorous protection surrounding you."
	std::string land_other;  // " has been mesmerized." (follows the target's name)
	std::string fade;  // "The aura fades."
};

struct spell_db_t
{
	std::vector<spell_info_t> spells;
	std::unordered_map<std::string, std::vector<int>> by_land;  // land_you text -> indexes
	std::unordered_map<std::string, std::vector<int>> by_fade;  // fade text -> indexes
	std::unordered_map<std::string, std::vector<int>> by_name;  // lowercase name -> indexes
};

// reads both files from the EverQuest folder; false if spells_us.txt is missing
bool Spells_Load (spell_db_t *db, const std::string &eq_dir);

// EverQuest folder next to a log ("<eq>/Logs/eqlog_x_y.txt" -> "<eq>")
std::string Spells_EqDirFromLog (const std::string &log_path);
