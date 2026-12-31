// loot_helper.cpp -- Log > Loot helper: who's won what, and who's due.
//
// Every loot line is kept for good in ~/.local/share/eq-linux-parse/loot.txt
// (when, who, count, item, from; tab separated), so a month of loot builds
// up even though the app only reads the newest 128 MB of the log. Reading the
// same lines again adds nothing: each is kept once.
//
// Attendance comes from fight history: the nights (6 am to 6 am) someone was
// in a named kill. The table puts whoever has the most nights per item first,
// the people who are due.

#include "app.h"
#include "files.h"
#include "imgui.h"
#include "imgui_stdlib.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

bool loot_helper_open;

namespace
{
const int NIGHT_STARTS = 6 * 3600;  // a night's day changes at 6 am

struct kept_loot_t
{
	time_t when = 0;
	std::string who, item, from;
	int count = 0;
};

std::vector<kept_loot_t> kept;  // every loot line ever seen, oldest first
// a line read again (the log is re-read at every start) mustn't count twice,
// but two real loots of the same item in one second must both count: per
// key (when|who|item|from), how many are kept, and how many this read of
// the log has had so far
std::unordered_map<std::string, int> kept_count;
std::unordered_map<std::string, int> read_count;
bool loaded;
bool may_save = true;  // screenshots never write loot.txt

std::string LootPath ()
{
	return Cfg_DataDir() + "/loot.txt";
}

std::string Key (time_t when, const std::string &who, const std::string &item, const std::string &from)
{
	return std::to_string((long long)when) + "|" + who + "|" + item + "|" + from;
}

void Load ()
{
	loaded = true;
	FILE *file = fopen(LootPath().c_str(), "r");
	if (!file)
		return;
	std::string line;
	while (Log_ReadLine(file, &line))
	{
		line.erase(line.find_last_not_of("\r\n") + 1);
		std::vector<std::string> fields;
		size_t start = 0;
		while (true)
		{
			size_t tab = line.find('\t', start);
			fields.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
			if (tab == std::string::npos)
				break;
			start = tab + 1;
		}
		if (fields.size() != 5)
			continue;
		kept_loot_t entry = { (time_t)atoll(fields[0].c_str()), fields[1], fields[3], fields[4], atoi(fields[2].c_str()) };
		kept_count[Key(entry.when, entry.who, entry.item, entry.from)]++;
		kept.push_back(entry);
	}
	fclose(file);
}

std::string NightOf (time_t when)
{
	time_t shifted = when - NIGHT_STARTS;
	tm date;
	char text[16];
	gmtime_r(&shifted, &date);
	strftime(text, sizeof(text), "%Y-%m-%d", &date);
	return text;
}

std::string Date (time_t when)
{
	tm date;
	char text[16];
	gmtime_r(&when, &date);
	strftime(text, sizeof(text), "%b %d", &date);
	return text;
}

struct person_t
{
	std::string name;
	std::vector<const kept_loot_t *> items;  // in the period, newest first
	int nights = 0;  // nights at named kills in the period
	time_t last_item = 0;  // newest item ever (not just the period)
	int nights_since = 0;  // nights attended since that item
};
}

// a loot line was read (live or backlog): keep it if it's new
void LootLog_Add (time_t when, const std::string &who, int count, const std::string &item, const std::string &from)
{
	if (!loaded)
		Load();
	std::string key = Key(when, who, item, from);
	if (++read_count[key] <= kept_count[key])
		return;  // already kept (this line, read before)
	kept_count[key]++;
	kept.push_back({ when, who, item, from, count });
	if (!may_save)
		return;
	FILE *file = fopen(LootPath().c_str(), "a");
	if (!file)
		return;
	fprintf(file, "%lld\t%s\t%d\t%s\t%s\n", (long long)when, who.c_str(), count, item.c_str(), from.c_str());
	fclose(file);
}

void LootLog_Init (bool save)
{
	may_save = save;
}

// a log is being read again from its start: its lines may repeat what's kept
void LootLog_NewRead ()
{
	read_count.clear();
}

