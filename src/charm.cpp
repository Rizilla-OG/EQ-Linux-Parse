// charm.cpp -- who a charmed mob is fighting for, see charm.h.

#include "charm.h"
#include "fight.h"
#include "files.h"
#include "spells.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace
{
constexpr int LAND_SLACK = 2;  // log times are whole seconds, and the landing line can be a bit late
constexpr int LONGEST_CAST = 12;  // s; an older cast has landed, or never will
constexpr int TICK = 6;  // spells last whole ticks, the first one a part of one
constexpr int LEADER_SECONDS = 360;  // a mob that named its leader: the spell isn't known, so neither is its length

// a charm, or another spell that says the same when it lands
struct candidate_t
{
	std::vector<std::string> charm_texts;  // " has been charmed."
	std::vector<std::string> other_texts;
	int cast_seconds = 0;
	int seconds = 0;  // -1 = until it ends
};
std::unordered_map<std::string, candidate_t> candidates;  // lowercase spell name

bool EndsWithAny (std::string_view body, const std::vector<std::string> &texts)
{
	return std::any_of(texts.begin(), texts.end(), [body] (const std::string &text)
		{ return body.size() > text.size() && body.compare(body.size() - text.size(), text.size(), text) == 0; });
}

// "A velium hunter" starts a sentence, "a velium hunter" doesn't: one key for both
std::string Key (const std::string &mob)
{
	std::string key = mob;
	if (!key.empty())
		key[0] = (char)tolower((unsigned char)key[0]);
	return key;
}

void Release (charm_watch_t *watch, const std::string &owner)
{
	for (auto charm = watch->held.begin(); charm != watch->held.end();)
		charm = charm->second.owner == owner ? watch->held.erase(charm) : std::next(charm);
}

void Hold (charm_watch_t *watch, const std::string &mob, const std::string &owner, time_t until)
{
	Release(watch, owner);  // nobody has two
	watch->held[Key(mob)] = { owner, until };
}

// "a velium hunter has been charmed.": whose cast was that?
void Landing (charm_watch_t *watch, std::string_view body, time_t when)
{
	auto fits = watch->casts.end();
	size_t text_length = 0;
	for (auto cast = watch->casts.begin(); cast != watch->casts.end(); ++cast)
	{
		auto spell = candidates.find(cast->spell);
		if (spell == candidates.end() || when - cast->when > spell->second.cast_seconds + LAND_SLACK)
			continue;
		const bool charm = EndsWithAny(body, spell->second.charm_texts);
		if (!charm && !EndsWithAny(body, spell->second.other_texts))
			continue;
		if (fits != watch->casts.end() && fits->who != cast->who)
			return;  // two people's casts fit: a guess would give one the other's damage
		fits = cast;  // their newest one
		text_length = 0;
		for (const std::string &text : spell->second.charm_texts)
		{
			if (charm && body.size() > text.size() && body.compare(body.size() - text.size(), text.size(), text) == 0)
				text_length = text.size();
		}
	}
	if (fits == watch->casts.end())
		return;
	const candidate_t &spell = candidates[fits->spell];
	const std::string owner = fits->who, mob(body.substr(0, body.size() - text_length));
	watch->casts.erase(fits);
	if (text_length && !Fight_IsPlayerName(Fight_OwnerOf(mob.c_str()).c_str()))  // a mob can charm one of us as well
		Hold(watch, mob, owner, spell.seconds > 0 ? when + spell.seconds + TICK : 0);
}
}

