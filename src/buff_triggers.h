// buff_triggers.h -- buff and spell timers as ordinary triggers, the way
// EQLogParser and GINA packs do them.
//
// A buff on you: the spell's "lands on you" text starts a timer as long as the
// spell file says, its "wears off" text (or your death) ends it early, and a
// warning can say "<buff> fading" before it ends. Your spell on someone else:
// "{S} has been mesmerized." starts a bar per target, "Your Mesmerize spell
// has worn off of {S}." or the target dying ends it. "Your X spell has worn off
// of {S}." can also be said on its own. Nothing here runs by itself: the app
// adds these to the trigger list, where they can be edited like any other.

#pragma once

#include "spells.h"
#include "trigger.h"

#include <string>

// trigger folders they go in
extern const char *const BUFF_GROUP_ON_YOU;  // "Buffs / On you"
extern const char *const BUFF_GROUP_ON_OTHERS;  // "Buffs / Your spells on others"
extern const char *const BUFF_GROUP_WORN_OFF;  // "Buffs / Worn off"
extern const char *const BUFF_GROUP_CASTS;  // "Buffs / Your casts"

// the variable the "your casts" trigger sets to the spell you last began casting
extern const char *const BUFF_LAST_CAST_VAR;  // "mycast"

// text escaped to match itself in a regex
std::string BuffTriggers_Escape (const std::string &text);

// a timer for a buff on you; warn_seconds 0 = no "fading" warning. cast_seen_only: it starts only when
// someone (you too) was seen casting this spell in the last 15 s, for a landing line other spells of
// other lengths share (BuffTriggers_CastsSeen keeps track). false if the spell has no landing text or no
// set length.
bool BuffTriggers_OnYou (const spell_info_t &spell, int warn_seconds, bool cast_seen_only, trigger_t *out);

// true when other buffs land with this spell's line but last a different time: a trigger can't
// tell them apart by the line alone (a bard's Chorus pulse and a 15 minute Breath of Life)
bool BuffTriggers_LandingShared (const spell_db_t &db, const spell_info_t &spell);

// a timer per target for your spell on someone else; warn_seconds 0 = no warning.
// It only starts when your last cast was this spell (BuffTriggers_LastCast keeps track).
bool BuffTriggers_OnOthers (const spell_info_t &spell, int warn_seconds, trigger_t *out);

// "Your <spell> spell has worn off of {S}." -> shows and says "<spell> worn off {S}"
trigger_t BuffTriggers_WornOff (const std::string &spell_name);

// remembers the spell you last began casting or singing, for 15 s (BUFF_LAST_CAST_SECONDS)
trigger_t BuffTriggers_LastCast ();
// your cast failed (interrupted, fizzled, resisted): nothing of it lands, so it's forgotten
trigger_t BuffTriggers_CastFailed ();
// anyone's cast, you too: sets "cast <spell>" for 15 s, for BuffTriggers_OnYou's cast_seen_only
trigger_t BuffTriggers_CastsSeen ();
extern const float BUFF_LAST_CAST_SECONDS;
