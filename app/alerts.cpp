// alerts.cpp -- glue between the trigger engine and the screen and speakers,
// and the alerts overlay window.
//
// New log lines go to the engine as they arrive. Once a frame the engine's
// new alerts are spoken, played and put on screen, and timers are ticked.
// The alerts overlay shows text alerts (fading out) above the timer bars.

#include "app.h"
#include "buff_triggers.h"
#include "imgui.h"
#include "imgui_stdlib.h"
#include "raid_roster.h"
#include "speech.h"
#include "trigger.h"

#include <algorithm>
#include <deque>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

trigger_engine_t trigger_engine;
std::string current_zone;
std::string current_log;
std::vector<shown_alert_t> shown_alerts;

namespace
{
std::string TriggersPath ()
{
	return Cfg_Dir() + "/triggers.txt";
}

// a starter set so the window isn't empty on first run
void DefaultTriggers (std::vector<trigger_t> *triggers)
{
	trigger_t tell;
	tell.name = "Tell";
	tell.group = "General";
	tell.pattern = "{S} tells you, '{S1}'";
	tell.display = "Tell from {S}: {S1}";
	tell.speak = "Tell from {S}";
	triggers->push_back(tell);

	trigger_t died;
	died.name = "I died";
	died.group = "General";
	died.pattern = "You have been slain by {S}!";
	died.display = "Slain by {S}";
	died.speak = "You died";
	died.priority = 1;
	triggers->push_back(died);

	trigger_t mez;
	mez.name = "Mez timer";
	mez.group = "Example";
	mez.enabled = false;
	mez.pattern = "{S} has been mesmerized.";
	mez.speak = "{S} mezzed";
	mez.timer_seconds = 24;
	mez.timer_name = "Mez: {S}";
	mez.warning_seconds = 5;
	mez.warning_speak = "mez fading on {S}";
	mez.end_display = "MEZ OFF {S}";
	mez.end_speak = "mez off {S}";
	mez.end_early.push_back({ "{S} has died.", false });
	triggers->push_back(mez);
}
}

void Alerts_Init ()
{
	if (!Trig_Load(&trigger_engine.triggers, TriggersPath().c_str()))
	{
		DefaultTriggers(&trigger_engine.triggers);
		Trig_Save(trigger_engine.triggers, TriggersPath().c_str());
	}
	// eqlp: buff timers became triggers (as in EQLogParser): once, the old built-in choices turn into them
	if (!cfg.buffs_are_triggers && Buffs_Ready())
	{
		if (BuffTriggers_FromOldChoices(&trigger_engine.triggers) > 0)
			Trig_Save(trigger_engine.triggers, TriggersPath().c_str());
		cfg.buffs_are_triggers = true;
		Cfg_Save();
	}
	if (BuffTriggers_KeepCasts(&trigger_engine.triggers))
		Trig_Save(trigger_engine.triggers, TriggersPath().c_str());
	trigger_engine.player = Log_Player();
	Trig_Compile(&trigger_engine);
	Speech_Start();
	if (!Speech_Problem().empty())
		fprintf(stderr, "speech: %s\n", Speech_Problem().c_str());
}

// eqlp: melee range coach. Three "too far away" (or "cannot see your
// target") in 6 s means you're out of reach for real, not one swing off:
// say so, at most every 15 s per kind.
void RangeCoach (const log_event_t &event, uint64_t now_ms)
{
	const uint64_t WINDOW_MS = 6000, QUIET_MS = 15000;
	const int FAILS_TO_SPEAK = 3;
	static std::deque<uint64_t> fails[2];  // ATTACK_TOO_FAR, ATTACK_NO_SIGHT
	static uint64_t said_at[2];
	if (!cfg.range_coach || event.miss > ATTACK_NO_SIGHT)
		return;
	std::deque<uint64_t> &recent = fails[event.miss];
	recent.push_back(now_ms);
	while (!recent.empty() && now_ms - recent.front() > WINDOW_MS)
		recent.pop_front();
	if ((int)recent.size() < FAILS_TO_SPEAK || (said_at[event.miss] && now_ms - said_at[event.miss] < QUIET_MS))
		return;
	said_at[event.miss] = now_ms;
	recent.clear();
	if (event.miss == ATTACK_TOO_FAR)
		Alerts_Test("Too far: get closer", "too far", "", 2);
	else
		Alerts_Test("Can't see your target", "can't see", "", 2);
}

