// report.cpp -- File > Raid night report: one night on one page.
//
// A night runs 6 am to 6 am (raids go past midnight). For the open log's
// lines that night: the loot, and who was in the raid when (from the raid's
// join and leave lines: times in and out, gaps when someone dropped and came
// back, linkdeads). Two more parts, off unless ticked: every named mob
// killed (zone, time, length, raid DPS, top three, deaths), and every player
// death and what killed them. Copy it as text for Discord, as a picture, or
// post it to a webhook (one message with a .txt file per part).

#include "app.h"
#include "files.h"
#include "imgui.h"
#include "imgui_stdlib.h"
#include "raid_roster.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <map>
#include <set>

bool report_window_open;
bool report_print_text;  // --report-text: print the newest night's text and quit (checks, docs)

namespace
{
const int NIGHT_STARTS = 6 * 3600;  // a night's day changes at 6 am

struct boss_t
{
	std::string name, zone;
	time_t start = 0;
	int seconds = 0;  // fighting time
	int span = 0;  // start to end, for what happened during it
	int64_t total = 0;
	std::string top;  // "Kaelith 924, Orrin 776, Selveth 738"
	int deaths = 0;
};

struct death_t
{
	time_t when = 0;
	std::string who, killer;
};

struct report_t
{
	std::string night;  // "2026-11-28"
	std::vector<boss_t> bosses;
	std::vector<death_t> deaths;
	std::vector<std::string> loot;  // "Brakka: Shadowed Blade (Overlord Vexxa)"
	std::vector<std::string> randoms;  // "21:04 0-100: Brakka 97, Velka 85"
	time_t from = 0, to = 0;  // the window the report covers
	bool by_hand = false;  // raid start or end set by hand
	time_t auto_from = 0, auto_to = 0;  // you in the raid, first join to last leave
	std::vector<attendee_t> roster;  // in the raid when, by first join
	std::map<std::string, int> kills_attended;  // name -> boss kills they were in
	int64_t damage = 0;
};

std::string NightOf (time_t when)
{
	time_t shifted = when - NIGHT_STARTS;
	tm date;
	char text[16];
	gmtime_r(&shifted, &date);
	strftime(text, sizeof(text), "%Y-%m-%d", &date);
	return text;
}

// eqlp: 12-hour clock, "7:30 PM" (riz: raiders read it that way; the log is 24-hour)
std::string Clock (time_t when)
{
	tm date;
	gmtime_r(&when, &date);
	int hours = date.tm_hour % 12 == 0 ? 12 : date.tm_hour % 12;
	char text[16];
	snprintf(text, sizeof(text), "%d:%02d %s", hours, date.tm_min, date.tm_hour < 12 ? "AM" : "PM");
	return text;
}

std::string Length (int seconds)
{
	char text[16];
	snprintf(text, sizeof(text), "%d:%02d", seconds / 60, seconds % 60);
	return text;
}

// "4:38" (hours) or "38m"
std::string Hours (int seconds)
{
	char text[16];
	if (seconds >= 3600)
		snprintf(text, sizeof(text), "%d:%02d", seconds / 3600, seconds / 60 % 60);
	else
		snprintf(text, sizeof(text), "%dm", seconds / 60);
	return text;
}

// "19:02-21:10, 21:25-end" for one person
std::string Spans (const attendee_t &person)
{
	std::string text;
	for (size_t i = 0; i < person.spans.size(); i++)
	{
		text += (i ? ", " : "") + Clock(person.spans[i].first) + "-";
		bool last = i + 1 == person.spans.size();
		text += last && person.still_in ? std::string("end") : Clock(person.spans[i].second);
	}
	return text;
}

// "LD 22:31, 23:05"
std::string Linkdeads (const attendee_t &person)
{
	std::string text;
	for (size_t i = 0; i < person.linkdead.size(); i++)
		text += (i ? ", " : "LD ") + Clock(person.linkdead[i]);
	return text;
}

std::vector<std::string> Nights (const session_t *session)
{
	std::set<std::string> nights;
	for (const fight_t &fight : session->log.done)
	{
		if (fight.killed)
			nights.insert(NightOf(fight.start));
	}
	const std::vector<roster_event_t> &events = Raid_Events();
	std::transform(events.begin(), events.end(), std::inserter(nights, nights.end()),
		[] (const roster_event_t &event)
		{ return NightOf(event.when); });
	return std::vector<std::string>(nights.rbegin(), nights.rend());  // newest first
}

// eqlp: raid start and end set by hand per night (an XP group before or after
// the raid stays out); 0 = automatic. Kept in raid_times.txt: night, from, to
std::map<std::string, std::pair<time_t, time_t>> raid_times;
bool raid_times_loaded;

std::string RaidTimesPath ()
{
	return Cfg_Dir() + "/raid_times.txt";
}

void LoadRaidTimes ()
{
	raid_times_loaded = true;
	FILE *file = fopen(RaidTimesPath().c_str(), "r");
	if (!file)
		return;
	char night[32];
	long long from, to;
	while (fscanf(file, "%31s %lld %lld", night, &from, &to) == 3)
		raid_times[night] = { (time_t)from, (time_t)to };
	fclose(file);
}

void SaveRaidTimes ()
{
	File_WriteAtomic(RaidTimesPath(), [] (FILE *file)
		{
		for (const auto &[night, times] : raid_times)
		{
			if (times.first || times.second)
				fprintf(file, "%s %lld %lld\n", night.c_str(), (long long)times.first, (long long)times.second);
		} });
}

time_t NightStart (const std::string &night)
{
	tm date = {};
	return strptime(night.c_str(), "%Y-%m-%d", &date) ? timegm(&date) + NIGHT_STARTS : 0;
}

// "7:30 PM", "7:30pm", "7pm" or "19:30" on that night (before 6 am is after
// midnight); 0 when it isn't a time
time_t ParseClock (const std::string &night, const std::string &text)
{
	int hours = 0, minutes = 0, used = 0;
	if (sscanf(text.c_str(), "%d:%d%n", &hours, &minutes, &used) != 2 && sscanf(text.c_str(), "%d%n", &hours, &used) != 1)
		return 0;
	std::string rest = text.substr(used);
	rest.erase(std::remove(rest.begin(), rest.end(), ' '), rest.end());
	std::transform(rest.begin(), rest.end(), rest.begin(), [] (unsigned char ch)
		{ return (char)std::tolower(ch); });
	bool am = rest == "am" || rest == "a", pm = rest == "pm" || rest == "p";
	if (!rest.empty() && !am && !pm)
		return 0;
	if (am || pm)
	{
		if (hours < 1 || hours > 12)
			return 0;
		hours = hours % 12 + (pm ? 12 : 0);
	}
	if (hours < 0 || hours > 23 || minutes < 0 || minutes > 59)
		return 0;
	time_t when = NightStart(night) - NIGHT_STARTS + hours * 3600 + minutes * 60;
	return hours * 3600 + minutes * 60 < NIGHT_STARTS ? when + 24 * 3600 : when;
}

// eqlp: raid roster dumps (/outputfile raidlist) from that night, added to
// the log's raid events: they name the people who were in the raid before
// you joined, who the log never sees join. The dumps sit in the EverQuest
// folder, one up from Logs.
std::vector<roster_event_t> EventsWithDumps (const session_t *session, time_t from, time_t to)
{
	std::vector<roster_event_t> events = Raid_Events();
	std::filesystem::path eq_dir = std::filesystem::path(session->path).parent_path().parent_path();
	std::error_code error;
	std::vector<std::pair<time_t, std::vector<std::string>>> dumps;
	for (const auto &entry : std::filesystem::directory_iterator(eq_dir, error))
	{
		std::string file_name = entry.path().filename().string();
		if (file_name.compare(0, 10, "RaidRoster") != 0 || entry.path().extension() != ".txt")
			continue;
		time_t when = 0;
		std::vector<std::string> names;
		std::string text = File_ReadAll(entry.path().string());
		if (Roster_ParseDump(file_name, text, &when, &names) && when >= from && when < to)
			dumps.push_back({ when, names });
	}
	std::sort(dumps.begin(), dumps.end());
	for (const auto &[when, names] : dumps)
		Roster_AddDump(&events, Log_Player(), when, names);
	return events;
}

void Build (const session_t *session, const std::string &night, report_t *report)
{
	*report = report_t();
	report->night = night;
	const record_store_t &store = session->log.records;
	std::map<std::string, int> &attended = report->kills_attended;
	time_t first = 0, last = 0;

	// the window: the whole night, or the raid times set by hand
	if (!raid_times_loaded)
		LoadRaidTimes();
	time_t night_start = NightStart(night);
	time_t from = night_start, to = night_start + 24 * 3600;
	auto set = raid_times.find(night);
	bool by_hand = set != raid_times.end() && (set->second.first || set->second.second);
	if (by_hand && set->second.first)
		from = set->second.first;
	if (by_hand && set->second.second)
		to = set->second.second;
	report->from = from;
	report->to = to;
	report->by_hand = by_hand;

	for (const fight_t &raw : session->log.done)
	{
		if (!raw.killed || raw.start < from || raw.start >= to || !Npc_IsNamed(raw.name))
			continue;
		fight_t fight = Fight_FoldPets(raw, session->log.pets);  // pets count for their owners, as on the meter
		if (!first || fight.start < first)
			first = fight.start;
		last = std::max(last, fight.end);
		boss_t boss = { fight.name, Zone_At(fight.start), fight.start, fight.Seconds(), (int)(fight.end - fight.start), 0, "", 0 };
		std::vector<meter_row_t> rows;
		Meter_Rows(fight, MODE_DAMAGE, &rows);
		for (size_t i = 0; i < rows.size(); i++)
		{
			boss.total += rows[i].total;
			attended[rows[i].name]++;
			if (i < 3)
				boss.top += (i ? ", " : "") + rows[i].name + " " + Fmt_Num(rows[i].per_second);
		}
		std::vector<meter_row_t> healers;
		Meter_Rows(fight, MODE_HEALING, &healers);
		for (const meter_row_t &healer : healers)
		{
			bool counted = std::any_of(rows.begin(), rows.end(), [&] (const meter_row_t &row)
				{ return row.name == healer.name; });
			if (!counted)
				attended[healer.name]++;
		}
		report->damage += boss.total;
		report->bosses.push_back(boss);
	}

	// every player death in the window (with a boss or not)
	if (night_start)
	{
		for (size_t index = store.First(from); index < store.events.size(); index++)
		{
			const event_record_t &record = store.events[index];
			if (record_store_t::Past(record, to))
				break;
			if (record.type != EV_DEATH || record.when < from || record.when >= to)
				continue;
			std::string who = store.Name(record.target);
			if (!Fight_IsPlayerName(who.c_str()))
				continue;
			report->deaths.push_back({ record.when, who, record.source ? store.Name(record.source) : "?" });
		}
		report->roster = Roster_Attendance(EventsWithDumps(session, night_start, night_start + 24 * 3600), from, to, session->last_log_time);
		// eqlp: raid loot only: what dropped while you were in the raid (the rest of the day is group loot)
		const attendee_t *you = nullptr;
		for (const attendee_t &person : report->roster)
		{
			if (person.name == Log_Player())
				you = &person;
		}
		if (you)
		{
			report->auto_from = you->spans.front().first;
			report->auto_to = you->spans.back().second;
		}
		// times set by hand: everything in them; else while you were in the raid (else the whole night)
		if (you && !by_hand)
		{
			for (const auto &[span_from, span_to] : you->spans)
			{
				std::vector<std::string> part = Loot_Between(span_from, span_to + 1, cfg.report_loot);
				report->loot.insert(report->loot.end(), part.begin(), part.end());
				std::vector<std::string> rolled = Rolls_Between(span_from, span_to + 1);
				report->randoms.insert(report->randoms.end(), rolled.begin(), rolled.end());
			}
		}
		else
		{
			report->loot = Loot_Between(from, to, cfg.report_loot);
			report->randoms = Rolls_Between(from, to);
		}
	}

	// each death goes to one kill: the biggest one going on then (pulls overlap)
	for (const death_t &death : report->deaths)
	{
		boss_t *during = nullptr;
		for (boss_t &boss : report->bosses)
		{
			bool going_on = death.when >= boss.start && death.when <= boss.start + boss.span + 5;
			if (going_on && (!during || boss.total > during->total))
				during = &boss;
		}
		if (during)
			during->deaths++;
	}
}

// the first line: night, raid window, counts
std::string Summary (const report_t &report)
{
	std::string text = "**Raid night " + report.night + "**" + (report.by_hand ? " (" + Clock(report.from) + "-" + Clock(report.to) + ")" : std::string()) + ": " + std::to_string(report.roster.size()) + " in the raid, " + std::to_string(report.loot.size()) + " loot";
	if (cfg.report_kills)
		text += ", " + std::to_string(report.bosses.size()) + " kills, " + Fmt_Num((double)report.damage) + " damage";
	if (cfg.report_deaths)
		text += ", " + std::to_string(report.deaths.size()) + " deaths";
	return text;
}

struct section_t
{
	std::string file;  // "loot" -> raid-<night>-loot.txt
	std::string title;  // its heading in the text
	std::string body;  // one "- " line each
};

// the report's parts, in order; kills, deaths and randoms only when ticked,
// empty parts left out. `markdown` bolds boss names (Discord text); the
// .txt files stay plain.
std::vector<section_t> Sections (const report_t &report, bool markdown)
{
	std::vector<section_t> sections;
	std::string bold = markdown ? "**" : "";
	if (cfg.report_kills && !report.bosses.empty())
	{
		section_t kills = { "kills", "Kills", "" };
		for (const boss_t &boss : report.bosses)
		{
			kills.body += "- " + Clock(boss.start) + " " + bold + boss.name + bold + (boss.zone.empty() ? "" : " (" + boss.zone + ")") + "  " + Length(boss.seconds) + ", " + Fmt_Num((double)boss.total / std::max(1, boss.seconds)) + " DPS";
			if (boss.deaths)
				kills.body += ", " + std::to_string(boss.deaths) + (boss.deaths == 1 ? " death" : " deaths");
			kills.body += "\n  top: " + boss.top + "\n";
		}
		sections.push_back(kills);
	}
	if (cfg.report_deaths && !report.deaths.empty())
	{
		section_t deaths = { "deaths", "Deaths", "" };
		for (const death_t &death : report.deaths)
			deaths.body += "- " + Clock(death.when) + " " + death.who + " (" + death.killer + ")\n";
		sections.push_back(deaths);
	}
	if (!report.loot.empty())
	{
		section_t loot = { "loot", "Loot", "" };
		for (const std::string &item : report.loot)
			loot.body += "- " + item + "\n";
		sections.push_back(loot);
	}
	if (cfg.report_randoms && !report.randoms.empty())
	{
		section_t randoms = { "randoms", "Randoms", "" };
		for (const std::string &line : report.randoms)
			randoms.body += "- " + line + "\n";
		sections.push_back(randoms);
	}
	if (!report.roster.empty())
	{
		section_t attendance = { "attendance", "Attendance (in-out, time in the raid)", "" };
		for (const attendee_t &person : report.roster)
		{
			attendance.body += "- " + person.name + " " + Spans(person) + " (" + Hours(person.seconds) + ")";
			std::string linkdead = Linkdeads(person);
			if (!linkdead.empty())
				attendance.body += ", " + linkdead;
			if (cfg.report_kills)
			{
				auto kills = report.kills_attended.find(person.name);
				attendance.body += ", " + std::to_string(kills == report.kills_attended.end() ? 0 : kills->second) + " kills";
			}
			attendance.body += "\n";
		}
		sections.push_back(attendance);
	}
	return sections;
}

// the report as Discord-ready text (markdown), for the clipboard
std::string AsText (const report_t &report)
{
	std::string text = Summary(report) + "\n";
	for (const section_t &section : Sections(report, true))
		text += "\n__" + section.title + "__\n" + section.body;
	return text;
}

// eqlp: one post, not a wall of messages: the summary line as the message,
// each part as its own .txt file (raid-2026-12-05-loot.txt, ...). Files sit
// in ~/.cache/eq-linux-parse until curl has sent them.
void PostAsFiles (const std::string &url, const report_t &report)
{
	const char *xdg = getenv("XDG_CACHE_HOME");
	const char *home = getenv("HOME");
	std::string dir = (xdg && *xdg ? std::string(xdg) : std::string(home ? home : ".") + "/.cache") + "/eq-linux-parse";
	std::error_code error;
	std::filesystem::create_directories(dir, error);
	std::vector<webhook_file_t> files;
	for (const section_t &section : Sections(report, false))
	{
		std::string name = "raid-" + report.night + "-" + section.file + ".txt";
		std::string path = dir + "/" + std::to_string(SDL_GetTicks()) + "-" + name;
		FILE *file = fopen(path.c_str(), "w");
		if (!file)
			continue;
		std::string text = "Raid night " + report.night + ": " + section.title + "\n\n" + section.body;
		fwrite(text.data(), 1, text.size(), file);
		fclose(file);
		files.push_back({ path, name, "text/plain" });
	}
	Webhook_PostFiles(url, Summary(report), files);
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
	static std::string night;
	static report_t report;
	static std::string built_for;
	static int built_opens = -1;
	static uint64_t built_at;
	static uint64_t copied_until;
	static std::string copied_what;

	std::vector<std::string> nights = Nights(session);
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
	// eqlp: raid start and end by hand: type a time, Enter; empty = automatic
	{
		if (!raid_times_loaded)
			LoadRaidTimes();
		static std::string from_text, to_text, texts_for;
		auto &times = raid_times[night];
		if (texts_for != night)
		{
			texts_for = night;
			from_text = times.first ? Clock(times.first) : "";
			to_text = times.second ? Clock(times.second) : "";
		}
		std::string from_hint = report.auto_from ? Clock(report.auto_from) + " (auto)" : "start";
		std::string to_hint = report.auto_to ? Clock(report.auto_to) + " (auto)" : "end";
		bool changed = false;
		ImGui::SameLine();
		ImGui::TextDisabled("Raid from");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(120);
		ImGui::InputTextWithHint("##raidfrom", from_hint.c_str(), &from_text);
		changed |= ImGui::IsItemDeactivatedAfterEdit();
		ImGui::SameLine();
		ImGui::TextDisabled("to");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(120);
		ImGui::InputTextWithHint("##raidto", to_hint.c_str(), &to_text);
		changed |= ImGui::IsItemDeactivatedAfterEdit();
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Times like 7:30 PM or 1:15 AM (after midnight counts as this night); 19:30 works too.\nEmpty: from the raid's own join and leave lines.");
		if (times.first || times.second)
		{
			ImGui::SameLine();
			if (ImGui::SmallButton("auto"))
			{
				from_text.clear();
				to_text.clear();
				changed = true;
			}
		}
		if (changed)
		{
			times = { ParseClock(night, from_text), ParseClock(night, to_text) };
			from_text = times.first ? Clock(times.first) : "";
			to_text = times.second ? Clock(times.second) : "";
			SaveRaidTimes();
			built_at = 0;  // rebuild now
		}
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

	if (ImGui::Button("Copy text"))
	{
		SDL_SetClipboardText(AsText(report).c_str());
		copied_until = SDL_GetTicks() + 2500;
		copied_what = "Copied, Discord formatting included";
	}
	ImGui::SameLine();
	if (ImGui::Button("Copy image"))
	{
		ImVec2 pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
		App_RequestImageCopy((int)pos.x, (int)pos.y, (int)size.x, (int)size.y);
		copied_until = SDL_GetTicks() + 2500;
		copied_what = "Copied this window as a picture";
	}
	ImGui::SameLine();
	ImGui::BeginDisabled(cfg.report_webhook.empty());
	if (ImGui::Button("Post"))
	{
		PostAsFiles(cfg.report_webhook, report);
		copied_until = SDL_GetTicks() + 2500;
		copied_what = "Posting to the webhook: one message, a .txt file per part";
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::SetNextItemWidth(-1);
	ImGui::InputTextWithHint("##webhook", "Discord webhook to post to (https://...)", &cfg.report_webhook);
	if (SDL_GetTicks() < copied_until)
		ImGui::TextColored(ImVec4(0.5f, 1.0f, 0.5f, 1.0f), "%s", copied_what.c_str());
	if (Webhook_Busy())
		ImGui::TextDisabled("Posting...");

	// eqlp: what the report shows (and copies and posts): pick the parts
	ImGui::TextDisabled("Show:");
	ImGui::SameLine();
	ImGui::Checkbox("Kills", &cfg.report_kills);
	ImGui::SameLine();
	ImGui::Checkbox("Deaths", &cfg.report_deaths);
	ImGui::SameLine();
	ImGui::Checkbox("Randoms", &cfg.report_randoms);
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("/random rolls, grouped by range, best first");
	ImGui::TextDisabled("Loot:");
	static const struct
	{
		const char *label;
		int bit;
		const char *help;
	} loot_kinds[] = {
		{ "Given", LOOT_GIVEN, "Handed out by the master looter" },
		{ "Raid targets", LOOT_NAMED, "Looted off a raid target's corpse (the built-in list, Classic through SoD)" },
		{ "Need/greed rolls", LOOT_ROLLED, "Won on an advanced loot roll (often trash)" },
		{ "Other", LOOT_OTHER, "Looted off anything else (trash)" },
	};
	for (const auto &kind : loot_kinds)
	{
		ImGui::SameLine();
		if (ImGui::CheckboxFlags(kind.label, &cfg.report_loot, kind.bit))
			built_at = 0;  // rebuild now
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", kind.help);
	}
	ImGui::Separator();
	ImGui::Text("%zu in the raid   %zu loot", report.roster.size(), report.loot.size());
	if (cfg.report_randoms)
	{
		ImGui::SameLine();
		ImGui::Text("  %zu randoms", report.randoms.size());
	}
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
		ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 62);
		ImGui::TableSetupColumn("Kill", ImGuiTableColumnFlags_WidthStretch, 1.6f);
		ImGui::TableSetupColumn("Length", ImGuiTableColumnFlags_WidthFixed, 50);
		ImGui::TableSetupColumn("DPS", ImGuiTableColumnFlags_WidthFixed, 55);
		ImGui::TableSetupColumn("Deaths", ImGuiTableColumnFlags_WidthFixed, 50);
		ImGui::TableSetupColumn("Top", ImGuiTableColumnFlags_WidthStretch, 2.2f);
		ImGui::TableHeadersRow();
		for (const boss_t &boss : report.bosses)
		{
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%s", Clock(boss.start).c_str());
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(boss.name.c_str());
			if (!boss.zone.empty())
			{
				ImGui::SameLine();
				ImGui::TextDisabled("%s", boss.zone.c_str());
			}
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(Length(boss.seconds).c_str());
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(Fmt_Num((double)boss.total / std::max(1, boss.seconds)));
			ImGui::TableNextColumn();
			if (boss.deaths)
				ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "%d", boss.deaths);
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(boss.top.c_str());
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
	if (cfg.report_randoms && !report.randoms.empty())
	{
		ImGui::SeparatorText("Randoms");
		for (const std::string &line : report.randoms)
			ImGui::BulletText("%s", line.c_str());
	}
	if (!report.roster.empty())
	{
		ImGui::SeparatorText("Attendance");
		ImGui::TextDisabled("Missing people who were in before you? Type /outputfile raidlist in game: the dump fills them in.");
		int columns = cfg.report_kills ? 5 : 4;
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
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(person.name.c_str());
				ImGui::TableNextColumn();
				// more than one span: they dropped out and came back
				if (person.spans.size() > 1)
					ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.35f, 1.0f), "%s", Spans(person).c_str());
				else
					ImGui::TextUnformatted(Spans(person).c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(Hours(person.seconds).c_str());
				ImGui::TableNextColumn();
				if (!person.linkdead.empty())
					ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "%s", Linkdeads(person).c_str() + 3);
				if (cfg.report_kills)
				{
					ImGui::TableNextColumn();
					auto kills = report.kills_attended.find(person.name);
					ImGui::Text("%d", kills == report.kills_attended.end() ? 0 : kills->second);
				}
			}
			ImGui::EndTable();
		}
	}
	if (report.roster.empty() && report.loot.empty() && report.randoms.empty())
		ImGui::TextDisabled("No raid or loot lines that night in the open log.");
	ImGui::EndChild();
	ImGui::End();
}
