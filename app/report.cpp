// report.cpp -- File > Raid night report: one night on one page.
//
// A night runs 6 am to 6 am (raids go past midnight). For the open log's
// lines that night: the loot, and who was in the raid when (from the raid's
// join and leave lines: times in and out, gaps when someone dropped and came
// back, linkdeads). Two more parts, off unless ticked: every named mob
// killed (zone, time, length, raid DPS, top three, deaths), and every player
// death and what killed them. Copy it as text for Discord, as a picture, or
// post it to a webhook.

#include "app.h"
#include "files.h"
#include "imgui.h"
#include "imgui_stdlib.h"
#include "raid_roster.h"

#include <algorithm>
#include <map>
#include <set>

bool	report_window_open;
bool	report_print_text;			// --report-text: print the newest night's text and quit (checks, docs)

namespace
{
const int	NIGHT_STARTS = 6 * 3600;		// a night's day changes at 6 am

struct boss_t
{
	std::string	name, zone;
	time_t		start;
	int			seconds;		// fighting time
	int			span;			// start to end, for what happened during it
	int64_t		total;
	std::string	top;			// "Kaelith 924, Orrin 776, Selveth 738"
	int			deaths;
};

struct death_t
{
	time_t		when;
	std::string	who, killer;
};

struct report_t
{
	std::string					night;		// "2026-11-28"
	std::vector<boss_t>			bosses;
	std::vector<death_t>		deaths;
	std::vector<std::string>	loot;		// "Brakka: Shadowed Blade (Overlord Vexxa)"
	std::vector<attendee_t>		roster;		// in the raid when, by first join
	std::map<std::string, int>	kills_attended;		// name -> boss kills they were in
	int64_t						damage;
};

std::string NightOf (time_t when)
{
	time_t	shifted = when - NIGHT_STARTS;
	tm		date;
	char	text[16];
	gmtime_r(&shifted, &date);
	strftime(text, sizeof(text), "%Y-%m-%d", &date);
	return text;
}

std::string Clock (time_t when)
{
	tm		date;
	char	text[16];
	gmtime_r(&when, &date);
	strftime(text, sizeof(text), "%H:%M", &date);
	return text;
}

std::string Length (int seconds)
{
	char	text[16];
	snprintf(text, sizeof(text), "%d:%02d", seconds / 60, seconds % 60);
	return text;
}

// "4:38" (hours) or "38m"
std::string Hours (int seconds)
{
	char	text[16];
	if (seconds >= 3600)
		snprintf(text, sizeof(text), "%d:%02d", seconds / 3600, seconds / 60 % 60);
	else
		snprintf(text, sizeof(text), "%dm", seconds / 60);
	return text;
}

// "19:02-21:10, 21:25-end" for one person
std::string Spans (const attendee_t &person)
{
	std::string	text;
	for (size_t i = 0; i < person.spans.size(); i++)
	{
		text += (i ? ", " : "") + Clock(person.spans[i].first) + "-";
		bool	last = i + 1 == person.spans.size();
		text += last && person.still_in ? std::string("end") : Clock(person.spans[i].second);
	}
	return text;
}

// "LD 22:31, 23:05"
std::string Linkdeads (const attendee_t &person)
{
	std::string	text;
	for (size_t i = 0; i < person.linkdead.size(); i++)
		text += (i ? ", " : "LD ") + Clock(person.linkdead[i]);
	return text;
}

std::vector<std::string> Nights (const session_t *session)
{
	std::set<std::string>	nights;
	for (const fight_t &fight : session->log.done)
	{
		if (fight.killed)
			nights.insert(NightOf(fight.start));
	}
	for (const roster_event_t &event : Raid_Events())
		nights.insert(NightOf(event.when));
	return std::vector<std::string>(nights.rbegin(), nights.rend());		// newest first
}

void Build (const session_t *session, const std::string &night, report_t *report)
{
	*report = report_t();
	report->night = night;
	const record_store_t	&store = session->log.records;
	std::map<std::string, int>	&attended = report->kills_attended;
	time_t	first = 0, last = 0;

	for (const fight_t &raw : session->log.done)
	{
		if (!raw.killed || NightOf(raw.start) != night || !Npc_IsNamed(raw.name))
			continue;
		fight_t	fight = Fight_FoldPets(raw, session->log.pets);		// pets count for their owners, as on the meter
		if (!first || fight.start < first)
			first = fight.start;
		last = std::max(last, fight.end);
		boss_t	boss = { fight.name, Zone_At(fight.start), fight.start, fight.Seconds(), (int)(fight.end - fight.start), 0, "", 0 };
		std::vector<meter_row_t>	rows;
		Meter_Rows(fight, MODE_DAMAGE, &rows);
		for (size_t i = 0; i < rows.size(); i++)
		{
			boss.total += rows[i].total;
			attended[rows[i].name]++;
			if (i < 3)
				boss.top += (i ? ", " : "") + rows[i].name + " " + Fmt_Num(rows[i].per_second);
		}
		std::vector<meter_row_t>	healers;
		Meter_Rows(fight, MODE_HEALING, &healers);
		for (const meter_row_t &healer : healers)
		{
			bool	counted = std::any_of(rows.begin(), rows.end(), [&](const meter_row_t &row) { return row.name == healer.name; });
			if (!counted)
				attended[healer.name]++;
		}
		report->damage += boss.total;
		report->bosses.push_back(boss);
	}

	// every player death that night (with a boss or not)
	time_t	night_start = 0;
	{
		tm	date = {};
		if (strptime(night.c_str(), "%Y-%m-%d", &date))
			night_start = timegm(&date) + NIGHT_STARTS;
	}
	if (night_start)
	{
		for (size_t index = store.First(night_start); index < store.events.size(); index++)
		{
			const event_record_t	&record = store.events[index];
			if (record_store_t::Past(record, night_start + 24 * 3600))
				break;
			if (record.type != EV_DEATH || record.when < night_start || record.when >= night_start + 24 * 3600)
				continue;
			std::string	who = store.Name(record.target);
			if (!Fight_IsPlayerName(who.c_str()))
				continue;
			report->deaths.push_back({ record.when, who, record.source ? store.Name(record.source) : "?" });
		}
		report->roster = Roster_Attendance(Raid_Events(), night_start, night_start + 24 * 3600, session->last_log_time);
		// eqlp: raid loot only: what dropped while you were in the raid (the rest of the day is group loot)
		const attendee_t	*you = nullptr;
		for (const attendee_t &person : report->roster)
		{
			if (person.name == Log_Player())
				you = &person;
		}
		if (you)
		{
			for (const auto &[from, to] : you->spans)
			{
				std::vector<std::string>	part = Loot_Between(from, to + 1, cfg.report_loot);
				report->loot.insert(report->loot.end(), part.begin(), part.end());
			}
		}
		else
			report->loot = Loot_Between(night_start, night_start + 24 * 3600, cfg.report_loot);
	}

	// each death goes to one kill: the biggest one going on then (pulls overlap)
	for (const death_t &death : report->deaths)
	{
		boss_t	*during = nullptr;
		for (boss_t &boss : report->bosses)
		{
			bool	going_on = death.when >= boss.start && death.when <= boss.start + boss.span + 5;
			if (going_on && (!during || boss.total > during->total))
				during = &boss;
		}
		if (during)
			during->deaths++;
	}
}

// the report as Discord-ready text (markdown); kills and deaths only when ticked
std::string AsText (const report_t &report)
{
	std::string	text = "**Raid night " + report.night + "**: " + std::to_string(report.roster.size()) + " in the raid, "
		+ std::to_string(report.loot.size()) + " loot";
	if (cfg.report_kills)
		text += ", " + std::to_string(report.bosses.size()) + " kills, " + Fmt_Num((double)report.damage) + " damage";
	if (cfg.report_deaths)
		text += ", " + std::to_string(report.deaths.size()) + " deaths";
	text += "\n";
	if (cfg.report_kills && !report.bosses.empty())
	{
		text += "\n__Kills__\n";
		for (const boss_t &boss : report.bosses)
		{
			text += "- " + Clock(boss.start) + " **" + boss.name + "**" + (boss.zone.empty() ? "" : " (" + boss.zone + ")") + "  "
				+ Length(boss.seconds) + ", " + Fmt_Num((double)boss.total / std::max(1, boss.seconds)) + " DPS";
			if (boss.deaths)
				text += ", " + std::to_string(boss.deaths) + (boss.deaths == 1 ? " death" : " deaths");
			text += "\n  top: " + boss.top + "\n";
		}
	}
	if (cfg.report_deaths && !report.deaths.empty())
	{
		text += "\n__Deaths__\n";
		for (const death_t &death : report.deaths)
			text += "- " + Clock(death.when) + " " + death.who + " (" + death.killer + ")\n";
	}
	if (!report.loot.empty())
	{
		text += "\n__Loot__\n";
		for (const std::string &item : report.loot)
			text += "- " + item + "\n";
	}
	if (!report.roster.empty())
	{
		text += "\n__Attendance__ (in-out, time in the raid)\n";
		for (const attendee_t &person : report.roster)
		{
			text += "- " + person.name + " " + Spans(person) + " (" + Hours(person.seconds) + ")";
			std::string	linkdead = Linkdeads(person);
			if (!linkdead.empty())
				text += ", " + linkdead;
			if (cfg.report_kills)
			{
				auto	kills = report.kills_attended.find(person.name);
				text += ", " + std::to_string(kills == report.kills_attended.end() ? 0 : kills->second) + " kills";
			}
			text += "\n";
		}
	}
	return text;
}

// webhook posts take 2000 characters: split at line ends, sent in order
void PostInParts (const std::string &url, const std::string &text)
{
	std::vector<std::string>	parts;
	size_t	start = 0;
	while (start < text.size())
	{
		size_t	end = std::min(text.size(), start + 1900);
		if (end < text.size())
		{
			size_t	line_end = text.rfind('\n', end);
			if (line_end != std::string::npos && line_end > start)
				end = line_end + 1;
		}
		parts.push_back(text.substr(start, end - start));
		start = end;
	}
	Webhook_PostInOrder(url, parts);
}
}

