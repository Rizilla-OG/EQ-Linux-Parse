// ui_loot.cpp -- the Loot and Rolls tabs of the Log window.
//
// Loot: "--Fennick has looted a Glowing Orb from Vyzh`dra's corpse.--" (and
// "--You have looted 2 ...--"): who got what from which corpse, newest
// first, searchable. Raid loot handed out by the master looter ("A Glowing
// Orb was given to Fennick.") counts too, marked as given.
//
// Rolls: /random answers come in two lines, "**A Magic Die is rolled by
// Fennick." then "**It could have been any number from 0 to 100, but this
// time it turned up a 57." Rolls are grouped by range; for a range, the
// rolls within a few minutes of the newest are ranked, so the winner of
// a loot roll is on top.

#include "app.h"
#include "raid_targets.h"
#include "files.h"
#include "imgui.h"
#include "imgui_stdlib.h"

#include <algorithm>
#include <cstring>
#include <deque>

namespace
{
struct loot_t
{
	time_t when = 0;
	std::string who;
	int count = 0;
	std::string item;
	std::string from;  // "Vyzh`dra the Exiled" ("" when given)
	bool given = false;  // handed out by the master looter
	bool rolled = false;  // won a need or greed roll (advanced loot)
};

struct roll_t
{
	time_t when = 0;
	std::string who;
	int low = 0, high = 0;
	int result = 0;
};

std::deque<loot_t> loot;
std::deque<roll_t> rolls;
std::string pending_roller;  // waiting for the "It could have been..." line
std::string loot_filter;
int roll_window = 3;  // minutes of rolls ranked together

std::string Body (const char *line, int len)
{
	while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
		len--;
	return len > 27 ? std::string(line + 27, len - 27) : std::string();
}
}

void Loot_Line (const char *line, int len, time_t when)
{
	std::string body = Body(line, len);
	if (body.size() < 10)
		return;

	// --X has looted a ITEM from MOB's corpse.--   /   --You have looted 2 ITEM from ...--
	if (body.compare(0, 2, "--") == 0 && body.compare(body.size() - 2, 2, "--") == 0)
	{
		std::string text = body.substr(2, body.size() - 4);
		if (!text.empty() && text.back() == '.')
			text.pop_back();
		size_t looted = text.find(" looted ");
		size_t from = text.rfind(" from ");
		if (looted == std::string::npos || from == std::string::npos || from < looted)
			return;
		loot_t entry;
		entry.when = when;
		entry.who = text.substr(0, looted);
		if (entry.who.size() > 4 && entry.who.compare(entry.who.size() - 4, 4, " has") == 0)
			entry.who.resize(entry.who.size() - 4);
		else if (entry.who == "You have")
			entry.who = Log_Player();
		std::string what = text.substr(looted + 8, from - looted - 8);
		entry.count = 1;
		if (what.compare(0, 2, "a ") == 0)
			what = what.substr(2);
		else if (what.compare(0, 3, "an ") == 0)
			what = what.substr(3);
		else if (isdigit((unsigned char)what[0]))
		{
			entry.count = atoi(what.c_str());
			what = what.substr(what.find(' ') + 1);
		}
		entry.item = what;
		entry.from = text.substr(from + 6);
		if (entry.from.size() > 9 && entry.from.compare(entry.from.size() - 9, 9, "'s corpse") == 0)
			entry.from.resize(entry.from.size() - 9);
		else if (entry.from.size() > 8 && entry.from.compare(entry.from.size() - 8, 8, "`s corpse") == 0)
			entry.from.resize(entry.from.size() - 8);
		loot.push_back(entry);
		if (loot.size() > 20000)
			loot.pop_front();
		LootLog_Add(entry.when, entry.who, entry.count, entry.item, entry.from);
		return;
	}

	// A Glowing Orb was given to Fennick.   /   2 Spell: Shadow Ward were given to Fennick.
	for (const char *tail : { " was given to ", " were given to " })
	{
		size_t at = body.rfind(tail);
		if (at == std::string::npos || body.back() != '.')
			continue;
		std::string who = body.substr(at + strlen(tail), body.size() - at - strlen(tail) - 1);
		if (who == "you")
			who = Log_Player();  // eqlp: "A Sword was given to you."
		bool name_ok = who.size() >= 3 && std::all_of(who.begin(), who.end(), [] (char ch)
											  { return isalpha((unsigned char)ch); });
		if (!name_ok)
			return;
		loot_t entry;
		entry.when = when;
		entry.who = who;
		entry.given = true;
		std::string what = body.substr(0, at);
		entry.count = 1;
		if (what.compare(0, 2, "A ") == 0)
			what = what.substr(2);
		else if (what.compare(0, 3, "An ") == 0)
			what = what.substr(3);
		else if (isdigit((unsigned char)what[0]))
		{
			entry.count = atoi(what.c_str());
			what = what.substr(what.find(' ') + 1);
		}
		entry.item = what;
		loot.push_back(entry);
		if (loot.size() > 20000)
			loot.pop_front();
		return;
	}

	// Fennick won the need roll on 1 item(s): Glowing Orb with a roll of 871.   (or "greed")
	for (const char *won : { " won the need roll on ", " won the greed roll on " })
	{
		size_t at = body.find(won);
		size_t colon = body.find(" item(s): ");
		size_t with = body.rfind(" with a roll of ");
		if (at == std::string::npos || colon == std::string::npos || with == std::string::npos || with < colon)
			continue;
		loot_t entry;
		entry.when = when;
		entry.who = body.substr(0, at);
		entry.rolled = true;
		entry.count = atoi(body.c_str() + at + strlen(won));
		entry.item = body.substr(colon + 10, with - colon - 10);
		if (entry.who.empty() || entry.item.empty())
			return;
		loot.push_back(entry);
		if (loot.size() > 20000)
			loot.pop_front();
		return;
	}

	// **A Magic Die is rolled by Fennick.
	// **It could have been any number from 0 to 100, but this time it turned up a 57.
	// eqlp: newer clients put both on one line: "**A Magic Die is rolled by Fennick. It could have been ..."
	static const char rolled[] = "**A Magic Die is rolled by ";
	static const char could[] = "It could have been any number from ";
	std::string rest;
	if (body.compare(0, sizeof(rolled) - 1, rolled) == 0)
	{
		pending_roller = body.substr(sizeof(rolled) - 1);
		size_t joined = pending_roller.find(". It could have been any number from ");
		if (joined == std::string::npos)
		{
			if (!pending_roller.empty() && pending_roller.back() == '.')
				pending_roller.pop_back();
			return;
		}
		rest = pending_roller.substr(joined + 2);
		pending_roller.resize(joined);
	}
	else if (body.compare(0, 2, "**") == 0 && body.compare(2, sizeof(could) - 1, could) == 0)
		rest = body.substr(2);
	if (rest.empty() || pending_roller.empty())
		return;
	roll_t roll;
	roll.when = when;
	roll.who = pending_roller;
	pending_roller.clear();
	if (sscanf(rest.c_str() + sizeof(could) - 1, "%d to %d", &roll.low, &roll.high) != 2)
		return;
	size_t up = rest.rfind("turned up a ");
	if (up == std::string::npos)
		return;
	roll.result = atoi(rest.c_str() + up + 12);
	rolls.push_back(roll);
	if (rolls.size() > 5000)
		rolls.pop_front();
}

