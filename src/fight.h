// fight.h -- groups log events into fights and keeps per-person totals.
//
// Every NPC gets its own fight: it opens on the first damage or swing
// between that NPC and a player, and closes when the NPC dies or after
// FIGHT_IDLE_SECONDS with nothing happening to it. Two mobs with the same
// name fought at once share a fight. Heals (and player deaths, and DoTs
// whose caster the log doesn't name) count once, in the fight that saw
// action last. Views merge fights that overlap (a pull, a boss and adds)
// with Fight_Merge.

#pragma once

#include "charm.h"
#include "eq_log.h"
#include "records.h"

#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define FIGHT_IDLE_SECONDS 15

// combined fights this many seconds apart or less are one stretch of fighting (EQLogParser's rule)
const int JOIN_GAP = 6;

// one spell, song or melee verb used by one person
struct ability_stats_t
{
	int64_t total;
	int32_t count;
	int32_t crits;
	int32_t max;
};

// everything one person (player or NPC) did in one fight
// gaps between swings up to this long are still "in melee" (slow weapons, hasted or not)
const int MELEE_GAP = 6;

const int NUM_HIT_TAGS = 13;  // HIT_CRIT .. HIT_WILDRAMPAGE

// one second of the log, and what was done in it
struct peak_second_t
{
	int64_t amount = 0;
	time_t at = 0;
};

struct combatant_t
{
	bool is_npc = false;
	time_t first_active = 0;  // first damage or heal out
	time_t last_active = 0;
	// eqlp: their own damage time, for DPS over the time they fought (EQLogParser's DPS; the fight's whole length gives SDPS)
	time_t first_damage = 0;  // first and last damage out in this fight
	time_t last_damage = 0;
	std::vector<std::pair<time_t, time_t>> damage_spans;  // (not saved) combined fights: each one's first..last damage, joined when 6 s or less apart

	// damage out, by kind
	int64_t dmg_melee = 0;
	int64_t dmg_nuke = 0;
	int64_t dmg_dot = 0;
	int64_t dmg_ds = 0;
	int32_t hits = 0;
	int32_t swings_missed = 0;  // own swings that missed or were avoided
	int32_t melee_seconds = 0;  // time spent swinging: gaps of up to MELEE_GAP between own swings count whole
	time_t last_swing = 0;  // (not saved) the last own swing, for melee_seconds
	int32_t too_far = 0;  // "Your target is too far away" (the logging character only)
	int32_t no_sight = 0;  // "You cannot see your target."
	int32_t feign_fails = 0;  // "X has fallen to the ground.": a feign death that didn't take
	int32_t mez_breaks = 0;  // "A goblin has been awakened by X.": X broke a mez
	int32_t crits = 0;
	int32_t max_hit = 0;
	std::string max_hit_with;

	// tanking
	int64_t taken_melee = 0;
	int64_t taken_spell = 0;  // nukes, DoTs, damage shields
	int32_t hits_taken = 0;
	int32_t resisted = 0;  // spells they resisted
	int32_t avoided[MISS_ABSORB + 1] = {};  // misses on us, by miss_kind_t

	// healing
	int64_t heal_out = 0;
	int64_t overheal_out = 0;
	int64_t heal_in = 0;

	int32_t deaths = 0;
	int32_t specials[3] = {};
	// eqlp: hits by tag ("(Riposte)", "(Flurry)", "(Double Bow Shot)"...), index = HIT_* bit number, as EQLogParser counts them
	int32_t tag_hits[NUM_HIT_TAGS] = {};
	int64_t tag_damage[NUM_HIT_TAGS] = {};  // special_t: their Harm Touch, Mana Burn, Life Burn landed (EQLogParser marks them)

	// (not saved, not added up) Seconds_Measure fills these in for the fight shown (src/seconds.h)
	peak_second_t best_damage, best_healing, worst_taken;
	int32_t busy_damage = 0, busy_healing = 0;  // seconds spent at it

	std::unordered_map<std::string, ability_stats_t> damage_by;  // Damage_AbilityKey(spell/verb, kind) -> totals
	std::unordered_map<std::string, ability_stats_t> heals_by;
};

