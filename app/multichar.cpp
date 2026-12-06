// multichar.cpp -- triggers for other characters' logs, for boxing.
//
// The open log is parsed in full; each extra log ticked in Triggers >
// Characters... is only followed for triggers. Every watched character has
// its own copy of the trigger engine, so {C} is that character's name and
// its timers run apart. What they fire goes through the same alerts (speech,
// text, sounds), with the character's name in front: "[Fennick] Tell from...".
// Watching starts at the end of the file: old lines don't fire. With "Add
// their fights to the parse" their own lines also go into the open log's
// fights (Session_FeedBoxLine), each character's numbers from their own log.

#include "app.h"
#include "imgui.h"
#include "trigger.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <memory>

namespace fs = std::filesystem;

bool	characters_window_open;

namespace
{
struct watched_t
{
	std::string			path;
	std::string			player;
	FILE				*file = nullptr;
	long long			offset = 0;
	std::string			partial;
	trigger_engine_t	engine;
};

std::vector<std::unique_ptr<watched_t>>	watched;

// the watch list in the settings: paths joined by '|'
std::vector<std::string> WatchList ()
{
	std::vector<std::string>	paths;
	size_t	start = 0;
	while (start < cfg.watched_logs.size())
	{
		size_t	bar = cfg.watched_logs.find('|', start);
		std::string	path = cfg.watched_logs.substr(start, bar == std::string::npos ? std::string::npos : bar - start);
		if (!path.empty())
			paths.push_back(path);
		if (bar == std::string::npos)
			break;
		start = bar + 1;
	}
	return paths;
}

void SetWatchList (const std::vector<std::string> &paths)
{
	cfg.watched_logs.clear();
	for (const std::string &path : paths)
		cfg.watched_logs += (cfg.watched_logs.empty() ? "" : "|") + path;
}

void Compile (watched_t &watch)
{
	watch.engine.triggers = trigger_engine.triggers;
	watch.engine.player = watch.player;
	Trig_Compile(&watch.engine);
}

// alerts and new lines of one watched log
void Poll (watched_t &watch, uint64_t now_ms)
{
	if (!watch.file)
		return;
	std::error_code	ec;
	long long		size = (long long)fs::file_size(watch.path, ec);
	if (ec)
		return;
	if (size < watch.offset)		// cleared or archived: follow from its new end
		watch.offset = size;
	if (size > watch.offset)
	{
		fseeko(watch.file, watch.offset, SEEK_SET);
		char	buffer[1 << 15];
		size_t	got;
		while ((got = fread(buffer, 1, sizeof(buffer), watch.file)) > 0)
		{
			watch.offset += (long long)got;
			const char	*cursor = buffer, *end = buffer + got;
			while (cursor < end)
			{
				const char	*newline = static_cast<const char *>(memchr(cursor, '\n', end - cursor));
				if (!newline)
				{
					watch.partial.append(cursor, end - cursor);
					break;
				}
				watch.partial.append(cursor, newline - cursor);
				Trig_Line(&watch.engine, watch.partial.c_str(), (int)watch.partial.size(), now_ms);
				if (cfg.box_merge)
					Session_FeedBoxLine(&app_session, watch.player, watch.partial.c_str(), (int)watch.partial.size());
				watch.partial.clear();
				cursor = newline + 1;
			}
		}
		clearerr(watch.file);
	}
	Trig_Tick(&watch.engine, now_ms);

	// hand what fired to the shared alerts, with the character's name
	for (alert_t &alert : watch.engine.alerts)
	{
		std::string	tag = "[" + watch.player + "] ";
		if (!alert.display.empty())
			alert.display = tag + alert.display;
		if (!alert.speak.empty())
			alert.speak = watch.player + ", " + alert.speak;
		trigger_engine.alerts.push_back(alert);
	}
	watch.engine.alerts.clear();
	trigger_engine.webhooks.insert(trigger_engine.webhooks.end(), watch.engine.webhooks.begin(), watch.engine.webhooks.end());
	watch.engine.webhooks.clear();
}
}

// the characters whose fights join the parse
void SyncBoxed ()
{
	app_session.boxed.clear();
	if (!cfg.box_merge)
		return;
	for (const auto &watch : watched)
	{
		if (watch->file)
			app_session.boxed.push_back(watch->player);
	}
}

