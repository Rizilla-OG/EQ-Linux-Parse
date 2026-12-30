// eq_log.cpp -- turns EverQuest Live log lines into log_event_t.
//
// Every line is "[stamp] body". The body is matched against a small set of
// fixed English shapes, cheapest test first (the tail of the line says most
// of what it is: "points of damage.", "non-melee damage.", "hit points by").
// No regex: lines come in by the thousand during a raid and plain string
// scans keep the parser well under a microsecond a line.
//
// Names are copied as written except for the self words, which are folded:
// You/YOU/YOUR -> the logging character, itself/himself/herself -> the
// source, so "You healed Rizilla" and "Rizilla healed itself" read the same.

#include "eq_log.h"
#include "damage_kind.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <strings.h>

namespace
{
char log_player[LOG_NAME_LEN] = "You";

// melee verbs, third person ("Tibbet slashes") and first ("You slash")
struct melee_verb_t
{
	const char *third;
	const char *first;
};

const melee_verb_t melee_verbs[] = {
	{ "hits", "hit" },
	{ "slashes", "slash" },
	{ "crushes", "crush" },
	{ "pierces", "pierce" },
	{ "bashes", "bash" },
	{ "kicks", "kick" },
	{ "bites", "bite" },
	{ "claws", "claw" },
	{ "punches", "punch" },
	{ "strikes", "strike" },
	{ "backstabs", "backstab" },
	{ "frenzies on", "frenzy on" },
	{ "smashes", "smash" },
	{ "stings", "sting" },
	{ "gores", "gore" },
	{ "mauls", "maul" },
	{ "rends", "rend" },
	{ "slices", "slice" },
	{ "shoots", "shoot" },
	{ "slams", "slam" },
	{ "sweeps", "sweep" },
	{ "learns", "learn" },
	{ "whips", "whip" },
	{ "stabs", "stab" },
	{ "burns", "burn" },
	{ "tails", "tail" },
	{ "flails", "flail" },
};

const int num_melee_verbs = sizeof(melee_verbs) / sizeof(melee_verbs[0]);

// "(Critical Flurry)" words -> HIT_* bits. Longest names first so
// "Wild Rampage" is not read as plain "Rampage".
struct hit_tag_t
{
	const char *word;
	uint16_t bit;
};

const hit_tag_t hit_tags[] = {
	{ "Wild Rampage", HIT_WILDRAMPAGE },
	{ "Rampage", HIT_RAMPAGE },
	{ "Critical", HIT_CRIT },
	{ "Crippling Blow", HIT_CRIT },
	{ "Riposte", HIT_RIPOSTE },
	{ "Flurry", HIT_FLURRY },
	{ "Lucky", HIT_LUCKY },
	{ "Twincast", HIT_TWINCAST },
	{ "Finishing Blow", HIT_FINISHING | HIT_CRIT },  // eqlp: a crit, as EQLogParser counts it
	{ "Double Bow Shot", HIT_DOUBLEBOW },
	{ "Headshot", HIT_HEADSHOT },
	{ "Assassinate", HIT_ASSASSINATE },
	{ "Slay Undead", HIT_SLAY },
	{ "Decapitate", HIT_SLAY },
	{ "Deadly Strike", HIT_SLAY | HIT_CRIT },
	{ "Strikethrough", HIT_STRIKETHRU },
};

const int num_hit_tags = sizeof(hit_tags) / sizeof(hit_tags[0]);

// copies src[0..len) into dst, cut to fit and always terminated
void CopyN (char *dst, int dst_size, const char *src, int len)
{
	if (len < 0)
		len = 0;
	if (len > dst_size - 1)
		len = dst_size - 1;
	memcpy(dst, src, len);
	dst[len] = 0;
}

bool StartsWith (const char *s, const char *prefix)
{
	return strncmp(s, prefix, strlen(prefix)) == 0;
}

bool EndsWith (const char *s, int len, const char *suffix)
{
	int n = (int)strlen(suffix);
	return len >= n && memcmp(s + len - n, suffix, n) == 0;
}

// last occurrence of needle in s[0..len), or nullptr
const char *FindLast (const char *s, int len, const char *needle)
{
	int n = (int)strlen(needle);
	for (int i = len - n; i >= 0; i--)
	{
		if (s[i] == needle[0] && memcmp(s + i, needle, n) == 0)
			return s + i;
	}
	return nullptr;
}

bool IsSelfWord (const char *s, int len)
{
	return (len == 3 && (memcmp(s, "You", 3) == 0 || memcmp(s, "YOU", 3) == 0 || memcmp(s, "you", 3) == 0)) || (len == 4 && (memcmp(s, "YOUR", 4) == 0 || memcmp(s, "your", 4) == 0 || memcmp(s, "Your", 4) == 0));
}

bool IsReflexive (const char *s)
{
	return !strcmp(s, "itself") || !strcmp(s, "himself") || !strcmp(s, "herself");
}

// copies a name, folding self words into the player name. EQ capitalises
// "a"/"an" at the start of a sentence, so "A temple guard" becomes
// "a temple guard" and matches the same mob mid-sentence.
void CopyName (char *dst, const char *src, int len)
{
	if (IsSelfWord(src, len))
	{
		CopyN(dst, LOG_NAME_LEN, log_player, (int)strlen(log_player));
		return;
	}
	// EQ sometimes pads a name with a space ("Emperor Ssraeshza  punches")
	while (len > 0 && src[0] == ' ')
	{
		src++;
		len--;
	}
	while (len > 0 && src[len - 1] == ' ')
		len--;
	CopyN(dst, LOG_NAME_LEN, src, len);
	if ((dst[0] == 'A' && dst[1] == ' ') || (dst[0] == 'A' && dst[1] == 'n' && dst[2] == ' '))
		dst[0] = 'a';
}

// reads tags from "(...)" at the end of body, cuts them off. The tag group
// only counts when it follows the sentence's own '.' or '!'.
uint16_t StripHitTags (char *body, int *len)
{
	if (*len < 4 || body[*len - 1] != ')')
		return 0;

	const char *open = FindLast(body, *len, " (");
	if (!open || open == body || (open[-1] != '.' && open[-1] != '!'))
		return 0;

	uint16_t flags = 0;
	char tags[128];
	CopyN(tags, sizeof(tags), open + 2, (int)(body + *len - 1 - (open + 2)));
	for (int i = 0; i < num_hit_tags; i++)
	{
		char *hit = strstr(tags, hit_tags[i].word);
		if (!hit)
			continue;
		flags |= hit_tags[i].bit;
		memset(hit, '_', strlen(hit_tags[i].word));  // so "Rampage" can't match inside "Wild Rampage"
	}

	*len = (int)(open - body);
	body[*len] = 0;
	return flags;
}

// "You slash Y" / "Tibbet slashes Y" -> source, verb, target. head is
// the text before " for N points of damage".
bool SplitMeleeHead (const char *head, int len, log_event_t *event)
{
	if (StartsWith(head, "You "))
	{
		const char *rest = head + 4;
		for (int i = 0; i < num_melee_verbs; i++)
		{
			int n = (int)strlen(melee_verbs[i].first);
			if (strncmp(rest, melee_verbs[i].first, n) == 0 && rest[n] == ' ')
			{
				CopyName(event->source, "You", 3);
				CopyN(event->spell, LOG_SPELL_LEN, melee_verbs[i].first, n);
				CopyName(event->target, rest + n + 1, (int)(head + len - (rest + n + 1)));
				return true;
			}
		}
		return false;
	}

	// earliest verb wins: attacker names come first and rarely hold a verb.
	// eqlp: one pass over the words, each compared with the verbs (was a strstr per verb)
	const char *best = nullptr;
	int best_verb = -1;
	for (const char *space = static_cast<const char *>(memchr(head, ' ', len)); space && !best; space = strchr(space + 1, ' '))
	{
		if (space >= head + len)
			break;
		const char *word = space + 1;
		for (int i = 0; i < num_melee_verbs; i++)
		{
			// a verb can be two words ("frenzies on"): it starts here and a space follows it
			size_t verb_len = strlen(melee_verbs[i].third);
			if (!strncmp(word, melee_verbs[i].third, verb_len) && word[verb_len] == ' ')
			{
				best = space;
				best_verb = i;
				break;
			}
		}
	}
	if (!best)
		return false;

	int verb_len = (int)strlen(melee_verbs[best_verb].third);
	CopyName(event->source, head, (int)(best - head));
	CopyN(event->spell, LOG_SPELL_LEN, melee_verbs[best_verb].first, (int)strlen(melee_verbs[best_verb].first));
	const char *target = best + 1 + verb_len + 1;
	CopyName(event->target, target, (int)(head + len - target));
	return true;
}

// "X slashes Y for 87 points of damage."
bool ParseMelee (const char *body, int len, log_event_t *event)
{
	const char *suffix = EndsWith(body, len, " points of damage.")  ? " points of damage."
						 : EndsWith(body, len, " point of damage.") ? " point of damage."
																	: nullptr;
	if (!suffix)
		return false;

	const char *for_at = FindLast(body, len, " for ");
	if (!for_at)
		return false;
	if (!SplitMeleeHead(body, (int)(for_at - body), event))
		return false;

	event->type = EV_MELEE;
	event->miss = DMG_MELEE;
	event->amount = event->full = atoi(for_at + 5);
	return true;
}

// "X hit Y for 512 points of fire damage by Tears of Solusek."
bool ParseNuke (const char *body, int len, log_event_t *event)
{
	const char *by = strstr(body, " damage by ");
	if (!by || body[len - 1] != '.')
		return false;

	const char *hit = strstr(body, " hit ");
	const char *for_at = strstr(body, " for ");
	if (!hit || !for_at || hit > for_at || for_at > by)
		return false;

	event->type = EV_NUKE;
	event->miss = DMG_DIRECT;
	CopyName(event->source, body, (int)(hit - body));
	CopyName(event->target, hit + 5, (int)(for_at - (hit + 5)));
	event->amount = event->full = atoi(for_at + 5);
	CopyN(event->spell, LOG_SPELL_LEN, by + 11, (int)(body + len - 1 - (by + 11)));

	// eqlp: "points of fire damage": the word before " damage by" is the resist type (EQLogParser keeps it for NPC resist stats)
	const char *word = by;
	while (word > for_at && word[-1] != ' ')
		word--;
	std::string type(word, by - word);
	for (int resist = RESIST_UNRESISTABLE; resist < NUM_RESISTS; resist++)
	{
		if (!strcasecmp(type.c_str(), Log_ResistName(resist)))
			event->resist = (uint8_t)resist;
	}

	// "Brisco hit Brisco ... by Cannibalize" -- self damage, keep it but as nuke on self
	return true;
}

// "Y has taken 106 damage from Breath of Ro by Pellwick."
// "Y has taken 575 damage by Caustic Mist."
// "You have taken 575 damage from Caustic Mist by Vyzh`dra the Cursed."
// "Y has taken 50 damage from your Splurt."
bool ParseDot (const char *body, int len, log_event_t *event)
{
	const char *taken = strstr(body, " has taken ");
	int skip = 11;
	if (!taken)
	{
		taken = strstr(body, " have taken ");
		skip = 12;
	}
	if (!taken || body[len - 1] != '.')
		return false;

	const char *num = taken + skip;
	const char *damage = strstr(num, " damage ");
	if (!damage)
		return false;

	event->type = EV_DOT;
	event->miss = DMG_DOT;
	CopyName(event->target, body, (int)(taken - body));
	event->amount = event->full = atoi(num);

	const char *end = body + len - 1;
	const char *rest = damage + 8;
	if (StartsWith(rest, "from your "))
	{
		CopyName(event->source, "You", 3);
		CopyN(event->spell, LOG_SPELL_LEN, rest + 10, (int)(end - (rest + 10)));
	}
	else if (StartsWith(rest, "from "))
	{
		const char *by = FindLast(rest, (int)(end - rest), " by ");
		if (by)
		{
			CopyN(event->spell, LOG_SPELL_LEN, rest + 5, (int)(by - (rest + 5)));
			CopyName(event->source, by + 4, (int)(end - (by + 4)));
			if (!event->spell[0])
			{
				// eqlp: "You have taken 154 damage from  by Telekinesis." -- no spell named: the "caster" is the spell
				CopyN(event->spell, LOG_SPELL_LEN, event->source, (int)strlen(event->source));
				event->source[0] = 0;
			}
			if (!event->source[0])
				event->miss = DMG_OTHER;  // eqlp: "...from SPELL by ." names no caster
		}
		else
			CopyN(event->spell, LOG_SPELL_LEN, rest + 5, (int)(end - (rest + 5)));
	}
	else if (StartsWith(rest, "by "))
	{
		// eqlp: no caster named: Other Damage, unless players can cast the spell (Damage_Resolve), as EQLogParser does
		CopyN(event->spell, LOG_SPELL_LEN, rest + 3, (int)(end - (rest + 3)));
		event->miss = DMG_OTHER;
	}
	return true;
}

// "Cleo's magical skin absorbs the damage of a Bone Spiked Golem's thorns." -- a rune soaked a damage shield
bool ParseDsAbsorbed (const char *body, int len, log_event_t *event)
{
	static const char skin[] = "'s magical skin absorbs the damage of ";
	const char *at = strstr(body, skin);
	if (!at || !EndsWith(body, len, "'s thorns."))
		return false;
	const char *owner = at + sizeof(skin) - 1;
	event->type = EV_MISS;
	event->miss = MISS_ABSORB;
	CopyName(event->target, body, (int)(at - body));
	CopyName(event->source, owner, (int)(body + len - 10 - owner));
	CopyN(event->spell, LOG_SPELL_LEN, "thorns", 6);
	return true;
}

// eqlp: "... for 30 points of non-melee damage." or "!", and "1 point" for a single one
static bool EndsWithNonMelee (const char *body, int len)
{
	static const char *const ends[] = { " points of non-melee damage.", " points of non-melee damage!", " point of non-melee damage.", " point of non-melee damage!" };
	return std::any_of(std::begin(ends), std::end(ends), [&] (const char *end)
		{ return EndsWith(body, len, end); });
}

// "Y is pierced by X's thorns for 30 points of non-melee damage."
// "Y is pierced by YOUR thorns for 30 points of non-melee damage."
// "YOU are pierced by a Bone Spiked Golem's thorns for 30 points of non-melee damage!"
bool ParseDamageShield (const char *body, int len, log_event_t *event)
{
	if (!EndsWithNonMelee(body, len))
		return false;

	const char *is = strstr(body, " is ");
	if (!is)
		is = strstr(body, " are ");  // "You are pierced by ..."
	const char *by = is ? strstr(is, " by ") : nullptr;
	const char *for_at = FindLast(body, len, " for ");
	if (!is || !by || !for_at || by > for_at)
		return false;

	event->type = EV_DS;
	event->miss = DMG_DS;
	CopyName(event->target, body, (int)(is - body));
	event->amount = event->full = atoi(for_at + 5);

	// owner: "X's thorns", or "YOUR thorns"
	const char *owner = by + 4;
	const char *poss = strstr(owner, "'s ");
	if (poss && poss < for_at)
	{
		CopyName(event->source, owner, (int)(poss - owner));
		CopyN(event->spell, LOG_SPELL_LEN, poss + 3, (int)(for_at - (poss + 3)));
	}
	else
	{
		const char *space = strchr(owner, ' ');
		if (space && space < for_at)
		{
			CopyName(event->source, owner, (int)(space - owner));
			CopyN(event->spell, LOG_SPELL_LEN, space + 1, (int)(for_at - (space + 1)));
		}
	}
	return true;
}

// Bane: extra damage on top of a spell, against the creature type it banes.
// "Y has taken an extra 625 points of non-melee damage from X's Greater Fetter spell."
// "Y has taken an extra 1000 points of non-melee damage from your Color Cloud spell."
// "X has harmed Y. It has taken an extra 1000 points of non-melee damage from your Color Cloud spell."
// (that last "your" is not always ours: the caster named first wins)
bool ParseBane (const char *body, int len, log_event_t *event)
{
	static const char from_text[] = " points of non-melee damage from ";
	const char *extra = strstr(body, " taken an extra ");
	if (!extra || !EndsWith(body, len, " spell."))
		return false;
	const char *from = strstr(extra, from_text);
	if (!from)
		return false;

	const char *spell_start = from + sizeof(from_text) - 1;
	const char *spell_end = body + len - 7;  // before " spell."
	if (spell_end <= spell_start)
		return false;

	event->type = EV_NUKE;
	event->miss = DMG_BANE;
	event->amount = event->full = atoi(extra + 16);

	// who took it, and maybe who did it
	const char *harmed = strstr(body, " has harmed ");
	const char *it = harmed ? strstr(harmed, ". It has") : nullptr;
	if (harmed && it && it < extra)
	{
		CopyName(event->source, body, (int)(harmed - body));
		CopyName(event->target, harmed + 12, (int)(it - (harmed + 12)));
	}
	else
	{
		const char *subject_end = strstr(body, " has taken an extra ");
		if (!subject_end)
			subject_end = strstr(body, " have taken an extra ");
		if (!subject_end)
			return false;
		CopyName(event->target, body, (int)(subject_end - body));
	}

	// whose spell: "your SPELL" or "X's SPELL"
	const char *owner_end = StartsWith(spell_start, "your ") ? nullptr : strstr(spell_start, "'s ");
	if (StartsWith(spell_start, "your "))
	{
		if (!event->source[0])
			CopyName(event->source, "You", 3);
		spell_start += 5;
	}
	else if (owner_end && owner_end < spell_end)
	{
		if (!event->source[0])
			CopyName(event->source, spell_start, (int)(owner_end - spell_start));
		spell_start = owner_end + 3;
	}
	CopyN(event->spell, LOG_SPELL_LEN, spell_start, (int)(spell_end - spell_start));
	return true;
}

// Damage the log names no source for.
// "Y was chilled to the bone for 410 points of non-melee damage."  (reverse damage shield)
// "YOU are chilled to the bone for 2700 points of non-melee damage!"
// "Y was hit by non-melee for 6734 points of damage."               (recourse, unknown)
bool ParseSourceless (const char *body, int len, log_event_t *event)
{
	static const char unknown_text[] = " was hit by non-melee for ";
	const char *unknown = strstr(body, unknown_text);
	if (unknown && EndsWith(body, len, " points of damage."))
	{
		event->type = EV_NUKE;
		event->miss = DMG_OTHER;
		CopyName(event->target, body, (int)(unknown - body));
		event->amount = event->full = atoi(unknown + sizeof(unknown_text) - 1);
		CopyN(event->spell, LOG_SPELL_LEN, "non-melee", 9);
		return true;
	}

	if (!EndsWithNonMelee(body, len))
		return false;
	const char *verb = strstr(body, " was ");
	if (!verb)
		verb = strstr(body, " are ");
	const int verb_len = 5;  // " was " and " are "
	const char *for_at = FindLast(body, len, " for ");
	if (!verb || !for_at || for_at < verb)
		return false;
	// a " by " means a damage shield with an owner (ParseDamageShield's)
	const char *by = strstr(verb, " by ");
	if (by && by < for_at)
		return false;

	event->type = EV_DS;
	event->miss = DMG_REVERSE_DS;
	CopyName(event->target, body, (int)(verb - body));
	event->amount = event->full = atoi(for_at + 5);
	CopyN(event->spell, LOG_SPELL_LEN, verb + verb_len, (int)(for_at - (verb + verb_len)));
	return true;
}

// "Rookette healed Child for 1418 (1639) hit points by Sha's Restoration."
// "Ondric healed himself for 12 hit points."
// "X healed Y over time for 300 hit points by Spell."
bool ParseHeal (const char *body, int len, log_event_t *event)
{
	// divine intervention: "The gods have healed Tibbet for 3000 points of damage."
	static const char gods[] = "The gods have healed ";
	if (StartsWith(body, gods) && EndsWith(body, len, " points of damage."))
	{
		const char *name = body + sizeof(gods) - 1;
		const char *for_at = FindLast(body, len, " for ");
		if (!for_at || for_at < name)
			return false;
		event->type = EV_HEAL;
		CopyN(event->source, LOG_NAME_LEN, "The gods", 8);
		CopyName(event->target, name, (int)(for_at - name));
		event->amount = event->full = atoi(for_at + 5);
		CopyN(event->spell, LOG_SPELL_LEN, "divine intervention", 19);
		return true;
	}

	const char *healed = strstr(body, " healed ");
	const char *hp = strstr(body, " hit points");
	if (!healed || !hp || hp < healed)
		return false;

	const char *for_at = strstr(healed, " for ");
	if (!for_at || for_at > hp)
		return false;

	event->type = EV_HEAL;
	// eqlp: "Bob has been healed over time for 200 hit points by Paragon of Spirit I." names who was
	// healed, not a healer (EQLogParser reads it the same way)
	std::string_view subject(body, healed - body);
	for (std::string_view passive : { std::string_view(" has been"), std::string_view(" have been") })
	{
		if (subject.size() > passive.size() && subject.substr(subject.size() - passive.size()) == passive)
		{
			CopyName(event->target, body, (int)(subject.size() - passive.size()));
			event->source[0] = 0;
			event->amount = atoi(for_at + 5);
			event->full = event->amount;
			const char *paren = strchr(for_at + 5, '(');
			if (paren && paren < hp)
				event->full = atoi(paren + 1);
			const char *by = strstr(hp, " by ");
			if (by)
				CopyN(event->spell, LOG_SPELL_LEN, by + 4, (int)(body + len - 1 - (by + 4)));
			return true;
		}
	}
	CopyName(event->source, body, (int)(healed - body));

	const char *target = healed + 8;
	const char *target_end = for_at;
	const char *over = strstr(target, " over time");
	if (over && over < for_at)
		target_end = over;

	char target_name[LOG_NAME_LEN];
	CopyN(target_name, sizeof(target_name), target, (int)(target_end - target));
	if (IsReflexive(target_name))
		strcpy(event->target, event->source);
	else
		CopyName(event->target, target, (int)(target_end - target));

	// "for A (B) hit points": A landed, B before the overheal cut
	const char *num = for_at + 5;
	event->amount = atoi(num);
	event->full = event->amount;
	const char *paren = strchr(num, '(');
	if (paren && paren < hp)
		event->full = atoi(paren + 1);

	const char *by = strstr(hp, " by ");
	if (by)
		CopyN(event->spell, LOG_SPELL_LEN, by + 4, (int)(body + len - 1 - (by + 4)));
	return true;
}

// "X tries to slash Y, but misses!" / "..., but Y parries!"
// "You try to punch Y, but miss!" / "..., but YOU dodge!"
bool ParseMiss (const char *body, int len, log_event_t *event)
{
	if (body[len - 1] != '!')
		return false;

	const char *but = FindLast(body, len, ", but ");
	if (!but)
		return false;

	const char *rest;
	if (StartsWith(body, "You try to "))
	{
		CopyName(event->source, "You", 3);
		rest = body + 11;
	}
	else
	{
		const char *tries = strstr(body, " tries to ");
		if (!tries || tries > but)
			return false;
		CopyName(event->source, body, (int)(tries - body));
		rest = tries + 10;
	}

	// verb is one word, except "frenzy on"
	int verb_len = StartsWith(rest, "frenzy on ") ? 9 : (int)(strchr(rest, ' ') ? strchr(rest, ' ') - rest : 0);
	if (verb_len <= 0 || rest + verb_len > but)
		return false;
	CopyN(event->spell, LOG_SPELL_LEN, rest, verb_len);
	CopyName(event->target, rest + verb_len + 1, (int)(but - (rest + verb_len + 1)));

	const char *outcome = but + 6;
	if (EndsWith(body, len, " miss!") || EndsWith(body, len, " misses!"))
		event->miss = MISS_MISS;
	else if (EndsWith(body, len, " parries!") || EndsWith(body, len, " parry!"))
		event->miss = MISS_PARRY;
	else if (EndsWith(body, len, " dodges!") || EndsWith(body, len, " dodge!"))
		event->miss = MISS_DODGE;
	else if (EndsWith(body, len, " ripostes!") || EndsWith(body, len, " riposte!"))
		event->miss = MISS_RIPOSTE;
	else if (EndsWith(body, len, " blocks!") || EndsWith(body, len, " block!") || strstr(outcome, "blocks with") || strstr(outcome, "block with"))
		event->miss = MISS_BLOCK;
	else if (strstr(outcome, "INVULNERABLE"))
		event->miss = MISS_INVULN;
	else if (strstr(outcome, "absorbs the blow"))
		event->miss = MISS_ABSORB;
	else
		return false;

	event->type = EV_MISS;
	return true;
}

// "X has died." / "You have slain X!" / "X has been slain by Y!" / "X was slain by Y!" /
// "You have been slain by Y!"
bool ParseDeath (const char *body, int len, log_event_t *event)
{
	if (EndsWith(body, len, " has died."))
	{
		CopyName(event->target, body, len - 10);
	}
	else if (EndsWith(body, len, " died.") && len > 6 && !memchr(body, ' ', len - 6))
	{
		CopyName(event->target, body, len - 6);  // eqlp: "Bob died." (one-word names only)
	}
	else if (StartsWith(body, "You have slain ") && body[len - 1] == '!')
	{
		CopyName(event->source, "You", 3);
		CopyN(event->target, LOG_NAME_LEN, body + 15, len - 16);
	}
	else if (StartsWith(body, "You have been slain by ") && body[len - 1] == '!')
	{
		CopyName(event->target, "You", 3);
		CopyN(event->source, LOG_NAME_LEN, body + 23, len - 24);
	}
	else if (!strcmp(body, "You died."))
	{
		CopyName(event->target, "You", 3);
	}
	else
	{
		// "X has been slain by Y!" or "X was slain by Y!"
		const char *slain = strstr(body, " has been slain by ");
		int skip = 19;
		if (!slain)
		{
			slain = strstr(body, " was slain by ");
			skip = 14;
		}
		if (!slain || body[len - 1] != '!')
			return false;
		CopyName(event->target, body, (int)(slain - body));
		CopyName(event->source, slain + skip, (int)(body + len - 1 - (slain + skip)));
	}

	event->type = EV_DEATH;
	return true;
}

// "X begins casting S." / "X begins singing S." / "You begin casting S."
// "You resist a mangled clairvoyant's Root!" / "Arbiter Korazhk resisted your Strike of Opportunity V!"
bool ParseResist (const char *body, int len, log_event_t *event)
{
	if (body[len - 1] != '!')
		return false;
	if (StartsWith(body, "You resist "))
	{
		const char *name = body + 11;
		const char *poss = FindLast(name, (int)(body + len - name), "'s ");
		event->type = EV_RESIST;
		CopyName(event->target, "You", 3);
		if (!poss)
		{
			// eqlp: "You resist Telekinesis!" names no caster
			CopyN(event->spell, LOG_SPELL_LEN, name, (int)(body + len - 1 - name));
			return true;
		}
		CopyName(event->source, name, (int)(poss - name));
		CopyN(event->spell, LOG_SPELL_LEN, poss + 3, (int)(body + len - 1 - (poss + 3)));
		return true;
	}
	const char *your = strstr(body, " resisted your ");
	if (!your)
		return false;
	event->type = EV_RESIST;
	CopyName(event->source, "You", 3);
	CopyName(event->target, body, (int)(your - body));
	CopyN(event->spell, LOG_SPELL_LEN, your + 15, (int)(body + len - 1 - (your + 15)));
	return true;
}

// "X begins casting S." / "X begins singing S." / "X activates Berate." (disciplines,
// abilities) and the "You ..." forms. event->miss tells which: cast_kind_t.
// "Morlo has captured an imperial guard's attention!" / "Morlo failed to taunt Emperor Ssraeshza ."
// "Morlo was partially successful in capturing Emperor Ssraeshza 's attention." / "You capture..."
bool ParseTaunt (const char *body, int len, log_event_t *event)
{
	static const struct
	{
		const char *text;  // between the taunter and the mob
		const char *tail;  // after the mob
		uint8_t result;
	} forms[] = {
		{ " has captured ", "'s attention!", TAUNT_TOOK },
		{ " capture ", "'s attention!", TAUNT_TOOK },
		{ " has captured ", "'s attention with an unparalleled approach!", TAUNT_TOOK },  // eqlp: improved taunt
		{ " capture ", "'s attention with an unparalleled approach!", TAUNT_TOOK },
		{ " was partially successful in capturing ", "'s attention.", TAUNT_PARTIAL },
		{ " were partially successful in capturing ", "'s attention.", TAUNT_PARTIAL },
		{ " failed to taunt ", ".", TAUNT_FAILED },
	};
	for (const auto &form : forms)
	{
		const char *at = strstr(body, form.text);
		if (!at || !EndsWith(body, len, form.tail))
			continue;
		const char *mob = at + strlen(form.text);
		const char *mob_end = body + len - strlen(form.tail);
		if (mob_end <= mob)
			continue;
		event->type = EV_TAUNT;
		event->miss = form.result;
		CopyName(event->source, body, (int)(at - body));
		CopyName(event->target, mob, (int)(mob_end - mob));
		CopyN(event->spell, LOG_SPELL_LEN, "taunt", 5);
		return true;
	}
	return false;
}

bool ParseCast (const char *body, int len, log_event_t *event)
{
	static const struct
	{
		const char *text;
		uint8_t kind;
	} forms[] = {
		{ " begins casting ", CAST_SPELL },
		{ " begin casting ", CAST_SPELL },
		{ " begins singing ", CAST_SONG },
		{ " begin singing ", CAST_SONG },
		{ " activates ", CAST_ABILITY },
		{ " activate ", CAST_ABILITY },
	};

	if (body[len - 1] != '.')
		return false;
	for (const auto &form : forms)
	{
		const char *at = strstr(body, form.text);
		if (!at)
			continue;
		int n = (int)strlen(form.text);
		// "You activate" / "X activates" only from the start: "...activates" can sit in other text
		if (form.kind == CAST_ABILITY && strchr(std::string(body, at - body).c_str(), ' ') && strncmp(body, "You ", 4) != 0)
			return false;
		event->type = EV_CAST;
		event->miss = form.kind;
		CopyName(event->source, body, (int)(at - body));
		CopyN(event->spell, LOG_SPELL_LEN, at + n, (int)(body + len - 1 - (at + n)));
		return true;
	}
	return false;
}

// "Bob's Root spell is interrupted." / "Your Root spell fizzles!". Names and spells can both hold
// "'s " ("a sage's servant", "Niv's Harmonic"), so the first one is only a guess: Fight_Feed, which
// knows who was casting what, settles it.
bool ParseCastFail (const char *body, int len, log_event_t *event)
{
	static const struct
	{
		const char *tail;
		cast_fail_t why;
	} forms[] = {
		{ " spell is interrupted.", CAST_INTERRUPTED },
		{ " spell fizzles!", CAST_FIZZLED },
	};
	for (const auto &form : forms)
	{
		if (!EndsWith(body, len, form.tail))
			continue;
		const char *spell_end = body + len - strlen(form.tail);
		const char *spell;
		if (StartsWith(body, "Your "))
		{
			spell = body + 5;
			CopyName(event->source, "You", 3);
		}
		else
		{
			const char *owner_end = strstr(body, "'s ");
			if (!owner_end || owner_end == body || owner_end + 3 >= spell_end)
				return false;
			spell = owner_end + 3;
			CopyName(event->source, body, (int)(owner_end - body));
		}
		if (spell >= spell_end)
			return false;
		event->type = EV_CAST_FAIL;
		event->miss = form.why;
		CopyN(event->spell, LOG_SPELL_LEN, spell, (int)(spell_end - spell));
		return true;
	}
	return false;
}

// "X tells the raid, '...'" etc. Only the speaker is kept; triggers read the raw line.
// a speaker's name; "Agnarr.Bob" (another server's player) is just "Bob"
void CopySpeaker (char *dst, const char *name, int name_len)
{
	const char *dot = static_cast<const char *>(memchr(name, '.', name_len));
	if (dot && !memchr(name, ' ', name_len))
	{
		name_len -= (int)(dot + 1 - name);
		name = dot + 1;
	}
	CopyName(dst, name, name_len);
}

bool ParseChat (const char *body, int len, log_event_t *event)
{
	static const char *const forms[] = {
		" tells the raid, '",
		" tells the group, '",
		" tells the guild, '",
		" tells you, '",
		" says, '",
		" shouts, '",
		" auctions, '",
		" says out of character, '",
	};

	if (body[len - 1] != '\'')
		return false;
	for (const char *const &form : forms)
	{
		const char *at = strstr(body, form);
		if (!at)
			continue;
		event->type = EV_CHAT;
		CopySpeaker(event->source, body, (int)(at - body));
		// the channel ("raid", "group", "guild", "you", "says"...) so later
		// stages can tell player chat from NPC speech
		static const char *const kinds[] = { "raid", "group", "guild", "you", "says", "shouts", "auctions", "ooc" };
		const char *kind = kinds[&form - forms];
		CopyN(event->spell, LOG_SPELL_LEN, kind, (int)strlen(kind));
		return true;
	}
	// eqlp: a custom channel: "Bob tells General1:1, 'hi'"
	const char *tells = strstr(body, " tells ");
	const char *open = tells ? strstr(tells, ", '") : nullptr;
	if (tells && open && tells > body && !memchr(body, ' ', tells - body))
	{
		const char *colon = static_cast<const char *>(memchr(tells + 7, ':', open - tells - 7));
		if (colon && colon + 1 < open && isdigit((unsigned char)colon[1]))
		{
			event->type = EV_CHAT;
			CopySpeaker(event->source, body, (int)(tells - body));
			CopyN(event->spell, LOG_SPELL_LEN, "channel", 7);
			return true;
		}
	}
	if (StartsWith(body, "You told ") || StartsWith(body, "You tell ") || StartsWith(body, "You say"))
	{
		event->type = EV_CHAT;
		CopyN(event->spell, LOG_SPELL_LEN, "you", 3);
		CopyName(event->source, "You", 3);
		return true;
	}
	return false;
}

// "Halvane says, 'My leader is Fennick.'" -- the pet's answer to /pet who leader
bool ParsePetOwner (const char *body, int len, log_event_t *event)
{
	static const char form[] = " says, 'My leader is ";
	const char *at = strstr(body, form);
	if (!at || !EndsWith(body, len, ".'"))
		return false;

	const char *owner = at + sizeof(form) - 1;
	event->type = EV_PET_OWNER;
	CopyN(event->source, LOG_NAME_LEN, body, (int)(at - body));
	CopyName(event->target, owner, (int)(body + len - 2 - owner));
	return true;
}

int MonthIndex (const char *m)
{
	static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
	for (int i = 0; i < 12; i++)
	{
		if (memcmp(months + i * 3, m, 3) == 0)
			return i;
	}
	return -1;
}

// days since 1970-01-01 for a civil date (Howard Hinnant's formula)
long DaysFromCivil (int year, int month, int day)
{
	year -= month <= 2;
	long era = (year >= 0 ? year : year - 399) / 400;
	long yoe = year - era * 400;
	long doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
	long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

int TwoDigits (const char *s)
{
	int hi = s[0] == ' ' ? 0 : s[0] - '0';
	return hi * 10 + (s[1] - '0');
}
}

void Log_SetPlayer (const char *name)
{
	CopyN(log_player, sizeof(log_player), name, (int)strlen(name));
}

const char *Log_Player ()
{
	return log_player;
}

// "[Sat Nov 28 19:33:41 2026]" -> seconds. The stamp is local game time
// with no zone; it is treated as UTC throughout, so only differences and
// display matter, never the real zone.
time_t Log_ParseStamp (const char *line, int len)
{
	if (len < 26 || line[0] != '[' || line[25] != ']')
		return 0;

	int month = MonthIndex(line + 5);
	if (month < 0)
		return 0;

	int day = TwoDigits(line + 9);
	int hour = TwoDigits(line + 12);
	int minute = TwoDigits(line + 15);
	int second = TwoDigits(line + 18);
	int year = atoi(line + 21);

	return (time_t)DaysFromCivil(year, month + 1, day) * 86400 + hour * 3600 + minute * 60 + second;
}

bool Log_ParseLine (const char *line, int len, log_event_t *out)
{
	memset(out, 0, sizeof(*out));

	while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
		len--;

	out->when = Log_ParseStamp(line, len);
	if (!out->when || len < 28)
		return false;

	// working copy of the body so tags can be cut off in place
	char body[512];
	int body_len = len - 27;
	if (body_len > (int)sizeof(body) - 1)
		body_len = (int)sizeof(body) - 1;
	memcpy(body, line + 27, body_len);
	body[body_len] = 0;
	if (body_len < 2)
		return true;

	if (StartsWith(body, "Logging to "))
	{
		out->type = EV_LOGON;
		return true;
	}

	// eqlp: you couldn't swing (melee range coach, uptime)
	static const struct
	{
		const char *text;
		attack_fail_t why;
	} attack_fails[] = {
		{ "Your target is too far away, get closer!", ATTACK_TOO_FAR },
		{ "You cannot see your target.", ATTACK_NO_SIGHT },
		{ "You must first click on the being you wish to attack!", ATTACK_NO_TARGET },
	};
	const auto fail = std::find_if(std::begin(attack_fails), std::end(attack_fails), [&] (const auto &f)
		{ return !strcmp(body, f.text); });
	if (fail != std::end(attack_fails))
	{
		out->type = EV_ATTACK_FAIL;
		out->miss = fail->why;
		CopyName(out->source, "You", 3);
		return true;
	}

	// eqlp: a failed feign death: "Bob has fallen to the ground." (yours shows with your name too)
	static const char fallen[] = " has fallen to the ground.";
	const int fallen_len = (int)sizeof(fallen) - 1;
	if (body_len > fallen_len && !strcmp(body + body_len - fallen_len, fallen) && !memchr(body, ' ', body_len - fallen_len))
	{
		out->type = EV_FEIGN_FAIL;
		CopyName(out->source, body, body_len - fallen_len);
		return true;
	}
	static const char convulses[] = " falls to the ground and convulses.";
	const int convulses_len = (int)sizeof(convulses) - 1;
	if (body_len > convulses_len && !strcmp(body + body_len - convulses_len, convulses))
	{
		out->type = EV_FEIGN_FAIL;
		out->miss = 1;
		CopyName(out->source, body, body_len - convulses_len);
		return true;
	}

	// eqlp: a broken mez: "A goblin has been awakened by Bob." (the breaker is always one name)
	static const char awakened[] = " has been awakened by ";
	const char *woke = strstr(body, awakened);
	if (woke && woke > body && body[body_len - 1] == '.')
	{
		const char *breaker = woke + sizeof(awakened) - 1;
		const int breaker_len = (int)(body + body_len - 1 - breaker);
		if (breaker_len > 0 && !memchr(breaker, ' ', breaker_len))
		{
			out->type = EV_MEZ_BREAK;
			CopyName(out->source, breaker, breaker_len);
			CopyName(out->target, body, (int)(woke - body));
			return true;
		}
	}

	// chat first: a quoted line can hold any of the shapes below
	if (ParsePetOwner(body, body_len, out))
		return true;
	if (ParseChat(body, body_len, out))
		return true;

	out->flags = StripHitTags(body, &body_len);

	if (ParseDamageShield(body, body_len, out))
		return true;
	if (ParseSourceless(body, body_len, out))
		return true;
	if (ParseBane(body, body_len, out))
		return true;
	if (ParseMelee(body, body_len, out))
		return true;
	if (ParseNuke(body, body_len, out))
		return true;
	if (ParseDot(body, body_len, out))
		return true;
	if (ParseHeal(body, body_len, out))
		return true;
	if (ParseMiss(body, body_len, out))
		return true;
	if (ParseDsAbsorbed(body, body_len, out))
		return true;
	if (ParseDeath(body, body_len, out))
		return true;
	if (ParseCast(body, body_len, out))
		return true;
	if (ParseCastFail(body, body_len, out))
		return true;
	if (ParseResist(body, body_len, out))
		return true;
	if (ParseTaunt(body, body_len, out))
		return true;

	// nothing matched: blank the half-filled fields, keep the stamp
	time_t when = out->when;
	memset(out, 0, sizeof(*out));
	out->when = when;
	return true;
}

time_t Log_Now ()
{
	time_t wall = time(nullptr);
	tm local;
	localtime_r(&wall, &local);
	return timegm(&local);
}

bool Log_ReadLine (FILE *file, std::string *line)
{
	line->clear();
	char chunk[1024];
	while (fgets(chunk, sizeof(chunk), file))
	{
		line->append(chunk);
		if (!line->empty() && line->back() == '\n')
			return true;
	}
	return !line->empty();
}

bool Log_PlayerFromPath (const char *path, char *name, int name_size)
{
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	if (strncmp(base, "eqlog_", 6) != 0)
		return false;

	const char *start = base + 6;
	const char *end = strchr(start, '_');
	if (!end || end == start)
		return false;
	CopyN(name, name_size, start, (int)(end - start));
	return true;
}

bool Log_IsMeleeVerb (const char *verb)
{
	for (int i = 0; i < num_melee_verbs; i++)
	{
		if (strcmp(verb, melee_verbs[i].first) == 0)
			return true;
	}
	return false;
}

bool Log_MySpellFailed (const char *body, int len, std::string *spell)
{
	while (len > 0 && (body[len - 1] == '\n' || body[len - 1] == '\r'))
		len--;
	std::string_view text(body, len);  // eqlp: lines aren't NUL-terminated
	spell->clear();
	if (text.substr(0, 5) != "Your ")
		return false;
	for (std::string_view tail : { std::string_view("spell is interrupted."), std::string_view("spell fizzles!") })
	{
		if (text.size() < 5 + tail.size() || text.substr(text.size() - tail.size()) != tail)
			continue;
		std::string_view name = text.substr(5, text.size() - 5 - tail.size());
		if (!name.empty() && name.back() != ' ')
			continue;
		if (!name.empty())
			spell->assign(name.substr(0, name.size() - 1));
		return true;
	}
	return false;
}

const char *Log_ResistName (int resist)
{
	static const char *const names[NUM_RESISTS] = { "", "Unresistable", "Magic", "Fire", "Cold", "Poison", "Disease",
		"Chromatic", "Prismatic", "Physical", "Corruption" };
	return resist > RESIST_UNKNOWN && resist < NUM_RESISTS ? names[resist] : "";
}