struct fight_t
{
	std::string name;  // the NPC this fight is with
	uint32_t serial = 0;  // which records are this fight's (open log only; 0 = none)
	std::vector<uint32_t> parts;  // a merged fight: the serials it's made of

	// the record serials this fight covers
	std::vector<uint32_t> Serials () const { return parts.empty() ? std::vector<uint32_t>{ serial } : parts; }
	time_t start = 0;
	time_t end = 0;  // last damage or miss involving the NPC
	bool killed = false;  // the NPC's death was seen
	bool hit_yet = false;  // (not saved) the NPC has been hit: start moves to the first hit on it
	std::unordered_map<std::string, combatant_t> people;

	int active_seconds = 0;  // merged fights: time actually fighting (gaps left out)

	int Seconds () const { return active_seconds > 0 ? active_seconds : (int)(end - start) + 1; }
	static int64_t DamageOut (const combatant_t &person) { return person.dmg_melee + person.dmg_nuke + person.dmg_dot + person.dmg_ds; }
};

// eqlp: who a failed feign death counts for (the app: monks, by their class at the time); none set = everyone
void Fight_SetFeignFilter (bool (*counts)(const char *name));

// "Riposte", "Flurry"...: the tag for HIT_* bit number `bit`
const char *Fight_TagName (int bit);

// the big once-in-a-while spells EQLogParser marks on a player (combatant_t::specials)
enum special_t
{
	SPECIAL_HARM_TOUCH,
	SPECIAL_MANA_BURN,
	SPECIAL_LIFE_BURN,
	NUM_SPECIALS
};

// "HT", "MB", "LB"; and the full names
const char *Fight_SpecialShort (int special);
const char *Fight_SpecialName (int special);

// seconds a person spent doing damage: first to last hit in each fight, fights
// 6 s or less apart counted as one stretch (EQLogParser's rule); 0 = none
int Fight_DamageSeconds (const combatant_t &person);

struct fight_log_t;
// eqlp: `who`'s average over their last `count` closed fights that had any of it, pets counted as theirs: damage (DPS over
// their own damage time, as the DPS column) or heals (over the fight's length). Total over total time, so long fights count most.
// *fights_used = how many it found (0 = none: returns 0)
double Fight_RecentAverage (const fight_log_t &log, const std::string &who, int count, bool heals, int *fights_used);

// is this a player name? One capitalised word, no pet "`s" tail, and not
// a single-word NPC the log has shown to be one
bool Fight_IsPlayerName (const char *name);

// what the log says about names: players talk on player channels, show in
// /who, own pets; a known player fighting a player-looking name makes it an NPC
void Fight_MarkPlayer (const std::string &name);
void Fight_MarkNpc (const std::string &name);
bool Fight_IsKnownPlayer (const std::string &name);
void Fight_ResetNames ();  // another character's log: learn names afresh (what was fixed by hand stays)

// eqlp: surer than the above (src/names.h has the lines that say so): a name proven to be a player is one,
// even if a fight had made it look like an NPC; one that casts pets' spells is a pet, its owner not known yet
void Fight_ProvePlayer (const std::string &name);
void Fight_MarkPet (const std::string &name);
// a pet nobody asked "/pet who leader": its row is "Kebaner (pet)"
bool Fight_IsUnclaimedPet (const std::string &name);

// eqlp: what a name is, said by hand: beats everything the log says (saved in names.txt)
enum name_kind_t
{
	NAME_AUTO,  // not fixed: worked out from the log
	NAME_PLAYER,
	NAME_PET,  // owner not known
	NAME_MOB,
};
void Fight_FixName (const std::string &name, name_kind_t kind);
name_kind_t Fight_NameFix (const std::string &name);
const std::unordered_map<std::string, name_kind_t> &Fight_NameFixes ();
int Fight_NamesVersion ();  // goes up when a name changes sides, or becomes a pet: shown fights fold again

// "Quorra`s warder", "Fennick`s charmed velium hunter" -> the player (pet damage goes to the owner); else name
std::string Fight_OwnerOf (const char *name);

// a name EQ could have made for a summoned pet ("Kebaner", "Gartik"): such a name
// that never showed as a player is shown as "Kebaner (pet)", not a raider
bool Fight_IsSummonedPetName (const char *name);

