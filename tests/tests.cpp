// tests.cpp -- eqlp_tests: checks the parser, fights, triggers, imports,
// spell data, mob spell learning, buff and target timers, classes and the
// chat share line, all against made-up lines and tests/fixtures.
//
// eqlp_tests [FIXTURES_DIR]
// With EQLP_SAMPLE=<a real eqlog> set, it also checks that the parser's
// melee total for EQLP_SAMPLE_PLAYER matches a plain text count of it.
//
// Settings files go to a throwaway folder, never ~/.config.

#include "app.h"
#include "damage_kind.h"
#include "bests.h"
#include "raid_records.h"
#include "raid_roster.h"
#include "raid_targets.h"
#include "coin.h"
#include "exp_track.h"
#include "pulls.h"
#include "raid_groups.h"
#include "fight_report.h"
#include "fight_io.h"
#include "json.h"
#include "piper_voice.h"
#include "replay.h"
#include "replay_export.h"
#include "seconds.h"
#include "names.h"
#include "settings_backup.h"
#include "spawns.h"
#include "spells.h"
#include "buff_triggers.h"
#include "trigger.h"
#include "trigger_export.h"
#include "trigger_import.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <numeric>
#include <string>
#include <unistd.h>
#include <zip.h>
#include <zlib.h>

session_t app_session;  // the app's own is in main.cpp: classes.cpp asks it for pets

