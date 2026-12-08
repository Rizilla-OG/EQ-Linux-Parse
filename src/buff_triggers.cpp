// buff_triggers.cpp -- builds buff and spell timers as triggers (see buff_triggers.h).

#include "buff_triggers.h"

#include <algorithm>
#include <cstring>

const char *const BUFF_GROUP_ON_YOU = "Buffs / On you";
const char *const BUFF_GROUP_ON_OTHERS = "Buffs / Your spells on others";
const char *const BUFF_GROUP_WORN_OFF = "Buffs / Worn off";
const char *const BUFF_GROUP_CASTS = "Buffs / Your casts";
const char *const BUFF_LAST_CAST_VAR = "mycast";
const float BUFF_LAST_CAST_SECONDS = 15;  // a cast's landing comes within this (long casts are ~10 s)

std::string BuffTriggers_Escape (const std::string &text)
{
	std::string out;
	for (char c : text)
	{
		if (strchr("\\^$.|?*+()[]{}", c))
			out += '\\';
		out += c;
	}
	return out;
}

namespace
{
end_early_t Ender (const std::string &pattern)
{
	end_early_t ender;
	ender.pattern = pattern;
	ender.regex = true;
	return ender;
}

// a warning only when it's shorter than the timer: EQLogParser skips one as long as the timer, or longer
float WarnFor (int warn_seconds, int length)
{
	return warn_seconds > 0 && warn_seconds < length ? (float)warn_seconds : 0.0f;
}
}

bool BuffTriggers_LandingShared (const spell_db_t &db, const spell_info_t &spell)
{
	auto sharing = db.by_land.find(spell.land_you);
	if (sharing == db.by_land.end())
		return false;
	return std::any_of(sharing->second.begin(), sharing->second.end(), [&] (int index)
		{ return db.spells[index].beneficial && db.spells[index].seconds != spell.seconds; });
}

bool BuffTriggers_OnYou (const spell_info_t &spell, int warn_seconds, bool cast_seen_only, trigger_t *out)
{
	if (spell.land_you.empty() || spell.seconds <= 0)
		return false;
	trigger_t trigger;
	trigger.name = spell.name;
	trigger.group = BUFF_GROUP_ON_YOU;
	trigger.comments = "Made from the game's spell file: starts when it lands on you, ends when it wears off or you die.";
	trigger.pattern = "^" + BuffTriggers_Escape(spell.land_you) + "$";
	trigger.regex = true;
	if (cast_seen_only)
	{
		// other spells land with this line too, for other lengths: only when someone was seen casting this one
		trigger.condition = "cast " + spell.name + " != ";
		trigger.comments += " Other spells land with the same line, so it only starts when someone was seen casting it in the last 15 s (needs \"Casts seen\" on).";
	}
	trigger.timer_seconds = (float)spell.seconds;
	trigger.timer_name = spell.name;
	trigger.timer_again = TIMER_RESTART;
	trigger.warning_seconds = WarnFor(warn_seconds, spell.seconds);
	if (trigger.warning_seconds > 0)
	{
		trigger.warning_display = spell.name + " fading";
		trigger.warning_speak = spell.name + " fading";
	}
	if (!spell.fade.empty())
		trigger.end_early.push_back(Ender("^" + BuffTriggers_Escape(spell.fade) + "$"));
	// one pattern for your death: a .tgf holds only 3 enders
	trigger.end_early.push_back(Ender("^(?:You have been slain by .+!|You died\\.)$"));
	trigger.end_early_display = "{null}";
	trigger.end_early_speak = "{null}";
	*out = trigger;
	return true;
}