void UI_ReportWindow (const session_t *session, bool *open)
{
	ImGui::SetNextWindowSize(ImVec2(720, 560), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Raid night report###report", open))
	{
		ImGui::End();
		return;
	}
	static std::string	night;
	static report_t		report;
	static std::string	built_for;
	static int			built_opens = -1;
	static uint64_t		built_at;
	static uint64_t		copied_until;
	static std::string	copied_what;

	std::vector<std::string>	nights = Nights(session);
	if ((night.empty() || std::find(nights.begin(), nights.end(), night) == nights.end()) && !nights.empty())
		night = nights[0];
	ImGui::SetNextItemWidth(160);
	if (ImGui::BeginCombo("Night", night.empty() ? "(no kills yet)" : night.c_str()))
	{
		for (const std::string &one : nights)
		{
			if (ImGui::Selectable(one.c_str(), one == night))
				night = one;
		}
		ImGui::EndCombo();
	}
	// rebuilt when the night or the log changes, at most every 5 s while it grows
	if (night != built_for || built_opens != session->opens || SDL_GetTicks() - built_at > 5000)
	{
		Build(session, night, &report);
		if (report_print_text)
		{
			fputs(AsText(report).c_str(), stdout);
			fflush(stdout);
			report_print_text = false;
		}
		built_for = night;
		built_opens = session->opens;
		built_at = SDL_GetTicks();
	}

	ImGui::SameLine();
	if (ImGui::Button("Copy text"))
	{
		SDL_SetClipboardText(AsText(report).c_str());
		copied_until = SDL_GetTicks() + 2500;
		copied_what = "Copied, Discord formatting included";
	}
	ImGui::SameLine();
	if (ImGui::Button("Copy image"))
	{
		ImVec2	pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
		App_RequestImageCopy((int)pos.x, (int)pos.y, (int)size.x, (int)size.y);
		copied_until = SDL_GetTicks() + 2500;
		copied_what = "Copied this window as a picture";
	}
	ImGui::SameLine();
	ImGui::BeginDisabled(cfg.report_webhook.empty());
	if (ImGui::Button("Post"))
	{
		PostInParts(cfg.report_webhook, AsText(report));
		copied_until = SDL_GetTicks() + 2500;
		copied_what = "Posting to the webhook, part by part";
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::SetNextItemWidth(-1);
	ImGui::InputTextWithHint("##webhook", "Discord webhook to post to (https://...)", &cfg.report_webhook);
	if (SDL_GetTicks() < copied_until)
		ImGui::TextColored(ImVec4(0.5f, 1.0f, 0.5f, 1.0f), "%s", copied_what.c_str());
	if (Webhook_Waiting())
		ImGui::TextDisabled("Posting: %zu parts to go", Webhook_Waiting());

	// eqlp: kills and deaths are extra parts; loot and attendance are the report
	ImGui::Checkbox("Kills", &cfg.report_kills);
	ImGui::SameLine();
	ImGui::Checkbox("Deaths", &cfg.report_deaths);
	ImGui::SameLine();
	static const char *const	loot_kinds[] = { "Loot: given only", "Loot: given + named mobs", "Loot: everything" };
	ImGui::SetNextItemWidth(200);
	if (ImGui::Combo("##loot", &cfg.report_loot, loot_kinds, 3))
		built_at = 0;		// rebuild now
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Given: handed out by the master looter. Named mobs: looted off a named mob's corpse.\n"
			"Everything: all loot while you were in the raid, trash too.");
	ImGui::SameLine();
	ImGui::TextDisabled("(also in the copied and posted text)");
	ImGui::Separator();
	ImGui::Text("%zu in the raid   %zu loot", report.roster.size(), report.loot.size());
	if (cfg.report_kills)
	{
		ImGui::SameLine();
		ImGui::Text("  %zu kills   %s damage", report.bosses.size(), Fmt_Num((double)report.damage));
	}
	if (cfg.report_deaths)
	{
		ImGui::SameLine();
		ImGui::Text("  %zu deaths", report.deaths.size());
	}
	ImGui::BeginChild("report", ImVec2(0, 0));
	if (cfg.report_kills && !report.bosses.empty() && ImGui::BeginTable("bosses", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV))
	{
		ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 45);
		ImGui::TableSetupColumn("Kill", ImGuiTableColumnFlags_WidthStretch, 1.6f);
		ImGui::TableSetupColumn("Length", ImGuiTableColumnFlags_WidthFixed, 50);
		ImGui::TableSetupColumn("DPS", ImGuiTableColumnFlags_WidthFixed, 55);
		ImGui::TableSetupColumn("Deaths", ImGuiTableColumnFlags_WidthFixed, 50);
		ImGui::TableSetupColumn("Top", ImGuiTableColumnFlags_WidthStretch, 2.2f);
		ImGui::TableHeadersRow();
		for (const boss_t &boss : report.bosses)
		{
			ImGui::TableNextRow();
			ImGui::TableNextColumn();	ImGui::TextDisabled("%s", Clock(boss.start).c_str());
			ImGui::TableNextColumn();	ImGui::TextUnformatted(boss.name.c_str());
			if (!boss.zone.empty())
			{
				ImGui::SameLine();
				ImGui::TextDisabled("%s", boss.zone.c_str());
			}
			ImGui::TableNextColumn();	ImGui::TextUnformatted(Length(boss.seconds).c_str());
			ImGui::TableNextColumn();	ImGui::TextUnformatted(Fmt_Num((double)boss.total / std::max(1, boss.seconds)));
			ImGui::TableNextColumn();
			if (boss.deaths)
				ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "%d", boss.deaths);
			ImGui::TableNextColumn();	ImGui::TextUnformatted(boss.top.c_str());
		}
		ImGui::EndTable();
	}
	if (cfg.report_deaths && !report.deaths.empty())
	{
		ImGui::SeparatorText("Deaths");
		for (const death_t &death : report.deaths)
			ImGui::BulletText("%s  %s  (%s)", Clock(death.when).c_str(), death.who.c_str(), death.killer.c_str());
	}
	if (!report.loot.empty())
	{
		ImGui::SeparatorText("Loot");
		for (const std::string &item : report.loot)
			ImGui::BulletText("%s", item.c_str());
	}
	if (!report.roster.empty())
	{
		ImGui::SeparatorText("Attendance");
		int	columns = cfg.report_kills ? 5 : 4;
		if (ImGui::BeginTable("roster", columns, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV))
		{
			ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 1.0f);
			ImGui::TableSetupColumn("In the raid", ImGuiTableColumnFlags_WidthStretch, 2.2f);
			ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 50);
			ImGui::TableSetupColumn("Linkdead", ImGuiTableColumnFlags_WidthStretch, 0.9f);
			if (cfg.report_kills)
				ImGui::TableSetupColumn("Kills", ImGuiTableColumnFlags_WidthFixed, 40);
			ImGui::TableHeadersRow();
			for (const attendee_t &person : report.roster)
			{
				ImGui::TableNextRow();
				ImGui::TableNextColumn();	ImGui::TextUnformatted(person.name.c_str());
				ImGui::TableNextColumn();
				// more than one span: they dropped out and came back
				if (person.spans.size() > 1)
					ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.35f, 1.0f), "%s", Spans(person).c_str());
				else
					ImGui::TextUnformatted(Spans(person).c_str());
				ImGui::TableNextColumn();	ImGui::TextUnformatted(Hours(person.seconds).c_str());
				ImGui::TableNextColumn();
				if (!person.linkdead.empty())
					ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "%s", Linkdeads(person).c_str() + 3);
				if (cfg.report_kills)
				{
					ImGui::TableNextColumn();
					auto	kills = report.kills_attended.find(person.name);
					ImGui::Text("%d", kills == report.kills_attended.end() ? 0 : kills->second);
				}
			}
			ImGui::EndTable();
		}
	}
	if (report.roster.empty() && report.loot.empty())
		ImGui::TextDisabled("No raid or loot lines that night in the open log.");
	ImGui::EndChild();
	ImGui::End();
}