void UI_LootHelper (bool *open)
{
	ImGui::SetNextWindowSize(ImVec2(760, 520), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Loot helper###loothelper", open))
	{
		ImGui::End();
		return;
	}
	if (!loaded)
		Load();
	static int days = 30;
	static bool named_only = true;
	static std::string search;
	ImGui::SetNextItemWidth(160);
	ImGui::SliderInt("days", &days, 7, 120);
	ImGui::SameLine();
	ImGui::Checkbox("Only loot from named mobs", &named_only);
	ImGui::SameLine();
	ImGui::SetNextItemWidth(160);
	ImGui::InputTextWithHint("##lootsearch", "search names or items", &search);

	time_t now = Log_Now();
	time_t since = now - (time_t)days * 86400;
	std::string tonight = NightOf(now);
	std::string wanted = Str_Lower(search);

	// nights each person was at a named kill, from fight history: only the
	// days in the window are read, and the result is kept until the window or
	// the history changes (or a minute passes, for tonight's new kills)
	static std::map<std::string, std::set<std::string>> attended;  // name -> nights
	static std::string attended_for;
	static uint64_t attended_at;
	std::string first_day = NightOf(since);
	std::string key = std::to_string(days) + "|" + std::to_string(History_Days().size());
	for (const std::string &day : History_Days())
	{
		if (day >= first_day)
			key += "|" + std::to_string(History_DayVersion(day));
	}
	if (key != attended_for || SDL_GetTicks() - attended_at > 60000)
	{
		attended.clear();
		for (const std::string &day : History_Days())
		{
			if (day < first_day)
				continue;  // older than the window: never read
			for (const fight_t &fight : History_Day(day))
			{
				if (fight.start < since || !fight.killed || !Npc_IsNamed(fight.name))
					continue;
				std::string night = NightOf(fight.start);
				for (const auto &[name, person] : fight.people)
				{
					// players only: one-word pets ("Gobekn") pass the name test but are pets
					if (Fight_IsPlayerName(name.c_str()) && !person.is_npc && !app_session.log.pets.count(name) && !Fight_IsUnclaimedPet(name) && (fight.DamageOut(person) > 0 || person.heal_out > 0))
						attended[name].insert(night);
				}
			}
		}
		attended_for = key;
		attended_at = SDL_GetTicks();
	}

	std::map<std::string, person_t> people;
	std::map<std::string, time_t> last_item_ever;
	for (const kept_loot_t &entry : kept)
	{
		if (named_only && !Npc_IsNamed(entry.from))
			continue;
		last_item_ever[entry.who] = std::max(last_item_ever[entry.who], entry.when);
		if (entry.when < since)
			continue;
		person_t &person = people[entry.who];
		person.items.insert(person.items.begin(), &entry);
	}
	for (auto &[name, nights] : attended)
		people[name].nights = (int)nights.size();
	for (auto &[name, person] : people)
	{
		person.name = name;
		person.last_item = last_item_ever.count(name) ? last_item_ever[name] : 0;
		std::string last_night = person.last_item ? NightOf(person.last_item) : "";
		for (const std::string &night : attended[name])
			person.nights_since += night > last_night;
	}

	if (!ImGui::BeginTabBar("loottabs"))
	{
		ImGui::End();
		return;
	}
	bool due_tab = ImGui::BeginTabItem(("Who's due (last " + std::to_string(days) + " days)").c_str());
	if (due_tab)
		ImGui::EndTabItem();
	bool tonight_tab = ImGui::BeginTabItem(("Tonight (" + tonight + ")").c_str());
	if (tonight_tab)
		ImGui::EndTabItem();
	ImGui::EndTabBar();

	if (tonight_tab)
	{
		ImGui::BeginChild("tonight");
		std::map<std::string, std::vector<std::string>> tonight_loot;
		for (const kept_loot_t &entry : kept)
		{
			if (NightOf(entry.when) == tonight && (!named_only || Npc_IsNamed(entry.from)))
				tonight_loot[entry.who].push_back((entry.count > 1 ? std::to_string(entry.count) + " " : "") + entry.item);
		}
		if (tonight_loot.empty())
			ImGui::TextDisabled("Nothing looted yet tonight.");
		for (const auto &[who, items] : tonight_loot)
		{
			std::string list;
			for (const std::string &item : items)
				list += (list.empty() ? "" : ", ") + item;
			ImGui::TextWrapped("%s: %s", who.c_str(), list.c_str());
		}
		ImGui::EndChild();
		ImGui::End();
		return;
	}

	// the last N days: most nights per item first
	std::vector<person_t *> rows;
	for (auto &[name, person] : people)
	{
		if (!wanted.empty())
		{
			bool match = Str_Lower(name).find(wanted) != std::string::npos;
			for (const kept_loot_t *item : person.items)
				match |= Str_Lower(item->item).find(wanted) != std::string::npos;
			if (!match)
				continue;
		}
		rows.push_back(&person);
	}
	std::sort(rows.begin(), rows.end(), [] (const person_t *a, const person_t *b)
		{
		double	due_a = (double)a->nights / (a->items.size() + 1), due_b = (double)b->nights / (b->items.size() + 1);
		return due_a != due_b ? due_a > due_b : a->name < b->name; });
	if (ImGui::BeginTable("loothelper", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV,
			ImVec2(0, -ImGui::GetFrameHeightWithSpacing())))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Player", ImGuiTableColumnFlags_WidthFixed, 150);
		ImGui::TableSetupColumn("Items", ImGuiTableColumnFlags_WidthFixed, 50);
		ImGui::TableSetupColumn("Nights", ImGuiTableColumnFlags_WidthFixed, 55);
		ImGui::TableSetupColumn("Nights since an item", ImGuiTableColumnFlags_WidthFixed, 140);
		ImGui::TableSetupColumn("Last item", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableHeadersRow();
		for (person_t *person : rows)
		{
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::PushID(person->name.c_str());
			bool expanded = ImGui::TreeNodeEx(person->name.c_str(), person->items.empty() ? ImGuiTreeNodeFlags_Leaf : 0);
			ImGui::TableNextColumn();
			ImGui::Text("%zu", person->items.size());
			ImGui::TableNextColumn();
			ImGui::Text("%d", person->nights);
			ImGui::TableNextColumn();
			if (person->last_item)
				ImGui::TextColored(person->nights_since >= 3 ? ImVec4(1.0f, 0.8f, 0.3f, 1.0f) : ImVec4(1, 1, 1, 1), "%d", person->nights_since);
			else
				ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "never");
			ImGui::TableNextColumn();
			if (!person->items.empty())
				ImGui::Text("%s  (%s)", person->items[0]->item.c_str(), Date(person->items[0]->when).c_str());
			if (expanded)
			{
				for (const kept_loot_t *item : person->items)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TableNextColumn();
					ImGui::TableNextColumn();
					ImGui::TableNextColumn();
					ImGui::TextDisabled("%s", Date(item->when).c_str());
					ImGui::TableNextColumn();
					ImGui::Text("%s%s  from %s", item->count > 1 ? (std::to_string(item->count) + " ").c_str() : "", item->item.c_str(), item->from.c_str());
				}
				ImGui::TreePop();
			}
			ImGui::PopID();
		}
		ImGui::EndTable();
	}

	// copy for Discord
	if (ImGui::Button("Copy as text"))
	{
		std::string text = "**Loot, last " + std::to_string(days) + " days** (most nights per item first)\n";
		for (const person_t *person : rows)
		{
			text += "- " + person->name + ": " + std::to_string(person->items.size()) + " items, " + std::to_string(person->nights) + " nights, " + (person->last_item ? std::to_string(person->nights_since) + " nights since an item" : std::string("never an item"));
			if (!person->items.empty())
				text += " (last: " + person->items[0]->item + ")";
			text += "\n";
		}
		SDL_SetClipboardText(text.c_str());
	}
	ImGui::SameLine();
	ImGui::TextDisabled("Kept for good in %s/loot.txt", Cfg_DataDir().c_str());
	ImGui::End();
}