void Alerts_Shutdown ()
{
	Buffs_Save();
	Class_Save();
	Speech_Stop();
	Trig_Free(&trigger_engine);
}

void Alerts_SetPlayer (const char *name)
{
	if (trigger_engine.player == name)
		return;
	trigger_engine.player = name;
	Trig_Compile(&trigger_engine);
}

void Alerts_SaveTriggers ()
{
	BuffTriggers_KeepCasts(&trigger_engine.triggers);
	Trig_Save(trigger_engine.triggers, TriggersPath().c_str());
	Trig_Compile(&trigger_engine);
	Multi_Recompile();
}

// zones entered, in log order, for Zone_At
std::vector<std::pair<time_t, std::string>> zone_history;

std::string Zone_At (time_t when)
{
	auto after = std::upper_bound(zone_history.begin(), zone_history.end(), when,
		[] (time_t at, const std::pair<time_t, std::string> &entry)
		{ return at < entry.first; });
	return after == zone_history.begin() ? std::string() : std::prev(after)->second;
}

// raid joins, leaves and linkdeads, in log order, for the night report
std::vector<roster_event_t> raid_events;
time_t raid_last_line;  // the line before, to see you were away

const std::vector<roster_event_t> &Raid_Events ()
{
	return raid_events;
}

void Zone_Clear ()
{
	zone_history.clear();
	raid_events.clear();
	raid_last_line = 0;
}

// eqlp: buffs already up when the log opens. Triggers only fire on live lines, so once the backlog is read,
// the log's last hours go through a copy of the Buffs triggers on log time, and the bars still running move to
// the real engine with the time they have left. Text and speech from the old lines are dropped.
namespace
{
const time_t BACKLOG_BUFF_SECONDS = 4 * 3600;  // longer than the buffs worth a bar
int buffs_replayed_opens = 0;  // app_session.opens last replayed

// the stamp of the first whole line at or after `offset` (0 at the end of the file); *line_start = where it starts
time_t StampAfter (FILE *file, long long offset, long long *line_start)
{
	fseeko(file, offset, SEEK_SET);
	if (offset > 0)
	{
		int c;
		while ((c = fgetc(file)) != EOF && c != '\n')
		{
		}
	}
	*line_start = ftello(file);
	char head[40];
	if (!fgets(head, sizeof(head), file))
		return 0;
	return Log_ParseStamp(head, (int)strlen(head));
}

// the newest stamp in the file's last 64 KB
time_t LastStamp (FILE *file, long long size)
{
	static char tail[65536];
	long long from = std::max(0LL, size - (long long)sizeof(tail));
	fseeko(file, from, SEEK_SET);
	size_t got = fread(tail, 1, sizeof(tail), file);
	time_t last = 0;
	for (size_t at = 0; at < got; at++)
	{
		if (tail[at] == '[' && (at == 0 || tail[at - 1] == '\n'))
		{
			time_t when = Log_ParseStamp(tail + at, (int)(got - at));
			last = when ? when : last;
		}
	}
	return last;
}

void ReplayBuffs (uint64_t now_ms)
{
	trigger_engine_t engine;
	for (const trigger_t &trigger : trigger_engine.triggers)
	{
		if (trigger.enabled && (trigger.group == BUFF_GROUP_ON_YOU || trigger.group == BUFF_GROUP_ON_OTHERS || trigger.group == BUFF_GROUP_CASTS))
			engine.triggers.push_back(trigger);
	}
	FILE *file = engine.triggers.empty() ? nullptr : fopen(app_session.path.c_str(), "rb");
	if (!file)
		return;
	fseeko(file, 0, SEEK_END);
	long long size = ftello(file);
	time_t last = LastStamp(file, size);
	if (!last)
	{
		fclose(file);
		return;
	}
	// eqlp: jump to the first line of the last hours (stamps only grow, so halve the file), then stream from there
	time_t from_time = last - BACKLOG_BUFF_SECONDS;
	long long low = 0, high = size, line_start = 0;
	while (high - low > 4096)
	{
		long long mid = low + (high - low) / 2;
		time_t when = StampAfter(file, mid, &line_start);
		if (when && when < from_time)
			low = mid;
		else
			high = mid;
	}
	StampAfter(file, low, &line_start);
	fseeko(file, line_start, SEEK_SET);

	engine.player = trigger_engine.player;
	Trig_Compile(&engine);
	char *line = nullptr;
	size_t capacity = 0;
	ssize_t got;
	while ((got = getline(&line, &capacity, file)) > 0)
	{
		int len = (int)got;
		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
			line[--len] = 0;
		time_t when = Log_ParseStamp(line, len);
		if (!when || when < from_time)
			continue;
		uint64_t log_ms = (uint64_t)when * 1000;
		Trig_Line(&engine, line, len, log_ms);
		Trig_Tick(&engine, log_ms);
		engine.alerts.clear();
		engine.webhooks.clear();
	}
	free(line);
	fclose(file);

	uint64_t last_ms = (uint64_t)last * 1000;
	for (const live_timer_t &timer : engine.timers)
	{
		if (timer.end_ms <= last_ms)
			continue;
		int id = engine.triggers[timer.trigger].id;
		auto into = std::find_if(trigger_engine.triggers.begin(), trigger_engine.triggers.end(), [id] (const trigger_t &trigger)
			{ return trigger.id == id; });
		if (into == trigger_engine.triggers.end())
			continue;
		live_timer_t moved = timer;
		moved.trigger = (int)(into - trigger_engine.triggers.begin());
		moved.start_ms = now_ms - std::min(now_ms, last_ms - timer.start_ms);
		moved.end_ms = now_ms + (timer.end_ms - last_ms);
		trigger_engine.timers.push_back(moved);
	}
	Trig_Free(&engine);
}
}

