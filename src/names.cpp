// names.cpp -- see names.h.

#include "names.h"
#include "files.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <utility>
#include <vector>

namespace
{
bool StartsWith (std::string_view text, std::string_view start)
{
	return text.size() >= start.size() && text.compare(0, start.size(), start) == 0;
}

bool EndsWith (std::string_view text, std::string_view end)
{
	return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

// one word that can be a character's name
bool IsName (std::string_view text)
{
	return text.size() >= 3 && isupper((unsigned char)text[0]) && text != "You" && text != "Your" && std::all_of(text.begin(), text.end(), [] (char c)
																										 { return isalpha((unsigned char)c) != 0; });
}

// the name `text` starts with, when what follows it is `after`
bool NameThen (std::string_view text, std::string_view after, std::string *name)
{
	const std::string_view word = text.substr(0, text.find(' '));
	if (!IsName(word) || !StartsWith(text.substr(word.size()), after))
		return false;
	*name = word;
	return true;
}

const char *const KIND_WORDS[] = { "", "player", "pet", "mob" };  // name_kind_t
}

bool Names_WhoLine (std::string_view body, std::string *title, std::string *name)
{
	// flags may come first: " AFK [60 ...", " <LINKDEAD>[ANONYMOUS] ..."
	while (!body.empty() && body[0] != '[')
	{
		if (body[0] == ' ')
			body.remove_prefix(1);
		else if (StartsWith(body, "AFK "))
			body.remove_prefix(4);
		else if (StartsWith(body, "<LINKDEAD>"))
			body.remove_prefix(10);
		else
			return false;
	}
	const size_t close = body.find("] ");
	if (close == std::string_view::npos)
		return false;
	const std::string_view inside = body.substr(1, close - 1);
	if (inside != "ANONYMOUS" && (inside.empty() || !isdigit((unsigned char)inside[0])))
		return false;
	const size_t name_at = body.find_first_not_of(' ', close + 1);
	if (name_at == std::string_view::npos)
		return false;
	// "Fennick (Iksar)", and old clients' "Fennick(Iksar)"
	std::string_view word = body.substr(name_at);
	word = word.substr(0, word.find_first_of(" ("));
	if (!IsName(word))
		return false;
	*title = inside;
	*name = word;
	return true;
}

bool Names_ProvesPlayer (std::string_view body, std::string *name)
{
	static const std::string_view guildmate = "Your guildmate ";
	static const std::string_view meals[] = { "Glug, glug, glug...", "Chomp, chomp, chomp..." };
	static const std::string_view endings[] = { " joined the raid.", " has left the raid.", " is now the leader of your raid.",
		" has joined the group.", " has left the group.", " is now the leader of your group." };

	if (body.size() < 8)
		return false;
	switch (body[0])
	{
	case '[':
	case ' ':
	case '<':
	{
		std::string title;
		return Names_WhoLine(body, &title, name);
	}
	case '-':
		return StartsWith(body, "--") && NameThen(body.substr(2), " has looted ", name);
	case 'Y':
		if (StartsWith(body, guildmate))
			return NameThen(body.substr(guildmate.size()), " has completed ", name);
		break;
	case 'G':
	case 'C':
		for (std::string_view meal : meals)
		{
			if (!StartsWith(body, meal))
				continue;
			const size_t name_at = body.find_first_not_of(' ', meal.size());
			return name_at != std::string_view::npos && NameThen(body.substr(name_at), " takes a ", name);
		}
		break;
	default:
		break;
	}
	if (NameThen(body, " invites you to join a ", name))
		return true;
	if (!EndsWith(body, " raid.") && !EndsWith(body, " group."))
		return false;
	return std::any_of(std::begin(endings), std::end(endings), [&] (std::string_view ending)
		{ return EndsWith(body, ending) && NameThen(body, ending, name) && name->size() + ending.size() == body.size(); });
}

bool Names_IsPetSpell (std::string_view spell)
{
	// a rank may follow: "Water Elemental Strike II"
	static const std::string_view pet_spells[] = { "Elemental Mastery Strike", "Elemental Mastery Blast", "Aura of Elemental Mastery",
		"Air Elemental Attack", "Air Elemental Strike", "Earth Elemental Attack", "Earth Elemental Strike",
		"Fire Elemental Attack", "Fire Elemental Aura", "Water Elemental Attack", "Water Elemental Strike",
		"Specter Lifetap", "Terror Lifetap" };
	return std::any_of(std::begin(pet_spells), std::end(pet_spells), [spell] (std::string_view pet_spell)
		{ return StartsWith(spell, pet_spell) && (spell.size() == pet_spell.size() || spell[pet_spell.size()] == ' '); });
}

bool Names_LoadFixes (const char *path)
{
	FILE *file = fopen(path, "r");
	if (!file)
		return false;
	char line[2 * LOG_NAME_LEN];
	while (fgets(line, sizeof(line), file))
	{
		line[strcspn(line, "\r\n")] = 0;
		char *tab = strchr(line, '\t');
		if (!tab)
			continue;
		*tab = 0;
		for (int kind = NAME_PLAYER; kind <= NAME_MOB; kind++)
		{
			if (!strcmp(tab + 1, KIND_WORDS[kind]))
				Fight_FixName(line, (name_kind_t)kind);
		}
	}
	fclose(file);
	return true;
}

bool Names_SaveFixes (const char *path)
{
	const auto &fixes = Fight_NameFixes();
	std::vector<std::pair<std::string, name_kind_t>> sorted(fixes.begin(), fixes.end());
	std::sort(sorted.begin(), sorted.end());
	return File_WriteAtomic(path, [&] (FILE *file)
		{
		for (const auto &[name, kind] : sorted)
			fprintf(file, "%s\t%s\n", name.c_str(), KIND_WORDS[kind]); });
}
