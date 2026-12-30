// ui_coin.cpp -- the Coin tab of the Log window: what your splits came to,
// this session or over the whole log, by mob, zone or day, or each one
// (src/coin.cpp reads them). The Experience window shows the session's total.

#include "app.h"
#include "coin.h"
#include "files.h"
#include "imgui.h"
#include "imgui_stdlib.h"

#include <algorithm>

namespace
{
coin_log_t coin;

enum view_by_t
{
	BY_MOB,
	BY_ZONE,
	BY_DAY,
	EACH_ONE,
};
int view_by = BY_MOB;
bool whole_log;
std::string coin_filter;

std::string MobName (const coin_gain_t &gain)
{
	return !gain.mob.empty() ? gain.mob : gain.split ? "(death not in the log)"
													 : "(looted off a corpse)";
}

std::string ZoneName (const coin_gain_t &gain)
{
	std::string zone = Zone_At(gain.when);
	return zone.empty() ? "(zone not known)" : zone;
}

std::string TimeText (time_t when, const char *format)
{
	tm date;
	char text[32];
	gmtime_r(&when, &date);
	strftime(text, sizeof(text), format, &date);
	return text;
}

// a night runs 6 am to 6 am, as in the raid night report
std::string DayName (const coin_gain_t &gain)
{
	return TimeText(gain.when - 6 * 3600, "%Y-%m-%d");
}

void Cell (const std::string &text)
{
	ImGui::TableNextColumn();
	ImGui::TextUnformatted(text.c_str());
}

void EachTable (time_t from, const std::string &wanted, ImGuiTableFlags flags)
{
	if (!ImGui::BeginTable("coin_each", 4, flags))
		return;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 130);
	ImGui::TableSetupColumn("Coin", ImGuiTableColumnFlags_WidthStretch, 1.0f);
	ImGui::TableSetupColumn("Mob", ImGuiTableColumnFlags_WidthStretch, 2.0f);
	ImGui::TableSetupColumn("Zone", ImGuiTableColumnFlags_WidthStretch, 2.0f);
	ImGui::TableHeadersRow();
	// newest first, filtered; only the rows on screen are drawn
	std::vector<const coin_gain_t *> shown;
	for (auto gain = coin.gains.rbegin(); gain != coin.gains.rend() && gain->when >= from; ++gain)
	{
		if (wanted.empty() || Str_Lower(MobName(*gain) + " " + ZoneName(*gain)).find(wanted) != std::string::npos)
			shown.push_back(&*gain);
	}
	ImGuiListClipper clipper;
	clipper.Begin((int)shown.size());
	while (clipper.Step())
	{
		for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
		{
			const coin_gain_t &gain = *shown[row];
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%s", TimeText(gain.when, "%b %d %H:%M:%S").c_str());
			Cell(Coin_Text(gain.copper));
			Cell(MobName(gain));
			Cell(ZoneName(gain));
		}
	}
	ImGui::EndTable();
}
}

void Coin_OnLine (const char *line, int len, const log_event_t &event)
{
	if (event.type == EV_DEATH)
	{
		// a mob, not a player or anyone's pet
		std::string dead = event.target;
		if (!dead.empty() && !Fight_IsPlayerName(dead.c_str()) && Fight_OwnerOf(dead.c_str()) == dead && !app_session.log.pets.count(dead))
			Coin_MobDied(&coin, dead, event.when);
		return;
	}
	if (event.type == EV_NONE && len > 27)
		Coin_Line(&coin, line + 27, len - 27, event.when);
}

void Coin_Clear ()
{
	coin = coin_log_t();
}

std::string Coin_SessionText (time_t from, double hours)
{
	const coin_total_t total = Coin_Total(coin, from);
	if (!total.count)
		return "";
	return Coin_Text(total.copper) + (hours > 0 ? "  (" + Coin_Text((int64_t)((double)total.copper / hours)) + " an hour)" : "");
}

void UI_CoinShowWholeLog ()
{
	whole_log = true;
}