void Alerts_OnLine (const char *line, int len, bool live, const log_event_t *event, void *)
{
	// "You have entered Sanctus Seru." (not "...an area where ...")
	static const char entered[] = "You have entered ";
	int after = 27 + (int)sizeof(entered) - 1;  // where the zone name starts
	if (len > after && !memcmp(line + 27, entered, sizeof(entered) - 1) && !(len >= after + 8 && !memcmp(line + after, "an area ", 8)))
	{
		int end = len;
		while (end > 0 && (line[end - 1] == '\n' || line[end - 1] == '\r' || line[end - 1] == '.'))
			end--;
		int start = 27 + (int)sizeof(entered) - 1;
		if (end > start)
		{
			current_zone.assign(line + start, end - start);
			zone_history.push_back({ event->when, current_zone });
		}
	}

	// eqlp: you were away (camped, a crash, linkdead): 15 min with no lines, or a fresh login, ends
	// every raid span there; the log can't see the raid while you're gone. EQ drops you from the
	// raid then; a quick rejoin brings the others back (Roster_Attendance)
	std::string_view login(line, len);
	bool logged_in = len > 27 && login.substr(27).rfind("Welcome to EverQuest!", 0) == 0;
	if (raid_last_line && (event->when - raid_last_line > 15 * 60 || logged_in) && !raid_events.empty() && raid_events.back().kind != ROSTER_YOU_OUT && raid_events.back().kind != ROSTER_YOU_AWAY)
		raid_events.push_back({ raid_last_line, ROSTER_YOU_AWAY, "" });
	if (event->when > 0)
		raid_last_line = event->when;

	// eqlp: only lines that end in "raid." or "Linkdead." can be raid lines; skips the parse for the rest
	std::string_view text(line, len);  // eqlp: the line may not end in a NUL
	if (len > 40 && (text.find(" raid.", 27) != std::string_view::npos || text.find(" Linkdead.", 27) != std::string_view::npos))
	{
		roster_event_t raid;
		if (Roster_ParseLine(line + 27, len - 27, Log_Player(), event->when, &raid))
			raid_events.push_back(raid);
	}

	uint64_t now = SDL_GetTicks();
	if (live)
		Trig_Line(&trigger_engine, line, len, now);
	if (live && event->type == EV_ATTACK_FAIL)
		RangeCoach(*event, now);
	if (live)
		Fct_Event(*event, now);
	Buffs_Line(line, len, *event);
	Spawns_Line(*event, live);
	Exp_OnLine(line, len, event->when);
	Coin_OnLine(line, len, *event);
	DeathRecap_Line(*event, live);
	Recast_Line(line, len, *event);
	BuffCheck_Line(line, len, *event);
	Class_Line(line, len, *event);
	Groups_Line(line, len, event->when);
	if (event->type == EV_CHAT || event->type == EV_NONE)  // custom channels parse as nothing
		Chat_Line(line, len);
	if (event->type == EV_NONE)
		Loot_Line(line, len, event->when);
}