std::vector<std::string> Loot_Between (time_t from, time_t to, int kinds)
{
	std::vector<std::string> out;
	for (const loot_t &entry : loot)
	{
		if (entry.when < from || entry.when >= to)
			continue;
		// eqlp: raid loot = handed out by the master looter, or off a raid target
		int kind = entry.given ? LOOT_GIVEN : entry.rolled              ? LOOT_ROLLED
										  : RaidTarget_Find(entry.from) ? LOOT_NAMED
																		: LOOT_OTHER;
		if (!(kinds & kind))
			continue;
		std::string item = (entry.count > 1 ? std::to_string(entry.count) + " " : "") + entry.item;
		std::string source = entry.given ? std::string("given") : entry.rolled ? std::string("roll")
																			   : entry.from;
		while (!source.empty() && source.back() == ' ')  // "Emperor Ssraeshza 's corpse"
			source.pop_back();
		out.push_back(entry.who + ": " + item + (source.empty() ? "" : " (" + source + ")"));
	}
	return out;
}

// eqlp: /random results grouped like the Rolls tab: same range, within the
// ranking window of the group's first roll; best first
std::vector<std::string> Rolls_Between (time_t from, time_t to)
{
	struct group_t
	{
		time_t first = 0;
		int low = 0, high = 0;
		std::vector<const roll_t *> rolls;
	};
	std::vector<group_t> groups;
	for (const roll_t &roll : rolls)
	{
		if (roll.when < from || roll.when >= to)
			continue;
		group_t *into = nullptr;
		for (group_t &group : groups)
		{
			if (group.low == roll.low && group.high == roll.high && roll.when - group.first <= roll_window * 60)
				into = &group;
		}
		if (!into)
		{
			groups.push_back({ roll.when, roll.low, roll.high, {} });
			into = &groups.back();
		}
		into->rolls.push_back(&roll);
	}
	std::vector<std::string> out;
	for (group_t &group : groups)
	{
		std::stable_sort(group.rolls.begin(), group.rolls.end(), [] (const roll_t *a, const roll_t *b)
			{ return a->result > b->result; });
		tm date;
		char clock[16];
		gmtime_r(&group.first, &date);
		strftime(clock, sizeof(clock), "%H:%M", &date);
		std::string line = std::string(clock) + " " + std::to_string(group.low) + "-" + std::to_string(group.high) + ": ";
		for (size_t i = 0; i < group.rolls.size(); i++)
			line += (i ? ", " : "") + group.rolls[i]->who + " " + std::to_string(group.rolls[i]->result);
		out.push_back(line);
	}
	return out;
}