bool BuffTriggers_OnOthers (const spell_info_t &spell, int warn_seconds, trigger_t *out)
{
	if (spell.land_other.size() < 2 || spell.seconds <= 0)
		return false;
	std::string name = BuffTriggers_Escape(spell.name);
	trigger_t trigger;
	trigger.name = spell.name + " on others";
	trigger.group = BUFF_GROUP_ON_OTHERS;
	trigger.comments = "Made from the game's spell file: a bar per target when your " + spell.name +
					   " lands, ended when it wears off or the target dies. Needs the \"Your last cast\" trigger on.";
	trigger.pattern = "^{S}" + BuffTriggers_Escape(spell.land_other) + "$";
	trigger.regex = true;
	trigger.condition = std::string(BUFF_LAST_CAST_VAR) + " == " + spell.name;
	trigger.timer_seconds = (float)spell.seconds;
	trigger.timer_name = spell.name + " {S}";
	trigger.timer_again = TIMER_RESTART;
	trigger.warning_seconds = WarnFor(warn_seconds, spell.seconds);
	if (trigger.warning_seconds > 0)
	{
		trigger.warning_display = spell.name + " fading on {S}";
		trigger.warning_speak = spell.name + " fading on {S}";
	}
	trigger.end_early.push_back(Ender("^Your " + name + " spell has worn off of {S}\\.$"));
	// one pattern for the target's death: a .tgf holds only 3 enders
	trigger.end_early.push_back(Ender("^(?:{S} (?:has been|was) slain by .+!|You have slain {S}!|{S} (?:has )?died\\.)$"));
	trigger.end_early_display = "{null}";
	trigger.end_early_speak = "{null}";
	*out = trigger;
	return true;
}

trigger_t BuffTriggers_WornOff (const std::string &spell_name)
{
	trigger_t trigger;
	trigger.name = spell_name + " worn off";
	trigger.group = BUFF_GROUP_WORN_OFF;
	trigger.pattern = "^Your " + BuffTriggers_Escape(spell_name) + " spell has worn off of {S}\\.$";
	trigger.regex = true;
	trigger.display = spell_name + " worn off {S}";
	trigger.speak = spell_name + " worn off {S}";
	return trigger;
}

trigger_t BuffTriggers_LastCast ()
{
	trigger_t trigger;
	trigger.name = "Your last cast";
	trigger.group = BUFF_GROUP_CASTS;
	trigger.comments = "Remembers the spell you last began casting for 15 s (in the variable mycast), so the timers in "
					   "\"Your spells on others\" start for your own spells and not someone else's.";
	trigger.pattern = "^You begin (?:casting|singing) (?<spell>.+)\\.$";
	trigger.regex = true;
	trigger.var_action = VAR_SET;
	trigger.var_name = BUFF_LAST_CAST_VAR;
	trigger.var_value = "{spell}";
	trigger.var_seconds = BUFF_LAST_CAST_SECONDS;
	return trigger;
}

trigger_t BuffTriggers_CastsSeen ()
{
	trigger_t trigger;
	trigger.name = "Casts seen";
	trigger.group = BUFF_GROUP_CASTS;
	trigger.comments = "Remembers for 15 s each spell anyone (you too) begins casting or singing, in the variable \"cast <spell>\", "
					   "for buffs whose landing line other spells share.";
	trigger.pattern = "^(?:You begin|.+ begins) (?:casting|singing) (?<spell>.+)\\.$";
	trigger.regex = true;
	trigger.var_action = VAR_SET;
	trigger.var_name = "cast {spell}";
	trigger.var_value = "yes";
	trigger.var_seconds = BUFF_LAST_CAST_SECONDS;
	return trigger;
}

trigger_t BuffTriggers_CastFailed ()
{
	trigger_t trigger;
	trigger.name = "Your cast failed";
	trigger.group = BUFF_GROUP_CASTS;
	trigger.comments = "Forgets your last cast when it was interrupted, fizzled or resisted: nothing of it landed.";
	trigger.pattern = "^(?:Your (?:.+ )?spell (?:is interrupted\\.|fizzles!)|Your target resisted the .+ spell\\.|.+ resisted your .+!)$";
	trigger.regex = true;
	trigger.var_action = VAR_CLEAR;
	trigger.var_name = BUFF_LAST_CAST_VAR;
	return trigger;
}
