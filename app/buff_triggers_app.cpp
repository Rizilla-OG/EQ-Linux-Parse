// buff_triggers_app.cpp -- buff timers as triggers, for the app: one per
// spell, made from the game's spell file (src/buff_triggers.h), plus the
// one-time move of the old built-in buff timers' choices into triggers.

#include "app.h"
#include "buff_triggers.h"
#include "files.h"

#include <algorithm>

namespace
{
const char *GroupOf (buff_trigger_kind_t kind)
{
	return kind == BUFF_ON_YOU ? BUFF_GROUP_ON_YOU : kind == BUFF_ON_OTHERS ? BUFF_GROUP_ON_OTHERS
																			: BUFF_GROUP_WORN_OFF;
}

std::string NameOf (buff_trigger_kind_t kind, const std::string &spell)
{
	return kind == BUFF_ON_YOU ? spell : kind == BUFF_ON_OTHERS ? spell + " on others"
																: spell + " worn off";
}

bool HaveTrigger (const std::vector<trigger_t> &triggers, const std::string &group, const std::string &name)
{
	return std::any_of(triggers.begin(), triggers.end(), [&] (const trigger_t &trigger)
		{ return trigger.group == group && trigger.name == name; });
}

// the spell file's entry for a name that can time it: lands with a text, lasts a set time
const spell_info_t *Timeable (const std::string &spell, buff_trigger_kind_t kind)
{
	const spell_db_t &db = Spells_Db();
	auto found = db.by_name.find(Str_Lower(spell));
	if (found == db.by_name.end())
		return nullptr;
	for (int index : found->second)
	{
		const spell_info_t &info = db.spells[index];
		const std::string &text = kind == BUFF_ON_YOU ? info.land_you : info.land_other;
		if (info.seconds > 0 && !text.empty())
			return &info;
	}
	return nullptr;
}

// the buff-on-you trigger that already starts on this spell's landing line, if any: spells that land with
// the same text (songs: "Breath of Life", "Chorus of Replenishment") share one, or one landing starts several bars
// (a spell timed only on a seen cast has a condition of its own, so it never shares)
bool CastSeenOnly (const spell_info_t &info)
{
	return !info.self_only && BuffTriggers_LandingShared(Spells_Db(), info);
}

const trigger_t *SameLanding (const std::vector<trigger_t> &triggers, const std::string &spell)
{
	const spell_info_t *info = Timeable(spell, BUFF_ON_YOU);
	trigger_t made;
	if (!info || CastSeenOnly(*info) || !BuffTriggers_OnYou(*info, 0, false, &made))
		return nullptr;
	auto found = std::find_if(triggers.begin(), triggers.end(), [&] (const trigger_t &trigger)
		{ return trigger.group == BUFF_GROUP_ON_YOU && trigger.pattern == made.pattern && trigger.condition.empty(); });
	return found == triggers.end() ? nullptr : &*found;
}
}

bool BuffTriggers_Have (const std::vector<trigger_t> &triggers, buff_trigger_kind_t kind, const std::string &spell)
{
	return HaveTrigger(triggers, GroupOf(kind), NameOf(kind, spell)) || (kind == BUFF_ON_YOU && SameLanding(triggers, spell));
}

bool BuffTriggers_Add (std::vector<trigger_t> *triggers, buff_trigger_kind_t kind, const std::string &spell, int warn_seconds)
{
	if (BuffTriggers_Have(*triggers, kind, spell))
		return false;
	trigger_t trigger;
	if (kind == BUFF_WORN_OFF)
		trigger = BuffTriggers_WornOff(spell);
	else
	{
		const spell_info_t *info = Timeable(spell, kind);
		if (!info)
			return false;
		bool made = kind == BUFF_ON_YOU ? BuffTriggers_OnYou(*info, warn_seconds, CastSeenOnly(*info), &trigger)
										: BuffTriggers_OnOthers(*info, warn_seconds, &trigger);
		if (!made)
			return false;
	}
	triggers->push_back(trigger);
	// timers that start only after a cast of the spell need the triggers that keep track
	BuffTriggers_KeepCasts(triggers);
	return true;
}

// eqlp: what the old built-in timers did, as triggers: each buff seen on you, each of your spells seen
// on others, each "worn off"; switched on where the old one showed a bar or spoke
int BuffTriggers_FromOldChoices (std::vector<trigger_t> *triggers)
{
	size_t before = triggers->size();
	auto add = [&] (buff_trigger_kind_t kind, const std::string &spell, int warn_seconds, bool enabled)
	{
		if (!BuffTriggers_Add(triggers, kind, spell, warn_seconds))
			return;
		auto made = std::find_if(triggers->begin(), triggers->end(), [&] (const trigger_t &trigger)
			{ return trigger.group == GroupOf(kind) && trigger.name == NameOf(kind, spell); });
		if (made != triggers->end())
			made->enabled = enabled;
	};
	// buffs that showed or spoke first: when spells share a landing line, theirs is the one kept
	for (bool switched_on : { true, false })
	{
		for (auto &[spell, pref] : Buffs_Prefs())
		{
			bool speaks = cfg.buff_alerts && pref.speak;
			bool enabled = speaks || (cfg.buff_bars && pref.bar);
			if (enabled == switched_on)
				add(BUFF_ON_YOU, spell, speaks ? cfg.buff_warn_seconds : 0, enabled);
		}
	}
	for (auto &[spell, pref] : Buffs_TargetPrefs())
	{
		bool warns = cfg.target_timers && pref.warn;
		bool enabled = cfg.target_timers && (pref.bar || pref.warn);
		add(BUFF_ON_OTHERS, spell, warns ? cfg.target_warn_seconds : 0, enabled);
	}
	for (auto &[spell, pref] : Buffs_WornPrefs())
		add(BUFF_WORN_OFF, spell, 0, cfg.buff_alerts && pref.alert);
	BuffTriggers_KeepCasts(triggers);
	return (int)(triggers->size() - before);
}

// eqlp: the cast-keeping triggers follow the timers that need them: "Your last cast" and "Your cast failed" are on
// while any of your spells on others is, "Casts seen" while any buff on you timed only on a seen cast is. Added
// when missing. Run on every save, so ticking a timer on in the list is enough.
bool BuffTriggers_KeepCasts (std::vector<trigger_t> *triggers)
{
	auto needed = [triggers] (const char *group)
	{
		return std::any_of(triggers->begin(), triggers->end(), [group] (const trigger_t &trigger)
			{ return trigger.enabled && trigger.group == group && !trigger.condition.empty(); });
	};
	bool on_others = needed(BUFF_GROUP_ON_OTHERS);
	bool casts_seen = needed(BUFF_GROUP_ON_YOU);
	bool changed = false;
	for (const trigger_t &helper : { BuffTriggers_LastCast(), BuffTriggers_CastFailed(), BuffTriggers_CastsSeen() })
	{
		bool want = helper.name == BuffTriggers_CastsSeen().name ? casts_seen : on_others;
		auto have = std::find_if(triggers->begin(), triggers->end(), [&] (const trigger_t &other)
			{ return other.group == helper.group && other.name == helper.name; });
		if (have == triggers->end())
		{
			if (!want)
				continue;
			triggers->push_back(helper);
			triggers->back().enabled = true;
			changed = true;
		}
		else if (have->enabled != want)
		{
			have->enabled = want;
			changed = true;
		}
	}
	return changed;
}
