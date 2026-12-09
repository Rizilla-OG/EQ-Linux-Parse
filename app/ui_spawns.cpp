// ui_spawns.cpp -- spawn timers: kills noted, respawns learned (src/spawns.cpp),
// bars in the Alerts window and the Log > Spawn timers window.
//
// Named mobs are timed by default (a capital first letter and not "A ..." /
// "An ...", never a player or a pet, killed by a player or a pet); "every
// mob" times trash too. Bars show
// for mobs in your zone; 30 s before one is up an alert says so, and again
// when it's up. The backlog teaches respawns too, but alerts only come live.

#include "app.h"
#include "imgui.h"
#include "imgui_stdlib.h"
#include "files.h"
#include "spawns.h"
#include "trigger.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <unordered_map>

bool spawns_window_open;

namespace
{
const int WARN_SECONDS = 30;
const int SHOW_UP_SECONDS = 60;  // a bar stays this long after the mob is up

spawn_table_t table;
std::string table_path;  // "" = never save (screenshots)
uint64_t saved_at;
std::unordered_map<std::string, long> last_left;  // key -> seconds left last frame, for crossing warnings

std::string Trim (const std::string &text)
{
	size_t first = text.find_first_not_of(' '), last = text.find_last_not_of(' ');
	return first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
}

std::string ZoneNow ()
{
	return current_zone.empty() ? std::string("(unknown zone)") : current_zone;
}

// worth a timer: a mob, and a named one unless every mob is timed
bool Timed (const std::string &name)
{
	if (name.empty() || name == Log_Player() || Fight_IsKnownPlayer(name) || Class_Of(name) >= 0 || app_session.log.pets.count(name))
		return false;
	if (name.find("'s ") != std::string::npos || name.find("`s ") != std::string::npos)
		return false;  // "Fennick`s warder", "Rizilla's corpse"
	return cfg.spawn_all || Npc_IsNamed(name);
}

// a player or a pet: mobs die to these, players die to mobs
bool OnOurSide (const std::string &name)
{
	return name == Log_Player() || Fight_IsKnownPlayer(name) || Class_Of(name) >= 0 || app_session.log.pets.count(name) || name.find("`s ") != std::string::npos || name.find("'s ") != std::string::npos;  // "Fennick`s warder"
}

void Say (const std::string &display, const std::string &speak)
{
	// eqlp: text and speech each have their own switch
	if (!cfg.spawn_text && !cfg.spawn_speak)
		return;
	trigger_engine.alerts.push_back({ cfg.spawn_text ? display : "", cfg.spawn_speak ? speak : "", "", 2, SDL_GetTicks(), "" });
}
}

bool Npc_IsNamed (const std::string &name)
{
	std::string lower = Str_Lower(name);
	if (name.empty() || lower.rfind("a ", 0) == 0 || lower.rfind("an ", 0) == 0)
		return false;
	return isupper((unsigned char)name[0]) != 0;
}

void Spawns_Init (bool may_save)
{
	std::string path = Cfg_Dir() + "/spawns.txt";
	Spawn_Load(&table, path);
	table_path = may_save ? path : "";
}

void Spawns_Line (const log_event_t &event, bool live)
{
	if (event.type != EV_DEATH)
		return;
	std::string name = Trim(event.target);
	std::string killer = Trim(event.source);
	if (!Timed(name) || killer.empty() || !OnOurSide(killer))  // "X has died." or a player killed by a mob
		return;
	const spawn_t *spawn = Spawn_Kill(&table, ZoneNow(), name, event.when);
	if (live && spawn)
		last_left.erase(Spawn_Key(spawn->zone, spawn->name));  // warnings start over
}

void Spawns_Frame ()
{
	time_t now = Log_Now();
	std::string zone = Str_Lower(ZoneNow());
	for (const auto &[key, spawn] : table.spawns)
	{
		long left;
		if (Str_Lower(spawn.zone) != zone || !Spawn_Left(spawn, now, &left))
			continue;
		auto before = last_left.find(key);
		if (before != last_left.end())
		{
			if (before->second > WARN_SECONDS && left <= WARN_SECONDS && left > 0)
				Say(spawn.name + " spawns in " + std::to_string(left) + " s", spawn.name + " soon");
			else if (before->second > 0 && left <= 0)
				Say(spawn.name + " is up", spawn.name + " is up");
		}
		last_left[key] = left;
	}
	if (table.dirty && !table_path.empty() && SDL_GetTicks() - saved_at > 5000)
	{
		Spawn_Save(&table, table_path);
		saved_at = SDL_GetTicks();
	}
}

void Spawns_Save ()
{
	if (table.dirty && !table_path.empty())
		Spawn_Save(&table, table_path);
}

std::vector<Multi_timer_t> Spawns_Timers ()
{
	std::vector<Multi_timer_t> bars;
	if (!cfg.spawn_bars)
		return bars;
	time_t now = Log_Now();
	uint64_t now_ms = SDL_GetTicks();
	std::string zone = Str_Lower(ZoneNow());
	for (const auto &[key, spawn] : table.spawns)
	{
		long left;
		if (Str_Lower(spawn.zone) != zone || !Spawn_Left(spawn, now, &left) || left < -SHOW_UP_SECONDS || left > spawn.respawn)
			continue;
		uint64_t end_ms = now_ms + (uint64_t)std::max(0L, left) * 1000;
		bars.push_back({ (left <= 0 ? "UP: " : "Spawn: ") + spawn.name, end_ms - (uint64_t)spawn.respawn * 1000, end_ms,
			(float)WARN_SECONDS });
	}
	std::sort(bars.begin(), bars.end(), [] (const Multi_timer_t &a, const Multi_timer_t &b)
		{ return a.end_ms < b.end_ms; });
	return bars;
}