void Multi_Sync ()
{
	std::vector<std::string>	wanted = WatchList();
	// drop watches no longer wanted (or now the open log)
	watched.erase(std::remove_if(watched.begin(), watched.end(), [&](const std::unique_ptr<watched_t> &watch)
	{
		bool	keep = std::find(wanted.begin(), wanted.end(), watch->path) != wanted.end() && watch->path != current_log;
		if (!keep && watch->file)
			fclose(watch->file);
		if (!keep)
			Trig_Free(&watch->engine);
		return !keep;
	}), watched.end());
	// open new ones, starting at their end
	for (const std::string &path : wanted)
	{
		if (path == current_log)
			continue;
		bool	have = std::any_of(watched.begin(), watched.end(), [&](const std::unique_ptr<watched_t> &watch) { return watch->path == path; });
		if (have)
			continue;
		auto	watch = std::make_unique<watched_t>();
		watch->path = path;
		char	name[LOG_NAME_LEN];
		watch->player = Log_PlayerFromPath(path.c_str(), name, sizeof(name)) ? name : fs::path(path).stem().string();
		watch->file = fopen(path.c_str(), "rb");
		if (!watch->file)
			continue;
		fseeko(watch->file, 0, SEEK_END);
		watch->offset = ftello(watch->file);
		Compile(*watch);
		watched.push_back(std::move(watch));
	}
	SyncBoxed();
}

void Multi_Recompile ()
{
	for (auto &watch : watched)
		Compile(*watch);
}

void Multi_Poll (uint64_t now_ms)
{
	for (auto &watch : watched)
		Poll(*watch, now_ms);
}

void Multi_Shutdown ()
{
	app_session.boxed.clear();
	for (auto &watch : watched)
	{
		if (watch->file)
			fclose(watch->file);
		Trig_Free(&watch->engine);
	}
	watched.clear();
}

// every watched character's running timers, named "[Fennick] Mez"
std::vector<Multi_timer_t> Multi_Timers ()
{
	std::vector<Multi_timer_t>	out;
	for (auto &watch : watched)
	{
		for (const live_timer_t &timer : watch->engine.timers)
		{
			const trigger_t	&trigger = watch->engine.triggers[timer.trigger];
			out.push_back({ "[" + watch->player + "] " + timer.name, timer.start_ms, timer.end_ms, trigger.warning_seconds });
		}
	}
	return out;
}

// Triggers > Characters...: every log in the open log's folder, with a watch box
void UI_CharactersWindow (bool *open)
{
	ImGui::SetNextWindowSize(ImVec2(520, 360), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Characters###characters", open))
	{
		ImGui::End();
		return;
	}
	ImGui::TextWrapped("Tick other characters' logs to run your triggers on them too (for boxing). "
		"Their alerts start with their name. The open log always runs triggers.");
	if (ImGui::Checkbox("Add their fights to the parse", &cfg.box_merge))
		SyncBoxed();
	ImGui::SameLine();
	ImGui::TextDisabled("(?)");
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Each ticked character's own log counts for what they did and what was done to them,\n"
			"so their numbers are whole even when your log missed some. From the time they're ticked on.");
	ImGui::Separator();

	std::vector<std::string>	logs;
	std::error_code				ec;
	fs::path					folder = fs::path(current_log).parent_path();
	fs::directory_iterator		it(folder, ec), end;
	for (; !ec && it != end; it.increment(ec))
	{
		std::string	name = it->path().filename().string();
		if (name.rfind("eqlog_", 0) == 0 && it->path().extension() == ".txt")
			logs.push_back(it->path().string());
	}
	std::sort(logs.begin(), logs.end());

	std::vector<std::string>	wanted = WatchList();
	bool						changed = false;
	for (const std::string &path : logs)
	{
		char		name[LOG_NAME_LEN];
		std::string	label = Log_PlayerFromPath(path.c_str(), name, sizeof(name)) ? name : path;
		std::string	server = fs::path(path).stem().string();
		size_t		underscore = server.rfind('_');
		if (underscore != std::string::npos)
			label += "  (" + server.substr(underscore + 1) + ")";
		bool	is_open = path == current_log;
		bool	on = is_open || std::find(wanted.begin(), wanted.end(), path) != wanted.end();
		ImGui::BeginDisabled(is_open);
		if (ImGui::Checkbox((label + (is_open ? "  -- the open log" : "") + "##" + path).c_str(), &on))
		{
			if (on)
				wanted.push_back(path);
			else
				wanted.erase(std::remove(wanted.begin(), wanted.end(), path), wanted.end());
			changed = true;
		}
		ImGui::EndDisabled();
	}
	if (logs.empty())
		ImGui::TextDisabled("No eqlog_*.txt files next to the open log.");
	if (changed)
	{
		SetWatchList(wanted);
		Multi_Sync();
	}
	ImGui::End();
}
