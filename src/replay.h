// replay.h -- one fight, second by second, for the Replay tab and its export.
//
// Built once from the open log's event records: each player's running total
// of damage, healing and damage taken at the end of every second, the fight's
// events in order (by their record, so the text is made only when shown),
// and marks for deaths and the mob's spell casts (the app adds your
// disciplines: they need the spell data). Scrubbing is then a lookup.
//
// The log stamps whole seconds, so events inside one second keep log order
// but no finer timing; there is no mob health in the log.

#pragma once

#include "records.h"

#include <cstdint>
#include <ctime>
#include <functional>
#include <string>
#include <vector>

enum replay_mode_t
{
	REPLAY_DAMAGE,
	REPLAY_HEALING,
	REPLAY_TAKEN,
	REPLAY_DAMAGE_SPELLS,		// rows are a player's spell or ability, not the player
	REPLAY_HEALING_SPELLS,
	NUM_REPLAY_MODES
};

enum replay_mark_t
{
	MARK_DEATH,			// a player died
	MARK_MOB_CAST,		// the mob began casting
	MARK_MY_DISC,		// you started a discipline (or other self-only buff); added by the app
};

// what a player did, for "What each did": their own swings and spells,
// their pet's hits apart (a DoT ticking or a damage shield isn't an action)
enum replay_act_kind_t
{
	ACT_MELEE,		// a hit landed
	ACT_MISS,		// a swing that missed (or was parried, dodged ...)
	ACT_CAST,		// "begins casting"
	ACT_NUKE,		// a spell landed
	ACT_HEAL,
	ACT_PET,		// their pet hit
	ACT_DOT,		// their DoT ticked (cast earlier, not an action this second)
};

// bits per player per second: what kind of thing they did
enum
{
	DID_MELEE	= 1,
	DID_SPELL	= 2,
	DID_HEAL	= 4,
	DID_PET		= 8,
	DID_DOT		= 16,
};

struct replay_act_t
{
	int			second;
	int			player;
	int			kind;		// replay_act_kind_t
	uint32_t	record;
};

struct replay_event_t
{
	int			second;		// into the fight
	uint32_t	record;		// index into the record store
};

struct replay_mark_entry_t
{
	int			second = 0;
	int			kind = 0;		// replay_mark_t
	std::string	label;		// "Quill died", "Shadow Tempest"
};

// a row in a by-spell mode: whose, and which spell or ability ("slash",
// "bite (pet)" for a pet's)
struct replay_spell_row_t
{
	int			player = 0;
	std::string	spell;
};

inline bool Replay_BySpell (int mode) { return mode == REPLAY_DAMAGE_SPELLS || mode == REPLAY_HEALING_SPELLS; }

struct replay_t
{
	std::string					fight;			// the mob
	time_t						start = 0;
	int							seconds = 0;	// the fight's length: seconds 0 .. seconds-1
	std::vector<std::string>	players;		// pets folded into owners
	// totals[mode][row][second]: running total at the end of that second; a
	// row is a player, or in a by-spell mode one of spell_rows[mode]
	std::vector<std::vector<int64_t>>	totals[NUM_REPLAY_MODES];
	std::vector<replay_spell_row_t>		spell_rows[NUM_REPLAY_MODES];
	std::vector<replay_act_t>			acts;		// in order
	std::vector<std::vector<uint8_t>>	doing;		// [player][second]: DID_ bits
	std::vector<replay_event_t>			events;		// in order
	std::vector<replay_mark_entry_t>	marks;
};

struct replay_fight_t
{
	std::string					name;
	time_t						start = 0, end = 0;
	std::vector<uint32_t>		serials;
};

// owner_of: a pet's owner (or the name itself); is_player: a player, not an NPC
void	Replay_Build (const record_store_t &store, const replay_fight_t &fight,
	const std::function<std::string (const std::string &)> &owner_of,
	const std::function<bool (const std::string &)> &is_player, replay_t *replay);

// running total of a player at a second (clamped into the fight)
int64_t	Replay_Total (const replay_t &replay, int mode, int player, int second);

// players with a hit or heal from second-window+1 .. second (who was engaged)
std::vector<int>	Replay_Active (const replay_t &replay, const record_store_t &store, int second, int window,
	const std::function<std::string (const std::string &)> &owner_of);