// pet name -> owner, learned from /pet who leader answers. Kept apart from
// the fights so a pet named late still folds into fights seen before.
typedef std::unordered_map<std::string, std::string> pet_map_t;

struct fight_log_t
{
	std::vector<fight_t> done;  // closed fights, in the order they closed
	std::vector<fight_t> open;  // one per NPC being fought right now
	int last_active = -1;  // index into open
	// eqlp: mobs with no "a"/"an" seen lower-case mid-sentence ("You kick myconid reaver"); EQ capitalises them at a
	// sentence start ("Myconid reaver hits YOU"), so that spelling is folded back to this one
	std::unordered_set<std::string> lowercase_mobs;
	pet_map_t pets;
	bool pets_changed = false;  // a pet was added or got a new owner since pets.txt was saved
	bool reading_old = false;  // the backlog: old lines add pets, never change a known owner
	record_store_t records;  // every event, for the detail views
	charm_watch_t charms;  // charmed mobs fight for whoever charmed them
	uint32_t next_serial = 1;
	// eqlp: failed feigns counted in the last few seconds (fight serial, who, when), taken back if a mob's
	// mass feign (Wave of Death) shows up around them; and when the last mass feign landed
	struct feign_t
	{
		uint32_t serial = 0;
		std::string who;
		time_t when = 0;
	};
	std::vector<feign_t> recent_feigns;
	time_t last_mass_feign = 0;
	// eqlp: mez breaks seen before their mob's fight opened (the line comes before the hit that broke it);
	// counted when the fight opens within MEZ_BREAK_WAIT seconds, else dropped (nobody fought it)
	struct mez_break_t
	{
		std::string mob;
		std::string breaker;
		time_t when = 0;
	};
	std::vector<mez_break_t> pending_mez_breaks;
};

// one fight covering several: summed people, earliest start to latest end,
// named after the NPC that took the most damage, "+2" for the others. Its
// Seconds() is the time any of them was going: gaps between them longer than
// JOIN_GAP don't count and overlaps count once, so DPS is the real average over the set.
fight_t Fight_Merge (const std::vector<const fight_t *> &fights);

// the same with nobody in it: just the name, times, kill and parts, for a row in a list
fight_t Fight_MergeHeader (const std::vector<const fight_t *> &fights);

// the time these fights cover: their start..end spans in order, ones that overlap or are JOIN_GAP or less apart joined
std::vector<std::pair<time_t, time_t>> Fight_Spans (const std::vector<const fight_t *> &fights);

// the log's own fights a shown one is made of (itself, or everything merged into it), first one first
std::vector<const fight_t *> Fight_Parts (const fight_log_t &log, const fight_t &fight);

// copy of `fight` with each known pet's numbers added into its owner
fight_t Fight_FoldPets (const fight_t &fight, const pet_map_t &pets);

// in a fight with its pets folded in: is this row one of ours, and the rows what a name took and did are on
// (an unclaimed summoned pet's is "Kebaner (pet)"; what a pet did is its owner's)
bool Fight_IsOurs (const fight_t &folded, const std::string &row);
std::string Fight_OwnRow (const fight_t &folded, const std::string &name);
std::string Fight_DoerRow (const fight_t &folded, const pet_map_t &pets, const std::string &name);

// eqlp: the fight with its players added up into rows named by row_of (their raid group); NPCs are left out
fight_t Fight_FoldInto (const fight_t &fight, const std::function<std::string(const std::string &player)> &row_of);

// pets.txt: one "pet owner" pair a line. Load merges into `pets`, but leaves out mobs that were charmed once
// (older versions saved those too; they stay in the file).
bool Fight_LoadPets (pet_map_t *pets, const char *path);
// takes names fixed as players or mobs out of the pets (pets.txt itself keeps every entry)
void Fight_DropFixedPets (pet_map_t *pets);
bool Fight_SavePets (const pet_map_t &pets, const char *path);

void Fight_Init (fight_log_t *log);
void Fight_Feed (fight_log_t *log, const log_event_t *event);

// closes the open fight when it has gone idle by `now` (call on a timer
// when tailing a live log, and once at end of file with force = true)
void Fight_Tick (fight_log_t *log, time_t now, bool force);