void Alerts_Replay (const char *path, int last_lines)
{
	FILE *file = fopen(path, "rb");
	if (!file)
		return;
	std::vector<std::string> lines;
	std::string line;
	while (Log_ReadLine(file, &line))
	{
		lines.push_back(line);
		if ((int)lines.size() > last_lines * 2)
			lines.erase(lines.begin(), lines.begin() + last_lines);
	}
	fclose(file);

	size_t start = lines.size() > (size_t)last_lines ? lines.size() - last_lines : 0;
	uint64_t now = SDL_GetTicks();
	for (size_t i = start; i < lines.size(); i++)
		Trig_Line(&trigger_engine, lines[i].c_str(), (int)lines[i].size(), now);
	trigger_engine.webhooks.clear();  // a replay never posts
}

bool Alerts_Busy ()
{
	return !shown_alerts.empty();
}

void Alerts_Test (const std::string &display, const std::string &speak, const std::string &sound, int priority)
{
	trigger_engine.alerts.push_back({ display, speak, sound, priority, SDL_GetTicks(), "" });
}

void Alerts_Frame (uint64_t now_ms)
{
	// a log just opened (and its backlog read): buffs already up get their bars
	if (buffs_replayed_opens != app_session.opens && !app_session.reading_backlog && app_session.file)
	{
		buffs_replayed_opens = app_session.opens;
		ReplayBuffs(now_ms);
	}
	Trig_Tick(&trigger_engine, now_ms);

	// keep buff and class choices, at most every 30 s
	static uint64_t next_save;
	if (now_ms >= next_save)
	{
		Buffs_Save();
		Class_Save();
		next_save = now_ms + 30000;
	}

	for (const alert_t &alert : trigger_engine.alerts)
	{
		Speech_Say(alert.speak, alert.priority);
		Speech_PlaySound(alert.sound);
		if (!alert.display.empty())
			shown_alerts.push_back({ alert.display, now_ms + (uint64_t)(cfg.alert_seconds * 1000), alert.priority,
				AlertWindows_Resolve(alert.window) });
	}
	trigger_engine.alerts.clear();
	for (const webhook_post_t &post : trigger_engine.webhooks)
		Webhook_Post(post.url, post.text);
	trigger_engine.webhooks.clear();
	Webhook_Tick();

	shown_alerts.erase(std::remove_if(shown_alerts.begin(), shown_alerts.end(),
						   [now_ms] (const shown_alert_t &a)
						   { return a.until_ms <= now_ms; }),
		shown_alerts.end());
	Speech_Tick();
}

namespace
{
// one countdown bar: name on the left, time left on the right
void DrawTimerBar (ImDrawList *draw, float width, const char *name, double left, double total, bool warn)
{
	float line = ImGui::GetTextLineHeight() + 4;
	ImVec2 pos = ImGui::GetCursorScreenPos();
	float fill = (float)(total > 0 ? left / total : 0);
	draw->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + line - 2), IM_COL32(0, 0, 0, 120), 2.0f);
	draw->AddRectFilled(pos, ImVec2(pos.x + width * fill, pos.y + line - 2),
		warn ? IM_COL32(200, 60, 40, 220) : IM_COL32(40, 90, 180, 220), 2.0f);

	char clock[16];
	if (left >= 60)
		snprintf(clock, sizeof(clock), "%d:%02d", (int)left / 60, (int)left % 60);
	else
		snprintf(clock, sizeof(clock), "%.0f", left);
	float clock_width = ImGui::CalcTextSize(clock).x;
	draw->AddText(ImVec2(pos.x + 5, pos.y + 2), IM_COL32(0, 0, 0, 220), name);
	draw->AddText(ImVec2(pos.x + 4, pos.y + 1), IM_COL32(255, 255, 255, 255), name);
	draw->AddText(ImVec2(pos.x + width - clock_width - 4, pos.y + 1), IM_COL32(255, 255, 255, 255), clock);
	ImGui::Dummy(ImVec2(width, line));
}

