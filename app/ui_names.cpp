// ui_names.cpp -- saying by hand who a name is, where the log can't tell:
// a pet with a player's name ("Biscuit"), or a mob with one ("Bronus").
//
// Right-click a name in a meter table, or a one-word mob in the fight list.
// "Player", "pet" and "mob" are kept in names.txt and win over the log
// (src/names.h). A pet's owner goes to pets.txt with the ones the pets tell
// themselves. Settings > Meters lists the fixes, to take them back.

#include "app.h"
#include "names.h"

#include "imgui.h"

#include <algorithm>
#include <set>

namespace
{
std::string FilePath ()
{
	return Cfg_Dir() + "/names.txt";
}

void Fix (const std::string &name, name_kind_t kind, const std::string &owner)
{
	const bool was_ours = Fight_IsPlayerName(name.c_str());
	Fight_FixName(name, kind);
	pet_map_t &pets = app_session.log.pets;
	if (kind == NAME_PLAYER || kind == NAME_MOB)
		pets.erase(name);
	if (kind == NAME_AUTO && owner.empty())
	{
		// taken back: pets.txt still knows the owner of one that had been called a player
		pet_map_t saved;
		Fight_LoadPets(&saved, app_session.pets_path.c_str());
		auto pet = saved.find(name);
		if (pet != saved.end())
			pets[name] = pet->second;
	}
	if (!owner.empty())
	{
		pets[name] = owner;
		// saved now: the log's own pets wait for its next line
		app_session.log.pets_changed = !Fight_SavePets(pets, app_session.pets_path.c_str());
	}
	Names_SaveFixes(FilePath().c_str());
	// which fight a hit was counted in depends on who's on our side: read the log again for that
	if (was_ours != Fight_IsPlayerName(name.c_str()))
		App_RequestReread();
}

// "Kebaner (pet)" -> "Kebaner"
std::string WithoutMark (const std::string &row)
{
	static const std::string mark = " (pet)";
	return row.size() > mark.size() && row.compare(row.size() - mark.size(), mark.size(), mark) == 0 ? row.substr(0, row.size() - mark.size()) : row;
}
}

void NameFixes_Load ()
{
	Names_LoadFixes(FilePath().c_str());
}

void UI_NameFixItems (const fight_t &fight, const std::string &row)
{
	const std::string name = WithoutMark(row);
	const name_kind_t fix = Fight_NameFix(name);
	const pet_map_t &pets = app_session.log.pets;
	auto pet = pets.find(name);
	const std::string owner = pet == pets.end() ? "" : pet->second;

	if (ImGui::MenuItem("A player", nullptr, fix == NAME_PLAYER))
		Fix(name, NAME_PLAYER, "");
	if (ImGui::BeginMenu("The pet of..."))
	{
		std::set<std::string> players;
		for (const auto &[other, person] : fight.people)
		{
			if (!person.is_npc && other != name && Fight_IsPlayerName(other.c_str()) && !pets.count(other))  // not "Quorra`s warder"
				players.insert(other);
		}
		std::string picked;
		for (const std::string &player : players)
		{
			if (ImGui::MenuItem(player.c_str(), nullptr, player == owner))
				picked = player;
		}
		if (!picked.empty())
			Fix(name, NAME_AUTO, picked);
		ImGui::EndMenu();
	}
	if (ImGui::MenuItem("A pet, owner not known", nullptr, fix == NAME_PET, owner.empty()))
		Fix(name, NAME_PET, "");
	if (ImGui::MenuItem("A mob", nullptr, fix == NAME_MOB))
		Fix(name, NAME_MOB, "");
	if (ImGui::MenuItem("Work it out from the log", nullptr, false, fix != NAME_AUTO))
		Fix(name, NAME_AUTO, "");
}

void UI_PetsOfItems (const fight_t &fight, const std::string &owner)
{
	std::set<std::string> theirs;
	for (const fight_t *part : Fight_Parts(app_session.log, fight))
	{
		for (const auto &[name, person] : part->people)
		{
			auto pet = app_session.log.pets.find(name);
			if (pet != app_session.log.pets.end() && pet->second == owner)
				theirs.insert(name);
		}
	}
	for (const std::string &name : theirs)
	{
		if (!ImGui::BeginMenu(("Their pet " + name + " is...").c_str()))
			continue;
		UI_NameFixItems(fight, name);
		ImGui::EndMenu();
	}
}

void UI_NameFixes ()
{
	const auto &fixes = Fight_NameFixes();
	if (fixes.empty())
	{
		ImGui::TextDisabled("Names you fixed: none. Right-click a name in a table to say it's a player, a pet or a mob.");
		return;
	}
	static const char *const kinds[] = { "", "a player", "a pet, owner not known", "a mob" };  // name_kind_t
	ImGui::TextUnformatted("Names you fixed:");
	std::vector<std::pair<std::string, name_kind_t>> sorted(fixes.begin(), fixes.end());
	std::sort(sorted.begin(), sorted.end());
	for (const auto &[name, kind] : sorted)
	{
		if (ImGui::SmallButton(("Undo##" + name).c_str()))
			Fix(name, NAME_AUTO, "");
		ImGui::SameLine();
		ImGui::Text("%s is %s", name.c_str(), kinds[kind]);
	}
}