void Loot_Clear ()
{
	LootLog_NewRead();
	loot.clear();
	rolls.clear();
	pending_roller.clear();
}

void UI_LootTab ()
{
	ImGui::SetNextItemWidth(280);
	ImGui::InputTextWithHint("##lootfilter", "filter by player, item or mob", &loot_filter);
	ImGui::SameLine();
	ImGui::TextDisabled("%zu items looted", loot.size());
	std::string wanted = Str_Lower(loot_filter);

	ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable;
	if (!ImGui::BeginTable("loot", 5, flags))
		return;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 130);
	ImGui::TableSetupColumn("Who", ImGuiTableColumnFlags_WidthStretch, 1.2f);
	ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 30);
	ImGui::TableSetupColumn("Item", ImGuiTableColumnFlags_WidthStretch, 2.5f);
	ImGui::TableSetupColumn("From", ImGuiTableColumnFlags_WidthStretch, 2.0f);
	ImGui::TableHeadersRow();
	// newest first, filtered; only the rows on screen are drawn
	std::vector<const loot_t *> shown;
	for (auto it = loot.rbegin(); it != loot.rend(); ++it)
	{
		if (wanted.empty() || Str_Lower(it->who + " " + it->item + " " + it->from).find(wanted) != std::string::npos)
			shown.push_back(&*it);
	}
	ImGuiListClipper clipper;
	clipper.Begin((int)shown.size());
	while (clipper.Step())
		for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
		{
			const loot_t *it = shown[row];
			char when[32];
			tm date;
			gmtime_r(&it->when, &date);
			strftime(when, sizeof(when), "%b %d %H:%M:%S", &date);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%s", when);
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(it->who.c_str());
			ImGui::TableNextColumn();
			ImGui::Text("%d", it->count);
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(it->item.c_str());
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(it->from.c_str());
		}
	ImGui::EndTable();
}

void UI_RollsTab ()
{
	if (rolls.empty())
	{
		ImGui::TextDisabled("No /random rolls in the log yet.");
		return;
	}
	ImGui::SetNextItemWidth(140);
	ImGui::SliderInt("minutes ranked together", &roll_window, 1, 30);

	// the newest roll's range, and every roll in it within the window, best first
	const roll_t &newest = rolls.back();
	std::vector<roll_t> round;
	for (auto it = rolls.rbegin(); it != rolls.rend(); ++it)
	{
		if (newest.when - it->when > roll_window * 60)
			break;
		if (it->low == newest.low && it->high == newest.high)
			round.push_back(*it);
	}
	std::stable_sort(round.begin(), round.end(), [] (const roll_t &a, const roll_t &b)
		{ return a.result > b.result; });
	ImGui::Text("Latest round: %d to %d, %zu rolls", newest.low, newest.high, round.size());
	for (size_t place = 0; place < round.size(); place++)
	{
		const roll_t &roll = round[place];
		ImVec4 color = place == 0 ? ImVec4(1.0f, 0.85f, 0.3f, 1) : ImVec4(0.85f, 0.85f, 0.85f, 1);
		ImGui::TextColored(color, "%zu. %-16s %d", place + 1, roll.who.c_str(), roll.result);
	}
	ImGui::SeparatorText("Every roll");
	ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
	if (!ImGui::BeginTable("rolls", 4, flags))
		return;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 130);
	ImGui::TableSetupColumn("Who");
	ImGui::TableSetupColumn("Range");
	ImGui::TableSetupColumn("Roll");
	ImGui::TableHeadersRow();
	ImGuiListClipper clipper;
	clipper.Begin((int)rolls.size());
	while (clipper.Step())
		for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
		{
			const auto *it = &rolls[rolls.size() - 1 - row];  // newest first
			char when[32];
			tm date;
			gmtime_r(&it->when, &date);
			strftime(when, sizeof(when), "%b %d %H:%M:%S", &date);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%s", when);
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(it->who.c_str());
			ImGui::TableNextColumn();
			ImGui::Text("%d-%d", it->low, it->high);
			ImGui::TableNextColumn();
			ImGui::Text("%d", it->result);
		}
	ImGui::EndTable();
}