// a buff on you: thinner green bar, h:mm:ss for long ones, no clock when endless
void DrawBuffBar (ImDrawList *draw, float width, const char *name, double left, double total, bool warn)
{
	float line = ImGui::GetTextLineHeight() + 2;
	ImVec2 pos = ImGui::GetCursorScreenPos();
	float fill = total > 0 ? (float)(left / total) : 1.0f;
	draw->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + line - 2), IM_COL32(0, 0, 0, 110), 2.0f);
	draw->AddRectFilled(pos, ImVec2(pos.x + width * fill, pos.y + line - 2),
		warn ? IM_COL32(200, 120, 30, 210) : IM_COL32(40, 140, 70, 200), 2.0f);

	char clock[24] = "";
	if (total > 0)
	{
		int s = (int)left;
		if (s >= 3600)
			snprintf(clock, sizeof(clock), "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
		else
			snprintf(clock, sizeof(clock), "%d:%02d", s / 60, s % 60);
	}
	float clock_width = ImGui::CalcTextSize(clock).x;
	draw->AddText(ImVec2(pos.x + 5, pos.y + 1), IM_COL32(0, 0, 0, 220), name);
	draw->AddText(ImVec2(pos.x + 4, pos.y), IM_COL32(235, 255, 235, 255), name);
	draw->AddText(ImVec2(pos.x + width - clock_width - 4, pos.y), IM_COL32(255, 255, 255, 255), clock);
	ImGui::Dummy(ImVec2(width, line));
}

// one of your spells on someone else: purple, mm:ss
void DrawTargetBar (ImDrawList *draw, float width, const char *name, double left, double total, bool warn)
{
	float line = ImGui::GetTextLineHeight() + 2;
	ImVec2 pos = ImGui::GetCursorScreenPos();
	float fill = total > 0 ? (float)(left / total) : 0.0f;
	draw->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + line - 2), IM_COL32(0, 0, 0, 110), 2.0f);
	draw->AddRectFilled(pos, ImVec2(pos.x + width * fill, pos.y + line - 2),
		warn ? IM_COL32(210, 60, 60, 220) : IM_COL32(120, 70, 170, 210), 2.0f);
	char clock[16];
	snprintf(clock, sizeof(clock), "%d:%02d", (int)left / 60, (int)left % 60);
	float clock_width = ImGui::CalcTextSize(clock).x;
	draw->AddText(ImVec2(pos.x + 5, pos.y + 1), IM_COL32(0, 0, 0, 220), name);
	draw->AddText(ImVec2(pos.x + 4, pos.y), IM_COL32(245, 235, 255, 255), name);
	draw->AddText(ImVec2(pos.x + width - clock_width - 4, pos.y), IM_COL32(255, 255, 255, 255), clock);
	ImGui::Dummy(ImVec2(width, line));
}

// one centred text alert with a drop shadow; false when it no longer fits
bool DrawAlertText (ImDrawList *draw, float width, float bottom, const char *text, bool urgent, int alpha)
{
	ImU32 color = urgent ? IM_COL32(255, 80, 60, alpha) : IM_COL32(255, 230, 120, alpha);
	ImVec2 size = ImGui::CalcTextSize(text, nullptr, false, width);
	ImVec2 pos = ImGui::GetCursorScreenPos();
	if (pos.y + size.y > bottom)
		return false;
	pos.x += (width - std::min(size.x, width)) * 0.5f;
	draw->AddText(nullptr, 0.0f, ImVec2(pos.x + 2, pos.y + 2), IM_COL32(0, 0, 0, alpha), text, nullptr, width);
	draw->AddText(nullptr, 0.0f, pos, color, text, nullptr, width);
	ImGui::Dummy(ImVec2(width, size.y));
	return true;
}
}