namespace
{
int checks, failures;
std::string fixtures = "tests/fixtures";
std::vector<std::string> alerts;  // what Alerts_Test was asked to show

#define CHECK(cond) Check((cond), #cond, __FILE__, __LINE__)
#define CHECK_EQ(a, b) CheckEq((a), (b), #a, __FILE__, __LINE__)

void Check (bool ok, const char *what, const char *file, int line)
{
	checks++;
	if (!ok)
	{
		failures++;
		printf("  FAIL %s:%d  %s\n", file, line, what);
	}
}

template <typename A, typename B>
void CheckEq (const A &a, const B &b, const char *what, const char *file, int line)
{
	checks++;
	if (!(a == b))
	{
		failures++;
		printf("  FAIL %s:%d  %s\n", file, line, what);
	}
}

void CheckEq (const std::string &a, const char *b, const char *what, const char *file, int line)
{
	checks++;
	if (a != b)
	{
		failures++;
		printf("  FAIL %s:%d  %s: got \"%s\", want \"%s\"\n", file, line, what, a.c_str(), b);
	}
}

void CheckEq (const char *a, const char *b, const char *what, const char *file, int line)
{
	CheckEq(std::string(a), b, what, file, line);
}

// log_event_t names are char arrays: compare the text, not the address
template <size_t N, size_t M>
void CheckEq (const char (&a)[N], const char (&b)[M], const char *what, const char *file, int line)
{
	CheckEq(std::string(a), static_cast<const char *>(b), what, file, line);
}

// "[Sat Nov 28 20:00:SS 2026] body"
std::string Line (const char *body, int second = 0, int minute = 0)
{
	char buf[512];
	snprintf(buf, sizeof(buf), "[Sat Nov 28 20:%02d:%02d 2026] %s", minute, second, body);
	return buf;
}

log_event_t Parse (const char *body)
{
	std::string line = Line(body);
	log_event_t ev;
	Log_ParseLine(line.c_str(), (int)line.size(), &ev);
	return ev;
}

void TestParser ()
{
	printf("parser\n");
	Log_SetPlayer("Tester");

	log_event_t ev = Parse("Bob slashes a test rat for 87 points of damage. (Critical Flurry)");
	CHECK_EQ(ev.type, EV_MELEE);
	CHECK_EQ(ev.source, "Bob");
	CHECK_EQ(ev.target, "a test rat");
	CHECK_EQ(ev.amount, 87);
	CHECK((ev.flags & HIT_CRIT) && (ev.flags & HIT_FLURRY));

	ev = Parse("You punch Vyzh`dra the Cursed for 7 points of damage.");
	CHECK_EQ(ev.source, "Tester");
	CHECK_EQ(ev.target, "Vyzh`dra the Cursed");
	CHECK_EQ(ev.spell, "punch");

	ev = Parse("A temple guard punches YOU for 57 points of damage. (Riposte)");
	CHECK_EQ(ev.source, "a temple guard");  // "A" folded to "a"
	CHECK_EQ(ev.target, "Tester");
	CHECK(ev.flags & HIT_RIPOSTE);

	ev = Parse("Grindle tries to slash an imperial guard, but an imperial guard parries!");
	CHECK_EQ(ev.type, EV_MISS);
	CHECK_EQ(ev.miss, MISS_PARRY);
	ev = Parse("You try to punch a rat, but miss!");
	CHECK_EQ(ev.miss, MISS_MISS);

	ev = Parse("Marrow hit Vyzh`dra the Cursed for 512 points of fire damage by Tears of Solusek.");
	CHECK_EQ(ev.type, EV_NUKE);
	CHECK_EQ(ev.spell, "Tears of Solusek");
	CHECK_EQ(ev.amount, 512);
	CHECK_EQ((int)ev.resist, (int)RESIST_FIRE);
	CHECK_EQ((int)Parse("a gnoll hit you for 300 points of unresistable damage by Harm Touch.").resist, (int)RESIST_UNRESISTABLE);
	CHECK_EQ((int)Parse("Biscuit has taken 575 damage by Caustic Mist.").resist, (int)RESIST_UNKNOWN);

	ev = Parse("Advisor Zekuzh has taken 106 damage from Breath of Ro by Pellwick.");
	CHECK_EQ(ev.type, EV_DOT);
	CHECK_EQ(ev.source, "Pellwick");
	ev = Parse("Biscuit has taken 575 damage by Caustic Mist.");
	CHECK_EQ(ev.type, EV_DOT);
	CHECK_EQ(ev.source, "");
	ev = Parse("You have taken 50 damage from Caustic Mist by Vyzh`dra the Cursed.");
	CHECK_EQ(ev.target, "Tester");

	ev = Parse("An imperial guard is pierced by Corvane's thorns for 30 points of non-melee damage.");
	CHECK_EQ(ev.type, EV_DS);
	CHECK_EQ(ev.source, "Corvane");
	ev = Parse("YOU are pierced by a Bone Spiked Golem's thorns for 12 points of non-melee damage!");
	CHECK_EQ(ev.type, EV_DS);
	CHECK_EQ(ev.target, "Tester");

	ev = Parse("Rookette healed Child for 1418 (1639) hit points by Sha's Restoration.");
	CHECK_EQ(ev.type, EV_HEAL);
	CHECK_EQ(ev.amount, 1418);
	CHECK_EQ(ev.full, 1639);
	ev = Parse("Ondric healed himself for 12 hit points.");
	CHECK_EQ(ev.target, "Ondric");

	CHECK_EQ(Parse("Janer has died.").type, EV_DEATH);
	ev = Parse("You have slain a temple guard!");
	CHECK_EQ(ev.target, "a temple guard");
	CHECK_EQ(Parse("Base begins singing Niv's Harmonic.").type, EV_CAST);
	CHECK_EQ(Parse("Vesper tells the raid, 'ok'").type, EV_CHAT);
	ev = Parse("Halvane says, 'My leader is Fennick.'");
	CHECK_EQ(ev.type, EV_PET_OWNER);
	CHECK_EQ(ev.target, "Fennick");

	ev = Parse("A gnoll is pierced by YOUR thorns for 1 point of non-melee damage.");  // one point: "point"
	CHECK(ev.type == EV_DS && ev.amount == 1);
	ev = Parse("A shrouded willsapper was slain by Garvel!");
	CHECK_EQ(ev.type, EV_DEATH);
	CHECK_EQ(ev.target, "a shrouded willsapper");
	CHECK_EQ(ev.source, "Garvel");
	ev = Parse("Emperor Ssraeshza  punches Oakhart for 669 points of damage.");
	CHECK_EQ(ev.source, "Emperor Ssraeshza");  // padding trimmed
	ev = Parse("The gods have healed Tibbet for 3000 points of damage.");
	CHECK_EQ(ev.type, EV_HEAL);
	CHECK_EQ(ev.target, "Tibbet");
	CHECK_EQ(ev.amount, 3000);
	ev = Parse("You resist a mangled clairvoyant's Root!");
	CHECK_EQ(ev.type, EV_RESIST);
	CHECK_EQ(ev.source, "a mangled clairvoyant");
	CHECK_EQ(ev.spell, "Root");
	ev = Parse("Arbiter Korazhk resisted your Strike of Opportunity V!");
	CHECK_EQ(ev.type, EV_RESIST);
	CHECK_EQ(ev.target, "Arbiter Korazhk");

	ev = Parse("Morlo has captured Emperor Ssraeshza 's attention!");
	CHECK_EQ(ev.type, EV_TAUNT);
	CHECK_EQ(ev.target, "Emperor Ssraeshza");
	CHECK_EQ(ev.miss, (uint8_t)TAUNT_TOOK);
	ev = Parse("Morlo failed to taunt an imperial guard.");
	CHECK_EQ(ev.miss, (uint8_t)TAUNT_FAILED);
	CHECK_EQ(ev.target, "an imperial guard");
	ev = Parse("Morlo was partially successful in capturing Emperor Ssraeshza 's attention.");
	CHECK_EQ(ev.miss, (uint8_t)TAUNT_PARTIAL);

	char name[64];
	CHECK(Log_PlayerFromPath("/x/Logs/eqlog_Rizilla_frostreaver.txt", name, sizeof(name)));
	CHECK_EQ(name, "Rizilla");
	CHECK(Log_ParseStamp("[Sat Nov 28 20:00:01 2026]", 26) - Log_ParseStamp("[Sat Nov 28 20:00:00 2026]", 26) == 1);

	// eqlp: lines read like EQLogParser reads them
	ev = Parse("Bob has been healed over time for 200 hit points by Paragon of Spirit I.");
	CHECK(ev.type == EV_HEAL && !ev.source[0] && ev.amount == 200);
	CHECK_EQ(ev.target, "Bob");
	CHECK_EQ(ev.spell, "Paragon of Spirit I");
	ev = Parse("You have been healed for 150 (300) hit points by Light of Life.");
	CHECK(ev.type == EV_HEAL && !ev.source[0] && ev.amount == 150 && ev.full == 300);
	ev = Parse("Bob died.");
	CHECK(ev.type == EV_DEATH);
	CHECK_EQ(ev.target, "Bob");
	CHECK(Parse("A gnoll pup died.").type != EV_DEATH);  // more than one word: left alone
	ev = Parse("Bo slashes a guard for 900 points of damage. (Finishing Blow)");
	CHECK((ev.flags & HIT_CRIT) && (ev.flags & HIT_FINISHING));
	ev = Parse("Agnarr.Bob tells you, 'hi'");
	CHECK_EQ(ev.source, "Bob");
	ev = Parse("Bob tells General1:1, 'hi all'");
	CHECK(ev.type == EV_CHAT);
	CHECK_EQ(ev.source, "Bob");
	CHECK_EQ(ev.spell, "channel");

	ev = Parse("Fennick has captured a stone gargoyle's attention with an unparalleled approach!");
	CHECK(ev.type == EV_TAUNT && ev.miss == TAUNT_TOOK);
	CHECK_EQ(ev.target, "a stone gargoyle");
	ev = Parse("You have taken 154 damage from  by Telekinesis.");
	CHECK(ev.type == EV_DOT && ev.miss == DMG_OTHER && !ev.source[0]);
	CHECK_EQ(ev.spell, "Telekinesis");
	ev = Parse("You resist Telekinesis!");
	CHECK(ev.type == EV_RESIST && !ev.source[0]);
	CHECK_EQ(ev.spell, "Telekinesis");
	ev = Parse("Bob has taken 161 damage by Pyrokinetic Hallucinations.");
	CHECK(ev.type == EV_DOT && ev.miss == DMG_OTHER && !ev.source[0]);  // no caster: Other, like EQLogParser
	Damage_SetPlayerSpells({ "boil blood" });
	CHECK(Damage_Resolve(DMG_OTHER, "Boil Blood", false) == DMG_DOT);  // a spell players cast: its caster died
	CHECK(Damage_Resolve(DMG_OTHER, "Pyrokinetic Hallucinations", false) == DMG_OTHER);
	Damage_SetPlayerSpells({});
	ev = Parse("Fennick has taken 400 damage from Presence of Doom by .");
	CHECK(ev.type == EV_DOT && ev.miss == DMG_OTHER && !ev.source[0]);
	ev = Parse("Cleo's magical skin absorbs the damage of a Bone Spiked Golem's thorns.");
	CHECK(ev.type == EV_MISS && ev.miss == MISS_ABSORB);
	CHECK_EQ(ev.target, "Cleo");
	CHECK_EQ(ev.source, "a Bone Spiked Golem");

	// eqlp: your own spell failing names the spell on today's client
	std::string failed;
	CHECK(Log_MySpellFailed("Your Abolish Enchantment spell is interrupted.\r\n", 48, &failed) && failed == "Abolish Enchantment");
	CHECK(Log_MySpellFailed("Your Root spell fizzles!", 24, &failed) && failed == "Root");
	CHECK(Log_MySpellFailed("Your spell is interrupted.", 26, &failed) && failed.empty());
	CHECK(!Log_MySpellFailed("Your Root spell has worn off of a gnoll.", 40, &failed));
	CHECK(!Log_MySpellFailed("Yourspell fizzles!", 18, &failed));
}

// damage kinds, grouped like EQLogParser: melee isn't a spell
void TestDamageKinds ()
{
	printf("damage kinds\n");
	Log_SetPlayer("Tester");

	CHECK_EQ(Parse("You punch a test rat for 7 points of damage.").miss, (uint8_t)DMG_MELEE);
	CHECK_EQ(Parse("Marrow hit a test rat for 512 points of fire damage by Tears of Solusek.").miss, (uint8_t)DMG_DIRECT);
	CHECK_EQ(Parse("A test rat has taken 106 damage from Breath of Ro by Pellwick.").miss, (uint8_t)DMG_DOT);
	CHECK_EQ(Parse("A test rat is pierced by Corvane's thorns for 30 points of non-melee damage.").miss, (uint8_t)DMG_DS);

	// reverse damage shield: no source
	log_event_t ev = Parse("A dendridic shard was chilled to the bone for 410 points of non-melee damage.");
	CHECK_EQ(ev.type, EV_DS);
	CHECK_EQ(ev.miss, (uint8_t)DMG_REVERSE_DS);
	CHECK_EQ(ev.target, "a dendridic shard");
	CHECK_EQ(ev.source, "");
	CHECK_EQ(ev.amount, 410);
	ev = Parse("YOU are chilled to the bone for 2700 points of non-melee damage!");
	CHECK_EQ(ev.miss, (uint8_t)DMG_REVERSE_DS);
	CHECK_EQ(ev.target, "Tester");

	// unknown non-melee
	ev = Parse("Demonstrated Depletion was hit by non-melee for 6734 points of damage.");
	CHECK_EQ(ev.type, EV_NUKE);
	CHECK_EQ(ev.miss, (uint8_t)DMG_OTHER);
	CHECK_EQ(ev.target, "Demonstrated Depletion");
	CHECK_EQ(ev.amount, 6734);

	// bane, three shapes
	ev = Parse("A wave sentinel has taken an extra 6250 points of non-melee damage from Kazint's Greater Fetter spell.");
	CHECK_EQ(ev.type, EV_NUKE);
	CHECK_EQ(ev.miss, (uint8_t)DMG_BANE);
	CHECK_EQ(ev.source, "Kazint");
	CHECK_EQ(ev.target, "a wave sentinel");
	CHECK_EQ(ev.spell, "Greater Fetter");
	CHECK_EQ(ev.amount, 6250);
	ev = Parse("A whorling wildfire has taken an extra 1000 points of non-melee damage from your Divergent Lightning Rk. III spell.");
	CHECK_EQ(ev.source, "Tester");
	CHECK_EQ(ev.spell, "Divergent Lightning Rk. III");
	ev = Parse("Lasassis has harmed a worry wraith. It has taken an extra 1000 points of non-melee damage from your Color Cloud spell.");
	CHECK_EQ(ev.source, "Lasassis");
	CHECK_EQ(ev.target, "a worry wraith");
	CHECK_EQ(ev.spell, "Color Cloud");
	CHECK_EQ(ev.amount, 1000);

	// keys and labels
	std::string name;
	damage_kind_t kind;
	Damage_SplitKey(Damage_AbilityKey("Envenomed Bolt", DMG_DOT), &name, &kind);
	CHECK_EQ(name, "Envenomed Bolt");
	CHECK_EQ((int)kind, (int)DMG_DOT);
	Damage_SplitKey("punch", &name, &kind);  // older history file
	CHECK_EQ((int)kind, (int)DMG_UNKNOWN);
	CHECK_EQ((int)Damage_Resolve(kind, name, true), (int)DMG_MELEE);
	CHECK_EQ(Damage_RowLabel("punch", DMG_MELEE), "Punch (Melee)");
	CHECK_EQ(Damage_RowLabel("pet: kick", DMG_MELEE), "pet: Kick (Melee)");
	CHECK_EQ(Damage_RowLabel("damage shield", DMG_DS), "Damage shield");

	// procs: only a player's direct damage, only with spell data
	Damage_SetProcSpells({ "strike of the chosen" });
	CHECK_EQ((int)Damage_Resolve(DMG_DIRECT, "Strike of the Chosen", true), (int)DMG_PROC);
	CHECK_EQ((int)Damage_Resolve(DMG_DIRECT, "Strike of the Chosen (pet)", true), (int)DMG_PROC);
	CHECK_EQ((int)Damage_Resolve(DMG_DIRECT, "Strike of the Chosen", false), (int)DMG_DIRECT);
	CHECK_EQ((int)Damage_Resolve(DMG_DIRECT, "Tears of Solusek", true), (int)DMG_DIRECT);
	Damage_SetProcSpells({});

	// a nuke and a DoT of one spell stay apart in the fight's abilities
	fight_log_t *log = new fight_log_t();
	Fight_Init(log);
	Fight_MarkPlayer("Pellwick");
	const char *const lines[] = {
		"Pellwick hit a test rat for 100 points of poison damage by Envenomed Bolt.",
		"A test rat has taken 50 damage from Envenomed Bolt by Pellwick.",
		"Pellwick punches a test rat for 10 points of damage.",
		"Pellwick hit a test rat for 4000 points of magic damage by Harm Touch XII.",
		"Pellwick hit a test rat for 900 points of magic damage by Mana Burn.",
		"Pellwick kicks a test rat for 20 points of damage. (Riposte)",
		"Pellwick kicks a test rat for 30 points of damage. (Riposte Strikethrough)",
		"Pellwick punches a test rat for 40 points of damage. (Critical Flurry)",
	};
	for (const char *line : lines)
	{
		log_event_t event = Parse(line);
		Fight_Feed(log, &event);
	}
	CHECK(!log->open.empty());
	if (!log->open.empty())
	{
		const auto &abilities = log->open[0].people["Pellwick"].damage_by;
		CHECK_EQ(abilities.size(), (size_t)6);
		const combatant_t &pellwick = log->open[0].people["Pellwick"];
		// hits by tag: a struck-through riposte isn't a riposte
		CHECK(pellwick.tag_hits[1] == 1 && pellwick.tag_damage[1] == 20);  // Riposte
		CHECK(pellwick.tag_hits[11] == 1 && pellwick.tag_hits[2] == 1 && pellwick.tag_damage[2] == 40);  // Strikethrough, Flurry
		CHECK_EQ(std::string(Fight_TagName(7)), "Double Bow Shot");
		CHECK(pellwick.specials[SPECIAL_HARM_TOUCH] == 1 && pellwick.specials[SPECIAL_MANA_BURN] == 1 && pellwick.specials[SPECIAL_LIFE_BURN] == 0);
		// the resist type rides along into the event records
		int poison = 0, magic = 0;
		for (const event_record_t &record : log->records.events)
		{
			poison += record.resist == RESIST_POISON;
			magic += record.resist == RESIST_MAGIC;
		}
		CHECK(poison == 1 && magic == 2);
		CHECK(abilities.count(Damage_AbilityKey("Envenomed Bolt", DMG_DIRECT)));
		CHECK(abilities.count(Damage_AbilityKey("Envenomed Bolt", DMG_DOT)));
		CHECK(abilities.count(Damage_AbilityKey("punch", DMG_MELEE)));
	}
	delete log;
	Fight_ResetNames();
}

// eqlp: broken mezzes: "A goblin has been awakened by Bob." counts on the goblin's fight
void TestMezBreaks ()
{
	printf("mez breaks\n");
	Log_SetPlayer("Tester");
	log_event_t ev = Parse("A test rat has been awakened by Pellwick.");
	CHECK_EQ(ev.type, EV_MEZ_BREAK);
	CHECK_EQ(ev.source, "Pellwick");
	CHECK_EQ(ev.target, "a test rat");
	CHECK(Parse("A test rat has been awakened by a goblin scout.").type != EV_MEZ_BREAK);  // one-word breakers only
	CHECK(Parse("Bob says, 'A test rat has been awakened by Pellwick.'").type != EV_MEZ_BREAK);

	fight_log_t *log = new fight_log_t();
	Fight_Init(log);
	auto feed = [&] (const char *body, int second)
	{
		std::string line = Line(body, second) + "\n";
		log_event_t event;
		Log_ParseLine(line.c_str(), (int)line.size(), &event);
		Fight_Feed(log, &event);
	};
	// the line comes before the hit that broke it: held, then counted when the fight opens
	feed("A test rat has been awakened by Pellwick.", 1);
	CHECK(log->open.empty());
	feed("Pellwick punches a test rat for 10 points of damage.", 1);
	// open already: counted on it (sentence case folded to the fight's name)
	feed("A test rat has been awakened by Pellwick.", 5);
	feed("A test rat has been awakened by Tester.", 6);
	// nobody fought this one inside the wait: dropped
	feed("A sleepy bat has been awakened by Tester.", 7);
	feed("You punch a sleepy bat for 10 points of damage.", 20);
	auto find = [&] (const char *name) -> fight_t *
	{
		for (std::vector<fight_t> *list : { &log->open, &log->done })
		{
			auto found = std::find_if(list->begin(), list->end(), [&] (const fight_t &fight)
				{ return fight.name == name; });
			if (found != list->end())
				return &*found;
		}
		return nullptr;
	};
	fight_t *rat = find("a test rat");
	fight_t *bat = find("a sleepy bat");
	CHECK(rat && bat);
	if (rat && bat)
	{
		CHECK_EQ(rat->people["Pellwick"].mez_breaks, 2);
		CHECK_EQ(rat->people["Tester"].mez_breaks, 1);
		CHECK_EQ(bat->people["Tester"].mez_breaks, 0);
	}
	delete log;
	Fight_ResetNames();
}

// eqlp: interrupts mark the cast they stopped, fizzles get a record of their own
// the web page report: its numbers are the meter's, and names stay text
void TestFightReport (const std::string &dir)
{
	printf("fight report page\n");
	Log_SetPlayer("Tester");
	fight_log_t *log = new fight_log_t();
	Fight_Init(log);
	auto feed = [&] (const char *body, int second)
	{
		std::string line = Line(body, second) + "\n";
		log_event_t event;
		Log_ParseLine(line.c_str(), (int)line.size(), &event);
		Fight_Feed(log, &event);
	};
	feed("a goblin shaman hits Brakka for 40 points of damage.", 0);  // the pull: before the first hit on it
	feed("You punch a goblin shaman for 10 points of damage.", 10);
	feed("Pellwick begins casting Root.", 11);
	feed("Pellwick's Root spell is interrupted.", 12);
	feed("a goblin shaman hits Brakka for 60 points of damage.", 13);
	feed("a goblin shaman tries to hit Brakka, but Brakka dodges!", 14);
	feed("a goblin shaman hits Brakka for 100 points of damage.", 15);
	feed("Brakka has been slain by a goblin shaman!", 15);
	feed("You punch a goblin shaman for 30 points of damage.", 16);
	feed("You have slain a goblin shaman!", 17);
	Fight_Tick(log, log->records.events.back().when + 100, true);
	CHECK_EQ((int)log->done.size(), 1);
	if (log->done.size() != 1)
	{
		delete log;
		return;
	}

	fight_t fight = Fight_FoldPets(log->done[0], log->pets);
	fight_report_input_t input;
	input.fight = &fight;
	input.parts = Fight_Parts(*log, fight);
	input.store = &log->records;
	input.pets = &log->pets;
	input.tags["Brakka"] = "WAR";
	input.you = "Tester";
	CHECK_EQ((int)input.parts.size(), 1);
	std::string data = FightReport_Data(input), error;
	json_t page;
	CHECK(Json_Parse(data.data(), data.size(), &page, &error));
	auto sum = [] (const json_t &list)
	{
		return std::accumulate(list.items.begin(), list.items.end(), 0, [] (int all, const json_t &item)
			{ return all + (int)item.Num(); });
	};
	auto name = [&] (const json_t &id)
	{ return page.Get("players").items[(int)id.Num()].items[0].text; };
	CHECK_EQ((int)page.Get("damage").items.size(), 1);
	const json_t &hitter = page.Get("damage").items[0];
	CHECK_EQ(name(hitter.Get("p")), "Tester");
	CHECK_EQ((int)hitter.Get("total").Num(), 40);
	CHECK_EQ((int)hitter.Get("hits").Num(), 2);
	CHECK_EQ(sum(page.Get("damageChart").Get("total")), 40);
	CHECK_EQ((int)hitter.Get("best").Num(), 30);  // the second punch, 6 s in
	CHECK_EQ((int)hitter.Get("bestAt").Num(), 6);
	CHECK_EQ((int)hitter.Get("busy").Num(), 7);
	// the pull's 40 is in the totals and in who hit whom, not on the chart
	CHECK_EQ((int)page.Get("tanking").items.size(), 1);
	const json_t &tank = page.Get("tanking").items[0];
	CHECK_EQ((int)tank.Get("melee").Num(), 200);
	CHECK_EQ((int)tank.Get("by").items[0].items[2].Num(), 200);
	CHECK_EQ((int)tank.Get("avoided").Num(), 1);
	CHECK_EQ((int)tank.Get("swings").Num(), 4);
	CHECK_EQ(sum(page.Get("tankingChart").Get("total")), 160);
	CHECK_EQ((int)page.Get("deaths").items.size(), 1);
	const json_t &death = page.Get("deaths").items[0];
	CHECK_EQ(name(death.items[0]), "Brakka");
	CHECK_EQ((int)death.items[1].Num(), 5);
	CHECK_EQ(death.items[3].text, "a goblin shaman");
	CHECK_EQ((int)death.items[4].items.size(), 3);
	const json_t &casts = page.Get("casts").Get("players");
	CHECK_EQ((int)casts.items.size(), 1);
	CHECK_EQ(name(casts.items[0].items[0]), "Pellwick");
	CHECK_EQ((int)casts.items[0].items[1].Num(), 1);
	CHECK_EQ((int)casts.items[0].items[2].Num(), 1);

	// by raid group: no groups known = no such rows; known = the same numbers, a row per group
	CHECK(page.Get("groups").type == JSON_NULL);
	input.groups = { { "Tester", 3 }, { "Pellwick", 3 } };  // Brakka is in none
	input.by_group = true;
	data = FightReport_Data(input);
	json_t grouped;
	CHECK(Json_Parse(data.data(), data.size(), &grouped, &error));
	CHECK(grouped.Get("byGroup").Bool());
	const json_t &by_group = grouped.Get("groups");
	CHECK_EQ((int)by_group.Get("damage").items.size(), 1);
	const json_t &third = by_group.Get("damage").items[0];
	CHECK(third.Get("p").Num() == 3 && third.Get("total").Num() == 40 && third.Get("best").Num() == 30 && third.Get("busy").Num() == 7);
	CHECK_EQ((int)by_group.Get("tanking").items.size(), 1);
	const json_t &none = by_group.Get("tanking").items[0];
	CHECK(none.Get("p").Num() == 0 && none.Get("melee").Num() == 200 && none.Get("deaths").Num() == 1);
	for (const json_t &player : grouped.Get("players").items)
		CHECK_EQ((int)player.items[2].Num(), player.items[0].text == "Brakka" ? 0 : 3);
	input.groups.clear();

	// a name can't end the page's script early
	fight.name = "</script><script>alert(1)</script>";
	std::string path = dir + "/report.html";
	CHECK(FightReport_ExportHtml(input, path, &error));
	std::string html;
	FILE *file = fopen(path.c_str(), "rb");
	CHECK(file != nullptr);
	if (file)
	{
		char chunk[4096];
		size_t got;
		while ((got = fread(chunk, 1, sizeof(chunk), file)) > 0)
			html.append(chunk, got);
		fclose(file);
	}
	size_t data_start = html.find("<script type=\"application/json\" id=\"data\">");
	size_t data_end = html.find("</script>", data_start);
	CHECK(data_start != std::string::npos && html.find("alert(1)") > data_start && html.find("alert(1)") < data_end);
	delete log;
}

void TestCastFails ()
{
	printf("interrupts and fizzles\n");
	Log_SetPlayer("Tester");
	log_event_t ev = Parse("Your Abolish Enchantment spell is interrupted.");
	CHECK_EQ(ev.type, EV_CAST_FAIL);
	CHECK_EQ(ev.miss, (uint8_t)CAST_INTERRUPTED);
	CHECK_EQ(ev.source, "Tester");
	CHECK_EQ(ev.spell, "Abolish Enchantment");
	ev = Parse("A goblin shaman's Root spell fizzles!");
	CHECK_EQ(ev.type, EV_CAST_FAIL);
	CHECK_EQ(ev.miss, (uint8_t)CAST_FIZZLED);
	CHECK_EQ(ev.source, "a goblin shaman");
	CHECK_EQ(ev.spell, "Root");
	CHECK_EQ(Parse("Pellwick's Niv's Harmonic spell is interrupted.").spell, "Niv's Harmonic");
	CHECK(Parse("Bob says, 'Pellwick's Root spell is interrupted.'").type != EV_CAST_FAIL);
	CHECK(Parse("Your spell is interrupted.").type != EV_CAST_FAIL);  // no name to go by
	CHECK(Parse("Your attempt to camp has been interrupted.").type != EV_CAST_FAIL);

	fight_log_t *log = new fight_log_t();
	Fight_Init(log);
	auto feed = [&] (const char *body, int second)
	{
		std::string line = Line(body, second) + "\n";
		log_event_t event;
		Log_ParseLine(line.c_str(), (int)line.size(), &event);
		Fight_Feed(log, &event);
	};
	// how many of this caster's casts of this spell started, were interrupted, fizzled: "3 1 0"
	auto casts = [&] (const char *caster, const char *spell)
	{
		int started = 0, interrupted = 0, fizzled = 0;
		for (const event_record_t &record : log->records.events)
		{
			if (log->records.Name(record.source) != caster || log->records.Name(record.spell) != spell)
				continue;
			started += record.type == EV_CAST;
			interrupted += record.type == EV_CAST && (record.flags & CASTING_INTERRUPTED);
			fizzled += record.type == EV_CAST_FAIL;
		}
		return std::to_string(started) + " " + std::to_string(interrupted) + " " + std::to_string(fizzled);
	};
	feed("You punch a goblin shaman for 10 points of damage.", 0);
	// the newest cast is the one stopped, past somebody else's cast of it
	feed("Pellwick begins casting Root.", 1);
	feed("Pellwick begins casting Root.", 5);
	feed("Tester begins casting Root.", 6);
	feed("Pellwick's Root spell is interrupted.", 7);
	CHECK_EQ(casts("Pellwick", "Root"), "2 1 0");
	CHECK_EQ(casts("Tester", "Root"), "1 0 0");
	// a repeated notice doesn't spoil the older cast
	feed("Pellwick's Root spell is interrupted.", 7);
	CHECK_EQ(casts("Pellwick", "Root"), "2 1 0");
	// two same-named mobs casting in the same second: one notice each
	feed("A goblin shaman begins casting Lightning Shock.", 8);
	feed("A goblin shaman begins casting Lightning Shock.", 8);
	feed("A goblin shaman's Lightning Shock spell is interrupted.", 9);
	feed("A goblin shaman's Lightning Shock spell is interrupted.", 9);
	CHECK_EQ(casts("a goblin shaman", "Lightning Shock"), "2 2 0");
	// "'s " in the mob's name and in the spell's
	feed("A sage's servant begins casting Niv's Harmonic.", 10);
	feed("A sage's servant's Niv's Harmonic spell is interrupted.", 11);
	CHECK_EQ(casts("a sage's servant", "Niv's Harmonic"), "1 1 0");
	feed("A sage's servant's Root spell fizzles!", 12);
	CHECK_EQ(casts("a sage's servant", "Root"), "0 0 1");
	// a fizzle isn't a cast
	feed("Your Root spell fizzles!", 13);
	CHECK_EQ(casts("Tester", "Root"), "1 0 1");
	// too long ago, or never seen: nothing marked
	feed("Pellwick begins casting Gate.", 14);
	feed("Pellwick's Gate spell is interrupted.", 50);
	feed("Pellwick's Origin spell is interrupted.", 50);
	CHECK_EQ(casts("Pellwick", "Gate"), "1 0 0");
	CHECK_EQ(casts("Pellwick", "Origin"), "0 0 0");
	// a mob without "a": its casts go by its fight's name
	feed("You punch myconid reaver for 10 points of damage.", 51);
	feed("Myconid reaver begins casting Spores.", 52);
	feed("Myconid reaver's Spores spell is interrupted.", 53);
	CHECK_EQ(casts("myconid reaver", "Spores"), "1 1 0");
	delete log;
	Fight_ResetNames();
}

// melee range coach: "too far" lines, time spent swinging
void TestMeleeCoach ()
{
	printf("melee coach\n");
	Log_SetPlayer("Tester");
	log_event_t ev = Parse("Your target is too far away, get closer!");
	CHECK_EQ(ev.type, EV_ATTACK_FAIL);
	CHECK_EQ(ev.miss, (uint8_t)ATTACK_TOO_FAR);
	CHECK_EQ(ev.source, "Tester");
	CHECK_EQ(Parse("You cannot see your target.").miss, (uint8_t)ATTACK_NO_SIGHT);
	CHECK_EQ(Parse("You must first click on the being you wish to attack!").miss, (uint8_t)ATTACK_NO_TARGET);
	ev = Parse("Pellwick has fallen to the ground.");
	CHECK_EQ(ev.type, EV_FEIGN_FAIL);
	CHECK_EQ(ev.source, "Pellwick");
	CHECK(Parse("A goblin scout has fallen to the ground.").type != EV_FEIGN_FAIL);  // one-word names only

	// no fight open: ignored; in a fight: counted on it
	fight_log_t *log = new fight_log_t();
	Fight_Init(log);
	auto feed = [&] (const char *body, int second)
	{
		std::string line = Line(body, second) + "\n";
		log_event_t event;
		Log_ParseLine(line.c_str(), (int)line.size(), &event);
		Fight_Feed(log, &event);
	};
	feed("Your target is too far away, get closer!", 0);
	CHECK(log->open.empty());
	feed("You punch a test rat for 10 points of damage.", 1);  // swings at 1, 3, 5: 1 + 2 + 2 = 5 s
	feed("You try to punch a test rat, but miss!", 3);
	feed("You punch a test rat for 10 points of damage.", 5);
	feed("Your target is too far away, get closer!", 6);
	feed("Your target is too far away, get closer!", 7);
	feed("You cannot see your target.", 8);
	feed("Tester has fallen to the ground.", 9);
	feed("Pellwick has fallen to the ground.", 9);
	feed("Pellwick has fallen to the ground.", 10);
	feed("You punch a test rat for 10 points of damage.", 20);  // 15 s gap: out of melee, counts 1
	CHECK(!log->open.empty());
	if (!log->open.empty())
	{
		const combatant_t &me = log->open[0].people["Tester"];
		CHECK_EQ(me.melee_seconds, 6);
		CHECK_EQ(me.too_far, 2);
		CHECK_EQ(me.no_sight, 1);
		CHECK_EQ(me.feign_fails, 1);
		CHECK_EQ(log->open[0].people["Pellwick"].feign_fails, 2);
	}
	// with a filter (the app: monks only) others aren't counted
	Fight_SetFeignFilter([] (const char *name)
		{ return !strcmp(name, "Pellwick"); });
	feed("Tester has fallen to the ground.", 21);
	feed("Pellwick has fallen to the ground.", 21);
	if (!log->open.empty())
		CHECK(log->open[0].people["Tester"].feign_fails == 1 && log->open[0].people["Pellwick"].feign_fails == 3);
	Fight_SetFeignFilter(nullptr);

	// a mob's mass feign (Wave of Death): "has fallen" lines just before or after it aren't fails
	CHECK_EQ(Parse("Bob falls to the ground and convulses.").type, EV_FEIGN_FAIL);
	CHECK_EQ(Parse("Bob falls to the ground and convulses.").miss, (uint8_t)1);
	feed("Pellwick has fallen to the ground.", 24);  // counted for now: 4
	feed("Bob falls to the ground and convulses.", 25);  // takes it back: 3
	feed("Pellwick has fallen to the ground.", 27);  // in the window: skipped
	feed("Pellwick has fallen to the ground.", 31);  // past it: 4
	if (!log->open.empty())
		CHECK_EQ(log->open[0].people["Pellwick"].feign_fails, 4);
	delete log;
	Fight_ResetNames();
}

void TestFights ()
{
	printf("fights\n");
	Log_SetPlayer("Tester");
	session_t *s = new session_t();
	std::string log = fixtures + "/eq/Logs/eqlog_Tester_testserver.txt";
	CHECK(Session_Open(s, log.c_str(), ""));
	Fight_Tick(&s->log, 0, true);

	// rat (killed, own fight), Big Boss (killed); the corpse line is ignored
	const fight_t *rat = nullptr, *boss = nullptr;
	for (const fight_t &f : s->log.done)
	{
		if (f.name == "a test rat")
			rat = &f;
		if (f.name == "Big Boss")
			boss = &f;
		CHECK(f.name.find("corpse") == std::string::npos);
	}
	CHECK(rat && rat->killed);
	CHECK(boss && boss->killed);
	if (rat)
	{
		CHECK_EQ(rat->people.at("Tester").dmg_melee, 10);
		CHECK_EQ(rat->people.at("Tester").taken_melee, 5);
		CHECK_EQ(rat->people.at("Tester").avoided[MISS_DODGE], 1);
		CHECK_EQ(rat->people.at("Tester").heal_in, 4);
		CHECK_EQ(rat->people.at("Cleo").overheal_out, 5);
		CHECK_EQ(Fight_FoldPets(*rat, s->log.pets).people.at("Bob").dmg_melee, 27);  // warder folds into Bob when shown
		CHECK_EQ(rat->people.at("Bob`s warder").dmg_melee, 7);  // its own row underneath
	}
	if (boss)
	{
		CHECK_EQ(boss->people.at("Wiz").dmg_nuke, 500);
		CHECK_EQ(boss->people.at("Nec").dmg_dot, 30);
		CHECK_EQ(boss->people.at("Tester").dmg_ds, 3);
	}

	// a single-word NPC: the logging player fights it, so it's an NPC
	{
		fight_log_t fl;
		Fight_Init(&fl);
		const char *lines[] = {
			"Fennick tells the raid, 'pull Bronus'",
			"You punch Bronus for 40 points of damage.",
			"Fennick hits Bronus for 60 points of damage.",
			"Bronus hits Fennick for 9 points of damage.",
		};
		for (const char *body : lines)
		{
			std::string line = Line(body, 30);
			log_event_t ev;
			Log_ParseLine(line.c_str(), (int)line.size(), &ev);
			Fight_Feed(&fl, &ev);
		}
		Fight_Tick(&fl, 0, true);
		CHECK_EQ(fl.done.size(), (size_t)1);
		if (fl.done.size() == 1)
		{
			CHECK_EQ(fl.done[0].name, "Bronus");
			CHECK_EQ(fl.done[0].people.at("Tester").dmg_melee, 40);
			CHECK_EQ(fl.done[0].people.at("Fennick").dmg_melee, 60);
			CHECK_EQ(fl.done[0].people.at("Fennick").taken_melee, 9);
		}
		CHECK(!Fight_IsPlayerName("Bronus"));
		CHECK(Fight_IsPlayerName("Fennick"));
		CHECK_EQ(Parse("Fennick tells you, 'hi'").spell, "you");
		CHECK_EQ(Parse("Fennick says out of character, 'hi'").spell, "ooc");
	}

	// eqlp: fixes found comparing with EQLogParser
	{
		fight_log_t fl;
		Fight_Init(&fl);
		auto feed = [&] (const char *body, int second)
		{
			std::string line = Line(body, second);
			log_event_t ev;
			Log_ParseLine(line.c_str(), (int)line.size(), &ev);
			Fight_Feed(&fl, &ev);
		};
		feed("Fennick tells the raid, 'go'", 1);
		feed("You punch a gnoll for 40 points of damage.", 1);
		feed("A gnoll hits Fennick`s warder for 50 points of damage.", 2);
		feed("Fennick`s warder bites a gnoll for 20 points of damage.", 2);
		feed("Fennick has taken 30 damage from Gnoll Rot by a gnoll shaman's corpse.", 3);  // DoT from a dead caster
		feed("A gnoll heals itself for 100 hit points by Mend.", 3);  // a mob's own heal
		feed("Fennick has been healed over time for 70 hit points by Paragon of Spirit I.", 3);  // no healer: not counted
		feed("Velketor`s Experiment Uzah hits Fennick for 10 points of damage.", 3);  // an NPC, not Velketor's pet
		feed("Fennick`s warder has been slain by a gnoll!", 4);
		feed("A gnoll has been slain by Tester!", 5);
		feed("You punch a gnoll for 12 points of damage.", 5);  // same second as the kill: still that fight
		feed("You punch a gnoll for 9 points of damage.", 8);  // a later second: the next gnoll
		Fight_Tick(&fl, 0, true);
		const fight_t *gnoll = nullptr, *shaman = nullptr, *uzah = nullptr;
		int gnolls = 0;
		for (const fight_t &f : fl.done)
		{
			if (f.name == "a gnoll" && !gnoll)
				gnoll = &f;
			gnolls += f.name == "a gnoll";
			shaman = f.name == "a gnoll shaman" ? &f : shaman;
			uzah = f.name == "Velketor`s Experiment Uzah" ? &f : uzah;
		}
		CHECK(gnoll && gnoll->killed && gnolls == 2);
		if (gnoll)
		{
			pet_map_t no_pets;
			fight_t shown = Fight_FoldPets(*gnoll, no_pets);
			CHECK_EQ(shown.people.at("Tester").dmg_melee, 52);  // the same-second punch counts
			CHECK_EQ(shown.people.at("Fennick").dmg_melee, 20);  // the warder's bite is Fennick's damage
			CHECK_EQ(shown.people.at("Fennick").taken_melee, 0);  // but what it took isn't Fennick's tanking
			CHECK_EQ(shown.people.at("Fennick").deaths, 0);
			CHECK_EQ(shown.people.at("Fennick`s warder").taken_melee, 50);
			CHECK_EQ(shown.people.at("Fennick`s warder").deaths, 1);
			CHECK(!shown.people.at("Fennick`s warder").is_npc);
			CHECK_EQ(shown.people.at("a gnoll").heal_out, 0);
			CHECK_EQ(shown.people.at("Fennick").heal_in, 0);
		}
		CHECK(!shaman);  // its dead caster opens no fight of its own
		CHECK(gnoll && gnoll->people.at("Fennick").taken_spell == 30);  // the DoT still counts, in the fight going on
		CHECK(uzah && uzah->people.count("Velketor") == 0);
		CHECK_EQ(Fight_OwnerOf("Velketor`s Experiment Uzah"), "Velketor`s Experiment Uzah");
		CHECK_EQ(Fight_OwnerOf("Fennick`s familiar"), "Fennick");
		for (const char *pet : { "Kebaner", "Libarer", "Kektik", "Zonartik", "Gartik", "Xabartik", "Zobobn", "Vobn" })
			CHECK(Fight_IsSummonedPetName(pet));
		for (const char *player : { "Fennick", "Tibbo", "Gartiks", "Zan", "Tester", "Xabby" })
			CHECK(!Fight_IsSummonedPetName(player));
	}

	// pets.txt keeps up with a pet's new owner (a renamed character), not only new pets
	{
		char log_path[] = "/tmp/eqlp_petlog_XXXXXX", pets_path[] = "/tmp/eqlp_pets_XXXXXX";
		close(mkstemp(log_path));
		close(mkstemp(pets_path));
		session_t *pets = new session_t();
		CHECK(Session_Open(pets, log_path, pets_path));
		auto append = [&] (const char *body)
		{
			FILE *file = fopen(log_path, "a");
			CHECK(file != nullptr);
			if (!file)
				return;
			fprintf(file, "[Sat Nov 28 20:00:00 2026] %s\n", body);
			fclose(file);
			Session_Poll(pets, 0);
		};
		auto saved_owner = [&]
		{
			pet_map_t loaded;
			Fight_LoadPets(&loaded, pets_path);
			return loaded.count("Halvane") ? loaded["Halvane"] : std::string();
		};
		append("Halvane says, 'My leader is Fennick.'");
		CHECK_EQ(saved_owner(), "Fennick");
		append("Halvane says, 'My leader is Grindle.'");  // the owner was renamed
		CHECK_EQ(saved_owner(), "Grindle");
		// reading an old log again: its older answer doesn't switch the pet back
		Session_Open(pets, log_path, pets_path);
		CHECK_EQ(saved_owner(), "Grindle");
		CHECK_EQ(pets->log.pets["Halvane"], "Grindle");
		Session_Close(pets);
		delete pets;
		remove(log_path);
		remove(pets_path);
	}

	// a log opened part way finds the zone its first lines were in
	{
		char path[] = "/tmp/eqlp_zone_XXXXXX";
		int handle = mkstemp(path);
		close(handle);
		FILE *file = fopen(path, "wb");
		CHECK(file != nullptr);
		if (!file)
			return;
		fputs("[Sat Nov 28 19:00:00 2026] You have entered Grieg's End.\n", file);
		std::string filler = "[Sat Nov 28 19:00:01 2026] " + std::string(200, 'x') + "\n";
		for (int i = 0; i < 12000; i++)  // about 2.6 MB: the search crosses 1 MB pieces
			fputs(filler.c_str(), file);
		fputs("[Sat Nov 28 19:10:00 2026] You have entered Sanctus Seru.\n", file);
		fputs("[Sat Nov 28 19:10:01 2026] You have entered an area where levitation effects do not function.\n", file);
		for (int i = 0; i < 6000; i++)
			fputs(filler.c_str(), file);
		long long middle = ftello(file);
		fputs("[Sat Nov 28 19:20:00 2026] You have entered The Nexus.\n", file);
		fclose(file);
		file = fopen(path, "rb");
		CHECK(file != nullptr);
		if (!file)
			return;
		std::string line;
		CHECK(Session_FindZoneBefore(file, middle, &line));
		CHECK(line.find("You have entered Sanctus Seru.") != std::string::npos);  // not the "area" line, not the later Nexus
		CHECK(Session_FindZoneBefore(file, 1000, &line) && line.find("Grieg's End") != std::string::npos);
		CHECK(!Session_FindZoneBefore(file, 10, &line));
		fclose(file);
		remove(path);
	}

	// boxing: a boxed character's numbers come from their own log, never twice
	{
		char main_path[] = "/tmp/eqlp_box_XXXXXX";
		int handle = mkstemp(main_path);
		close(handle);
		FILE *main_log = fopen(main_path, "w");
		CHECK(main_log != nullptr);
		if (!main_log)
			return;
		fputs("[Sat Nov 28 20:00:00 2026] Welcome to EverQuest!\n", main_log);
		fclose(main_log);
		// stamped now: the session closes fights by the real clock
		char stamp[40];
		time_t now_log = Log_Now();
		tm date;
		gmtime_r(&now_log, &date);
		strftime(stamp, sizeof(stamp), "[%a %b %d %H:%M:%S %Y]", &date);
		auto stamped = [&] (const char *line)
		{ return std::string(stamp) + (line + 26); };  // swaps the fixed stamp
		session_t *boxing = new session_t();
		CHECK(Session_Open(boxing, main_path, ""));
		Log_SetPlayer("Tester");
		boxing->boxed = { "Fennick" };
		main_log = fopen(main_path, "a");
		CHECK(main_log != nullptr);
		if (!main_log)
			return;
		for (const char *line : { "[Sat Nov 28 20:00:01 2026] You punch a gnoll for 20 points of damage.\n",
				 "[Sat Nov 28 20:00:01 2026] Fennick slashes a gnoll for 10 points of damage.\n",  // your view of Fennick: partial
				 "[Sat Nov 28 20:00:02 2026] A gnoll hits Fennick for 5 points of damage.\n" })
			fputs(stamped(line).c_str(), main_log);
		fclose(main_log);
		Session_Poll(boxing, 1000);
		const char *box_lines[] = {
			"[Sat Nov 28 20:00:01 2026] You slash a gnoll for 10 points of damage.",
			"[Sat Nov 28 20:00:01 2026] You slash a gnoll for 15 points of damage.",
			"[Sat Nov 28 20:00:02 2026] A gnoll hits YOU for 5 points of damage.",
			"[Sat Nov 28 20:00:02 2026] Tester punches a gnoll for 20 points of damage.",  // yours: your log has it
		};
		for (const char *line : box_lines)
		{
			std::string now_line = stamped(line);
			Session_FeedBoxLine(boxing, "Fennick", now_line.c_str(), (int)now_line.size());
		}
		CHECK_EQ(Log_Player(), std::string("Tester"));
		Fight_Tick(&boxing->log, 0, true);
		CHECK(boxing->log.done.size() == 1);
		if (boxing->log.done.size() == 1)
		{
			const fight_t &gnoll = boxing->log.done[0];
			CHECK_EQ(gnoll.people.at("Tester").dmg_melee, 20);
			CHECK_EQ(gnoll.people.at("Fennick").dmg_melee, 25);
			CHECK_EQ(gnoll.people.at("Fennick").taken_melee, 5);
		}
		Session_Close(boxing);
		delete boxing;
		remove(main_path);
	}

	// an idle log's last fight closes on the clock, so it reaches history
	{
		session_t *idle = new session_t();
		Session_Open(idle, (fixtures + "/eq/Logs/eqlog_Tester_testserver.txt").c_str(), "");
		Session_Poll(idle, 0);
		CHECK(idle->log.open.empty());
		Session_Close(idle);
		delete idle;
	}

	// every counted event is kept, tagged with its fight
	{
		const record_store_t &store = s->log.records;
		int rat_events = (int)std::count_if(store.events.begin(), store.events.end(),
			[&] (const event_record_t &record)
			{ return rat && record.fight == rat->serial; });
		CHECK(rat && rat->serial != 0 && boss && boss->serial != rat->serial);
		CHECK(rat_events >= 6);  // punch, slash, bite, dodge, heal, warder bite, slain
		CHECK_EQ(store.Name(store.events[0].source), "Tester");
	}

	// replay: totals at the fight's last second match the meter, and pets fold in
	{
		const fight_t *fight = boss ? boss : rat;
		CHECK(fight != nullptr);
		if (fight)
		{
			replay_t replay;
			auto owner_of = [] (const std::string &name)
			{ return Fight_OwnerOf(name.c_str()); };
			auto is_player = [] (const std::string &name)
			{ return Fight_IsPlayerName(name.c_str()); };
			Replay_Build(s->log.records, { fight->name, fight->start, fight->end, fight->Serials() }, owner_of, is_player, &replay);
			CHECK(replay.seconds == (int)(fight->end - fight->start) + 1 && !replay.players.empty());
			fight_t folded = Fight_FoldPets(*fight, s->log.pets);
			for (int player = 0; player < (int)replay.players.size(); player++)
			{
				auto person = folded.people.find(replay.players[player]);
				CHECK(person != folded.people.end());
				if (person != folded.people.end())
					CHECK_EQ(Replay_Total(replay, REPLAY_DAMAGE, player, replay.seconds - 1), folded.DamageOut(person->second));
			}
			// running totals never go down, and before the fight there's nothing
			for (int player = 0; player < (int)replay.players.size(); player++)
			{
				for (int second = 1; second < replay.seconds; second++)
					CHECK(Replay_Total(replay, REPLAY_DAMAGE, player, second) >= Replay_Total(replay, REPLAY_DAMAGE, player, second - 1));
			}
			CHECK(Replay_Total(replay, REPLAY_DAMAGE, 0, -5) == Replay_Total(replay, REPLAY_DAMAGE, 0, 0));  // clamped, not out of range
			CHECK(Replay_Total(replay, 99, 0, 0) == 0 && Replay_Total(replay, REPLAY_DAMAGE, 999, 0) == 0);
			CHECK(!replay.events.empty());

			// by spell: each player's spells add up to their total
			for (int spell_mode : { REPLAY_DAMAGE_SPELLS, REPLAY_HEALING_SPELLS })
			{
				int player_mode = spell_mode == REPLAY_DAMAGE_SPELLS ? REPLAY_DAMAGE : REPLAY_HEALING;
				std::vector<int64_t> sums(replay.players.size(), 0);
				for (size_t row = 0; row < replay.spell_rows[spell_mode].size(); row++)
					sums[replay.spell_rows[spell_mode][row].player] += Replay_Total(replay, spell_mode, (int)row, replay.seconds - 1);
				for (size_t player = 0; player < replay.players.size(); player++)
					CHECK_EQ(sums[player], Replay_Total(replay, player_mode, (int)player, replay.seconds - 1));
			}
			CHECK(!replay.spell_rows[REPLAY_DAMAGE_SPELLS].empty());
			// what each did: every hit a player landed shows as an action that second
			CHECK(!replay.acts.empty() && replay.doing.size() == replay.players.size());
			for (const replay_act_t &act : replay.acts)
			{
				CHECK(act.player >= 0 && act.player < (int)replay.players.size() && act.second >= 0 && act.second < replay.seconds);
				if (act.kind == ACT_MELEE)
					CHECK(replay.doing[act.player][act.second] & DID_MELEE);
			}

			// the export: its data reads back, and a name can't end the page's script early
			replay_look_t look;
			look.you = "Tester";
			look.when = "2026-11-28 20:00:00";
			std::string data = Replay_ExportData(replay, s->log.records, look);
			json_t parsed;
			std::string error;
			CHECK(Json_Parse(data.data(), data.size(), &parsed, &error));
			CHECK(parsed.Get("seconds").Num() == replay.seconds && parsed.Get("players").items.size() == replay.players.size());
			CHECK(parsed.Get("amounts").items.size() == NUM_REPLAY_MODES && !parsed.Get("events").items.empty());
			replay_t sneaky = replay;
			sneaky.fight = "</script><script>alert(1)</script>";
			char page_path[] = "/tmp/eqlp_replay_XXXXXX";
			close(mkstemp(page_path));
			CHECK(Replay_ExportHtml(sneaky, s->log.records, look, page_path, &error));
			FILE *page = fopen(page_path, "rb");
			CHECK(page != nullptr);
			if (!page)
				return;
			std::string html;
			char chunk[4096];
			size_t got;
			while ((got = fread(chunk, 1, sizeof(chunk), page)) > 0)
				html.append(chunk, got);
			fclose(page);
			size_t data_start = html.find("<script type=\"application/json\" id=\"data\">");
			size_t data_end = html.find("</script>", data_start);
			CHECK(data_start != std::string::npos && html.find("alert(1)") > data_start && html.find("alert(1)") < data_end);
			remove(page_path);
		}
	}

	// merge: two fights, the bigger names it
	std::vector<const fight_t *> both = { rat, boss };
	fight_t merged = Fight_Merge(both);
	CHECK_EQ(merged.name, "Big Boss +1");
	CHECK(merged.Serials().size() == 2);
	Session_Close(s);
	delete s;
}

// charmed mobs fight for whoever charmed them (src/charm.h)
void TestCharm (const std::string &dir)
{
	printf("charmed mobs\n");
	spell_db_t db;
	auto spell = [&db] (const char *name, bool charm, int seconds, const char *land)
	{
		spell_info_t info;
		info.name = name;
		info.charm = charm;
		info.seconds = seconds;
		info.cast_ms = 4000;
		info.land_other = land;
		db.spells.push_back(info);
	};
	spell("Test Charm", true, 60, " has been charmed.");
	spell("Test Lull", false, 60, " has been charmed.");  // says the same
	spell("Test Nuke", false, 0, " burns.");
	Charm_SetSpells(db);
	Fight_ResetNames();
	fight_log_t log;
	Fight_Init(&log);
	auto say = [&log] (const std::string &body, int second, int minute = 0)
	{
		const std::string line = Line(body.c_str(), second, minute);
		log_event_t event;
		CHECK(Log_ParseLine(line.c_str(), (int)line.size(), &event));
		Charm_Line(&log.charms, body, event);
		Fight_Feed(&log, &event);
	};
	auto damage = [&log] (const char *mob, const char *who)
	{
		int64_t sum = 0;
		for (const std::vector<fight_t> *list : { &log.done, &log.open })
		{
			for (const fight_t &raw : *list)
			{
				const fight_t fight = Fight_FoldPets(raw, log.pets);
				auto person = fight.people.find(who);
				if (fight.name == mob && person != fight.people.end())
					sum += fight_t::DamageOut(person->second);
			}
		}
		return (int)sum;
	};
	// mobs fighting mobs is nobody's business
	say("A cave bat bites a snow orc for 10 points of damage.", 0);
	CHECK(log.open.empty());
	say("Pellwick begins casting Test Charm.", 1);
	say("a cave bat has been charmed.", 5);
	CHECK(Charm_Owner(log.charms, "A cave bat", log.charms.held["a cave bat"].until) != nullptr);
	say("A cave bat bites a snow orc for 100 points of damage.", 6);
	say("A cave bat tries to bite a snow orc, but misses!", 7);
	say("A snow orc hits a cave bat for 30 points of damage.", 7);
	say("Pellwick hits a snow orc for 5 points of damage.", 8);
	say("Fennick healed a cave bat for 25 hit points by Test Heal.", 8);
	CHECK_EQ((int)log.open.size(), 1);
	CHECK_EQ(damage("a snow orc", "Pellwick"), 105);
	CHECK(!log.open[0].people.at("Pellwick`s charmed cave bat").is_npc);  // before folding too: the fight list counts it
	const fight_t orc = Fight_FoldPets(log.open[0], log.pets);
	auto bat = orc.people.find("Pellwick`s charmed cave bat");  // what it took stays its own, on our side
	CHECK(bat != orc.people.end() && !bat->second.is_npc && bat->second.taken_melee == 30 && bat->second.heal_in == 25);
	CHECK(orc.people.count("Fennick") && orc.people.at("Fennick").heal_out == 25);
	// another bat bites the raid, and gets hit: that one is a mob, the charmed one still isn't
	say("A cave bat bites Brakka for 7 points of damage.", 9);
	say("Brakka slashes a cave bat for 50 points of damage.", 9);
	say("A cave bat has been slain by Brakka!", 10);
	say("A cave bat bites a snow orc for 1 point of damage.", 11);
	CHECK_EQ(damage("a snow orc", "Pellwick"), 106);
	CHECK_EQ(damage("a cave bat", "Brakka"), 50);
	CHECK_EQ(damage("a cave bat", "a cave bat"), 7);
	// two people's casts fit: nobody's. An interrupted one doesn't count
	say("Quill begins casting Test Charm.", 20);
	say("Brakka begins casting Test Lull.", 21);
	say("a rat has been charmed.", 24);
	CHECK(!Charm_Owner(log.charms, "a rat", 0));
	say("Quill begins casting Test Charm.", 30);
	say("Brakka begins casting Test Lull.", 31);
	say("Brakka's Test Lull spell is interrupted.", 32);
	say("a rat has been charmed.", 34);
	const std::string *owner = Charm_Owner(log.charms, "a rat", 0);
	CHECK(owner && *owner == "Quill");
	say("Quill begins casting Test Lull.", 40);  // not a charm
	say("a snake has been charmed.", 44);
	say("a mole has been charmed.", 45);  // no cast at all
	CHECK(!Charm_Owner(log.charms, "a snake", 0) && !Charm_Owner(log.charms, "a mole", 0));
	// one each: the next charm lets the last one go. So does its end, their death, and zoning
	say("Quill begins casting Test Charm.", 50);
	say("a snake has been charmed.", 54);
	CHECK(Charm_Owner(log.charms, "a snake", 0) && !Charm_Owner(log.charms, "a rat", 0));
	say("A cave bat bites a snow orc for 1000 points of damage.", 30, 1);  // 85 s after a 60 s charm
	CHECK_EQ(damage("a snow orc", "Pellwick"), 106);
	say("Quill has been slain by a snow orc!", 31, 1);
	CHECK(!Charm_Owner(log.charms, "a snake", 0));
	say("You begin casting Test Charm.", 40, 1);
	say("a rat has been charmed.", 44, 1);
	CHECK(Charm_Owner(log.charms, "a rat", 0) != nullptr);
	say("Your Test Charm spell has worn off of a rat.", 50, 1);
	CHECK(!Charm_Owner(log.charms, "a rat", 0));
	say("You begin casting Test Charm.", 0, 2);
	say("a rat has been charmed.", 4, 2);
	say("You have entered an area where levitation effects do not function.", 5, 2);
	CHECK(Charm_Owner(log.charms, "a rat", 0) != nullptr);
	say("You have entered Test Woods.", 6, 2);
	CHECK(log.charms.held.empty());
	// a mob can charm one of us
	say("Quill begins casting Test Charm.", 10, 2);
	say("Brakka has been charmed.", 14, 2);
	CHECK(log.charms.held.empty());
	// a charmed mob names its leader: for a while, never as a pet. A mob's own pet isn't anyone's either
	say("A cave bat says, 'My leader is Pellwick.'", 20, 2);
	say("Gobaner says, 'My leader is Big Boss.'", 20, 2);
	owner = Charm_Owner(log.charms, "a cave bat", 0);
	CHECK(owner && *owner == "Pellwick");
	CHECK(log.pets.empty() && !log.pets_changed);
	// older versions saved them as pets: left out, but kept in the file
	const std::string path = dir + "/charmed_pets.txt";
	FILE *file = fopen(path.c_str(), "w");
	CHECK(file != nullptr);
	if (file)
	{
		fputs("A cave bat Pellwick\nGobaner Quill\nQuill`s warder Quill\n", file);
		fclose(file);
	}
	pet_map_t pets;
	CHECK(Fight_LoadPets(&pets, path.c_str()));
	CHECK(pets.size() == 2 && !pets.count("A cave bat"));
	CHECK(Fight_SavePets(pets, path.c_str()));
	char line[64] = "";
	file = fopen(path.c_str(), "r");
	CHECK(file && fgets(line, sizeof(line), file) && !strcmp(line, "A cave bat Pellwick\n"));
	if (file)
		fclose(file);
	Charm_SetSpells(spell_db_t());
	Fight_ResetNames();
}

// fights put together into pulls (src/pulls.h)
void TestPulls ()
{
	printf("pulls\n");
	auto mob = [] (const char *name, time_t start, time_t end, int taken, bool killed)
	{
		fight_t fight;
		fight.name = name;
		fight.serial = (uint32_t)start;
		fight.start = start;
		fight.end = end;
		fight.killed = killed;
		fight.people[name].is_npc = true;
		fight.people[name].taken_melee = taken;
		return fight;
	};
	// in the order they closed: the add dies before its boss, a runner is given up on after the rat
	const std::vector<fight_t> list = {
		mob("an add", 1010, 1020, 500, true),
		mob("Big Boss", 1000, 1060, 9000, true),
		mob("a rat", 1066, 1070, 100, true),  // 6 s after the boss
		mob("a runner", 1050, 1055, 50, false),
		mob("a bat", 1078, 1080, 100, true),  // 8 s after the rat
	};
	std::vector<pull_t> pulls = Pulls_Find(list, { 0, 1, 2, 3, 4 }, 6);
	CHECK_EQ((int)pulls.size(), 2);
	CHECK(pulls[0].fights == (std::vector<int>{ 1, 0, 3, 2 }));  // by start
	CHECK_EQ(pulls[0].header.name, "Big Boss +3");
	CHECK(pulls[0].header.killed && pulls[0].header.people.empty() && pulls[0].header.parts.size() == 4);
	CHECK_EQ(pulls[0].header.Seconds(), 71);  // 1000..1070, the 6 s gap in it
	CHECK_EQ(pulls[1].header.name, "a bat");
	CHECK_EQ((int)Pulls_Find(list, { 0, 1, 2, 3, 4 }, 0).size(), 3);  // no gap: only what overlaps
	CHECK_EQ((int)Pulls_Find(list, { 0, 1, 2, 3, 4 }, 8).size(), 1);
	// a long gap joins the row, but the quiet time isn't fighting time
	pulls = Pulls_Find(list, { 2, 4 }, 30);
	CHECK(pulls.size() == 1 && pulls[0].header.Seconds() == 5 + 3);
	// left out of the list (too small, another zone): it doesn't hold a pull together
	CHECK_EQ((int)Pulls_Find(list, { 0, 4 }, 6).size(), 2);
	CHECK(Pulls_Find(list, {}, 6).empty());
	// the newest pull: the last one when it's quiet, what's being fought with its dead when it's not
	fight_log_t log;
	auto all = [] (const fight_t &)
	{ return true; };
	CHECK(Pulls_Newest(log, 6, all).empty());
	log.done = list;
	std::vector<const fight_t *> newest = Pulls_Newest(log, 6, all);
	CHECK(newest.size() == 1 && newest[0]->name == "a bat");
	CHECK_EQ((int)Pulls_Newest(log, 8, all).size(), 5);
	log.open.push_back(mob("Bigger Boss", 1085, 1100, 100, false));
	newest = Pulls_Newest(log, 6, all);
	CHECK(newest.size() == 2 && newest[0]->name == "a bat" && newest[1]->name == "Bigger Boss");
	newest = Pulls_Newest(log, 6, [] (const fight_t &fight)
		{ return fight.name != "a bat"; });
	CHECK(newest.size() == 1 && newest[0]->name == "Bigger Boss");
	// the row's header says what the combined fight says
	const fight_t merged = Fight_Merge({ &list[1], &list[0], &list[3], &list[2] });
	CHECK(merged.name == "Big Boss +3" && merged.Seconds() == 71 && merged.people.size() == 4);
}

trigger_engine_t *Engine (std::vector<trigger_t> triggers);
void Fire (trigger_engine_t *e, const char *body, uint64_t ms);

// the timer and {COUNTER} rules EQLogParser follows (eqlp-compare/5-triggers.md)
void TestTriggerTimersLikeEqlp ()
{
	printf("triggers like EQLogParser\n");
	auto said = [] (const trigger_engine_t *e, const std::string &text)
	{
		return std::any_of(e->alerts.begin(), e->alerts.end(), [&] (const alert_t &a)
			{ return a.speak == text; });
	};

	// end early ends only the timer its {S} matches, and says its own text
	trigger_t mez;
	mez.name = "mez";
	mez.pattern = "{S} has been mesmerized.";
	mez.timer_seconds = 30;
	mez.timer_name = "Mez {S}";
	mez.end_speak = "mez off {S}";
	mez.end_early.push_back({ "{S} has died.", false });
	mez.end_early_speak = "{S} broke";
	trigger_t root = mez;
	root.name = "root";
	root.pattern = "{S} is rooted.";
	root.end_early.assign(1, { "^{S} is free", true });
	root.end_early_speak = "{null}";
	root.end_speak = "root off";
	trigger_t plain = mez;
	plain.name = "plain";
	plain.pattern = "{S} is stunned.";
	plain.end_early_speak.clear();
	plain.end_speak = "stun off {S}";
	trigger_engine_t *e = Engine({ mez, root, plain });
	Fire(e, "a guard has been mesmerized.", 1000);
	Fire(e, "a gnoll has been mesmerized.", 1000);
	Fire(e, "a gnoll has died.", 2000);
	CHECK_EQ(e->timers.size(), (size_t)1);
	CHECK(e->timers.size() == 1 && e->timers[0].name == "Mez a guard");
	CHECK(said(e, "a gnoll broke"));
	Trig_StopAll(e);

	// a regex ender gets the capture escaped: "a.b" doesn't end on "aXb"; {null} says nothing
	e->alerts.clear();
	Fire(e, "a.b is rooted.", 3000);
	Fire(e, "aXb is free", 3500);
	CHECK_EQ(e->timers.size(), (size_t)1);
	Fire(e, "a.b is free", 4000);
	CHECK(e->timers.empty());
	CHECK(e->alerts.empty());  // no start text, and {null} at the end

	// no end-early text: the end text instead
	e->alerts.clear();
	Fire(e, "a bat is stunned.", 5000);
	Fire(e, "a bat has died.", 6000);
	CHECK(said(e, "stun off a bat"));
	Trig_Free(e);
	delete e;

	// {1} {2}: groups with no name
	trigger_t hits;
	hits.pattern = "^(\\w+) hits (\\w+) for";
	hits.regex = true;
	hits.speak = "{1} on ${2}";
	// a looping timer says its own text again each time round; a warning as long as the timer is skipped
	trigger_t loop;
	loop.pattern = "start the drums";
	loop.speak = "drums";
	loop.timer_seconds = 10;
	loop.timer_loops = 1;
	loop.warning_seconds = 10;
	loop.warning_speak = "never";
	loop.end_speak = "beat";
	e = Engine({ hits, loop });
	Fire(e, "Fennick hits Cleo for 5 points.", 1000);
	CHECK(said(e, "Fennick on Cleo"));
	e->alerts.clear();
	Fire(e, "start the drums", 1000);
	Trig_Tick(e, 2000);
	Trig_Tick(e, 11000);
	CHECK(said(e, "beat"));
	CHECK_EQ(std::count_if(e->alerts.begin(), e->alerts.end(), [] (const alert_t &a)
				 { return a.speak == "drums"; }),
		(long)2);
	CHECK(!said(e, "never"));
	CHECK_EQ(e->timers.size(), (size_t)1);
	Trig_Tick(e, 21000);
	CHECK(e->timers.empty());
	Trig_Free(e);
	delete e;

	// {COUNTER}: the fires within 0.75 s of the first (whole seconds) count up; sliding moves the window
	trigger_t count;
	count.pattern = "a wave";
	count.speak = "wave {COUNTER}";
	trigger_t slide = count;
	slide.pattern = "a slide";
	slide.speak = "slide {COUNTER}";
	slide.counter_slides = true;
	e = Engine({ count, slide });
	for (uint64_t ms : { 1000, 1000, 1000, 1900, 2000 })
		Fire(e, "a wave", ms);
	for (uint64_t ms : { 1000, 1900, 2800, 3700 })
		Fire(e, "a slide", ms);
	std::vector<std::string> spoken(e->alerts.size());
	std::transform(e->alerts.begin(), e->alerts.end(), spoken.begin(), [] (const alert_t &a)
		{ return a.speak; });
	std::vector<std::string> want = { "wave 1", "wave 2", "wave 3", "wave 4", "wave 1", "slide 1", "slide 2", "slide 3", "slide 4" };
	CHECK(spoken == want);
	Trig_Free(e);
	delete e;
}

// eqlp: buff and spell timers made as triggers, run through the trigger engine
void TestBuffTriggers ()
{
	printf("buff triggers\n");
	auto said = [] (const trigger_engine_t *e, const std::string &text)
	{
		return std::any_of(e->alerts.begin(), e->alerts.end(), [&] (const alert_t &a)
			{ return a.speak == text; });
	};
	auto running = [] (const trigger_engine_t *e, const std::string &name)
	{
		return std::any_of(e->timers.begin(), e->timers.end(), [&] (const live_timer_t &t)
			{ return t.name == name; });
	};

	spell_info_t wolf;
	wolf.name = "Spirit of Wolf";
	wolf.seconds = 600;
	wolf.beneficial = true;
	wolf.land_you = "You feel the spirit of wolf.";
	wolf.land_other = " runs like the wind.";
	wolf.fade = "The spirit of wolf leaves you.";
	spell_info_t mez;
	mez.name = "Mesmerize";
	mez.seconds = 24;
	mez.land_other = " has been mesmerized.";
	spell_info_t instant = wolf;
	instant.seconds = 0;

	trigger_t on_you, on_others, nothing;
	CHECK(BuffTriggers_OnYou(wolf, 30, false, &on_you));
	CHECK(!BuffTriggers_OnYou(instant, 30, false, &nothing));  // no length: no timer
	CHECK(BuffTriggers_OnOthers(mez, 6, &on_others));
	CHECK_EQ(BuffTriggers_Escape("a.b (c)"), "a\\.b \\(c\\)");
	trigger_engine_t *e = Engine({ on_you, on_others, BuffTriggers_WornOff("Mesmerize"), BuffTriggers_LastCast() });
	CHECK(std::all_of(e->errors.begin(), e->errors.end(), [] (const std::string &error)
		{ return error.empty(); }));

	// on you: lands, warns 30 s before, the fade line ends it quietly
	Fire(e, "You feel the spirit of wolf.", 1000);
	CHECK(running(e, "Spirit of Wolf"));
	Trig_Tick(e, 1000 + 571 * 1000);
	CHECK(said(e, "Spirit of Wolf fading"));
	e->alerts.clear();
	Fire(e, "The spirit of wolf leaves you.", 1000 + 580 * 1000);
	CHECK(!running(e, "Spirit of Wolf") && e->alerts.empty());
	// your death ends it too
	Fire(e, "You feel the spirit of wolf.", 700000);
	Fire(e, "You have been slain by a gnoll!", 701000);
	CHECK(!running(e, "Spirit of Wolf"));

	// on others: only after your own cast of it, a bar per target
	Fire(e, "A gnoll has been mesmerized.", 800000);  // someone else's: you never cast it
	CHECK(e->timers.empty());
	Fire(e, "You begin casting Mesmerize.", 801000);
	Fire(e, "A gnoll has been mesmerized.", 803000);
	Fire(e, "A gnoll pup has been mesmerized.", 803000);  // an AE: same second
	CHECK(running(e, "Mesmerize A gnoll") && running(e, "Mesmerize A gnoll pup"));
	Trig_Tick(e, 803000 + 19 * 1000);
	CHECK(said(e, "Mesmerize fading on A gnoll"));
	// worn off ends that target's bar only, and says so
	e->alerts.clear();
	Fire(e, "Your Mesmerize spell has worn off of a gnoll.", 824000);
	CHECK(!running(e, "Mesmerize A gnoll") && running(e, "Mesmerize A gnoll pup"));
	CHECK(said(e, "Mesmerize worn off a gnoll"));
	// the target dying ends its bar
	Fire(e, "a gnoll pup has been slain by Bob!", 825000);
	CHECK(e->timers.empty());
	// another cast in between: their mez isn't yours
	Fire(e, "You begin casting Spirit of Wolf.", 830000);
	Fire(e, "A rat has been mesmerized.", 831000);
	CHECK(e->timers.empty());

	// your last cast is forgotten after 15 s, or when it fails: then a landing isn't yours
	Trig_StopAll(e);
	Fire(e, "You begin casting Mesmerize.", 900000);
	Fire(e, "A bat has been mesmerized.", 916000);
	CHECK(e->timers.empty());
	trigger_engine_t *failing = Engine({ on_others, BuffTriggers_LastCast(), BuffTriggers_CastFailed() });
	Fire(failing, "You begin casting Mesmerize.", 1000);
	Fire(failing, "Your Mesmerize spell is interrupted.", 2000);
	Fire(failing, "A bat has been mesmerized.", 3000);
	CHECK(failing->timers.empty());
	Fire(failing, "You begin casting Mesmerize.", 4000);
	Fire(failing, "Your target resisted the Mesmerize spell.", 5000);
	Fire(failing, "A bat has been mesmerized.", 6000);
	CHECK(failing->timers.empty());
	Fire(failing, "You begin casting Mesmerize.", 7000);
	Fire(failing, "A bat has been mesmerized.", 9000);
	CHECK_EQ(failing->timers.size(), (size_t)1);
	Trig_Free(failing);
	delete failing;

	// a landing line shared with a spell of another length: only your own cast starts it
	spell_db_t shared;
	spell_info_t chorus = wolf;
	chorus.name = "Chorus of Wolves";
	chorus.seconds = 18;
	shared.spells = { wolf, chorus };
	shared.by_land[wolf.land_you] = { 0, 1 };
	CHECK(BuffTriggers_LandingShared(shared, wolf));
	spell_db_t alone;
	alone.spells = { wolf };
	alone.by_land[wolf.land_you] = { 0 };
	CHECK(!BuffTriggers_LandingShared(alone, wolf));
	trigger_t own_wolf;
	CHECK(BuffTriggers_OnYou(wolf, 30, true, &own_wolf));
	trigger_engine_t *own = Engine({ own_wolf, BuffTriggers_CastsSeen() });
	Fire(own, "Singer begins singing Chorus of Wolves.", 500);
	Fire(own, "You feel the spirit of wolf.", 1000);  // the bard's chorus
	CHECK(own->timers.empty());
	Fire(own, "Druey begins casting Spirit of Wolf.", 2000);  // someone else's wolf on you counts
	Fire(own, "You feel the spirit of wolf.", 5000);
	CHECK_EQ(own->timers.size(), (size_t)1);
	CHECK_EQ(own->variables.count("cast spirit of wolf"), (size_t)1);
	Fire(own, "Some other line.", 2000 + 15000);  // forgotten 15 s after the cast
	CHECK_EQ(own->variables.count("cast spirit of wolf"), (size_t)0);
	Trig_Free(own);
	delete own;

	// a spell name with regex marks still matches itself
	trigger_engine_t *marks = Engine({ BuffTriggers_WornOff("Aura (Rk. II)") });
	Fire(marks, "Your Aura (Rk. II) spell has worn off of Bob.", 1000);
	CHECK(said(marks, "Aura (Rk. II) worn off Bob"));
	Trig_Free(marks);
	delete marks;
	Trig_Free(e);
	delete e;
}

trigger_engine_t *Engine (std::vector<trigger_t> triggers)
{
	trigger_engine_t *e = new trigger_engine_t();
	e->player = "Tester";
	e->triggers = std::move(triggers);
	Trig_Compile(e);
	return e;
}

void Fire (trigger_engine_t *e, const char *body, uint64_t ms)
{
	std::string line = Line(body);
	Trig_Line(e, line.c_str(), (int)line.size(), ms);
}

void TestTriggers ()
{
	printf("triggers\n");
	trigger_t tell;
	tell.name = "tell";
	tell.pattern = "{S} tells you, '{S1}'";
	tell.display = "${S}: {S1}";
	trigger_t big;
	big.name = "big";
	big.pattern = "hits YOU for {N>=1000} points";
	big.speak = "big hit {N}";
	trigger_t me;
	me.name = "me";
	me.pattern = "{C} has died.";
	me.speak = "dead";
	trigger_t timed;
	timed.name = "mez";
	timed.pattern = "^(?<mob>.+) has been mesmerized\\.$";
	timed.regex = true;
	timed.timer_seconds = 10;
	timed.timer_name = "Mez {mob}";
	timed.warning_seconds = 3;
	timed.warning_speak = "soon {mob}";
	timed.end_speak = "off {mob}";
	timed.timer_again = TIMER_RESTART;
	timed.end_early.push_back({ "{S} has died.", false });
	trigger_t ts;
	ts.name = "ts";
	ts.pattern = "start timer {TS} now";
	trigger_t lock;
	lock.name = "lock";
	lock.pattern = "spam";
	lock.speak = "spam {COUNTER}";
	lock.lockout = 5;

	trigger_engine_t *e = Engine({ tell, big, me, timed, ts, lock });
	for (const std::string &err : e->errors)
		CHECK(err.empty());

	Fire(e, "Fennick tells you, 'need mana?'", 1000);
	Fire(e, "A dragon hits YOU for 999 points of damage.", 1000);
	Fire(e, "A dragon hits YOU for 4000 points of damage.", 1000);
	Fire(e, "Tester has died.", 1000);
	CHECK_EQ(e->alerts.size(), (size_t)3);
	if (e->alerts.size() == 3)
	{
		CHECK_EQ(e->alerts[0].display, "Fennick: need mana?");
		CHECK_EQ(e->alerts[1].speak, "big hit 4000");
		CHECK_EQ(e->alerts[2].speak, "dead");
	}
	e->alerts.clear();

	// timer: start, restart (one bar), warning, end
	Fire(e, "a guard has been mesmerized.", 1000);
	Fire(e, "a guard has been mesmerized.", 2000);
	CHECK_EQ(e->timers.size(), (size_t)1);
	CHECK_EQ(e->timers[0].name, "Mez a guard");
	Trig_Tick(e, 9500);
	Trig_Tick(e, 12500);
	CHECK(e->timers.empty());
	bool warned = false, ended = false;
	for (const alert_t &a : e->alerts)
	{
		warned |= a.speak == "soon a guard";
		ended |= a.speak == "off a guard";
	}
	CHECK(warned && ended);

	// early end
	Fire(e, "a guard has been mesmerized.", 20000);
	Fire(e, "a guard has died.", 21000);
	CHECK(e->timers.empty());

	// {TS} sets the length
	Fire(e, "start timer 1:30 now", 30000);
	CHECK(e->timers.size() == 1 && e->timers[0].end_ms - e->timers[0].start_ms == 90000);
	Trig_StopAll(e);

	// lockout (and {COUNTER} back to 1: the second fire is long past the 0.75 s window)
	e->alerts.clear();
	Fire(e, "spam", 40000);
	Fire(e, "spam", 41000);
	Fire(e, "spam", 46000);
	CHECK_EQ(e->alerts.size(), (size_t)2);
	if (e->alerts.size() == 2)
		CHECK_EQ(e->alerts[1].speak, "spam 1");

	// test a trigger over a whole log
	trigger_t rat;
	rat.pattern = "{S} bites YOU for {N} points";
	rat.display = "{S} bit for {N}";
	std::vector<trigger_hit_t> hits;
	int matches = 0;
	std::string err;
	CHECK(Trig_TestLog(rat, "Tester", (fixtures + "/eq/Logs/eqlog_Tester_testserver.txt").c_str(), 10, &hits, &matches, &err));
	CHECK_EQ(matches, 1);
	CHECK(hits.size() == 1 && hits[0].display == "A test rat bit for 5");

	// timers follow their trigger by id when others are deleted; lockouts carry over
	{
		trigger_t first;
		first.name = "first";
		first.pattern = "aaa";
		trigger_t bar;
		bar.name = "bar";
		bar.pattern = "^(?<mob>.+) has been mesmerized\\.$";
		bar.regex = true;
		bar.timer_seconds = 30;
		bar.end_speak = "bar ended";
		bar.lockout = 60;
		trigger_engine_t *moving = Engine({ first, bar });
		Fire(moving, "a rat has been mesmerized.", 1000);
		CHECK_EQ(moving->timers.size(), (size_t)1);
		moving->triggers.erase(moving->triggers.begin());  // delete "first", then Save
		Trig_Compile(moving);
		CHECK(moving->timers.size() == 1 && moving->timers[0].trigger == 0);
		moving->alerts.clear();
		Fire(moving, "a rat has been mesmerized.", 5000);  // still locked out
		CHECK(moving->alerts.empty());
		Trig_Tick(moving, 40000);
		CHECK(!moving->alerts.empty() && moving->alerts.back().speak == "bar ended");
		Trig_Free(moving);
		delete moving;
	}

	// the line before must match too; captures from both lines can be used
	{
		trigger_t two_lines;
		two_lines.name = "two lines";
		two_lines.previous_pattern = "{S1} roars with fury!";
		two_lines.pattern = "{S} begins to cast a spell.";
		two_lines.speak = "{S1} enraged, {S} casting";
		trigger_engine_t *paired = Engine({ two_lines });
		Fire(paired, "Sky Boss begins to cast a spell.", 1000);  // no line before
		Fire(paired, "Nothing to see.", 1100);
		Fire(paired, "Sky Boss begins to cast a spell.", 1200);  // wrong line before
		CHECK(paired->alerts.empty());
		Fire(paired, "Sky Boss roars with fury!", 1300);
		Fire(paired, "Wizard Pal begins to cast a spell.", 1400);
		CHECK(paired->alerts.size() == 1 && paired->alerts[0].speak == "Sky Boss enraged, Wizard Pal casting");
		trigger_test_t tested = Trig_Test(two_lines, "Tester", "Pal begins to cast a spell.", "Boss roars with fury!");
		CHECK(tested.matched && tested.speak == "Boss enraged, Pal casting");
		CHECK(!Trig_Test(two_lines, "Tester", "Pal begins to cast a spell.", "something else").matched);
		Trig_Free(paired);
		delete paired;
	}

	// a trigger made from a log line matches it, and the same line with other numbers
	{
		std::string pattern = Trig_PatternFromLine("Tester is stunned for 12 seconds by Lord Test (3).", "Tester");
		CHECK_EQ(pattern, "{C} is stunned for {N} seconds by Lord Test ({N2}).");
		CHECK_EQ(Trig_PatternFromLine("Testers wave at Tester2.", "Tester"), "Testers wave at Tester{N}.");  // only the whole name
		trigger_t made;
		made.pattern = pattern;
		CHECK(Trig_Test(made, "Tester", "Tester is stunned for 12 seconds by Lord Test (3).").matched);
		CHECK(Trig_Test(made, "Tester", "Tester is stunned for 9 seconds by Lord Test (1).").matched);
		CHECK(!Trig_Test(made, "Tester", "Bob is stunned for 9 seconds by Lord Test (1).").matched);
		made.pattern = Trig_PatternFromLine("Long flowing robes take form and begin to attack you.", "Tester");
		CHECK(Trig_Test(made, "Tester", "Long flowing robes take form and begin to attack you.").matched);
	}

	// characters, variables, conditions, webhooks
	{
		trigger_t add;
		add.name = "add up";
		add.pattern = "{S} joins the fight";
		add.var_action = VAR_ADD;
		add.var_name = "Adds";
		add.speak = "add {var:adds}";
		trigger_t third;
		third.name = "third add";
		third.pattern = "{S} joins the fight";
		third.condition = "adds >= 3";
		third.speak = "three adds";
		third.webhook_url = "https://example.invalid/hook";
		third.webhook_text = "{S} is add {var:adds}";
		trigger_t reset;
		reset.pattern = "The fight is over";
		reset.var_action = VAR_CLEAR;
		reset.var_name = "adds";
		trigger_t other;
		other.pattern = "{S} joins the fight";
		other.characters = "Fennick, Somebody";
		other.speak = "not for Tester";
		trigger_engine_t *vars = Engine({ add, third, reset, other });
		Fire(vars, "a whelp joins the fight", 1000);
		Fire(vars, "a whelp joins the fight", 1100);
		Fire(vars, "a drake joins the fight", 1200);
		std::vector<std::string> said;
		std::transform(vars->alerts.begin(), vars->alerts.end(), std::back_inserter(said), [] (const alert_t &alert)
			{ return alert.speak; });
		CHECK(said.size() == 4 && said[0] == "add 1" && said[1] == "add 2" && said[2] == "add 3" && said[3] == "three adds");
		CHECK(vars->webhooks.size() == 1 && vars->webhooks[0].text == "a drake is add 3");
		Fire(vars, "The fight is over", 1300);
		CHECK(!vars->variables.count("adds"));
		Trig_Free(vars);
		delete vars;
	}

	// trigger packs: exported, imported back the same, minus what's private
	{
		trigger_t tempest;
		tempest.name = "Shadow Tempest";
		tempest.group = "Raids / Demo Keep / Overlord Vexxa";
		tempest.pattern = "{S} begins casting Shadow Tempest";
		tempest.display = "TEMPEST - spread out!";
		tempest.speak = "Tempest, spread";
		tempest.sound = "/home/someone/sounds/alarm.wav";
		tempest.priority = 1;
		tempest.lockout = 5;
		tempest.timer_seconds = 30;
		tempest.timer_name = "Next Shadow Tempest";
		tempest.timer_again = TIMER_RESTART;
		tempest.warning_seconds = 5;
		tempest.warning_speak = "Tempest in five";
		tempest.end_early.push_back({ "Overlord Vexxa has been slain", false });
		tempest.end_early_display = "Vexxa down";
		tempest.end_early_speak = "{null}";
		tempest.counter_reset = 30;
		tempest.counter_slides = true;
		tempest.previous_pattern = "Overlord Vexxa roars";
		tempest.webhook_url = "https://discord.com/api/webhooks/secret";
		tempest.webhook_text = "Tempest!";
		tempest.characters = "Rizilla";
		trigger_t tells;
		tells.name = "Tells";
		tells.group = "Raids / Demo Keep";
		tells.pattern = "^(?<who>\\w+) tells you, '(?<what>.*)'$";
		tells.regex = true;
		tells.speak = "Tell from {who}";
		char path[] = "/tmp/eqlp_pack_export_XXXXXX";
		int handle = mkstemp(path);
		close(handle);
		std::string pack = std::string(path) + ".tgf.gz";
		std::string error;
		CHECK(Trig_ExportEqlp({ tempest, tells }, pack, &error));
		trigger_import_t back;
		CHECK(Trig_Import(pack.c_str(), &back));
		CHECK(back.triggers.size() == 2);
		if (back.triggers.size() == 2)
		{
			const trigger_t &imported_tempest = back.triggers[0].name == "Shadow Tempest" ? back.triggers[0] : back.triggers[1];
			const trigger_t &imported_tell = back.triggers[0].name == "Tells" ? back.triggers[0] : back.triggers[1];
			CHECK_EQ(imported_tempest.group, "Raids / Demo Keep / Overlord Vexxa");
			CHECK(imported_tempest.pattern == tempest.pattern && imported_tempest.display == tempest.display && imported_tempest.speak == tempest.speak);
			CHECK(imported_tempest.priority == 1 && imported_tempest.lockout == 5 && imported_tempest.timer_seconds == 30 && imported_tempest.timer_name == "Next Shadow Tempest");
			CHECK(imported_tempest.timer_again == TIMER_RESTART && imported_tempest.warning_seconds == 5 && imported_tempest.warning_speak == "Tempest in five");
			CHECK(imported_tempest.end_early.size() == 1 && imported_tempest.end_early[0].pattern == "Overlord Vexxa has been slain");
			CHECK_EQ(imported_tempest.previous_pattern, "Overlord Vexxa roars");
			CHECK(imported_tempest.end_early_display == "Vexxa down" && imported_tempest.end_early_speak == "{null}");
			CHECK(imported_tempest.counter_reset == 30 && imported_tempest.counter_slides);
			CHECK(imported_tell.counter_reset == 0.75f && !imported_tell.counter_slides);
			CHECK_EQ(imported_tempest.sound, "alarm.wav");  // no folder path
			CHECK(imported_tempest.webhook_url.empty() && imported_tempest.webhook_text == "Tempest!");  // never the webhook address
			CHECK(imported_tempest.characters.empty());
			CHECK(imported_tell.regex && imported_tell.pattern == tells.pattern && imported_tell.group == "Raids / Demo Keep");
		}
		remove(path);
		remove(pack.c_str());
	}

	// Piper voices: multi-character phonemes go, the rest stays as it was
	{
		char path[] = "/tmp/eqlp_voice_XXXXXX";
		int handle = mkstemp(path);
		const char *voice = "{\"audio\": {\"sample_rate\": 22050}, \"noise_scale\": 0.667, \"name\": \"a \\\"quoted\\\" voice\","
							" \"phoneme_id_map\": {\"a\": [14], \"\u0251\": [51], \"aa\": [99], \"t\u0283\": [100], \"_\": [0]}}";
		ssize_t wrote = write(handle, voice, strlen(voice));
		(void)wrote;
		close(handle);
		int removed = -1;
		std::string error;
		CHECK(PiperVoice_Fix(path, &removed, &error) && removed == 2);
		CHECK(PiperVoice_Fix(path, &removed, &error) && removed == 0);  // already fixed: left alone
		FILE *file = fopen(path, "rb");
		CHECK(file != nullptr);
		if (!file)
			return;
		char text[2048] = "";
		size_t got = fread(text, 1, sizeof(text) - 1, file);
		fclose(file);
		json_t fixed;
		CHECK(Json_Parse(text, got, &fixed, &error));
		const json_t &phonemes = fixed.Get("phoneme_id_map");
		CHECK(phonemes.members.size() == 3 && phonemes.Get("\u0251").items.size() == 1 && phonemes.Get("\u0251").items[0].Num() == 51);
		CHECK(fixed.Get("noise_scale").Num() == 0.667 && fixed.Get("audio").Get("sample_rate").Num() == 22050);
		CHECK_EQ(fixed.Get("name").Str(), "a \"quoted\" voice");
		remove(path);
	}

	// settings backups: everything comes back, the old is kept, and a zip can't write outside
	{
		namespace fs = std::filesystem;
		char root_template[] = "/tmp/eqlp_backup_XXXXXX";
		std::string root = mkdtemp(root_template);
		std::string config = root + "/config", data = root + "/data", zip_path = root + "/backup.zip";
		fs::create_directories(config);
		fs::create_directories(data + "/history");
		std::string saved_to_unused;
		auto put = [] (const std::string &path, const char *text)
		{ FILE *f = fopen(path.c_str(), "wb"); CHECK(f != nullptr); if (!f) return; fputs(text, f); fclose(f); };
		auto get = [] (const std::string &path)
		{ std::string out; FILE *f = fopen(path.c_str(), "rb"); if (!f) return out;
			char b[256]; size_t n; while ((n = fread(b, 1, sizeof(b), f)) > 0) out.append(b, n); fclose(f); return out; };
		put(config + "/triggers.txt", "name=Tempest\n");
		put(config + "/eq-linux-parse.ini", "tts_volume=0.5\n");
		put(data + "/history/2026-11-28.txt", "a fight\n");
		put(data + "/loot.txt", "1000\tFennick\t1\tShadowed Blade\tOverlord Vexxa\n");
		fs::create_directories(data + "/voices");
		put(data + "/voices/keep.onnx", "a voice\n");  // never part of a backup, never touched by one
		std::string error;
		CHECK(Backup_Write(zip_path, config, data, &error));
		int files = 0;
		CHECK(Backup_Check(zip_path, &files, &error) && files == 4);

		// a damaged backup changes nothing
		std::string broken = root + "/broken.zip";
		{
			std::string whole = get(zip_path);
			FILE *out = fopen(broken.c_str(), "wb");
			CHECK(out != nullptr);
			if (!out)
				return;
			fwrite(whole.data(), 1, whole.size() / 2, out);
			fclose(out);
		}
		CHECK(!Backup_Restore(broken, config, data, "broken", &saved_to_unused, &error));
		CHECK_EQ(get(config + "/triggers.txt"), "name=Tempest\n");

		put(config + "/triggers.txt", "name=changed\n");
		remove((data + "/history/2026-11-28.txt").c_str());
		remove((data + "/loot.txt").c_str());
		put(config + "/new_since.txt", "made after the backup\n");  // a restore replaces: this goes
		put(data + "/history/2026-11-29.txt", "a later day\n");
		std::string saved_to;
		CHECK(Backup_Restore(zip_path, config, data, "test", &saved_to, &error));
		CHECK_EQ(get(config + "/triggers.txt"), "name=Tempest\n");
		CHECK_EQ(get(data + "/history/2026-11-28.txt"), "a fight\n");
		CHECK(saved_to == data + "/backups/before-restore-test.zip" && fs::exists(saved_to));
		CHECK(!fs::exists(config + "/new_since.txt") && !fs::exists(data + "/history/2026-11-29.txt"));
		CHECK_EQ(get(data + "/loot.txt"), "1000\tFennick\t1\tShadowed Blade\tOverlord Vexxa\n");
		CHECK_EQ(get(data + "/voices/keep.onnx"), "a voice\n");

		// a backup from before loot was carried (no data/ in it) leaves loot.txt alone
		std::string old_backup = root + "/old.zip";
		{
			int code = 0;
			zip_t *old = zip_open(old_backup.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &code);
			zip_file_add(old, "config/triggers.txt", zip_source_buffer(old, "name=Old\n", 9, 0), ZIP_FL_OVERWRITE);
			zip_close(old);
		}
		CHECK(Backup_Restore(old_backup, config, data, "old", &saved_to, &error));
		CHECK_EQ(get(config + "/triggers.txt"), "name=Old\n");
		CHECK_EQ(get(data + "/loot.txt"), "1000\tFennick\t1\tShadowed Blade\tOverlord Vexxa\n");

		// a booby-trapped zip: names that climb out, folders, hidden files
		std::string evil_path = root + "/evil.zip";
		int code = 0;
		zip_t *evil = zip_open(evil_path.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &code);
		const char *names[] = { "config/../escaped.txt", "../escaped.txt", "/tmp/escaped.txt", "config/sub/deep.txt", "config/.hidden", "config/ok.txt" };
		for (const char *name : names)
			zip_file_add(evil, name, zip_source_buffer(evil, "x", 1, 0), ZIP_FL_OVERWRITE);
		zip_close(evil);
		CHECK(Backup_Check(evil_path, &files, &error) && files == 1);
		CHECK(Backup_Restore(evil_path, config, data, "test2", &saved_to, &error));
		CHECK(fs::exists(config + "/ok.txt") && !fs::exists(root + "/escaped.txt") && !fs::exists(config + "/sub") && !fs::exists(config + "/.hidden") && !fs::exists("/tmp/escaped.txt"));
		CHECK(!Backup_Check(root + "/missing.zip", &files, &error));
		fs::remove_all(root);
	}

	// personal bests
	{
		best_table_t bests;
		double old_best = 0;
		CHECK(Best_Kill(&bests, "Emperor Ssraeshza", 290, 900, 1000, &old_best) == 0);  // first kill: a best, not "beaten"
		CHECK(Best_Kill(&bests, "Emperor Ssraeshza", 250, 900, 2000, &old_best) == 0);
		CHECK(Best_Kill(&bests, "Emperor Ssraeshza", 312, 900, 3000, &old_best) == 1 && old_best == 290);
		CHECK(Best_Kill(&bests, "Emperor Ssraeshza", 999, 900, 2500, &old_best) == 0);  // old line read again
		CHECK(Best_Kill(&bests, "Emperor Ssraeshza", 999, 10, 4000, &old_best) == 0);  // too short to count
		const best_t *emperor = Best_Find(bests, "emperor ssraeshza");
		CHECK(emperor && emperor->best == 312 && emperor->best_when == 3000 && emperor->kills == 3 && emperor->last == 312);
		char path[] = "/tmp/eqlp_bests_XXXXXX";
		int handle = mkstemp(path);
		close(handle);
		CHECK(Best_Save(&bests, path));
		best_table_t loaded;
		CHECK(Best_Load(&loaded, path));
		const best_t *back = Best_Find(loaded, "Emperor Ssraeshza");
		CHECK(back && back->name == "Emperor Ssraeshza" && back->best == 312 && back->kills == 3 && back->last_when == 3000);
		remove(path);
	}

	// raid targets: case, ' vs ` and a corpse's trailing space don't matter
	{
		const raid_target_t *emperor = RaidTarget_Find("emperor ssraeshza ");
		CHECK(emperor && std::string(emperor->expansion) == "Luclin" && std::string(emperor->zone) == "Ssraeshza Temple");
		CHECK(RaidTarget_Find("Arch Lich Rhag'Zadune") != nullptr);
		CHECK(RaidTarget_Find("a decaying skeleton") == nullptr);
		CHECK(RaidTarget_Count() > 400);
	}

	// raid records: fastest kill and top DPS per named mob
	{
		raid_record_table_t records;
		raid_record_t before;
		CHECK(Record_Kill(&records, "Overlord Vexxa", 200, 1000, "Brakka", 800, &before) == 0);  // first kill: no "beaten"
		CHECK(Record_Kill(&records, "Overlord Vexxa", 180, 2000, "Velka", 750, &before) == RECORD_FASTEST && before.fastest == 200);
		CHECK(Record_Kill(&records, "Overlord Vexxa", 170, 3000, "Velka", 900, &before) == (RECORD_FASTEST | RECORD_TOP_DPS) && before.top_who == "Brakka" && before.top_dps == 800);
		CHECK(Record_Kill(&records, "Overlord Vexxa", 10, 4000, "Velka", 5000, &before) == 0);  // too short to count
		CHECK(Record_Kill(&records, "Overlord Vexxa", 100, 2500, "Velka", 5000, &before) == 0);  // read again
		CHECK(Record_Kill(&records, "Overlord Vexxa", 190, 5000, "", 0, &before) == 0);  // nobody's damage: kill counts
		const raid_record_t *vexxa = Record_Find(records, "overlord vexxa");
		CHECK(vexxa && vexxa->kills == 4 && vexxa->fastest == 170 && vexxa->fastest_when == 3000 && vexxa->top_who == "Velka" && vexxa->top_dps == 900 && vexxa->last_when == 5000);
		Record_Kill(&records, "Captain Morvane", 40, 6000, "", 0, &before);  // empty top who saves and loads
		char path[] = "/tmp/eqlp_records_XXXXXX";
		int handle = mkstemp(path);
		close(handle);
		CHECK(Record_Save(&records, path));
		raid_record_table_t loaded;
		CHECK(Record_Load(&loaded, path));
		const raid_record_t *back = Record_Find(loaded, "Overlord Vexxa");
		CHECK(back && back->name == "Overlord Vexxa" && back->kills == 4 && back->fastest == 170 && back->top_who == "Velka" && back->top_dps == 900 && back->top_when == 3000 && back->last_when == 5000);
		const raid_record_t *captain = Record_Find(loaded, "captain morvane");
		CHECK(captain && captain->kills == 1 && captain->top_who.empty() && captain->fastest == 40);
		remove(path);
	}

	// raid attendance: join, leave, linkdead, you leaving
	{
		std::vector<roster_event_t> events;
		auto line = [&] (const char *text, time_t when)
		{
			roster_event_t event;
			if (Roster_ParseLine(text, (int)strlen(text), "Tester", when, &event))
				events.push_back(event);
		};
		line("You have joined the raid.", 1000);
		line("Brakka joined the raid.", 1000);
		line("Velka joined the raid.", 1000);
		line("Velka has gone Linkdead.", 1500);
		line("Velka has left the raid.", 1600);
		line("Velka joined the raid.", 1900);  // back after the disconnect
		line("Quill joined the raid.", 2000);
		line("Brakka tells the raid, 'Velka joined the raid.'", 2050);  // chat isn't a raid line
		line("Brakka has left the raid.", 2500);
		line("You were removed from the raid.", 3000);
		line("Quill joined the raid.", 3100);  // after you're out: a new raid
		CHECK(events.size() == 10);
		std::vector<attendee_t> people = Roster_Attendance(events, 0, 100000, 3500);
		auto find = [&] (const char *name) -> const attendee_t *
		{
			auto found = std::find_if(people.begin(), people.end(), [&] (const attendee_t &person)
				{ return person.name == name; });
			return found != people.end() ? &*found : nullptr;
		};
		const attendee_t *velka = find("Velka"), *brakka = find("Brakka"), *quill = find("Quill"), *you = find("Tester");
		CHECK(velka && velka->spans.size() == 2 && velka->seconds == 600 + 1100 && velka->linkdead.size() == 1 && !velka->still_in);
		CHECK(brakka && brakka->spans.size() == 1 && brakka->seconds == 1500);
		CHECK(quill && quill->spans.size() == 2 && quill->seconds == 1000 + 400 && quill->still_in);
		CHECK(you && you->seconds == 2000);
		CHECK(people.size() == 4 && people.back().name == "Quill");  // by first join
		// a window cuts the spans
		std::vector<attendee_t> late = Roster_Attendance(events, 2400, 2800, 3500);
		CHECK(late.size() == 4 && late[0].seconds == 100);  // Brakka: 2400..2500
	}

	// raid roster dumps fill in who the log never saw join
	{
		time_t when = 0;
		std::vector<raid_member_t> members;
		CHECK(Roster_ParseDump("RaidRoster_demoserver-20261205-191500.txt", "1\tBrakka\t60\tWarrior\tGroup Leader\t\t\t\n1\tOrrin\t60\tCleric\t\t\t\t\n2\tSelveth\t59\tWizard\tRaid Leader\t\t\t\n", &when, &members));
		CHECK(when == 1796498100 && members.size() == 3 && members[1].name == "Orrin" && members[1].group == 1 && members[2].group == 2);
		CHECK(!Roster_ParseDump("notes.txt", "1\tBrakka\t60\tWarrior\n", &when, &members));

		std::vector<roster_event_t> events = {
			{ 1000, ROSTER_JOIN, "Tester" },
			{ 1000, ROSTER_JOIN, "Brakka" },
			{ 1200, ROSTER_JOIN, "Selveth" },
			{ 1300, ROSTER_LEAVE, "Selveth" },
		};
		Roster_AddDump(&events, "Tester", 1500, { { "Brakka", 1 }, { "Orrin", 1 }, { "Selveth", 2 } });
		std::vector<attendee_t> people = Roster_Attendance(events, 0, 100000, 2000);
		auto find = [&] (const char *name) -> const attendee_t *
		{
			auto found = std::find_if(people.begin(), people.end(), [&] (const attendee_t &person)
				{ return person.name == name; });
			return found != people.end() ? &*found : nullptr;
		};
		const attendee_t *orrin = find("Orrin"), *selveth = find("Selveth"), *brakka = find("Brakka");
		CHECK(orrin && orrin->spans.size() == 1 && orrin->spans[0].first == 1000);  // in before you: from your join
		CHECK(selveth && selveth->spans.size() == 2 && selveth->spans[1].first == 1500);  // left, back without a line: from the dump
		CHECK(brakka && brakka->spans.size() == 1);  // already in: unchanged

		// eqlp: camped or crashed: everyone's time stops; a quick rejoin brings them back, a late one doesn't
		roster_event_t you_join;
		CHECK(Roster_ParseLine("You have joined the raid.", 25, "Tester", 1000, &you_join) && you_join.you && you_join.name == "Tester");
		roster_event_t rejoin = you_join, late_rejoin = you_join;
		rejoin.when = 2300;
		late_rejoin.when = 9000;
		std::vector<roster_event_t> crash = {
			you_join,
			{ 1000, ROSTER_JOIN, "Brakka" },
			{ 1100, ROSTER_JOIN, "Orrin" },
			{ 1200, ROSTER_LEAVE, "Orrin" },
			{ 2000, ROSTER_YOU_AWAY, "" },
			rejoin,
			{ 3000, ROSTER_YOU_OUT, "" },  // the raid ends
			{ 5000, ROSTER_YOU_AWAY, "" },  // gone for the night
			late_rejoin,  // a new raid much later
		};
		people = Roster_Attendance(crash, 0, 100000, 10000);
		brakka = find("Brakka");
		orrin = find("Orrin");
		CHECK(brakka && brakka->spans.size() == 2 && brakka->spans[0].second == 2000 && brakka->spans[1].first == 2300 && brakka->spans[1].second == 3000);
		CHECK(brakka && brakka->seconds == 1700 && !brakka->still_in);  // the 5 minutes away count for nobody
		CHECK(orrin && orrin->spans.size() == 1);  // left before the crash: not brought back
		const attendee_t *tester = find("Tester");
		CHECK(tester && tester->spans.size() == 3 && tester->still_in);
		std::vector<roster_event_t> slow = { you_join, { 1000, ROSTER_JOIN, "Brakka" }, { 2000, ROSTER_YOU_AWAY, "" }, late_rejoin };
		people = Roster_Attendance(slow, 0, 100000, 10000);
		brakka = find("Brakka");
		CHECK(brakka && brakka->spans.size() == 1 && !brakka->still_in);  // away too long: not brought back

		// eqlp: an old raid the log never saw you leave (app not running): your next join a day later ends it at its last line
		std::vector<roster_event_t> stale = { you_join, { 1000, ROSTER_JOIN, "Brakka" }, { 1500, ROSTER_JOIN, "Orrin" }, { 2000, ROSTER_LINKDEAD, "Orrin" }, late_rejoin, { 9000, ROSTER_JOIN, "Selveth" } };
		people = Roster_Attendance(stale, 0, 100000, 10000);
		brakka = find("Brakka");
		CHECK(brakka && brakka->spans.size() == 1 && brakka->spans[0].second == 2000 && !brakka->still_in);
		Roster_AddDump(&stale, "Tester", 9500, { { "Tester", 1 }, { "Brakka", 1 }, { "Selveth", 2 } });  // Brakka in the new raid before you
		people = Roster_Attendance(stale, 0, 100000, 10000);
		brakka = find("Brakka");
		CHECK(brakka && brakka->spans.size() == 2 && brakka->spans[1].first == 9000 && brakka->still_in);
		orrin = find("Orrin");
		CHECK(orrin && !orrin->still_in);
	}

	// experience and AA rates
	{
		exp_tracker_t exp;
		auto line = [&] (const char *body, time_t when)
		{ Exp_Line(&exp, body, (int)strlen(body), when); };
		line("You gain party experience (with a bonus)!", 1000);
		line("You gained raid experience (with a bonus)! (0.250%)", 1600);
		line("You have gained an ability point!  You now have 1 ability point.", 1800);
		line("You gain experience!", 2200);
		line("You have gained an ability point!  You now have 2 ability points.", 2400);
		line("Tumbly experiences a mystical transvergence.", 2500);
		line("You regain some experience from resurrection. (5%)", 2600);
		exp_stats_t stats = Exp_Stats(exp, 3400);  // 40 minutes in, still playing
		CHECK(stats.gains == 3 && stats.percent_shown == 1 && stats.percent > 0.249 && stats.percent < 0.251);
		CHECK(stats.aa == 2 && exp.aa_banked == 2 && stats.minutes_per_aa == 10.0 && stats.next_aa_in == -400);
		CHECK(stats.hours > 0.666 && stats.hours < 0.667 && stats.gains_per_hour > 4.49 && stats.gains_per_hour < 4.51 && !stats.away);
		CHECK(Exp_Stats(exp, 2600 + SESSION_GAP).away && Exp_Stats(exp, 2600 + SESSION_GAP).hours < 0.5);
		line("You gain experience!", 2600 + SESSION_GAP + 10);  // back after time away: new session
		CHECK(Exp_Stats(exp, 2600 + SESSION_GAP + 20).gains == 1);
	}

	// coin: every way it's written, and which mob paid
	{
		auto parse = [] (const char *body, bool *split)
		{ return (int)Coin_Parse(body, (int)strlen(body), split); };
		bool split = false;
		CHECK_EQ(parse("You receive 12 platinum, 3 gold, 4 silver and 5 copper as your split.", &split), 12345);
		CHECK(split);
		CHECK_EQ(parse("You receive 129 platinum, 2 gold and 1 copper as your split (with a lucky bonus).", &split), 129201);
		CHECK_EQ(parse("You receive 7 silver as your split.\r\n", &split), 70);
		CHECK_EQ(parse("You receive 112 platinum and 5 silver from the corpse.", &split), 112050);
		CHECK(!split);
		CHECK_EQ(parse("You receive 1 platinum 4 silver from Fennick Coppervein for the Fine Steel Warhammer(s).", &split), 0);
		CHECK_EQ(parse("You receive nothing as your split.", &split), 0);
		CHECK_EQ(parse("Bob says, 'You receive 5 platinum as your split.'", &split), 0);
		CHECK_EQ(Coin_Text(12345), "12p 3g");
		CHECK_EQ(Coin_Text(1234005), "1,234p");
		CHECK_EQ(Coin_Text(1234567000), "1,234,567p");
		CHECK_EQ(Coin_Text(340), "3g 4s");
		CHECK_EQ(Coin_Text(7), "7c");
		CHECK_EQ(Coin_Text(0), "0c");

		coin_log_t coin;
		auto line = [&] (const char *body, time_t when)
		{ Coin_Line(&coin, body, (int)strlen(body), when); };
		line("You receive 1 gold as your split.", 100);  // the death follows, in the same second
		Coin_MobDied(&coin, "a goblin", 100);
		Coin_MobDied(&coin, "a bat", 200);  // paid nothing
		line("You receive 2 gold as your split.", 200);
		Coin_MobDied(&coin, "a goblin", 201);  // so this one paid, not the bat
		Coin_MobDied(&coin, "Captain Morvane", 300);  // the death came first
		line("You receive 5 platinum as your split.", 300);
		Coin_MobDied(&coin, "a rat", 340);  // much later: not its coin
		line("You receive 1 silver as your split.", 400);  // no death seen
		line("You receive 1 gold as your split.", 500);  // two at once: in order
		line("You receive 2 gold as your split.", 500);
		Coin_MobDied(&coin, "a wolf", 500);
		Coin_MobDied(&coin, "a bear", 500);
		std::vector<std::string> mobs;
		std::transform(coin.gains.begin(), coin.gains.end(), std::back_inserter(mobs), [] (const coin_gain_t &gain)
			{ return gain.mob; });
		CHECK(mobs == std::vector<std::string>({ "a goblin", "a goblin", "Captain Morvane", "", "a wolf", "a bear" }));
		std::vector<coin_total_t> by_mob = Coin_Group(coin, 0, [] (const coin_gain_t &gain)
			{ return gain.mob; });
		CHECK(by_mob.size() == 5 && by_mob[0].name == "Captain Morvane" && by_mob[1].name == "a goblin");
		CHECK(by_mob[1].copper == 300 && by_mob[1].count == 2 && by_mob[1].best == 200 && by_mob[1].last == 200);
		CHECK(Coin_Total(coin, 0).copper == 5610 && Coin_Total(coin, 400).count == 3 && Coin_Total(coin, 999).count == 0);
	}

	// raid groups: read from /who raid, the nearest list that night in the same raid, and a fight added up by them
	{
		std::vector<raid_look_t> looks;
		auto line = [&] (const char *body, time_t when)
		{ return RaidGroups_Line(&looks, body, (int)strlen(body), when); };
		const time_t eight = 1796587200;  // Sat Dec 05 20:00 2026
		CHECK(!line("[60 Warlord (Warrior)] Brakka (Iksar) <Demo Guild> ZONE: Sanctus Seru", eight - 60));  // a plain /who
		CHECK(line("[60 Warlord (Warrior)] Brakka (Group: 1)", eight));
		CHECK(!line("Players in your raid:", eight));  // it can land mid-list
		CHECK(line(" AFK [60 High Priest (Cleric)] Orrin  (Group: 1)", eight));
		CHECK(line("[ANONYMOUS] Selveth (Group: 12)", eight));
		CHECK(line("[59 Sorcerer (Wizard)] Fennick (Group: None)", eight));
		CHECK(!line("There are 4 players in your raid. ", eight));
		CHECK(!line("Bob tells the raid,  '[60 Warlord (Warrior)] Brakka (Group: 5)'", eight));
		CHECK(line("[60 Warlord (Warrior)] Brakka (Group: 2)", eight + 3600));
		CHECK(looks.size() == 2 && looks[0].groups.size() == 4 && looks[0].groups["Orrin"] == 1 && looks[0].groups["Selveth"] == 12 && looks[0].groups["Fennick"] == 0);

		raid_group_map_t groups = RaidGroups_At(looks, {}, eight + 600);
		CHECK(groups["Brakka"] == 1 && groups["Selveth"] == 12);
		groups = RaidGroups_At(looks, {}, eight + 3000);
		CHECK(groups["Brakka"] == 2 && groups["Orrin"] == 1);  // moved; Orrin only in the older list
		CHECK_EQ(RaidGroups_Name(groups, "Brakka"), "Group 2");
		CHECK_EQ(RaidGroups_Name(groups, "Fennick"), "No group");
		CHECK_EQ(RaidGroups_Name(groups, "Stranger"), "No group");
		CHECK(RaidGroups_At(looks, {}, eight - 1800)["Brakka"] == 1);  // the fight came before the first list
		CHECK(RaidGroups_At(looks, {}, eight + 24 * 3600).empty());  // another night
		const std::vector<roster_event_t> left = { { eight + 1200, ROSTER_YOU_OUT, "" } };
		CHECK(RaidGroups_At(looks, left, eight + 1100)["Brakka"] == 1);
		CHECK(RaidGroups_At(looks, left, eight + 1300)["Brakka"] == 2);  // a new raid: only its own list
		const std::vector<roster_event_t> crash = { { eight + 1200, ROSTER_YOU_AWAY, "" }, { eight + 1500, ROSTER_JOIN, "Tester", true } };
		CHECK(RaidGroups_At(looks, crash, eight + 1600).count("Orrin") == 1);  // back in minutes: the same raid
		const std::vector<roster_event_t> gone = { { eight + 1200, ROSTER_YOU_AWAY, "" }, { eight + 3500, ROSTER_JOIN, "Tester", true } };
		CHECK(RaidGroups_At(looks, gone, eight + 3550).count("Orrin") == 0);

		fight_t fight;
		fight.name = "Captain Morvane";
		fight.start = eight;
		fight.end = eight + 99;
		auto hitter = [&] (const char *name, int64_t melee, int max_hit, int from, int to)
		{
			combatant_t &person = fight.people[name];
			person.dmg_melee = melee;
			person.max_hit = max_hit;
			person.first_damage = eight + from;
			person.last_damage = eight + to;
		};
		hitter("Brakka", 1000, 90, 0, 19);
		hitter("Orrin", 200, 120, 10, 29);  // overlaps Brakka: 30 s together
		hitter("Selveth", 700, 300, 50, 59);
		hitter("Stranger", 50, 5, 0, 0);
		hitter("Captain Morvane", 5000, 999, 0, 99);
		fight.people["Captain Morvane"].is_npc = true;
		groups = RaidGroups_At(looks, {}, fight.end);
		int players = 0, different = 0;
		RaidGroups_Count(fight, groups, &players, &different);
		CHECK(players == 3 && different == 2);
		fight_t by_group = RaidGroups_Fold(fight, groups);
		CHECK(by_group.people.size() == 3 && by_group.Seconds() == 100 && by_group.name == "Captain Morvane");
		const combatant_t &first = by_group.people["Group 1"];
		CHECK(first.dmg_melee == 1200 && first.max_hit == 120 && Fight_DamageSeconds(first) == 30);
		CHECK(by_group.people["Group 12"].dmg_melee == 700 && by_group.people["No group"].dmg_melee == 50);
	}

	// spawn timers: learned from the shortest gap, typed ones kept, old lines ignored
	{
		spawn_table_t spawns;
		Spawn_Kill(&spawns, "Sanctus Seru", "Lord Inquisitor Seru", 10000);
		CHECK(spawns.spawns.size() == 1 && spawns.spawns.begin()->second.respawn == 0);
		Spawn_Kill(&spawns, "Sanctus Seru", "Lord Inquisitor Seru", 10000 + 1505);  // 25:05 later
		spawn_t &seru = spawns.spawns[Spawn_Key("sanctus seru", "lord inquisitor seru")];
		CHECK(seru.respawn == 1500 && seru.kills == 2);
		Spawn_Kill(&spawns, "Sanctus Seru", "Lord Inquisitor Seru", 11505 + 1300);  // quicker: learned down
		CHECK(seru.respawn == 1300);
		Spawn_Kill(&spawns, "Sanctus Seru", "Lord Inquisitor Seru", 12805 + 60);  // too short: a second one up
		CHECK(seru.respawn == 1300 && seru.kills == 4);
		Spawn_Kill(&spawns, "Sanctus Seru", "Lord Inquisitor Seru", 11000);  // re-read old line
		CHECK(seru.kills == 4);
		long left;
		CHECK(Spawn_Left(seru, 12865 + 1000, &left) && left == 300);
		seru.respawn = 2400;
		seru.by_hand = true;
		Spawn_Kill(&spawns, "Sanctus Seru", "Lord Inquisitor Seru", 12865 + 1500);
		CHECK(seru.respawn == 2400);
		Spawn_Kill(&spawns, "Ssraeshza Temple", "Lord Inquisitor Seru", 20000);  // other zone, own timer
		CHECK(spawns.spawns.size() == 2);

		CHECK(Spawn_ParseTime("6:40") == 400 && Spawn_ParseTime("18") == 1080 && Spawn_ParseTime("1:02:00") == 3720);
		CHECK(Spawn_ParseTime("90s") == 90 && Spawn_ParseTime("2m:10s") == 130 && Spawn_ParseTime("soon") == 0);
		CHECK(Spawn_FormatTime(400) == "6:40" && Spawn_FormatTime(3720) == "1:02:00");

		char path[] = "/tmp/eqlp_spawns_XXXXXX";
		int handle = mkstemp(path);
		close(handle);
		CHECK(Spawn_Save(&spawns, path));
		spawn_table_t loaded;
		CHECK(Spawn_Load(&loaded, path) && loaded.spawns.size() == 2);
		const spawn_t &back = loaded.spawns[Spawn_Key("Sanctus Seru", "Lord Inquisitor Seru")];
		CHECK(back.respawn == 2400 && back.by_hand && back.last_kill == 14365 && back.kills == 5 && back.zone == "Sanctus Seru");
		remove(path);
	}

	// records are found by time, with an hour of slack for clock steps
	{
		record_store_t store;
		for (time_t when : { 1000, 2000, 5000, 9000, 9000, 20000 })
		{
			event_record_t record = {};
			record.when = when;
			store.events.push_back(record);
		}
		CHECK(store.First(9000) == 3 && store.First(6000) == 2);  // 6000 reaches back an hour, to 5000
		CHECK(store.First(20000) == 5);
		CHECK(store.First(99999) == store.events.size());
		CHECK(store.Name(12345).empty());  // an id from an older store reads as ""
		CHECK(record_store_t::Past(store.events[5], 10000) && !record_store_t::Past(store.events[4], 9000));
	}

	// a {m,n} count isn't text the line must hold
	trigger_t counted;
	counted.pattern = "^Go \\w{1,30}$";
	counted.regex = true;
	CHECK(Trig_Test(counted, "Tester", "Go home").matched);

	// a bad regex is reported, not fatal
	trigger_t bad;
	bad.pattern = "(oops";
	bad.regex = true;
	trigger_test_t t = Trig_Test(bad, "Tester", "x");
	CHECK(!t.error.empty());

	// save and load keep every field
	char path[] = "/tmp/eqlp_triggers_XXXXXX";
	int fd = mkstemp(path);
	close(fd);
	CHECK(Trig_Save(e->triggers, path));
	std::vector<trigger_t> back;
	CHECK(Trig_Load(&back, path));
	CHECK_EQ(back.size(), e->triggers.size());

	// Windows line breaks in imported text survive a save and load
	{
		std::vector<trigger_t> crlf(1);
		crlf[0].name = "crlf";
		crlf[0].comments = "line one\r\nline two";
		CHECK(Trig_Save(crlf, path));
		std::vector<trigger_t> crlf_back;
		CHECK(Trig_Load(&crlf_back, path));
		CHECK(crlf_back.size() == 1 && crlf_back[0].comments == "line one\r\nline two");

		// the end-early texts and the {COUNTER} window too (an unset window stays 0.75 s)
		std::vector<trigger_t> early(2);
		early[0].end_early_display = "broke {S}";
		early[0].end_early_speak = "{null}";
		early[0].counter_reset = 0;
		early[0].counter_slides = true;
		early[0].var_seconds = 15;
		CHECK(Trig_Save(early, path));
		std::vector<trigger_t> early_back;
		CHECK(Trig_Load(&early_back, path));
		CHECK(early_back.size() == 2 && early_back[0].end_early_display == "broke {S}" && early_back[0].end_early_speak == "{null}");
		CHECK(early_back.size() == 2 && early_back[0].counter_reset == 0 && early_back[0].counter_slides);
		CHECK(early_back.size() == 2 && early_back[1].counter_reset == 0.75f && !early_back[1].counter_slides);
		CHECK(early_back.size() == 2 && early_back[0].var_seconds == 15 && early_back[1].var_seconds == 0);
		CHECK(Trig_Save(e->triggers, path));
	}
	if (back.size() == e->triggers.size())
	{
		CHECK_EQ(back[3].timer_name, "Mez {mob}");
		CHECK_EQ(back[3].end_early.size(), (size_t)1);
		CHECK_EQ(back[0].display, "${S}: {S1}");
	}
	{
		std::vector<trigger_t> with_previous(1);
		with_previous[0].previous_pattern = "^(?<who>\\w+) roars";
		with_previous[0].previous_regex = true;
		CHECK(Trig_Save(with_previous, path));
		std::vector<trigger_t> loaded;
		CHECK(Trig_Load(&loaded, path));
		CHECK(loaded.size() == 1 && loaded[0].previous_pattern == "^(?<who>\\w+) roars" && loaded[0].previous_regex);
		CHECK(Trig_Save(e->triggers, path));
	}
	unlink(path);
	Trig_Free(e);
	delete e;
}

void TestImport ()
{
	printf("import\n");
	json_t j;
	std::string err;
	CHECK(Json_Parse("{\"a\":[1,2,{\"b\":\"x\\u00e9\"}],\"t\":true}", 37, &j, &err));
	CHECK_EQ(j.Get("a").items.size(), (size_t)3);
	CHECK_EQ(j.Get("a").items[2].Get("b").Str(), "x\xc3\xa9");
	CHECK(j.Get("t").Bool());
	CHECK(!Json_Parse("{\"a\":", 5, &j, &err));

	// an EQLogParser export: Triggers / Triggers / Raids / Boss -> trigger
	const char *pack =
		"[{\"Name\":\"Triggers\",\"Nodes\":[{\"Name\":\"Triggers\",\"Nodes\":[{\"Name\":\"Raids\",\"Nodes\":[{\"Name\":\"Boss\",\"Nodes\":["
		"{\"Name\":\"AE\",\"Nodes\":[],\"TriggerData\":{\"Pattern\":\"Boss begins casting AE.\",\"UseRegex\":false,"
		"\"TextToSpeak\":\"AE\",\"TimerType\":1,\"DurationSeconds\":30,\"AltTimerName\":\"next AE\",\"TriggerAgainOption\":2,"
		"\"EndEarlyPattern\":\"Boss has died\",\"EndUseRegex\":false,\"Priority\":1}}]}]}]}]}]";
	char path[] = "/tmp/eqlp_pack_XXXXXX";
	int fd = mkstemp(path);
	close(fd);
	gzFile gz = gzopen(path, "wb");
	gzwrite(gz, pack, (unsigned)strlen(pack));
	gzclose(gz);

	trigger_import_t r;
	CHECK(Trig_Import(path, &r));
	CHECK_EQ(r.triggers.size(), (size_t)1);
	if (r.triggers.size() == 1)
	{
		const trigger_t &t = r.triggers[0];
		CHECK_EQ(t.group, "Raids / Boss");
		CHECK(!t.enabled);
		CHECK_EQ(t.timer_seconds, 30.0f);
		CHECK_EQ(t.timer_again, (int)TIMER_RESTART);
		CHECK_EQ(t.end_early.size(), (size_t)1);
		CHECK_EQ(t.priority, 1);
	}
	unlink(path);

	// a GINA package (made up): nested folders, flags, timers, CDATA, entities
	trigger_import_t gina;
	CHECK(Trig_Import((fixtures + "/test_pack.gtp").c_str(), &gina));
	CHECK_EQ(gina.triggers.size(), (size_t)2);
	CHECK_EQ(gina.missing_sounds, 1);
	for (const trigger_t &trigger : gina.triggers)
	{
		if (trigger.name == "Big AE")
		{
			CHECK_EQ(trigger.group, "Raids / Test Temple");
			CHECK_EQ(trigger.pattern, "{S} begins casting Test Storm & Fire.");
			CHECK(!trigger.regex && !trigger.enabled);
			CHECK_EQ(trigger.display, "AE from {S}");
			CHECK_EQ(trigger.speak, "A E");
			CHECK_EQ(trigger.priority, 1);
			CHECK_EQ(trigger.timer_seconds, 45.0f);
			CHECK_EQ(trigger.timer_name, "Next AE");
			CHECK_EQ(trigger.timer_again, (int)TIMER_RESTART);
			CHECK_EQ(trigger.warning_seconds, 5.0f);
			CHECK_EQ(trigger.warning_speak, "AE soon");
			CHECK_EQ(trigger.warning_display, "");  // UseText was False
			CHECK_EQ(trigger.end_display, "AE now");
			CHECK(trigger.end_early.size() == 2 && trigger.end_early[1].regex);
		}
		else
		{
			CHECK_EQ(trigger.group, "Raids");
			CHECK_EQ(trigger.pattern, "^(?<who>\\w+) tells you, '(.+)'$");
			CHECK(trigger.regex);
			CHECK_EQ(trigger.speak, "");  // UseTextToVoice was False
			CHECK(Trig_Test(trigger, "Tester", "Fennick tells you, 'hi'").display == "Tell: Fennick");
		}
	}

	// a bare ShareData.xml saved as UTF-16 (GINA does that)
	{
		const char *xml = "<SharedData><TriggerGroups><TriggerGroup><Name>Solo</Name><Triggers><Trigger>"
						  "<Name>Rez</Name><TriggerText>{S} is trying to resurrect you</TriggerText><UseText>True</UseText>"
						  "<DisplayText>rez from {S}</DisplayText><TimerType>NoTimer</TimerType></Trigger></Triggers>"
						  "</TriggerGroup></TriggerGroups></SharedData>";
		std::string utf16 = "\xFF\xFE";
		for (const char *ch = xml; *ch; ch++)
		{
			utf16 += *ch;
			utf16 += '\0';
		}
		char xml_path[] = "/tmp/eqlp_gina_XXXXXX";
		int xml_fd = mkstemp(xml_path);
		CHECK(write(xml_fd, utf16.data(), utf16.size()) == (ssize_t)utf16.size());
		close(xml_fd);
		trigger_import_t bare;
		CHECK(Trig_Import(xml_path, &bare));
		CHECK(bare.triggers.size() == 1 && bare.triggers[0].display == "rez from {S}" && bare.triggers[0].group == "Solo");
		unlink(xml_path);
	}
}

// "only if": several parts, either-or, contains; a counter that forgets itself
void TestConditions ()
{
	printf("only if\n");
	trigger_engine_t engine;
	engine.player = "Tester";
	auto holds = [&] (const char *condition, const char *zone, const char *adds)
	{
		engine.triggers.assign(1, trigger_t());
		engine.triggers[0].pattern = "go";
		engine.triggers[0].display = "yes";
		engine.triggers[0].condition = condition;
		Trig_Compile(&engine);
		engine.variables = { { "zone", zone }, { "adds", adds } };
		engine.alerts.clear();
		Trig_Line(&engine, "go", 2, 1000);
		return !engine.alerts.empty();
	};
	CHECK(holds("adds >= 3", "", "3") && !holds("adds >= 3", "", "2"));
	CHECK(holds("adds >= 3", "", "10"));  // as numbers
	CHECK(holds("zone == Hate|Fear", "fear", "") && !holds("zone == Hate|Fear", "Growth", ""));
	CHECK(!holds("zone != Hate|Fear", "Fear", "") && holds("zone != Hate|Fear", "Growth", ""));
	CHECK(holds("zone contains Hate", "Plane of Hate", "") && !holds("zone contains Hate", "Plane of Fear", ""));
	CHECK(holds("zone contains Hate and adds > 0", "Plane of Hate", "1"));
	CHECK(!holds("zone contains Hate and adds > 0", "Plane of Hate", "0"));
	CHECK(!holds("zone contains Hate AND adds > 0", "Plane of Fear", "1"));
	CHECK(holds("zone == Tick and Tock", "Tick and Tock", ""));  // an "and" in a value isn't a new part
	CHECK(holds("adds == 1 and zone == Tick and Tock", "Tick and Tock", "1"));
	CHECK(holds("zone == ", "", "") && !holds("zone == ", "Hate", ""));
	CHECK(holds("zone != ", "Hate", "") && !holds("zone != ", "", ""));
	CHECK(holds("zone ==  and adds == 2", "", "2"));  // "nothing", then another part
	CHECK(holds("", "", "") && holds("zone", "", ""));
	std::vector<std::string> names = Trig_ConditionNames("Zone contains Hate and Step of X == 2");
	CHECK(names.size() == 2 && names[0] == "zone" && names[1] == "step of x");

	engine.triggers.assign(1, trigger_t());
	engine.triggers[0].pattern = "hit";
	engine.triggers[0].display = "{var:hits}";
	engine.triggers[0].var_action = VAR_ADD;
	engine.triggers[0].var_name = "hits";
	engine.triggers[0].var_seconds = 10;
	Trig_Compile(&engine);
	engine.variables.clear();
	engine.alerts.clear();
	for (uint64_t at : { 1000, 9000, 17000, 28000 })  // each hit gives it 10 s more; the last is 11 s later
		Trig_Line(&engine, "hit", 3, at);
	CHECK(engine.alerts.size() == 4 && engine.alerts[2].display == "3" && engine.alerts[3].display == "1");
	Trig_Free(&engine);
}

std::string WriteTemp (const std::string &folder, const char *name, const std::string &text)
{
	std::string path = folder + "/" + name;
	FILE *file = fopen(path.c_str(), "wb");
	CHECK(file != nullptr);
	if (file)
	{
		fwrite(text.data(), 1, text.size(), file);
		fclose(file);
	}
	return path;
}

// EQ Nag shares: a made-up pack, played the way NAG would
void TestNag ()
{
	printf("eq nag import\n");
	trigger_import_t pack;
	CHECK(Trig_Import((fixtures + "/test_pack.nag").c_str(), &pack));
	CHECK_EQ(pack.triggers.size(), (size_t)21);
	CHECK_EQ(pack.folders, 2);
	CHECK_EQ(pack.skipped_overlays, 1);
	CHECK_EQ(pack.missing_sounds, 1);
	CHECK_EQ(pack.partly, 2);  // Glow; Cast resisted
	CHECK_EQ(pack.skipped, 2);  // opens a window; nothing ticked. The divider doesn't count
	CHECK(std::none_of(pack.triggers.begin(), pack.triggers.end(), [] (const trigger_t &trigger)
		{ return trigger.enabled; }));
	auto find = [&] (const char *name) -> const trigger_t &
	{
		static const trigger_t none;
		auto found = std::find_if(pack.triggers.begin(), pack.triggers.end(), [&] (const trigger_t &trigger)
			{ return trigger.name == name; });
		CHECK(found != pack.triggers.end());
		return found == pack.triggers.end() ? none : *found;
	};
	const trigger_t &tempest = find("Tempest");
	CHECK_EQ(tempest.group, "Raids / Vexxa");
	CHECK_EQ(tempest.condition, "CurrentZone contains Demo Keep");  // the folder's
	CHECK(tempest.priority == 1 && tempest.lockout == 3 && tempest.timer_again == TIMER_RESTART_ALL);
	CHECK(tempest.timer_seconds == 45 && tempest.warning_seconds == 5 && tempest.warning_speak.empty());
	CHECK(tempest.comments.find("For the shadow boss.") == 0 && tempest.comments.find("Your zone") != std::string::npos);
	CHECK_EQ(find("Pulse").end_display, "");  // NAG's "notify when ended" was off
	CHECK(find("Pulse (timer)").timer_loops == 3 && find("Pulse (timer)").display.empty());
	CHECK_EQ(find("Glow").sound, "red sky.wav");
	CHECK(find("Glow").comments.find("the screen glow") != std::string::npos && find("Glow").comments.find("only for CLR") != std::string::npos);
	CHECK(find("Camp bar").group == "EQ Nag");  // its folder isn't in the pack

	trigger_engine_t engine;
	engine.player = "Tester";
	engine.triggers = pack.triggers;
	for (trigger_t &trigger : engine.triggers)
		trigger.enabled = true;
	Trig_Compile(&engine);
	CHECK(std::all_of(engine.errors.begin(), engine.errors.end(), [] (const std::string &error)
		{ return error.empty(); }));
	uint64_t now = 100000;
	// what a line shows and says, "show/say" for each alert
	auto line = [&] (const char *text, uint64_t seconds_later = 1)
	{
		now += seconds_later * 1000;
		engine.alerts.clear();
		Trig_Tick(&engine, now);
		Trig_Line(&engine, text, (int)strlen(text), now);
		std::string out;
		for (const alert_t &alert : engine.alerts)
			out += (out.empty() ? "" : " + ") + alert.display + "/" + alert.speak;
		return out;
	};
	auto bars = [&] ()
	{
		std::string out;
		for (const live_timer_t &timer : engine.timers)
			out += (out.empty() ? "" : ", ") + timer.name;
		return out;
	};

	CHECK_EQ(line("Vexxa begins casting Shadow Tempest."), "");  // the zone isn't known yet
	line("You have entered an area where levitation effects do not function.");
	CHECK(engine.variables.count("currentzone") == 0);
	line("You have entered The Demo Keep.");
	CHECK_EQ(engine.variables["currentzone"], "The Demo Keep");
	CHECK_EQ(line("Vexxa begins casting Shadow Tempest."), "Tempest from Vexxa/Tempest, Tester");
	CHECK_EQ(bars(), "Next Tempest");
	CHECK_EQ(line("Vexxa begins casting Shadow Tempest."), "");  // its 3 s cooldown
	CHECK_EQ(line("Your shadow fades."), "Shadow gone/");
	CHECK_EQ(line("nothing", 40), "Vexxa soon/");
	CHECK_EQ(line("Vexxa has been slain by Thessa!"), "/Tempest now");  // ended by a line: NAG says the end text
	CHECK_EQ(bars(), "");

	CHECK_EQ(line("The floor pulses (7)."), "Pulse 7/");
	CHECK_EQ(bars(), "Pulse, Pulse");
	CHECK_EQ(line("nothing", 20), "");  // round again, without its text
	CHECK_EQ(line("nothing", 41), "");  // the 60 s one ends quietly
	CHECK_EQ(bars(), "Pulse");
	engine.timers.clear();

	line("Your bones are brittle.");
	CHECK_EQ(line("Your bones are brittle."), "");
	CHECK_EQ(line("Your bones are brittle."), "Brittle x3/");
	line("Your bones are no longer brittle.");
	line("Your bones are brittle.");
	line("Your bones are brittle.");
	CHECK_EQ(line("Your bones are brittle.", 31), "");  // 30 s without one: it starts over
	CHECK_EQ(engine.variables["brittle"], "1");

	CHECK_EQ(line("The portal closes."), "");  // out of order
	line("Quill opens a portal.");
	CHECK_EQ(line("The portal closes."), "");
	line("The portal hums.");
	line("something else");
	CHECK_EQ(line("The portal closes."), "Quill's portal closed/");
	CHECK_EQ(line("The portal closes."), "");  // once

	line("a bat has taken 99 damage from your Rot.");
	CHECK_EQ(bars(), "");
	line("a bat has taken 100 damage from your Rot.");
	line("a rat has taken 499 damage from your Rot.");
	line("a rat has taken 499 damage from your Rot.");
	CHECK_EQ(bars(), "Rot - a bat, Rot - a rat");
	line("a bat has been slain by Thessa!");
	CHECK_EQ(bars(), "Rot - a rat");
	engine.timers.clear();

	CHECK_EQ(line("Pellwick tells the raid, 'camp 5m'"), "/Camp 5m");
	CHECK_EQ(bars(), "");  // it only says it
	line("Pellwick tells the raid, 'bar 5m'");
	CHECK(engine.timers.size() == 1 && engine.timers[0].name == "Camp in 5m" && engine.timers[0].end_ms - engine.timers[0].start_ms == 300000);

	// a line that must have the spell being cast: the helper keeps it, the clear comes after the text
	line("You begin casting Ember Lance.");
	CHECK_EQ(line("Your Frost Lance spell is interrupted."), "");
	CHECK_EQ(line("Your Ember Lance spell is interrupted."), "Ember Lance stopped/");
	CHECK_EQ(line("Your Ember Lance spell is interrupted."), "");  // forgotten
	CHECK_EQ(find("Cast stopped").comments.find("Not carried over"), std::string::npos);
	CHECK_EQ(line("Fennick resisted your Ember Lance!"), "Ember Lance! resisted/");  // no telling where it ends: any text

	CHECK_EQ(line("Adds pour in."), "");
	CHECK_EQ(line("Vexxa enters the fire phase."), "");  // small letter: the phrase minds case
	CHECK_EQ(line("Vexxa enters the Fire phase."), "Phase Fire/");
	CHECK_EQ(line("Adds pour in."), "Adds in Fire/");
	line("Vexxa enters the Stone phase.");
	CHECK_EQ(line("Adds pour in."), "");
	Trig_Free(&engine);

	// other ways a NAG file can look
	char folder_name[] = "/tmp/eqlp_nag_XXXXXX";
	CHECK(mkdtemp(folder_name) != nullptr);
	std::string folder = folder_name;
	const std::string one = "{\"triggerId\":\"a\",\"name\":\"One\",\"capturePhrases\":[{\"phrase\":\"^You (?<what>\\\\w+) ${Thing}\","
							"\"useRegEx\":true,\"phraseId\":\"p\"}],\"actions\":[{\"actionType\":\"0\",\"displayText\":\"${what} {S1.upper} {TS}\","
							"\"duration\":1e999},{\"actionType\":1,\"phraseId\":\"p\",\"audioFileId\":\"s\"},{\"actionType\":0,\"phraseId\":\"q\","
							"\"displayText\":\"another phrase's\"}],\"cooldownDuration\":\"x\",\"useCooldown\":\"true\"}";
	trigger_import_t alone;
	CHECK(Trig_Import(WriteTemp(folder, "one.json", one).c_str(), &alone));  // one trigger by itself, old style
	CHECK(alone.triggers.size() == 1 && alone.triggers[0].pattern == "^You (?<what>\\w+) (?<Thing>.+)" && alone.triggers[0].display == "{what} {S1} ");
	CHECK(alone.partly == 1 && alone.triggers.size() == 1 && alone.triggers[0].lockout == 0);
	WriteTemp(folder, "files-database.json", "{\"files\":[{\"fileId\":\"s\",\"fileName\":\"bell.wav\"}]}");
	trigger_import_t database;
	CHECK(Trig_Import(WriteTemp(folder, "trigger-database.json", "\xEF\xBB\xBF{\"folders\":[],\"triggers\":[" + one + ",null,7,{\"capturePhrases\":[1]}]}").c_str(), &database));
	CHECK(database.triggers.size() == 1 && database.triggers[0].sound == "bell.wav" && database.triggers[0].group == "EQ Nag");
	trigger_import_t wrapped;
	CHECK(Trig_Import(WriteTemp(folder, "share.json", "{\"manifest\":{},\"share\":{\"quickShares\":[{\"model\":{\"triggers\":[" + one + "]}}]}}").c_str(), &wrapped));
	CHECK_EQ(wrapped.triggers.size(), (size_t)1);
	trigger_import_t bad;
	CHECK(!Trig_Import(WriteTemp(folder, "empty.json", "{\"quickShares\":[]}").c_str(), &bad) && !bad.error.empty());
	CHECK(!Trig_Import(WriteTemp(folder, "broken.nag", "PK\x03\x04 not a zip").c_str(), &bad) && !bad.error.empty());
	std::filesystem::remove_all(folder);
}

void TestSpells ()
{
	printf("spells\n");
	spell_db_t db;
	CHECK(Spells_Load(&db, fixtures + "/eq"));
	CHECK_EQ(Spells_EqDirFromLog("/a/b/Logs/eqlog_x_y.txt"), "/a/b");
	auto wolf = db.by_name.find("test wolf");
	CHECK(wolf != db.by_name.end());
	if (wolf != db.by_name.end())
	{
		const spell_info_t &s = db.spells[wolf->second[0]];
		CHECK_EQ(s.seconds, 2160);
		CHECK(s.beneficial);
		CHECK_EQ((int)s.resist, (int)RESIST_UNRESISTABLE);  // [29] = 0
		CHECK_EQ(s.class_mask, (uint16_t)((1 << CLASS_RNG) | (1 << CLASS_DRU) | (1 << CLASS_SHM) | (1 << CLASS_BST)));
		CHECK_EQ(s.land_other, " is surrounded by a test aura.");
	}
	CHECK(db.by_land.count("You are test mesmerized."));
	CHECK(db.by_fade.count("The test wolf leaves you."));
	CHECK(!db.by_land.count(""));  // instant spells don't land
}

// feeds lines through the app's own hooks (no triggers here)
void Feed (const char *body, int second, int minute = 0)
{
	std::string line = Line(body, second, minute) + "\n";
	log_event_t ev;
	Log_ParseLine(line.c_str(), (int)line.size(), &ev);
	Buffs_Line(line.c_str(), (int)line.size(), ev);
	Class_Line(line.c_str(), (int)line.size(), ev);
}

// the buffs and spells you're seen using (what the Buffs tab offers triggers for), and the one-time
// move of the old built-in timers' choices into triggers
void TestBuffs ()
{
	printf("buffs\n");
	cfg.buff_alerts = cfg.target_timers = cfg.buff_bars = true;
	cfg.buff_warn_seconds = 30;
	cfg.target_warn_seconds = 6;
	Log_SetPlayer("Tester");
	Buffs_Init(fixtures + "/eq/Logs/eqlog_Tester_testserver.txt");
	CHECK(Buffs_Ready());

	// your own buff lands on you: seen, and a long one would have spoken
	Feed("You begin casting Test Wolf.", 0);
	Feed("You feel the spirit of the test wolf.", 0);
	CHECK(Buffs_Prefs().count("Test Wolf") && Buffs_Prefs()["Test Wolf"].speak);

	// your mez lands on a mob; someone else's a second later isn't yours
	Feed("You begin casting Test Mez.", 0, 5);
	Feed("A test guard has been test mesmerized.", 2, 5);
	Feed("Bob has been test mesmerized.", 3, 5);
	CHECK_EQ(Buffs_TargetPrefs()["Test Mez"].seen, 1);
	CHECK(Buffs_TargetPrefs()["Test Mez"].warn);  // detrimental on a mob warned

	// a landing older than the cast (a new log's backlog) isn't yours; nor one after a resist
	Feed("You begin casting Test Mez.", 0, 30);
	Feed("a test cow has been test mesmerized.", 59, 29);
	Feed("You begin casting Test Mez.", 30, 5);
	Feed("Your target resisted the Test Mez spell.", 31, 5);
	Feed("a test guard has been test mesmerized.", 32, 5);
	CHECK_EQ(Buffs_TargetPrefs()["Test Mez"].seen, 1);

	// worn off: on for a player, off for a mob; nothing is said by the buff code any more
	alerts.clear();
	Feed("Your Test Wolf spell has worn off of Fennick.", 40, 5);
	Feed("Your Test Root spell has worn off of a test rat.", 41, 5);
	CHECK(Buffs_WornPrefs()["Test Wolf"].alert && !Buffs_WornPrefs()["Test Root"].alert);
	CHECK(alerts.empty());

	// the old choices become triggers, once: none twice
	std::vector<trigger_t> triggers;
	int made = BuffTriggers_FromOldChoices(&triggers);
	CHECK(made >= 5);
	CHECK_EQ(BuffTriggers_FromOldChoices(&triggers), 0);
	auto find = [&] (const std::string &name) -> const trigger_t *
	{
		auto found = std::find_if(triggers.begin(), triggers.end(), [&] (const trigger_t &trigger)
			{ return trigger.name == name; });
		return found == triggers.end() ? nullptr : &*found;
	};
	const trigger_t *wolf = find("Test Wolf"), *mez = find("Test Mez on others"), *last_cast = find("Your last cast");
	const trigger_t *wolf_off = find("Test Wolf worn off"), *root_off = find("Test Root worn off");
	CHECK(wolf && wolf->enabled && wolf->warning_seconds == 30 && wolf->group == BUFF_GROUP_ON_YOU);
	CHECK(mez && mez->enabled && mez->warning_seconds == 6 && mez->timer_seconds == 24);
	CHECK(last_cast && last_cast->enabled);
	CHECK(wolf_off && wolf_off->enabled && root_off && !root_off->enabled);
	CHECK(BuffTriggers_Have(triggers, BUFF_ON_OTHERS, "Test Mez") && !BuffTriggers_Have(triggers, BUFF_ON_OTHERS, "Test Wolf"));
	CHECK(!BuffTriggers_Add(&triggers, BUFF_ON_YOU, "No Such Spell", 0));

	// and they run: your mez bar, your buff ended by its fade line
	trigger_engine_t *e = Engine(triggers);
	CHECK(std::all_of(e->errors.begin(), e->errors.end(), [] (const std::string &error)
		{ return error.empty(); }));
	Fire(e, "You begin casting Test Mez.", 1000);
	Fire(e, "A test guard has been test mesmerized.", 3000);
	Fire(e, "You feel the spirit of the test wolf.", 3000);
	CHECK(std::any_of(e->timers.begin(), e->timers.end(), [] (const live_timer_t &t)
		{ return t.name == "Test Mez A test guard"; }));
	Fire(e, "The test wolf leaves you.", 9000);
	CHECK(e->timers.size() == 1);
	Trig_Free(e);
	delete e;
}

// disciplines: self-only buffs are yours with no cast line, and marked for the replay
void TestBuffCasters ()
{
	printf("own buffs\n");
	Buffs_Init(fixtures + "/eq/Logs/eqlog_Tester_testserver.txt");  // fresh: no casts from other tests
	Feed("You assume a test stance.", 0, 20);
	CHECK(Buffs_Prefs().count("Test Stance Discipline"));
	CHECK(!Buffs_DiscMarks().empty() && Buffs_DiscMarks().back().name == "Test Stance Discipline");
	size_t marks_before = Buffs_DiscMarks().size();
	Feed("You begin casting Test Wolf.", 1, 20);
	Feed("You feel the spirit of the test wolf.", 2, 20);
	CHECK_EQ(Buffs_DiscMarks().size(), marks_before);  // a cast buff isn't a discipline mark
	// someone else's buff on you isn't known to be yours
	Feed("Singer begins singing Test Song.", 0, 21);
	Feed("Your feet tap.", 1, 21);
	CHECK(!Buffs_Prefs().count("Test Song"));
	Feed("You begin singing Test Song.", 0, 22);
	Feed("Your feet tap.", 1, 22);
	CHECK(Buffs_Prefs().count("Test Song"));

	// two songs landing with the same line share one trigger: one landing, one bar
	std::vector<trigger_t> songs;
	CHECK(BuffTriggers_Add(&songs, BUFF_ON_YOU, "Test Song", 0));
	CHECK(BuffTriggers_Have(songs, BUFF_ON_YOU, "Test Chant"));
	CHECK(!BuffTriggers_Add(&songs, BUFF_ON_YOU, "Test Chant", 0));
	CHECK_EQ(songs.size(), (size_t)1);
}

void TestClasses ()
{
	printf("classes\n");
	Feed("Druey begins casting Test Wolf.", 0, 10);
	Feed("Druey begins casting Test Wolf.", 1, 10);
	CHECK_EQ(Class_Of("Druey"), -1);  // four classes share it: not sure yet
	Feed("Enchy begins casting Test Mez.", 2, 10);
	Feed("Enchy begins casting Test Mez.", 3, 10);
	CHECK_EQ(Class_Of("Enchy"), (int)CLASS_ENC);
	Feed("Singer begins singing Test Song.", 4, 10);
	Feed("Singer begins singing Test Song.", 5, 10);
	CHECK_EQ(Class_Of("Singer"), (int)CLASS_BRD);
	Feed("Stabby backstabs a test rat for 300 points of damage.", 6, 10);
	Feed("Stabby backstabs a test rat for 300 points of damage.", 7, 10);
	CHECK_EQ(Class_Of("Stabby"), (int)CLASS_ROG);
	Feed("[60 Grandmaster (Monk)] Fisty (Iksar) <Test Guild>", 8, 10);
	CHECK_EQ(Class_Of("Fisty"), (int)CLASS_MNK);
	Class_Set("Druey", CLASS_DRU);
	CHECK_EQ(Class_Of("Druey"), (int)CLASS_DRU);
}

void TestShare ()
{
	printf("share\n");
	fight_t f;
	f.name = "Big Boss";
	f.start = 0;
	f.end = 59;
	for (int i = 0; i < 40; i++)
	{
		combatant_t &c = f.people["Player" + std::to_string(i)];
		c.dmg_melee = 10000 - i * 100;
	}
	f.people["Big Boss"].is_npc = true;
	std::string line = Share_ChatLine(f, MODE_DAMAGE, 200);
	CHECK(line.size() <= 200);
	CHECK(line.rfind("Big Boss 1:00 |", 0) == 0);
	CHECK(line.find("1. Player0 ") != std::string::npos);
	for (char c : line)
		CHECK((unsigned char)c >= 32 && (unsigned char)c < 127);
	std::string table = Share_Table(f, MODE_DAMAGE, false);
	CHECK(table.find("Rank\tName\tDamage") != std::string::npos);
	CHECK(table.find("Best second") == std::string::npos);
	f.people["Player0"].best_damage.amount = 777;
	f.people["Player0"].busy_damage = 31;
	table = Share_Table(f, MODE_DAMAGE, true);
	CHECK(table.find("\tMax hit with\tBest second\tBusy seconds\n1\tPlayer0\t") != std::string::npos);
	CHECK(table.find("\t777\t31\n2\tPlayer1\t") != std::string::npos);
}

// best second and busy time: worked out by hand from the lines
void TestSeconds ()
{
	printf("best second and busy time\n");
	Log_SetPlayer("Tester");
	fight_log_t *log = new fight_log_t();
	Fight_Init(log);
	log->pets["Fluffy"] = "Pellwick";
	auto feed = [&] (const char *body, int minute, int second)
	{
		std::string line = Line(body, second, minute) + "\n";
		log_event_t event;
		Log_ParseLine(line.c_str(), (int)line.size(), &event);
		Fight_Feed(log, &event);
	};
	feed("a goblin shaman hits Brakka for 500 points of damage.", 0, 0);  // the pull: a worst second, but no clock yet
	feed("You punch a goblin shaman for 10 points of damage.", 0, 5);
	feed("You punch a goblin shaman for 15 points of damage.", 0, 5);
	feed("Pellwick slashes a goblin shaman for 40 points of damage.", 0, 6);
	feed("Fluffy bites a goblin shaman for 25 points of damage.", 0, 6);  // the pet's is its owner's, same second
	feed("Pellwick slashes a goblin shaman for 50 points of damage.", 0, 7);
	feed("You try to punch a goblin shaman, but miss!", 0, 15);  // 10 s of quiet: still one stretch, and a miss is busy
	feed("You punch a goblin shaman for 20 points of damage.", 0, 26);  // 11 s: a new one
	feed("a goblin shaman hits Brakka for 60 points of damage.", 0, 27);
	feed("a goblin shaman hits Brakka for 70 points of damage.", 0, 27);
	feed("Pellwick healed Brakka for 100 (130) hit points by Light Healing.", 0, 27);
	feed("Pellwick healed Brakka for 0 (130) hit points by Light Healing.", 0, 30);  // all of it overheal: busy, no best
	feed("You have slain a goblin shaman!", 0, 35);
	Fight_Tick(log, log->records.events.back().when + 100, true);
	CHECK_EQ((int)log->done.size(), 1);
	if (log->done.size() == 1)
	{
		fight_t fight = Fight_FoldPets(log->done[0], log->pets);
		const auto spans = Fight_Spans(Fight_Parts(*log, fight));
		Seconds_Measure(log->records, log->pets, spans, fight, [] (const std::string &player)
			{ return player; }, &fight);
		const combatant_t &you = fight.people["Tester"], &pellwick = fight.people["Pellwick"], &brakka = fight.people["Brakka"];
		CHECK_EQ((int)you.best_damage.amount, 25);
		CHECK_EQ((int)(you.best_damage.at - fight.start), 0);
		CHECK_EQ(you.busy_damage, 12);  // 0:05-0:15 is 11 seconds, 0:26 one more
		CHECK_EQ((int)pellwick.best_damage.amount, 65);
		CHECK_EQ((int)(pellwick.best_damage.at - fight.start), 1);
		CHECK_EQ(pellwick.busy_damage, 2);
		CHECK_EQ((int)pellwick.best_healing.amount, 100);
		CHECK_EQ(pellwick.busy_healing, 4);
		CHECK_EQ((int)brakka.worst_taken.amount, 500);
		CHECK_EQ(brakka.busy_damage, 0);
		CHECK_EQ((int)fight.people["a goblin shaman"].best_damage.amount, 0);  // mobs aren't measured
		for (const auto &[name, person] : fight.people)
			CHECK(person.busy_damage <= fight.Seconds() && person.busy_healing <= fight.Seconds());

		// two players in one row: the best second is what they did together
		fight_t rows = Fight_FoldInto(fight, [] (const std::string &)
			{ return std::string("Group 1"); });
		Seconds_Measure(log->records, log->pets, spans, fight, [] (const std::string &)
			{ return std::string("Group 1"); }, &rows);
		CHECK_EQ((int)rows.people["Group 1"].best_damage.amount, 65);
		CHECK_EQ(rows.people["Group 1"].busy_damage, 12);
		CHECK_EQ((int)rows.people["Group 1"].worst_taken.amount, 500);
	}
	delete log;
}

// players, pets and one-word mobs: what proves which, and fixing one by hand
void TestNames (const std::string &dir)
{
	printf("names\n");
	auto proven = [] (const char *body)
	{
		std::string name;
		return Names_ProvesPlayer(body, &name) ? name : std::string("-");
	};
	CHECK_EQ(proven("Fennick joined the raid."), "Fennick");
	CHECK_EQ(proven("Fennick has left the raid."), "Fennick");
	CHECK_EQ(proven("Fennick is now the leader of your raid."), "Fennick");
	CHECK_EQ(proven("Fennick has joined the group."), "Fennick");
	CHECK_EQ(proven("Fennick has left the group."), "Fennick");
	CHECK_EQ(proven("Fennick is now the leader of your group."), "Fennick");
	CHECK_EQ(proven("Fennick invites you to join a group."), "Fennick");
	CHECK_EQ(proven("Fennick invites you to join a raid.  Would you like to join?"), "Fennick");
	CHECK_EQ(proven("Your guildmate Fennick has completed Hunter of Kael achievement."), "Fennick");
	CHECK_EQ(proven("Glug, glug, glug...  Fennick takes a drink from their Water Flask."), "Fennick");
	CHECK_EQ(proven("Chomp, chomp, chomp...  Fennick takes a bite from their Fresh Fish."), "Fennick");
	CHECK_EQ(proven("--Fennick has looted a Rusty Dagger from a gnoll's corpse.--"), "Fennick");
	CHECK_EQ(proven("[60 Grandmaster (Monk)] Fennick (Iksar) <Some Guild>"), "Fennick");
	CHECK_EQ(proven("[60 Warder (Ranger)] Fennick (Group: 7)"), "Fennick");
	CHECK_EQ(proven("[1 Warrior] Fennick(Gnome)"), "Fennick");
	CHECK_EQ(proven(" AFK [60 Grandmaster (Monk)] Fennick (Iksar)"), "Fennick");
	CHECK_EQ(proven(" <LINKDEAD>[ANONYMOUS] Fennick "), "Fennick");
	CHECK_EQ(proven("[ANONYMOUS] Fennick "), "Fennick");
	// not proof: yourself, mobs, and someone only saying so
	CHECK_EQ(proven("You have joined the raid."), "-");
	CHECK_EQ(proven("--You have looted a Rusty Dagger.--"), "-");
	CHECK_EQ(proven("a gnoll has left the group."), "-");
	CHECK_EQ(proven("Fennick says, 'Brakka joined the raid.'"), "-");
	CHECK_EQ(proven("Fennick says, 'I left the raid."), "-");
	CHECK_EQ(proven("[Fennick] Brakka"), "-");
	CHECK_EQ(proven("Glug, glug, glug...  "), "-");
	CHECK_EQ(proven("[ANONYMOUS] "), "-");
	CHECK_EQ(proven(""), "-");

	CHECK(Names_IsPetSpell("Elemental Mastery Strike"));
	CHECK(Names_IsPetSpell("Water Elemental Strike II"));
	CHECK(Names_IsPetSpell("Specter Lifetap"));
	CHECK(!Names_IsPetSpell("Lifetap"));
	CHECK(!Names_IsPetSpell("Allied Elemental Strike I"));
	CHECK(!Names_IsPetSpell("Fire Elemental Strikes"));

	Log_SetPlayer("Tester");
	Fight_ResetNames();
	fight_log_t *log = new fight_log_t();
	Fight_Init(log);
	auto feed = [&] (const char *body, int second)
	{
		std::string line = Line(body, second) + "\n";
		log_event_t event;
		Log_ParseLine(line.c_str(), (int)line.size(), &event);
		Fight_Feed(log, &event);
	};
	// a pet with a player's name shows itself by its spell
	feed("Mister hits a gnoll for 10 points of damage.", 0);
	CHECK(!Fight_IsUnclaimedPet("Mister"));
	const int version = Fight_NamesVersion();
	feed("Mister begins casting Elemental Mastery Strike.", 1);
	CHECK(Fight_IsUnclaimedPet("Mister"));
	CHECK(Fight_NamesVersion() != version);
	feed("a gnoll begins casting Fire Elemental Attack.", 1);
	CHECK(!Fight_IsUnclaimedPet("a gnoll"));
	// a charmed player hit you before anything showed they're a player: a mob, until proven
	feed("Brakka hits YOU for 50 points of damage.", 2);
	CHECK(!Fight_IsPlayerName("Brakka"));
	Fight_ProvePlayer("Brakka");
	CHECK(Fight_IsPlayerName("Brakka") && Fight_IsKnownPlayer("Brakka"));
	feed("Brakka hits YOU for 50 points of damage.", 3);
	CHECK(Fight_IsPlayerName("Brakka"));
	// a player whose name is built like a pet's
	CHECK(Fight_IsUnclaimedPet("Kebaner"));
	Fight_ProvePlayer("Kebaner");
	CHECK(!Fight_IsUnclaimedPet("Kebaner"));
	feed("You have slain a gnoll!", 4);
	Fight_Tick(log, log->records.events.back().when + 100, true);
	auto gnoll = std::find_if(log->done.begin(), log->done.end(), [] (const fight_t &fight)
		{ return fight.name == "a gnoll"; });
	CHECK(gnoll != log->done.end());
	if (gnoll != log->done.end())
	{
		fight_t fight = Fight_FoldPets(*gnoll, log->pets);
		CHECK(fight.people.count("Mister (pet)") == 1 && fight.people.count("Mister") == 0);
		// by hand: a player after all, then somebody's pet
		Fight_FixName("Mister", NAME_PLAYER);
		CHECK(Fight_FoldPets(*gnoll, log->pets).people.count("Mister") == 1);
		Fight_FixName("Mister", NAME_AUTO);
		log->pets["Mister"] = "Brakka";
		CHECK(Fight_FoldPets(*gnoll, log->pets).people["Brakka"].dmg_melee == 10);
	}

	// fixes win over the log, both ways, and come back from the file
	Fight_FixName("Mister", NAME_PLAYER);
	Fight_FixName("Brakka", NAME_MOB);
	Fight_FixName("Biscuit", NAME_PET);
	CHECK(!Fight_IsPlayerName("Brakka") && !Fight_IsKnownPlayer("Brakka"));
	Fight_DropFixedPets(&log->pets);
	CHECK(log->pets.empty());
	feed("Mister says, 'My leader is Brakka.'", 5);
	CHECK(log->pets.empty());
	const std::string path = dir + "/names.txt";
	CHECK(Names_SaveFixes(path.c_str()));
	for (const char *name : { "Mister", "Brakka", "Biscuit" })
		Fight_FixName(name, NAME_AUTO);
	CHECK(Fight_NameFixes().empty() && Fight_IsPlayerName("Brakka"));
	CHECK(Names_LoadFixes(path.c_str()));
	CHECK_EQ((int)Fight_NameFixes().size(), 3);
	CHECK(Fight_NameFix("Mister") == NAME_PLAYER && Fight_NameFix("Brakka") == NAME_MOB && Fight_NameFix("Biscuit") == NAME_PET);
	Fight_ResetNames();  // another log: fixes stay
	CHECK(Fight_IsUnclaimedPet("Biscuit") && !Fight_IsPlayerName("Brakka"));
	for (const char *name : { "Mister", "Brakka", "Biscuit" })
		Fight_FixName(name, NAME_AUTO);
	Fight_ResetNames();
	delete log;
}

void TestRecentAverage ()
{
	printf("recent average\n");
	fight_log_t log;
	auto add = [&log] (time_t start, int64_t damage, int64_t heals, int damage_seconds)
	{
		fight_t fight;
		fight.name = "a gnoll";
		fight.start = start;
		fight.end = start + 19;  // 20 s fight
		combatant_t &me = fight.people["Bob"];
		me.dmg_melee = damage;
		me.heal_out = heals;
		if (damage_seconds)
		{
			me.first_damage = start;
			me.last_damage = start + damage_seconds - 1;
		}
		log.done.push_back(fight);
	};
	add(1000, 9999, 0, 1);  // oldest: left out when count is 2
	add(2000, 1000, 400, 10);
	add(3000, 0, 200, 0);  // heals only: not a damage fight
	add(4000, 3000, 0, 10);
	int used = 0;
	CHECK(Fight_RecentAverage(log, "Bob", 2, false, &used) == 200.0 && used == 2);  // (1000+3000) / (10+10)
	CHECK(Fight_RecentAverage(log, "Bob", 30, true, &used) == 15.0 && used == 2);  // (400+200) / (20+20)
	CHECK(Fight_RecentAverage(log, "Nobody", 30, false, &used) == 0.0 && used == 0);
	// a pet's damage is its owner's
	log.pets["Gobaner"] = "Bob";
	log.done.back().people["Gobaner"].dmg_melee = 1000;
	CHECK(Fight_RecentAverage(log, "Bob", 1, false, &used) == 400.0 && used == 1);  // (3000+1000) / 10
}

void TestHistory ()
{
	printf("history\n");

	// write a fight and read it back
	fight_t a;
	a.name = "Big Boss";
	a.start = 1000;
	a.end = 1059;
	a.killed = true;
	combatant_t &p = a.people["Bob"];
	p.dmg_melee = 600;
	p.max_hit = 90;
	p.max_hit_with = "slash";
	p.avoided[MISS_PARRY] = 3;
	p.heal_out = 40;
	p.melee_seconds = 50;
	p.too_far = 4;
	p.no_sight = 1;
	p.first_damage = 1010;
	p.last_damage = 1029;
	p.specials[SPECIAL_LIFE_BURN] = 2;
	p.tag_hits[12] = 5;
	p.tag_damage[12] = 777;
	p.feign_fails = 3;
	p.mez_breaks = 2;
	p.damage_by["slash"] = { 600, 10, 2, 90 };
	a.people["Big Boss"].is_npc = true;

	char path[] = "/tmp/eqlp_fight_XXXXXX";
	int fd = mkstemp(path);
	FILE *f = fdopen(fd, "w+");
	CHECK(f != nullptr);
	if (!f)
		return;
	Fight_Write(f, a);
	Fight_Write(f, a);
	rewind(f);
	fight_t b;
	CHECK(Fight_Read(f, &b));
	CHECK_EQ(b.name, "Big Boss");
	CHECK(b.killed && b.start == 1000 && b.end == 1059);
	CHECK_EQ(b.people["Bob"].dmg_melee, 600);
	CHECK_EQ(b.people["Bob"].max_hit_with, "slash");
	CHECK_EQ(b.people["Bob"].avoided[MISS_PARRY], 3);
	CHECK_EQ(b.people["Bob"].damage_by["slash"].crits, 2);
	CHECK_EQ(b.people["Bob"].melee_seconds, 50);
	CHECK_EQ(b.people["Bob"].too_far, 4);
	CHECK_EQ(b.people["Bob"].no_sight, 1);
	CHECK(b.people["Bob"].first_damage == 1010 && b.people["Bob"].last_damage == 1029);
	CHECK_EQ(b.people["Bob"].specials[SPECIAL_LIFE_BURN], 2);
	CHECK(b.people["Bob"].tag_hits[12] == 5 && b.people["Bob"].tag_damage[12] == 777);
	CHECK_EQ(b.people["Bob"].feign_fails, 3);
	CHECK_EQ(b.people["Bob"].mez_breaks, 2);
	CHECK(b.people["Big Boss"].is_npc);
	CHECK(Fight_Read(f, &b));
	CHECK(!Fight_Read(f, &b));
	fclose(f);
	unlink(path);

	// combining: 60 s + 30 s fights 10 min apart average over 90 s, not the span
	fight_t c = a;
	c.start = 1600;
	c.end = 1629;
	std::vector<const fight_t *> two = { &a, &c };
	fight_t both = Fight_Merge(two);
	CHECK_EQ(both.Seconds(), 90);

	// DPS over their own time: Bob hit from 1010 to 1029 (20 s) in a 60 s fight
	CHECK_EQ(Fight_DamageSeconds(a.people["Bob"]), 20);
	std::vector<meter_row_t> rows;
	Meter_Rows(a, MODE_DAMAGE, &rows);
	CHECK(rows.size() == 1 && rows[0].own_seconds == 20 && rows[0].own_per_second == 30.0 && rows[0].per_second == 10.0);
	// an older saved fight with no hit times: DPS falls back to the whole fight
	fight_t old = a;
	old.people["Bob"].first_damage = old.people["Bob"].last_damage = 0;
	Meter_Rows(old, MODE_DAMAGE, &rows);
	CHECK(rows.size() == 1 && rows[0].own_per_second == rows[0].per_second);
	// combined: two stretches 10 min apart add up (20 + 20); 6 s or less apart they're one stretch
	c.people["Bob"].first_damage = 1610;
	c.people["Bob"].last_damage = 1629;
	CHECK_EQ(Fight_DamageSeconds(Fight_Merge(two).people["Bob"]), 40);
	fight_t close = c;
	close.people["Bob"].first_damage = 1035;  // 6 s after 1029
	close.people["Bob"].last_damage = 1040;
	fight_t later = c;
	later.people["Bob"].first_damage = 1047;  // 7 s after 1040
	later.people["Bob"].last_damage = 1047;
	std::vector<const fight_t *> three = { &a, &close, &later };
	CHECK_EQ(Fight_DamageSeconds(Fight_Merge(three).people["Bob"]), 31 + 1);
	CHECK_EQ(both.people["Bob"].dmg_melee, 1200);
	// overlapping fights (adds) count their shared time once
	fight_t add = a;
	add.start = 1030;
	add.end = 1079;
	std::vector<const fight_t *> overlap = { &a, &add };
	CHECK_EQ(Fight_Merge(overlap).Seconds(), 80);

	// fights 6 s apart are one stretch (EQLogParser's rule), 7 s apart are two
	fight_t near = a;
	near.start = a.end + 6;
	near.end = near.start + 9;
	std::vector<const fight_t *> joined = { &a, &near };
	CHECK_EQ(Fight_Merge(joined).Seconds(), 60 + 5 + 10);
	near.start++;
	near.end++;
	CHECK_EQ(Fight_Merge(joined).Seconds(), 60 + 10);

	// a block cut short by a crash is skipped; the fights around it still read
	{
		char cut_path[] = "/tmp/eqlp_cut_XXXXXX";
		int cut_fd = mkstemp(cut_path);
		FILE *cut = fdopen(cut_fd, "w+");
		CHECK(cut != nullptr);
		if (!cut)
			return;
		Fight_Write(cut, a);
		fprintf(cut, "F\t5000\t5100\t0\tHalf Written\nP\tGhost\t0\t1\n");  // no "E"
		Fight_Write(cut, c);
		fprintf(cut, "F\t6000\t6100\t0\tBad Line\nP\tShort\t1\nE\n");  // damaged, then "E"
		Fight_Write(cut, a);
		rewind(cut);
		int read = 0;
		fight_t fight;
		while (Fight_Read(cut, &fight))
		{
			read++;
			CHECK(fight.name == "Big Boss");
			CHECK(!fight.people.count("Ghost") && !fight.people.count("Short"));
		}
		CHECK_EQ(read, 3);
		fclose(cut);
		unlink(cut_path);
	}

	// history: reading the same log again (a second session) keeps one copy
	// of each fight
	std::string log = fixtures + "/eq/Logs/eqlog_Tester_testserver.txt";
	{
		// a backlog read in small slices ends up the same as one read whole
		session_t *whole = new session_t();
		session_t *sliced = new session_t();
		Session_Open(whole, log.c_str(), "");
		CHECK(Session_Start(sliced, log.c_str(), "") && sliced->reading_backlog);
		int slices = 0;
		while (sliced->reading_backlog && slices < 100000)
		{
			Session_ReadBacklog(sliced, 200);
			slices++;
		}
		CHECK(slices > 1 && !sliced->reading_backlog && Session_BacklogDone(sliced) == 1.0f);
		CHECK_EQ(sliced->lines, whole->lines);
		CHECK_EQ(sliced->log.done.size() + sliced->log.open.size(), whole->log.done.size() + whole->log.open.size());
		CHECK_EQ(sliced->log.records.events.size(), whole->log.records.events.size());
		delete whole;
		delete sliced;
	}
	session_t *first = new session_t();
	Session_Open(first, log.c_str(), "");
	Fight_Tick(&first->log, 0, true);
	History_Sync(first);
	session_t *second = new session_t();
	Session_Open(second, log.c_str(), "");
	Fight_Tick(&second->log, 0, true);
	History_Sync(second);
	const std::vector<std::string> &days = History_Days();
	CHECK(!days.empty() && days[0] == "2026-11-28");
	size_t fights_saved = 0;
	if (!days.empty())
	{
		fights_saved = History_Day(days[0]).size();
		CHECK_EQ(fights_saved, first->log.done.size());
		CHECK_EQ(History_DayLabel(days[0]), "Sat Nov 28");
	}

	// a live read split a fight in two; a re-read sees one: no damage twice
	session_t *split = new session_t();
	split->opens = 1;
	fight_t boss = second->log.done.back();  // Big Boss, 20:00:10..14
	fight_t half = boss;
	half.end = boss.start + 1;
	split->log.done = { half };
	History_Sync(split);
	if (!days.empty())
		CHECK_EQ(History_Day(days[0]).size(), fights_saved);

	// the same mob again the second the last one died (back to back pulls) is a new fight
	session_t *next_pull = new session_t();
	next_pull->opens = 1;
	fight_t again = boss;
	again.start = boss.end;
	again.end = boss.end + 3;
	next_pull->log.done = { again };
	History_Sync(next_pull);
	if (!days.empty())
		CHECK_EQ(History_Day(days[0]).size(), fights_saved + 1);

	// a reopened log drops picks that would point at other fights
	view_t view = {};
	view.pick = -1;
	View_Update(&view, first);
	view.picks = { 0, 1 };
	View_Update(&view, first);
	CHECK_EQ(view.combined, 2);
	Session_Open(first, log.c_str(), "");
	View_Update(&view, first);
	CHECK(view.picks.empty());

	Session_Close(first);
	Session_Close(second);
	delete first;
	delete second;
	delete split;
	delete next_pull;
}

// disciplines: started before the pull still count for their part inside it, with the damage meanwhile
void TestSentenceCase ()
{
	printf("sentence case\n");
	// EQ capitalises a mob with no article at a sentence start: still one mob, one fight, named lower-case
	fight_log_t *log = new fight_log_t();
	Fight_Init(log);
	Fight_MarkPlayer("Pellwick");
	const char *const lines[] = {
		"Myconid reaver hits Pellwick for 10 points of damage.",  // seen capitalised first
		"Pellwick punches myconid reaver for 100 points of damage.",
		"Myconid reaver hits Pellwick for 12 points of damage.",
		"Pellwick punches myconid reaver for 200 points of damage.",
		"Myconid reaver was slain by Pellwick!",
	};
	for (const char *line : lines)
	{
		log_event_t event = Parse(line);
		Fight_Feed(log, &event);
	}
	Fight_Tick(log, 2000000000, true);
	CHECK_EQ((int)log->done.size(), 1);
	if (!log->done.empty())
	{
		const fight_t &fight = log->done[0];
		CHECK(fight.name == "myconid reaver" && fight.killed);
		CHECK_EQ((long long)fight_t::DamageOut(fight.people.at("Pellwick")), 300LL);
		// the mob's own row: one, lower-case, with both of its hits
		CHECK(!fight.people.count("Myconid reaver") && fight.people.count("myconid reaver"));
		if (fight.people.count("myconid reaver"))
			CHECK_EQ((long long)fight_t::DamageOut(fight.people.at("myconid reaver")), 22LL);
		// and its records carry the lower-case name
		bool capital_left = false;
		for (const event_record_t &record : log->records.events)
			capital_left |= log->records.Name(record.source) == "Myconid reaver" || log->records.Name(record.target) == "Myconid reaver";
		CHECK(!capital_left);
	}
	delete log;
}

void TestDiscs ()
{
	printf("discs\n");
	Log_SetPlayer("Tester");
	Buffs_Init(fixtures + "/eq/Logs/eqlog_Tester_testserver.txt");  // loads the spell file (Test Wolf lasts 2160 s)
	std::string path = fixtures + "/../discs_test_log.txt";
	FILE *file = fopen(path.c_str(), "w");
	CHECK(file != nullptr);
	if (!file)
		return;
	fputs("[Mon Dec 07 10:00:00 2026] Pellwick activates Test Wolf.\n"
		  "[Mon Dec 07 10:00:00 2026] Pellwick activates Test Nuke.\n"
		  "[Mon Dec 07 10:00:10 2026] Pellwick hits a test rat for 100 points of damage.\n"
		  "[Mon Dec 07 10:00:13 2026] Pellwick hits a test rat for 50 points of damage.\n"
		  "[Mon Dec 07 10:00:14 2026] a test rat has been slain by Pellwick!\n"
		  "[Mon Dec 07 10:00:15 2026] Pellwick activates Test Wolf.\n",
		file);  // after the fight: not in it
	fclose(file);
	session_t *session = new session_t();
	CHECK(Session_Open(session, path.c_str(), ""));
	Fight_Tick(&session->log, 0, true);
	CHECK_EQ(session->log.done.size(), (size_t)1);
	if (!session->log.done.empty())
	{
		view_t view = {};
		view.fight = session->log.done[0];
		const std::vector<disc_use_t> &uses = Discs_InFight(session, &view);
		CHECK_EQ(uses.size(), (size_t)1);  // Test Nuke has no duration: not a disc
		if (!uses.empty())
		{
			CHECK_EQ(uses[0].player, "Pellwick");
			CHECK_EQ(uses[0].disc, "Test Wolf");
			CHECK_EQ(uses[0].damage, (int64_t)150);
			CHECK(uses[0].start < view.fight.start && uses[0].end == view.fight.end);
			CHECK_EQ(Discs_SecondsInFight(uses[0], view.fight), view.fight.Seconds());
		}
	}
	Session_Close(session);
	delete session;
	unlink(path.c_str());
}

// optional: a real log, melee total vs a plain text count
void TestSample ()
{
	const char *sample = getenv("EQLP_SAMPLE");
	const char *player = getenv("EQLP_SAMPLE_PLAYER");
	if (!sample || !player)
		return;
	printf("sample log %s\n", sample);
	Log_SetPlayer(player);

	// count "You <verb> X for N points of damage." by hand
	FILE *f = fopen(sample, "r");
	CHECK(f != nullptr);
	if (!f)
		return;
	long long by_hand = 0;
	char buf[1024];
	while (fgets(buf, sizeof(buf), f))
	{
		const char *body = buf + 27;
		const char *end = strstr(body, " points of damage.");
		const char *point = strstr(body, " point of damage.");
		if (strncmp(body, "You ", 4) || !strncmp(body, "You have taken", 14) || (!end && !point))
			continue;
		if (strstr(body, " damage by ") || strstr(body, "non-melee"))
			continue;
		const char *num = end ? end : point;
		while (num > body && num[-1] >= '0' && num[-1] <= '9')
			num--;
		by_hand += atoll(num);
	}
	fclose(f);

	session_t *s = new session_t();
	Session_Open(s, sample, "");
	Log_SetPlayer(player);
	Fight_Tick(&s->log, 0, true);
	long long parsed = 0;
	for (const fight_t &fight : s->log.done)
	{
		auto it = fight.people.find(player);
		if (it != fight.people.end())
			parsed += it->second.dmg_melee;
	}
	printf("  melee by hand %lld, parsed %lld\n", by_hand, parsed);
	CHECK_EQ(parsed, by_hand);
	Session_Close(s);
	delete s;
}
}

