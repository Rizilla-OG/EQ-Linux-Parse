// eq_log.h -- one EverQuest Live log line turned into one event.
//
// The log is plain text, one event per line, each line led by a fixed
// "[Sat Nov 28 19:33:41 2026] " stamp. Log_ParseLine reads the stamp,
// works out which kind of line it is and pulls out who did what to whom
// for how much. "You", "YOU", "YOUR" and "itself" are folded into real
// names so every later stage only ever sees names.

#pragma once

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>

enum event_type_t : uint8_t
{
	EV_NONE,  // line we do not care about (chat, faction, system spam)
	EV_MELEE,  // "X slashes Y for N points of damage."
	EV_MISS,  // "X tries to slash Y, but misses!" (and parry/dodge/riposte/block)
	EV_NUKE,  // "X hit Y for N points of fire damage by SPELL."
	EV_DOT,  // "Y has taken N damage from SPELL by X." / "...damage by SPELL."
	EV_DS,  // "Y is pierced by X's thorns for N points of non-melee damage."
	EV_HEAL,  // "X healed Y for A (B) hit points by SPELL."
	EV_DEATH,  // "X has died." / "You have slain X!" / "X has been slain by Y!"
	EV_CAST,  // "X begins casting SPELL." / "...singing SONG." / "X activates Berate." (kind in miss)
	EV_CHAT,  // "X tells the raid, '...'" and the like
	EV_PET_OWNER,  // "Halvane says, 'My leader is Fennick.'" (/pet who leader) -- source pet, target owner
	EV_RESIST,  // "You resist a guard's Root!" / "Arbiter Korazhk resisted your Strike!" -- source caster, target resister
	EV_TAUNT,  // "X has captured Y's attention!" -- result (taunt_result_t) in miss
	EV_LOGON,  // "Logging to 'eqlog.txt' is now *ON*." -- session marker
	EV_ATTACK_FAIL,  // "Your target is too far away, get closer!" -- why (attack_fail_t) in miss, source = you
	EV_FEIGN_FAIL,  // "X has fallen to the ground." -- a feign death that failed, source = X; miss 1 = a mob's
					// mass feign landed ("X falls to the ground and convulses.", Wave of Death): not anyone's fail
	EV_MEZ_BREAK,  // "A goblin has been awakened by Bob." -- source = Bob (who broke it), target = the mob
	EV_CAST_FAIL,  // "Bob's Root spell is interrupted." / "Your Root spell fizzles!" -- how (cast_fail_t) in miss
};

// why you couldn't swing, for EV_ATTACK_FAIL
enum attack_fail_t : uint8_t
{
	ATTACK_TOO_FAR,  // "Your target is too far away, get closer!"
	ATTACK_NO_SIGHT,  // "You cannot see your target."
	ATTACK_NO_TARGET,  // "You must first click on the being you wish to attack!"
};

// how a swing failed, for EV_MISS
enum miss_kind_t : uint8_t
{
	MISS_MISS,
	MISS_PARRY,
	MISS_DODGE,
	MISS_RIPOSTE,
	MISS_BLOCK,
	MISS_INVULN,  // "...but Y is INVULNERABLE!"
	MISS_ABSORB,  // "...but Y's magical skin absorbs the blow!"
};

// a spell's resist type: from "for 512 points of fire damage by X", or the
// spell file (spells_us.txt [29] + 1)
enum resist_type_t : uint8_t
{
	RESIST_UNKNOWN,  // not said
	RESIST_UNRESISTABLE,
	RESIST_MAGIC,
	RESIST_FIRE,
	RESIST_COLD,
	RESIST_POISON,
	RESIST_DISEASE,
	RESIST_CHROMATIC,  // the lowest of the resists
	RESIST_PRISMATIC,  // their average
	RESIST_PHYSICAL,
	RESIST_CORRUPTION,
	NUM_RESISTS
};

// "Fire", "Cold"... ("" for RESIST_UNKNOWN)
const char *Log_ResistName (int resist);

// what an EV_CAST was, in log_event_t::miss
enum cast_kind_t : uint8_t
{
	CAST_SPELL,  // "begins casting"
	CAST_SONG,  // "begins singing"
	CAST_ABILITY,  // "activates": disciplines and abilities
};

// why a cast came to nothing, for EV_CAST_FAIL. An interrupt follows its "begins casting" line;
// a fizzle has no such line at all: the cast never started
enum cast_fail_t : uint8_t
{
	CAST_INTERRUPTED,  // "... spell is interrupted."
	CAST_FIZZLED,  // "... spell fizzles!"
};

// how a taunt went, in log_event_t::miss
enum taunt_result_t : uint8_t
{
	TAUNT_TOOK,  // "has captured Y's attention!"
	TAUNT_PARTIAL,  // "was partially successful in capturing Y's attention."
	TAUNT_FAILED,  // "failed to taunt Y."
};

// trailing "(Critical Flurry)" style tags, as bits
enum
{
	HIT_CRIT = 1 << 0,
	HIT_RIPOSTE = 1 << 1,
	HIT_FLURRY = 1 << 2,
	HIT_RAMPAGE = 1 << 3,
	HIT_LUCKY = 1 << 4,
	HIT_TWINCAST = 1 << 5,
	HIT_FINISHING = 1 << 6,
	HIT_DOUBLEBOW = 1 << 7,
	HIT_HEADSHOT = 1 << 8,
	HIT_ASSASSINATE = 1 << 9,
	HIT_SLAY = 1 << 10,  // slay undead / decapitate / deadly strike
	HIT_STRIKETHRU = 1 << 11,
	HIT_WILDRAMPAGE = 1 << 12,
};

#define LOG_NAME_LEN 64
#define LOG_SPELL_LEN 80

struct log_event_t
{
	time_t when;
	event_type_t type;
	uint8_t miss;  // miss_kind_t for EV_MISS; cast_kind_t, taunt_result_t; damage_kind_t for damage
	uint8_t resist;  // resist_type_t: the damage type a nuke line names
	uint16_t flags;  // HIT_* bits
	int32_t amount;  // damage, or heal actually landed
	int32_t full;  // heal before overheal cut; == amount otherwise
	char source[LOG_NAME_LEN];  // who did it ("" when the log does not say)
	char target[LOG_NAME_LEN];  // who took it
	char spell[LOG_SPELL_LEN];  // spell, song or melee verb ("punch")
};

// the logging character; "You"/"YOU" become this. Set before parsing.
void Log_SetPlayer (const char *name);
const char *Log_Player ();

// parses one line (no trailing newline needed). Returns false for lines that
// are not even log lines (no stamp). EV_NONE lines still return true.
bool Log_ParseLine (const char *line, int len, log_event_t *out);

// "punch", "frenzy on": one of the melee verbs the parser stores
bool Log_IsMeleeVerb (const char *verb);

// parse just the "[Sat Nov 28 19:33:41 2026]" stamp; 0 when malformed
time_t Log_ParseStamp (const char *line, int len);

// now on the log's clock: local time read as UTC, like the stamps
time_t Log_Now ();

// reads one whole line (any length, line end kept) into line; false at end
bool Log_ReadLine (FILE *file, std::string *line);

// "eqlog_Rizilla_frostreaver.txt" -> "Rizilla"; false if name does not match
bool Log_PlayerFromPath (const char *path, char *name, int name_size);

// a line's text after the stamp: is it your own spell failing? "Your Root spell is interrupted.",
// "Your Root spell fizzles!" (and the older "Your spell ..." forms). `spell` gets the name, or ""
bool Log_MySpellFailed (const char *body, int len, std::string *spell);
