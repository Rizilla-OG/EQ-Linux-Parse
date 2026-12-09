// ui_records.cpp -- raid records (src/raid_records.cpp): the fastest kill
// and the top DPS by anyone on each raid target (src/raid_targets.cpp), an
// alert when one falls, and Log > Raid records.
//
// The first run (no records.txt yet) fills them from the fight history,
// oldest day first; then from the open log's named kills, its backlog
// quietly, new kills with an alert. Same-time kills are only counted once.

#include "app.h"
#include "raid_targets.h"
#include "files.h"
#include "imgui.h"
#include "imgui_stdlib.h"
#include "raid_records.h"
#include "trigger.h"

#include <algorithm>

bool records_window_open;

namespace
{
raid_record_table_t table;
std::string table_path;  // "" = never save (screenshots)
bool filled_from_history;
size_t next_done;  // session->log.done counted so far
int counted_opens = -1;
uint64_t saved_at;

// the kill's top damage dealer (pets count for owners, as on the meter)
void TopDps (const fight_t &fight, std::string *who, double *dps)
{
	std::vector<meter_row_t> rows;
	Meter_Rows(Fight_FoldPets(fight, app_session.log.pets), MODE_DAMAGE, &rows);
	who->clear();
	*dps = 0;
	for (const meter_row_t &row : rows)
	{
		if (row.per_second > *dps)
		{
			*dps = row.per_second;
			*who = row.name;
		}
	}
}

bool Counts (const fight_t &fight)
{
	// eqlp: raid targets only (raid_targets.cpp), so a group named never sets a raid record
	return fight.killed && RaidTarget_Find(fight.name);
}

// one kill; an alert for each record it broke when `say` is set
void Count (const fight_t &fight, bool say)
{
	std::string who;
	double dps;
	raid_record_t before;
	TopDps(fight, &who, &dps);
	int beaten = Record_Kill(&table, fight.name, fight.Seconds(), fight.end, who, dps, &before);
	if (!say)
		return;
	char text[240];
	if (beaten & RECORD_FASTEST)
	{
		int now = fight.Seconds();
		snprintf(text, sizeof(text), "Fastest %s kill: %d:%02d (was %d:%02d)", fight.name.c_str(), now / 60, now % 60,
			before.fastest / 60, before.fastest % 60);
		trigger_engine.alerts.push_back({ text, "Raid record", "", 3, SDL_GetTicks(), "" });
	}
	if (beaten & RECORD_TOP_DPS)
	{
		std::string was = Fmt_Num(before.top_dps);
		snprintf(text, sizeof(text), "Top DPS on %s: %s %s (was %s, %s)", fight.name.c_str(), who.c_str(), Fmt_Num(dps),
			was.c_str(), before.top_who.c_str());
		trigger_engine.alerts.push_back({ text, "Raid record", "", 3, SDL_GetTicks(), "" });
	}
}

// eqlp: the first run learns every named kill already in the history
void FillFromHistory ()
{
	std::vector<std::string> days = History_Days();  // newest first
	std::reverse(days.begin(), days.end());
	for (const std::string &day : days)
	{
		std::vector<const fight_t *> kills;
		for (const fight_t &fight : History_Day(day))
		{
			if (Counts(fight))
				kills.push_back(&fight);
		}
		std::sort(kills.begin(), kills.end(), [] (const fight_t *a, const fight_t *b)
			{ return a->end < b->end; });
		for (const fight_t *fight : kills)
			Count(*fight, false);
	}
}

std::string Day (time_t when)
{
	tm date;
	char text[16];
	gmtime_r(&when, &date);
	strftime(text, sizeof(text), "%Y-%m-%d", &date);
	return text;
}
}

void Records_Init (bool may_save)
{
	std::string path = Cfg_Dir() + "/records.txt";
	filled_from_history = Record_Load(&table, path);  // there already: filled before
	table_path = may_save ? path : "";
}

void Records_Frame (const session_t *session)
{
	if (!filled_from_history)
	{
		filled_from_history = true;
		FillFromHistory();
		table.dirty = true;  // written even with no kills, so this runs once
	}
	// a new log: its fights from the start, quietly (they're the backlog)
	if (counted_opens != session->opens)
	{
		counted_opens = session->opens;
		next_done = 0;
	}
	for (; next_done < session->log.done.size(); next_done++)
	{
		const fight_t &fight = session->log.done[next_done];
		if (Counts(fight))
			Count(fight, !session->reading_backlog && next_done >= session->backlog_fights);  // fights from the backlog count quietly
	}
	if (table.dirty && !table_path.empty() && SDL_GetTicks() - saved_at > 5000)
	{
		Record_Save(&table, table_path);
		saved_at = SDL_GetTicks();
	}
}

void Records_Save ()
{
	if (table.dirty && !table_path.empty())
		Record_Save(&table, table_path);
}

void UI_RecordsWindow (bool *open)
{
	ImGui::SetNextWindowSize(ImVec2(760, 440), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Raid records###records", open))
	{
		ImGui::End();
		return;
	}
	static std::string search;
	ImGui::SetNextItemWidth(220);
	ImGui::InputTextWithHint("##search", "search mobs", &search);
	ImGui::SameLine();
	ImGui::TextDisabled("Named kills of %d s or more, from your history and this log", RECORD_MIN_SECONDS);
	std::vector<const raid_record_t *> rows;
	std::string wanted = Str_Lower(search);
	for (const auto &[key, record] : table.records)
	{
		if (wanted.empty() || key.find(wanted) != std::string::npos)
			rows.push_back(&record);
	}
	std::sort(rows.begin(), rows.end(), [] (const raid_record_t *a, const raid_record_t *b)
		{ return a->last_when > b->last_when; });
	const ImVec4 gold(1.0f, 0.82f, 0.35f, 1.0f);
	if (ImGui::BeginTable("records", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Mob", ImGuiTableColumnFlags_WidthStretch, 2.0f);
		ImGui::TableSetupColumn("Kills", ImGuiTableColumnFlags_WidthFixed, 45);
		ImGui::TableSetupColumn("Fastest", ImGuiTableColumnFlags_WidthFixed, 60);
		ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_WidthFixed, 90);
		ImGui::TableSetupColumn("Top DPS", ImGuiTableColumnFlags_WidthFixed, 70);
		ImGui::TableSetupColumn("By", ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableSetupColumn("On##top", ImGuiTableColumnFlags_WidthFixed, 90);
		ImGui::TableHeadersRow();
		for (const raid_record_t *record : rows)
		{
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(record->name.c_str());
			ImGui::TableNextColumn();
			ImGui::Text("%d", record->kills);
			ImGui::TableNextColumn();
			ImGui::TextColored(gold, "%d:%02d", record->fastest / 60, record->fastest % 60);
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%s", Day(record->fastest_when).c_str());
			ImGui::TableNextColumn();
			if (record->top_who.empty())
				ImGui::TextDisabled("-");
			else
				ImGui::TextColored(gold, "%s", Fmt_Num(record->top_dps));
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(record->top_who.c_str());
			ImGui::TableNextColumn();
			if (!record->top_who.empty())
				ImGui::TextDisabled("%s", Day(record->top_when).c_str());
		}
		ImGui::EndTable();
	}
	if (rows.empty())
		ImGui::TextDisabled("No named kills yet.");
	ImGui::End();
}