void UI_CoinTab ()
{
	double hours = 0;
	const time_t session = Exp_Session(&hours);
	const time_t from = whole_log ? 0 : session;
	if (ImGui::RadioButton("This session", !whole_log))
		whole_log = false;
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Since you were last away for 30 minutes, or pressed Reset in Log > Experience.");
	ImGui::SameLine();
	if (ImGui::RadioButton("Whole log", whole_log))
		whole_log = true;
	ImGui::SameLine(0, 24);
	const coin_total_t total = Coin_Total(coin, from);
	if (!total.count)
		ImGui::TextDisabled(whole_log ? "No coin in this log yet." : "No coin this session yet.");
	else if (whole_log)
		ImGui::Text("%s from %d kills, %s each", Coin_Text(total.copper).c_str(), total.count, Coin_Text(total.copper / total.count).c_str());
	else
		ImGui::Text("%s from %d kills, %s each", Coin_SessionText(from, hours).c_str(), total.count, Coin_Text(total.copper / total.count).c_str());

	static const char *const views[] = { "By mob", "By zone", "By day", "Each one" };
	for (int view = 0; view < IM_ARRAYSIZE(views); view++)
	{
		if (view)
			ImGui::SameLine();
		ImGui::RadioButton(views[view], &view_by, view);
	}
	ImGui::SameLine(0, 24);
	ImGui::SetNextItemWidth(240);
	ImGui::InputTextWithHint("##coinfilter", "filter by mob or zone", &coin_filter);
	const std::string wanted = Str_Lower(coin_filter);

	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable;
	if (view_by == EACH_ONE)
	{
		EachTable(from, wanted, flags);
		return;
	}

	// added up again only when something changed: a long log has thousands
	static std::vector<coin_total_t> rows;
	static std::string rows_for;
	const std::string key = std::to_string(app_session.opens) + "|" + std::to_string(coin.gains.size()) + "|" + std::to_string(coin.waiting.size()) + "|" + std::to_string(from) + "|" + std::to_string(view_by) + "|" + wanted;
	if (key != rows_for)
	{
		rows_for = key;
		coin_log_t matching;
		std::copy_if(coin.gains.begin(), coin.gains.end(), std::back_inserter(matching.gains), [&] (const coin_gain_t &gain)
			{ return wanted.empty() || Str_Lower(MobName(gain) + " " + ZoneName(gain)).find(wanted) != std::string::npos; });
		rows = Coin_Group(matching, from, view_by == BY_MOB ? MobName : view_by == BY_ZONE ? ZoneName
																						   : DayName);
		if (view_by == BY_DAY)
			std::sort(rows.begin(), rows.end(), [] (const coin_total_t &a, const coin_total_t &b)
				{ return a.name > b.name; });  // newest first
	}
	if (!ImGui::BeginTable("coin", 6, flags))
		return;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn(view_by == BY_MOB ? "Mob" : view_by == BY_ZONE ? "Zone"
																		   : "Day (6 am to 6 am)",
		ImGuiTableColumnFlags_WidthStretch, 2.5f);
	ImGui::TableSetupColumn("Coin", ImGuiTableColumnFlags_WidthStretch, 1.0f);
	ImGui::TableSetupColumn("Kills", ImGuiTableColumnFlags_WidthStretch, 0.6f);
	ImGui::TableSetupColumn("Each", ImGuiTableColumnFlags_WidthStretch, 1.0f);
	ImGui::TableSetupColumn("Best", ImGuiTableColumnFlags_WidthStretch, 1.0f);
	ImGui::TableSetupColumn("Last", ImGuiTableColumnFlags_WidthFixed, 130);
	ImGui::TableHeadersRow();
	for (const coin_total_t &row : rows)
	{
		ImGui::TableNextRow();
		Cell(row.name);
		Cell(Coin_Text(row.copper));
		Cell(std::to_string(row.count));
		Cell(Coin_Text(row.copper / row.count));
		Cell(Coin_Text(row.best));
		ImGui::TableNextColumn();
		ImGui::TextDisabled("%s", TimeText(row.last, "%b %d %H:%M:%S").c_str());
	}
	ImGui::EndTable();
}