std::vector<alert_window_t> AlertWindows_Get ()
{
	std::vector<alert_window_t> windows;
	size_t start = 0;
	while (start < cfg.alert_windows.size())
	{
		size_t end = cfg.alert_windows.find(';', start);
		std::string one = cfg.alert_windows.substr(start, end == std::string::npos ? std::string::npos : end - start);
		alert_window_t window = { "", 100, 100, 320, 200 };
		char name[128] = "";
		if (sscanf(one.c_str(), "%127[^,],%d,%d,%d,%d", name, &window.x, &window.y, &window.w, &window.h) >= 1 && name[0])
		{
			window.name = name;
			windows.push_back(window);
		}
		if (end == std::string::npos)
			break;
		start = end + 1;
	}
	return windows;
}

void AlertWindows_Set (const std::vector<alert_window_t> &windows)
{
	cfg.alert_windows.clear();
	for (const alert_window_t &window : windows)
	{
		char one[200];
		snprintf(one, sizeof(one), "%s,%d,%d,%d,%d", window.name.c_str(), window.x, window.y, window.w, window.h);
		cfg.alert_windows += (cfg.alert_windows.empty() ? "" : ";") + std::string(one);
	}
}

std::string AlertWindows_Resolve (const std::string &name)
{
	if (name.empty())
		return "";
	std::vector<alert_window_t> windows = AlertWindows_Get();
	if (std::any_of(windows.begin(), windows.end(), [&name] (const alert_window_t &window)
			{ return window.name == name; }))
		return name;
	return "";  // a window that was removed: its alerts go to the main one
}

bool alert_windows_open;