void Charm_SetSpells (const spell_db_t &db)
{
	candidates.clear();
	std::unordered_map<std::string, bool> texts;
	for (const spell_info_t &spell : db.spells)
	{
		if (spell.charm && !spell.land_other.empty())
			texts[spell.land_other] = true;
	}
	for (const spell_info_t &spell : db.spells)
	{
		if (!texts.count(spell.land_other))
			continue;
		candidate_t &candidate = candidates[Str_Lower(spell.name)];
		std::vector<std::string> &list = spell.charm ? candidate.charm_texts : candidate.other_texts;
		if (std::find(list.begin(), list.end(), spell.land_other) == list.end())
			list.push_back(spell.land_other);
		candidate.cast_seconds = std::max(candidate.cast_seconds, std::min((spell.cast_ms + 999) / 1000, LONGEST_CAST - LAND_SLACK));
		// several versions share a name: the longest
		if (spell.charm && candidate.seconds >= 0)
			candidate.seconds = spell.seconds < 0 ? -1 : std::max(candidate.seconds, spell.seconds);
	}
}

void Charm_Line (charm_watch_t *watch, std::string_view body, const log_event_t &event)
{
	static const std::string_view worn_off = " spell has worn off";
	switch (event.type)
	{
	case EV_CAST:
	{
		std::string spell = Str_Lower(event.spell);
		if (candidates.count(spell) && Fight_IsPlayerName(event.source))
			watch->casts.push_back({ event.source, std::move(spell), event.when });
		return;
	}
	case EV_CAST_FAIL:
	{
		if (event.miss != CAST_INTERRUPTED)
			return;
		const std::string spell = Str_Lower(event.spell);
		auto cast = std::find_if(watch->casts.rbegin(), watch->casts.rend(), [&] (const charm_watch_t::cast_t &made)
			{ return made.who == event.source && made.spell == spell; });
		if (cast != watch->casts.rend())
			watch->casts.erase(std::next(cast).base());
		return;
	}
	case EV_PET_OWNER:
		if (Charm_IsMobName(event.source) && !Charm_Owner(*watch, event.source, event.when))
			Hold(watch, event.source, event.target, event.when + LEADER_SECONDS);
		return;
	case EV_DEATH:
		Release(watch, event.target);
		return;
	case EV_LOGON:
		watch->casts.clear();
		watch->held.clear();
		return;
	default:
		break;
	}
	if (!watch->casts.empty())
	{
		watch->casts.erase(std::remove_if(watch->casts.begin(), watch->casts.end(), [&] (const charm_watch_t::cast_t &cast)
							   { return event.when - cast.when > LONGEST_CAST || event.when < cast.when; }),
			watch->casts.end());
		Landing(watch, body, event.when);
	}
	if (watch->held.empty() || body.compare(0, 3, "You") != 0)
		return;
	// "Your Allure spell has worn off of a velium hunter."
	const size_t worn = body.compare(0, 5, "Your ") == 0 ? body.find(worn_off) : std::string_view::npos;
	if (worn != std::string_view::npos && worn > 5)
	{
		auto spell = candidates.find(Str_Lower(std::string(body.substr(5, worn - 5))));
		if (spell != candidates.end() && !spell->second.charm_texts.empty())
			Release(watch, Log_Player());
	}
	// zoned: charmed mobs stay behind ("...an area where levitation effects do not function." isn't a zone)
	else if (body.compare(0, 17, "You have entered ") == 0 && body.compare(17, 8, "an area ") != 0)
	{
		watch->casts.clear();
		watch->held.clear();
	}
}

const std::string *Charm_Owner (const charm_watch_t &watch, const std::string &mob, time_t when)
{
	if (watch.held.empty() || mob.empty())
		return nullptr;
	auto charm = watch.held.find(Key(mob));
	return charm != watch.held.end() && (!charm->second.until || when <= charm->second.until) ? &charm->second.owner : nullptr;
}

std::string Charm_RowName (const std::string &owner, const std::string &mob)
{
	size_t name = 0;
	for (const char *article : { "a ", "an ", "the ", "A ", "An ", "The " })
	{
		if (mob.compare(0, strlen(article), article) == 0)
			name = strlen(article);
	}
	return owner + "`s charmed " + mob.substr(name);
}

bool Charm_IsMobName (const std::string &name)
{
	return name.find(' ') != std::string::npos && Fight_OwnerOf(name.c_str()) == name;
}
