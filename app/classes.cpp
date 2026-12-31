// classes.cpp -- works out each player's class, for coloring the meters.
//
// Every clue in the log adds votes for classes:
//   a spell they begin casting  -> each class that can cast it, 1/N each
//                                  (spells_us.txt [36..51]: level per class, 255 = can't)
//   a song                      -> Bard
//   backstab / frenzy           -> Rogue / Berserker
//   a Double Bow Shot           -> Ranger
//   owning "<Name>`s warder"    -> Beastlord
//   a /who line "[60 Grandmaster (Monk)] Name"  -> that class, for certain
// A player's class is the top vote once it has at least two votes and twice
// the runner-up. Spells most classes share (item clickies) don't vote.
// Decided classes are kept in classes.txt: names never change.

#include "app.h"
#include "names.h"
#include "files.h"
#include "spells.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <strings.h>
#include <unordered_map>

namespace
{
const char *const class_short[NUM_CLASSES] = {
	"WAR",
	"CLR",
	"PAL",
	"RNG",
	"SHD",
	"DRU",
	"MNK",
	"BRD",
	"ROG",
	"SHM",
	"NEC",
	"WIZ",
	"MAG",
	"ENC",
	"BST",
	"BER",
};
const char *const class_long[NUM_CLASSES] = {
	"Warrior",
	"Cleric",
	"Paladin",
	"Ranger",
	"Shadow Knight",
	"Druid",
	"Monk",
	"Bard",
	"Rogue",
	"Shaman",
	"Necromancer",
	"Wizard",
	"Magician",
	"Enchanter",
	"Beastlord",
	"Berserker",
};

// bar colors, picked to tell apart side by side and keep white text readable
const class_color_t class_colors[NUM_CLASSES] = {
	{ 155, 100, 55 },  // WAR brown
	{ 150, 150, 165 },  // CLR silver
	{ 200, 110, 150 },  // PAL pink
	{ 70, 140, 50 },  // RNG green
	{ 105, 55, 140 },  // SHD dark purple
	{ 200, 120, 35 },  // DRU orange
	{ 40, 135, 135 },  // MNK teal
	{ 195, 55, 115 },  // BRD magenta
	{ 175, 155, 30 },  // ROG gold
	{ 50, 60, 170 },  // SHM deep blue
	{ 110, 40, 60 },  // NEC wine
	{ 70, 185, 230 },  // WIZ light sky
	{ 205, 75, 45 },  // MAG flame
	{ 145, 85, 205 },  // ENC violet
	{ 135, 115, 75 },  // BST tan
	{ 175, 35, 35 },  // BER red
};

const int MAX_SHARED = 6;  // spells more classes than this can cast don't vote

struct player_class_t
{
	float votes[NUM_CLASSES] = {};
	int decided = -1;
	bool certain = false;  // from /who or classes.txt
};

std::unordered_map<std::string, player_class_t> players;
bool dirty;

std::string FilePath ()
{
	return Cfg_Dir() + "/classes.txt";
}

bool IsPet (const std::string &name)
{
	return app_session.log.pets.count(name) || Fight_IsUnclaimedPet(name);
}

void Decide (player_class_t &player)
{
	if (player.certain)
		return;
	int best = -1;
	float top = 0, second = 0;
	for (int c = 0; c < NUM_CLASSES; c++)
	{
		if (player.votes[c] > top)
		{
			second = top;
			top = player.votes[c];
			best = c;
		}
		else if (player.votes[c] > second)
			second = player.votes[c];
	}
	if (best >= 0 && top >= 2.0f && top >= 2.0f * second && best != player.decided)
	{
		player.decided = best;
		dirty = true;
	}
}

void Vote (const std::string &name, int cls, float weight)
{
	// a pet isn't of a class, tho a water pet backstabs
	if (name.empty() || !Fight_IsPlayerName(name.c_str()) || IsPet(name))
		return;
	player_class_t &player = players[name];
	player.votes[cls] += weight;
	Decide(player);
}

// "Grandmaster (Monk)", "Monk", "Shadow Knight" -> class index, -1 if unknown
int ClassFromWho (std::string text)
{
	size_t open = text.find('(');
	if (open != std::string::npos)
	{
		size_t close = text.find(')', open);
		text = text.substr(open + 1, close == std::string::npos ? std::string::npos : close - open - 1);
	}
	for (int c = 0; c < NUM_CLASSES; c++)
	{
		if (!strcasecmp(text.c_str(), class_long[c]))
			return c;
	}
	return -1;
}

// "[60 Grandmaster (Monk)] Fennick (Iksar) <Guild> ZONE: ...", " AFK [60 Monk] Fennick ..."
void ReadWho (const std::string &body)
{
	std::string title, who;
	if (!Names_WhoLine(body, &title, &who) || !Fight_IsPlayerName(who.c_str()))
		return;
	const size_t space = title.find(' ');
	const int cls = space == std::string::npos ? -1 : ClassFromWho(title.substr(space + 1));
	if (cls < 0)
		return;  // anonymous
	player_class_t &player = players[who];
	if (player.decided != cls || !player.certain)
		dirty = true;
	player.decided = cls;
	player.certain = true;
}
}

