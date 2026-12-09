// ui_bests.cpp -- personal bests (src/bests.cpp): learned from the open
// log's named kills (the backlog too), an alert for a new best, a line on
// the overlay while fighting a mob you have a best on, and Log > Personal
// bests.

#include "app.h"
#include "bests.h"
#include "files.h"
#include "imgui.h"
#include "imgui_stdlib.h"
#include "trigger.h"

#include <algorithm>

bool bests_window_open;

namespace
{
best_table_t table;
std::string table_path;  // "" = never save (screenshots)
size_t next_done;  // session->log.done counted so far
int counted_opens = -1;
uint64_t saved_at;

// your DPS in a fight, pets included as on the meter; 0 when you weren't
// really in it (under 1% of the damage)
double YourDps (const fight_t &fight)
{
	std::vector<meter_row_t> rows;
	Meter_Rows(Fight_FoldPets(fight, app_session.log.pets), MODE_DAMAGE, &rows);
	auto mine = std::find_if(rows.begin(), rows.end(), [] (const meter_row_t &row)
		{ return row.name == Log_Player(); });
	if (mine != rows.end())
		return mine->share >= 0.01 ? mine->per_second : 0;
	return 0;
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

void Bests_Init (bool may_save)
{
	std::string path = Cfg_Dir() + "/bests.txt";
	Best_Load(&table, path);
	table_path = may_save ? path : "";
}

void Bests_Frame (const session_t *session)
{
	// a new log: count its fights from the start, quietly (they're the backlog)
	if (counted_opens != session->opens)
	{
		counted_opens = session->opens;
		next_done = 0;
	}
	for (; next_done < session->log.done.size(); next_done++)
	{
		const fight_t &fight = session->log.done[next_done];
		bool backlog = session->reading_backlog || next_done < session->backlog_fights;  // fights from the backlog count quietly
		if (!fight.killed || !Npc_IsNamed(fight.name) || Fight_IsKnownPlayer(fight.name))
			continue;
		double old_best = 0, dps = YourDps(fight);
		if (Best_Kill(&table, fight.name, dps, fight.Seconds(), fight.end, &old_best) && !backlog)
		{
			char text[200];
			snprintf(text, sizeof(text), "New personal best on %s: %s DPS (was %s)", fight.name.c_str(), Fmt_Num(dps), Fmt_Num(old_best));
			trigger_engine.alerts.push_back({ text, "New personal best", "", 3, SDL_GetTicks(), "" });
		}
	}
	if (table.dirty && !table_path.empty() && SDL_GetTicks() - saved_at > 5000)
	{
		Best_Save(&table, table_path);
		saved_at = SDL_GetTicks();
	}
}

void Bests_Save ()
{
	if (table.dirty && !table_path.empty())
		Best_Save(&table, table_path);
}

// "PB 312  now 290 (93%)" while fighting a mob you have a best on
std::string Bests_OverlayLine (const view_t *view)
{
	if (!view->has_fight || !view->built_live)
		return "";
	const best_t *best = Best_Find(table, view->fight.name);
	if (!best || best->best <= 0)
		return "";
	double now = YourDps(view->fight);
	char text[96];
	snprintf(text, sizeof(text), "PB %s  now %s (%d%%)", Fmt_Num(best->best), Fmt_Num(now), (int)(100 * now / best->best));
	return text;
}

void UI_BestsWindow (bool *open)
{
	ImGui::SetNextWindowSize(ImVec2(620, 420), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Personal bests###bests", open))
	{
		ImGui::End();
		return;
	}
	static std::string search;
	ImGui::SetNextItemWidth(220);
	ImGui::InputTextWithHint("##search", "search mobs", &search);
	ImGui::SameLine();
	ImGui::TextDisabled("Your DPS on named kills of %d s or more", BEST_MIN_SECONDS);
	std::vector<const best_t *> rows;
	std::string wanted = Str_Lower(search);
	for (const auto &[key, best] : table.bests)
	{
		if (wanted.empty() || key.find(wanted) != std::string::npos)
			rows.push_back(&best);
	}
	std::sort(rows.begin(), rows.end(), [] (const best_t *a, const best_t *b)
		{ return a->last_when > b->last_when; });
	if (ImGui::BeginTable("bests", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Mob", ImGuiTableColumnFlags_WidthStretch, 2.0f);
		ImGui::TableSetupColumn("Best", ImGuiTableColumnFlags_WidthFixed, 70);
		ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_WidthFixed, 90);
		ImGui::TableSetupColumn("Last", ImGuiTableColumnFlags_WidthFixed, 110);
		ImGui::TableSetupColumn("Kills", ImGuiTableColumnFlags_WidthFixed, 45);
		ImGui::TableHeadersRow();
		for (const best_t *best : rows)
		{
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(best->name.c_str());
			ImGui::TableNextColumn();
			ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.35f, 1.0f), "%s", Fmt_Num(best->best));
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%s", Day(best->best_when).c_str());
			ImGui::TableNextColumn();
			ImGui::Text("%s", Fmt_Num(best->last));
			if (best->best > 0)
			{
				ImGui::SameLine();
				ImGui::TextDisabled("(%d%%)", (int)(100 * best->last / best->best));
			}
			ImGui::TableNextColumn();
			ImGui::Text("%d", best->kills);
		}
		ImGui::EndTable();
	}
	if (rows.empty())
		ImGui::TextDisabled("No named kills yet.");
	ImGui::End();
}