// stand-in for the alerts window: remember what would show
void Alerts_Test (const std::string &display, [[maybe_unused]] const std::string &speak, [[maybe_unused]] const std::string &sound,
	[[maybe_unused]] int priority)
{
	alerts.push_back(display);
}

int main (int argc, char **argv)
{
	if (argc > 1)
		fixtures = argv[1];

	// settings go to a throwaway folder
	char dir[] = "/tmp/eqlp_tests_XXXXXX";
	if (!mkdtemp(dir))
		return 2;
	setenv("XDG_CONFIG_HOME", dir, 1);
	setenv("XDG_DATA_HOME", dir, 1);

	TestParser();
	TestDamageKinds();
	TestMeleeCoach();
	TestFights();
	TestTriggers();
	TestTriggerTimersLikeEqlp();
	TestBuffTriggers();
	TestImport();
	TestConditions();
	TestNag();
	TestSpells();
	TestBuffs();
	TestClasses();
	TestBuffCasters();
	TestShare();
	TestRecentAverage();
	TestHistory();
	TestSentenceCase();
	TestMezBreaks();
	TestCastFails();
	TestFightReport(dir);
	TestDiscs();
	TestSeconds();
	TestNames(dir);
	TestPulls();
	TestCharm(dir);
	TestSample();

	std::string cleanup = std::string("rm -r -- '") + dir + "'";
	if (system(cleanup.c_str()) != 0)
		printf("note: could not remove %s\n", dir);

	printf("%d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