const char *Class_Short (int cls)
{
	return cls >= 0 && cls < NUM_CLASSES ? class_short[cls] : "";
}
const char *Class_Long (int cls)
{
	return cls >= 0 && cls < NUM_CLASSES ? class_long[cls] : "Unknown";
}

class_color_t Class_Color (int cls)
{
	return cls >= 0 && cls < NUM_CLASSES ? class_colors[cls] : class_color_t{ 0, 0, 0 };
}

int Class_Of (const std::string &name)
{
	auto it = players.find(name);
	return it == players.end() || IsPet(name) ? -1 : it->second.decided;
}

void Class_Set (const std::string &name, int cls)
{
	player_class_t &player = players[name];
	player.decided = cls;
	player.certain = cls >= 0;
	if (cls < 0)
		Decide(player);  // back to the votes
	dirty = true;
}

void Class_Load ()
{
	FILE *file = fopen(FilePath().c_str(), "r");
	if (!file)
		return;
	char line[256];
	while (fgets(line, sizeof(line), file))
	{
		line[strcspn(line, "\r\n")] = 0;
		char *tab = strchr(line, '\t');
		if (!tab)
			continue;
		*tab = 0;
		for (int c = 0; c < NUM_CLASSES; c++)
		{
			if (!strcmp(tab + 1, class_short[c]))
			{
				players[line].decided = c;
				players[line].certain = true;
			}
		}
	}
	fclose(file);
}

void Class_Save ()
{
	if (!dirty)
		return;
	bool saved = File_WriteAtomic(FilePath(), [] (FILE *file)
		{
		for (auto &[name, player] : players)
		{
			if (player.decided >= 0)
				fprintf(file, "%s\t%s\n", name.c_str(), class_short[player.decided]);
		} });
	if (saved)
		dirty = false;
}

void Class_Line (const char *line, int len, const log_event_t &event)
{
	// lines come straight from the read buffer, not 0 terminated: copy the body
	while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
		len--;
	if (len <= 27)
		return;
	std::string body(line + 27, len - 27);

	if (body[0] == '[' || body[0] == ' ' || body[0] == '<')
	{
		ReadWho(body);
		return;
	}

	if (event.type == EV_CAST)
	{
		// songs: "begins singing"
		if (body.find(" begins singing ") != std::string::npos || body.find(" begin singing ") != std::string::npos)
		{
			Vote(event.source, CLASS_BRD, 1.0f);
			return;
		}
		const spell_db_t &db = Spells_Db();
		auto it = db.by_name.find(Str_Lower(event.spell));
		if (it == db.by_name.end())
			return;
		uint16_t mask = db.spells[it->second[0]].class_mask;
		int count = __builtin_popcount(mask);
		if (count == 0 || count > MAX_SHARED)
			return;
		for (int c = 0; c < NUM_CLASSES; c++)
		{
			if (mask & (1 << c))
				Vote(event.source, c, 1.0f / count);
		}
		return;
	}

	if (event.type == EV_MELEE || event.type == EV_MISS)
	{
		if (!strcmp(event.spell, "backstab"))
			Vote(event.source, CLASS_ROG, 1.0f);
		else if (!strcmp(event.spell, "frenzy on"))
			Vote(event.source, CLASS_BER, 1.0f);
		else if (event.flags & HIT_DOUBLEBOW)
			Vote(event.source, CLASS_RNG, 0.5f);

		// "Quorra`s warder" fighting means Quorra is a Beastlord
		const char *warder = strstr(event.source, "`s warder");
		if (warder && !warder[9])
			Vote(std::string(event.source, warder - event.source), CLASS_BST, 1.0f);
	}
}