// Triggers > Alert windows...: add and remove named alert windows
void UI_AlertWindowsManager (bool *open)
{
	ImGui::SetNextWindowSize(ImVec2(420, 300), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Alert windows###alertwindows", open))
	{
		ImGui::End();
		return;
	}
	ImGui::TextWrapped("Extra windows for alerts, like \"Raid calls\". Pick one per trigger in the trigger editor "
					   "(Window). Mob spell, buff and other characters' bars stay in the main Alerts window.");
	std::vector<alert_window_t> windows = AlertWindows_Get();
	bool changed = false;
	for (size_t index = 0; index < windows.size(); index++)
	{
		ImGui::PushID((int)index);
		ImGui::BulletText("%s", windows[index].name.c_str());
		ImGui::SameLine();
		if (ImGui::SmallButton("remove"))
		{
			windows.erase(windows.begin() + index);
			changed = true;
			ImGui::PopID();
			break;
		}
		ImGui::PopID();
	}
	static std::string new_name;
	ImGui::SetNextItemWidth(200);
	ImGui::InputTextWithHint("##newwindow", "new window name", &new_name);
	ImGui::SameLine();
	bool clash = AlertWindows_Resolve(new_name) == new_name && !new_name.empty();
	ImGui::BeginDisabled(new_name.empty() || clash || new_name.find_first_of(",;") != std::string::npos);
	if (ImGui::Button("Add"))
	{
		windows.push_back({ new_name, 120 + 30 * (int)windows.size(), 120 + 30 * (int)windows.size(), 320, 200 });
		new_name.clear();
		changed = true;
	}
	ImGui::EndDisabled();
	if (changed)
		AlertWindows_Set(windows);
	ImGui::End();
}

void UI_Alerts (const std::string &window)
{
	uint64_t now = SDL_GetTicks();
	bool placing = !cfg.overlay_locked;
	bool main_window = window.empty();

	const ImGuiViewport *vp = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(vp->Pos);
	ImGui::SetNextWindowSize(vp->Size);
	ImGui::SetNextWindowBgAlpha(placing ? 0.45f : 0.0f);
	ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 3));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, placing ? 1.0f : 0.0f);  // locked: nothing but what it shows
	ImGui::Begin("##alerts", nullptr, flags);
	ImDrawList *draw = ImGui::GetWindowDrawList();
	float width = ImGui::GetContentRegionAvail().x;
	float bottom = vp->Pos.y + vp->Size.y;

	// while unlocked: a bright frame, a title, and sample alerts so it's
	// clear how much room bars and text take
	if (placing)
	{
		ImVec2 tl(vp->Pos.x + 1, vp->Pos.y + 1);
		ImVec2 br(vp->Pos.x + vp->Size.x - 1, vp->Pos.y + vp->Size.y - 1);
		draw->AddRect(tl, br, IM_COL32(255, 200, 60, 255), 4.0f, 0, 2.0f);
		draw->AddTriangleFilled(ImVec2(br.x - 14, br.y), br, ImVec2(br.x, br.y - 14), IM_COL32(255, 200, 60, 255));
		ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.25f, 1.0f), "%s%s -- drag to move, corner to resize",
			main_window ? "ALERTS" : "ALERTS: ", window.c_str());
		ImGui::TextColored(ImVec4(0.8f, 0.8f, 0.8f, 1.0f), "Overlay > Lock in place when done");
	}

	// timer bars on top, soonest to end first
	std::vector<const live_timer_t *> timers;
	for (const live_timer_t &t : trigger_engine.timers)
	{
		const trigger_t &trig = trigger_engine.triggers[t.trigger];
		// eqlp: buff bars can be off while the buffs still time and warn (Show bars for buffs on you)
		if (trig.group == BUFF_GROUP_ON_YOU && !cfg.buff_bars)
			continue;
		if (AlertWindows_Resolve(trig.window) == window)
			timers.push_back(&t);
	}
	std::sort(timers.begin(), timers.end(), [] (auto *a, auto *b)
		{ return a->end_ms < b->end_ms; });
	for (const live_timer_t *t : timers)
	{
		const trigger_t &trig = trigger_engine.triggers[t->trigger];
		double left = t->end_ms > now ? (t->end_ms - now) / 1000.0 : 0;
		double total = (t->end_ms - t->start_ms) / 1000.0;
		bool warn = trig.warning_seconds > 0 && left <= trig.warning_seconds;
		// eqlp: buff timers keep their own look: green for buffs on you, purple for your spells on others
		if (trig.group == BUFF_GROUP_ON_YOU)
			DrawBuffBar(draw, width, t->name.c_str(), left, total, warn);
		else if (trig.group == BUFF_GROUP_ON_OTHERS)
			DrawTargetBar(draw, width, t->name.c_str(), left, total, warn);
		else
			DrawTimerBar(draw, width, t->name.c_str(), left, total, warn);
	}
	std::vector<Multi_timer_t> others;
	if (main_window)
	{
		others = Multi_Timers();
		std::vector<Multi_timer_t> spawn_timers = Spawns_Timers();
		others.insert(others.end(), spawn_timers.begin(), spawn_timers.end());
		if (cfg.recast_timers)
		{
			std::vector<Multi_timer_t> recast_timers = Recast_Timers();
			others.insert(others.end(), recast_timers.begin(), recast_timers.end());
		}
	}
	for (const Multi_timer_t &other : others)
	{
		double left = other.end_ms > now ? (other.end_ms - now) / 1000.0 : 0;
		DrawTimerBar(draw, width, other.name.c_str(), left, (other.end_ms - other.start_ms) / 1000.0,
			other.warning_seconds > 0 && left <= other.warning_seconds);
	}
	if (placing && timers.empty())
	{
		// samples count down over and over
		double cycle = (now % 30000) / 1000.0;
		DrawTimerBar(draw, width, "Sample timer: Mez (an imperial guard)", 30 - cycle, 30, false);
		DrawTimerBar(draw, width, "Sample timer: Complete Heal", 10 - fmod(cycle, 10), 10, 10 - fmod(cycle, 10) < 4);
	}

	if (main_window)
		DeathRecap_Draw(&app_session, width);

	// text alerts under the timers, newest first, as many as fit,
	// fading over their last second
	ImGui::PushFont(nullptr, cfg.alert_font_size);
	for (auto it = shown_alerts.rbegin(); it != shown_alerts.rend(); ++it)
	{
		if (it->window != window)
			continue;
		float left = it->until_ms > now ? (float)(it->until_ms - now) / 1000.0f : 0.0f;  // never wraps below zero
		int alpha = (int)(255 * SDL_clamp(left, 0.0f, 1.0f));
		if (!DrawAlertText(draw, width, bottom, it->text.c_str(), it->priority <= 1, alpha))
			break;
	}
	if (placing && shown_alerts.empty())
	{
		DrawAlertText(draw, width, bottom, "Sample alert text", false, 255);
		DrawAlertText(draw, width, bottom, "Urgent alert", true, 255);
	}
	ImGui::PopFont();

	ImGui::End();
	ImGui::PopStyleVar(2);
}
