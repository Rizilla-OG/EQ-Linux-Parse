// ui_exp.cpp -- Log > Experience: exp and AA rates (src/exp_track.cpp), and
// an optional line under the overlay's title ("AA 2.1/h  next ~12m").
// Live lines and the backlog both count; a session starts after 30 minutes
// away from the keyboard, or with Reset.

#include "app.h"
#include "exp_track.h"
#include "imgui.h"

#include <cmath>

bool exp_window_open;

namespace
{
exp_tracker_t tracker;

std::string Minutes (double minutes)
{
	char text[32];
	if (minutes >= 60)
		snprintf(text, sizeof(text), "%dh %02dm", (int)(minutes / 60), (int)fmod(minutes, 60));
	else
		snprintf(text, sizeof(text), "%dm", (int)std::lround(minutes));
	return text;
}
}

void Exp_OnLine (const char *line, int len, time_t when)
{
	if (len > 27)
		Exp_Line(&tracker, line + 27, len - 27, when);
}

void Exp_Clear ()
{
	tracker = exp_tracker_t();
}

time_t Exp_Session (double *hours)
{
	*hours = Exp_Stats(tracker, Log_Now()).hours;
	return tracker.session_start;
}

// "AA 2.1/h  next ~12m  84 kills/h"; "" before anything is known
std::string Exp_OverlayLine ()
{
	exp_stats_t stats = Exp_Stats(tracker, Log_Now());
	if ((!stats.gains && !stats.aa) || stats.away)
		return "";
	char text[128];
	if (stats.minutes_per_aa > 0)
		snprintf(text, sizeof(text), "AA %.1f/h  next ~%s  %.0f kills/h", stats.aa_per_hour,
			stats.next_aa_in > 0 ? Minutes(stats.next_aa_in / 60.0).c_str() : "now", stats.gains_per_hour);
	else
		snprintf(text, sizeof(text), "AA %d  %.0f kills/h", stats.aa, stats.gains_per_hour);
	return text;
}

void UI_ExpWindow (bool *open)
{
	ImGui::SetNextWindowSize(ImVec2(420, 0), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Experience###experience", open, ImGuiWindowFlags_AlwaysAutoResize))
	{
		ImGui::End();
		return;
	}
	exp_stats_t stats = Exp_Stats(tracker, Log_Now());
	ImGui::TextDisabled(stats.away ? "Last session (no log lines for 30 minutes)." : "This session: since 30 minutes away, or Reset.");
	if (ImGui::BeginTable("exp", 2, ImGuiTableFlags_RowBg))
	{
		auto row = [] (const char *label, const std::string &value)
		{
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%s", label);
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(value.c_str());
		};
		char text[64];
		row("Played", Minutes(stats.hours * 60));
		snprintf(text, sizeof(text), "%d  (%.0f an hour)", stats.gains, stats.gains_per_hour);
		row("Kills with exp", text);
		if (stats.percent_shown)
		{
			snprintf(text, sizeof(text), "%.3f%%  (from %d of %d that showed it)", stats.percent, stats.percent_shown, stats.gains);
			row("Exp gained", text);
		}
		snprintf(text, sizeof(text), "%d  (%.1f an hour)", stats.aa, stats.aa_per_hour);
		row("AA points", text);
		if (stats.minutes_per_aa > 0)
		{
			row("Time per AA", Minutes(stats.minutes_per_aa));
			if (!stats.away)
				row("Next AA", stats.next_aa_in > 0 ? "in about " + Minutes(stats.next_aa_in / 60.0) : std::string("any time now"));
		}
		if (tracker.aa_banked >= 0)
			row("Unspent AA", std::to_string(tracker.aa_banked));
		if (stats.levels)
			row("Levels", std::to_string(stats.levels));
		const std::string coin = Coin_SessionText(tracker.session_start, stats.hours);
		if (!coin.empty())
			row("Coin", coin);
		ImGui::EndTable();
	}
	if (ImGui::Button("Reset"))
		Exp_Reset(&tracker, Log_Now());
	ImGui::SameLine();
	ImGui::Checkbox("Show on the overlay", &cfg.exp_overlay);
	ImGui::End();
}