// Log > Spawn timers...: every mob known, its respawn (typed or learned) and when it's up
void UI_SpawnsWindow (bool *open)
{
	ImGui::SetNextWindowSize(ImVec2(760, 420), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Spawn timers###spawns", open))
	{
		ImGui::End();
		return;
	}
	static bool this_zone = true;
	static std::string search;
	ImGui::Text("Zone: %s", ZoneNow().c_str());
	ImGui::SameLine(0, 20);
	ImGui::Checkbox("This zone only", &this_zone);
	ImGui::SameLine();
	ImGui::SetNextItemWidth(180);
	ImGui::InputTextWithHint("##search", "search names", &search);
	ImGui::Checkbox("Bars in the Alerts window", &cfg.spawn_bars);
	ImGui::SameLine();
	ImGui::Checkbox("Show when one is up", &cfg.spawn_text);
	ImGui::SameLine();
	ImGui::Checkbox("Say when one is up", &cfg.spawn_speak);
	ImGui::SameLine();
	ImGui::Checkbox("Time every mob (not just named)", &cfg.spawn_all);
	ImGui::TextDisabled("Respawns are learned from the shortest time between two kills. Type one in (6:40, 18, 1:02:00) to set it.");

	std::vector<std::pair<std::string, spawn_t *>> rows;
	std::string zone = Str_Lower(ZoneNow()), wanted = Str_Lower(search);
	// nothing killed here yet: show every zone rather than an empty list
	bool any_here = std::any_of(table.spawns.begin(), table.spawns.end(),
		[&] (const auto &entry)
		{ return Str_Lower(entry.second.zone) == zone; });
	bool only_here = this_zone && any_here;
	if (this_zone && !any_here)
		ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "No kills in %s yet: showing every zone.", ZoneNow().c_str());
	for (auto &[key, spawn] : table.spawns)
	{
		if (only_here && Str_Lower(spawn.zone) != zone)
			continue;
		if (!wanted.empty() && Str_Lower(spawn.name).find(wanted) == std::string::npos)
			continue;
		rows.push_back({ key, &spawn });
	}
	time_t now = Log_Now();
	// soonest up first, unknown respawns last
	std::sort(rows.begin(), rows.end(), [&] (const auto &a, const auto &b)
		{
		long	left_a, left_b;
		bool	known_a = Spawn_Left(*a.second, now, &left_a), known_b = Spawn_Left(*b.second, now, &left_b);
		if (known_a != known_b)
			return known_a;
		return known_a ? left_a < left_b : a.second->name < b.second->name; });

	std::string forget;
	ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable;
	if (ImGui::BeginTable("spawns", 7, flags))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 2.0f);
		ImGui::TableSetupColumn("Zone", ImGuiTableColumnFlags_WidthStretch, 1.4f);
		ImGui::TableSetupColumn("Respawn", ImGuiTableColumnFlags_WidthFixed, 90);
		ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 90);
		ImGui::TableSetupColumn("Last kill", ImGuiTableColumnFlags_WidthFixed, 120);
		ImGui::TableSetupColumn("Kills", ImGuiTableColumnFlags_WidthFixed, 45);
		ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 140);
		ImGui::TableHeadersRow();
		for (auto &[key, spawn] : rows)
		{
			ImGui::PushID(key.c_str());
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(spawn->name.c_str());
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%s", spawn->zone.c_str());

			// respawn: shows the learned or typed time; typing one sets it for good
			ImGui::TableNextColumn();
			std::string respawn_text = spawn->respawn ? Spawn_FormatTime(spawn->respawn) : "";
			ImGui::SetNextItemWidth(70);
			if (ImGui::InputTextWithHint("##respawn", "?", &respawn_text, ImGuiInputTextFlags_EnterReturnsTrue))
			{
				int seconds = Spawn_ParseTime(respawn_text);
				spawn->respawn = seconds;
				spawn->by_hand = seconds > 0;
				table.dirty = true;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(spawn->by_hand ? "Set by hand" : spawn->respawn ? "Learned from kills"
																				  : "Not known yet: kill it twice, or type a time");
			if (spawn->by_hand)
			{
				ImGui::SameLine(0, 2);
				ImGui::TextDisabled("*");
			}

			ImGui::TableNextColumn();
			long left;
			if (!Spawn_Left(*spawn, now, &left))
				ImGui::TextDisabled("--");
			else if (left <= 0)
				ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "UP");
			else
				ImGui::TextColored(left <= WARN_SECONDS ? ImVec4(1.0f, 0.8f, 0.3f, 1.0f) : ImVec4(1, 1, 1, 1), "%s", Spawn_FormatTime(left).c_str());

			ImGui::TableNextColumn();
			if (spawn->last_kill)
			{
				char when[32];
				tm date;
				gmtime_r(&spawn->last_kill, &date);
				strftime(when, sizeof(when), "%b %d %H:%M", &date);
				ImGui::TextDisabled("%s", when);
			}
			ImGui::TableNextColumn();
			ImGui::Text("%d", spawn->kills);
			ImGui::TableNextColumn();
			if (ImGui::SmallButton("killed now"))
			{
				spawn->last_kill = now;
				spawn->kills++;
				last_left.erase(key);
				table.dirty = true;
			}
			ImGui::SameLine();
			if (ImGui::SmallButton("forget"))
				forget = key;
			ImGui::PopID();
		}
		ImGui::EndTable();
	}
	if (!forget.empty())
	{
		table.spawns.erase(forget);
		last_left.erase(forget);
		table.dirty = true;
	}
	if (rows.empty())
		ImGui::TextDisabled("No kills yet.");
	ImGui::End();
}
