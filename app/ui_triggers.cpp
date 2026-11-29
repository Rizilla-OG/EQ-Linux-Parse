// ui_triggers.cpp -- the trigger editor, a window inside the main window.
//
// Edits a copy of the trigger list; Save writes triggers.txt and swaps the
// copy into the running engine. Groups ("Raids / PoP / Time") show as a
// folder tree, each folder with an on/off box for everything under it. The
// search box flattens the tree to triggers whose name or pattern match.
// The test box runs the trigger being edited against any line you paste.

#include "app.h"
#include "imgui.h"
#include "imgui_internal.h"		// ImGuiItemFlags_MixedValue for half-on folders
#include "imgui_stdlib.h"
#include "speech.h"
#include "trigger.h"
#include "trigger_export.h"
#include "trigger_import.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <atomic>
#include <map>
#include <thread>

bool	trigger_editor_open;

namespace
{
// a folder in the tree; built from the group paths
struct folder_t
{
	std::map<std::string, folder_t>	kids;		// sorted by name
	std::vector<int>				triggers;	// indexes into editing
	int								total;		// triggers here and below
	int								on;
};

std::vector<trigger_t>	editing;
bool					loaded;
bool					dirty;
bool					tree_stale = true;
folder_t				tree;
int						picked = -1;
std::string				search;
std::string				status;			// last import result
std::string				test_line = "[Sat Nov 28 19:33:41 2026] Fennick tells you, 'need mana?'";
std::string				test_previous_line;		// for triggers with a line-before pattern

// "Test on my log" results for one trigger
std::vector<trigger_hit_t>	log_hits;
int						log_matches = -1;		// -1 = not run for log_hits_for
int						log_hits_for = -1;
std::string				log_error;

// "Test on my log" reads the whole log: on its own thread, so a big log
// doesn't freeze the window. Its results land here, then in log_hits.
std::thread				log_test_thread;
std::atomic<bool>		log_test_running;
std::atomic<bool>		log_test_stop;
std::vector<trigger_hit_t>	log_test_hits;
int						log_test_matches;
std::string				log_test_error;
std::string				log_test_for;			// which trigger it's for: id, name and pattern (its place in the list
												// can change, and a new trigger has no id until saved)

// which sound box the file dialog fills; the trigger is found again by
// name and pattern, since the list can change while the dialog is open
enum { SOUND_MAIN, SOUND_END };
int						sound_for_trigger = -1;
std::string				sound_for_key;
int						sound_for_field;

const ImVec4	color_bad(1.0f, 0.45f, 0.4f, 1.0f);
const ImVec4	color_good(0.45f, 1.0f, 0.5f, 1.0f);
const ImVec4	color_dim(0.6f, 0.62f, 0.66f, 1.0f);

void Load ()
{
	editing = trigger_engine.triggers;
	loaded = true;
	dirty = false;
	tree_stale = true;
	if (picked >= (int)editing.size())
		picked = -1;
	if (picked < 0 && !editing.empty())
		picked = 0;
}

void Save ()
{
	trigger_engine.triggers = editing;
	Alerts_SaveTriggers();
	editing = trigger_engine.triggers;		// new triggers now have their ids
	dirty = false;
}

// "Raids / PoP / Time" -> { "Raids", "PoP", "Time" }
std::vector<std::string> SplitGroup (const std::string &group)
{
	std::vector<std::string>	parts;
	size_t						start = 0;
	while (start < group.size())
	{
		size_t	at = group.find(" / ", start);
		parts.push_back(group.substr(start, at == std::string::npos ? std::string::npos : at - start));
		if (at == std::string::npos)
			break;
		start = at + 3;
	}
	return parts;
}

int CountTree (folder_t &f)
{
	f.total = (int)f.triggers.size();
	f.on = 0;
	for (int i : f.triggers)
		f.on += editing[i].enabled;
	for (auto &[name, kid] : f.kids)
	{
		f.total += CountTree(kid);
		f.on += kid.on;
	}
	return f.total;
}

void BuildTree ()
{
	tree = folder_t();
	for (int i = 0; i < (int)editing.size(); i++)
	{
		folder_t	*f = &tree;
		for (const std::string &part : SplitGroup(editing[i].group))
			f = &f->kids[part];
		f->triggers.push_back(i);
	}
	CountTree(tree);
	tree_stale = false;
}

void SetAll (folder_t &f, bool on)
{
	for (int i : f.triggers)
		editing[i].enabled = on;
	for (auto &[name, kid] : f.kids)
		SetAll(kid, on);
}

bool HasError (int i)
{
	return !dirty && i < (int)trigger_engine.errors.size() && !trigger_engine.errors[i].empty();
}

void TriggerRow (int i)
{
	trigger_t	&trigger = editing[i];
	ImGui::PushID(i);
	if (ImGui::Checkbox("##on", &trigger.enabled))
	{
		dirty = true;
		tree_stale = true;
	}
	ImGui::SameLine();
	bool	bad = HasError(i);
	if (bad)
		ImGui::PushStyleColor(ImGuiCol_Text, color_bad);
	if (ImGui::Selectable(trigger.name.empty() ? "(unnamed)" : trigger.name.c_str(), picked == i))
		picked = i;
	if (bad)
		ImGui::PopStyleColor();
	ImGui::PopID();
}

void FolderNode (const std::string &name, folder_t &f, const std::string &path)
{
	ImGui::PushID(path.c_str());

	// tri-state box: all on, all off, or some
	bool	all_on = f.on == f.total && f.total > 0;
	bool	mixed = f.on > 0 && f.on < f.total;
	if (mixed)
		ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
	if (ImGui::Checkbox("##folder", &all_on))
	{
		SetAll(f, mixed ? true : all_on);
		dirty = true;
		tree_stale = true;
	}
	if (mixed)
		ImGui::PopItemFlag();
	ImGui::SameLine();

	if (path.find(" / ") == std::string::npos)
		ImGui::SetNextItemOpen(true, ImGuiCond_Once);		// top level starts open
	bool	open = ImGui::TreeNodeEx("##node", ImGuiTreeNodeFlags_SpanAvailWidth, "%s  (%d/%d)",
		name.empty() ? "(no group)" : name.c_str(), f.on, f.total);
	if (open)
	{
		for (auto &[kid_name, kid] : f.kids)
			FolderNode(kid_name, kid, path + " / " + kid_name);
		for (int i : f.triggers)
			TriggerRow(i);
		ImGui::TreePop();
	}
	ImGui::PopID();
}

bool Contains (const std::string &hay, const std::string &needle)
{
	return std::search(hay.begin(), hay.end(), needle.begin(), needle.end(),
		[](char a, char b) { return tolower((unsigned char)a) == tolower((unsigned char)b); }) != hay.end();
}

// the zone word that matches the most trigger folders: "Sanctus Seru" -> "Seru"
std::string ZoneSearchWord (const std::string &zone)
{
	std::string	best;
	int			best_hits = 0;
	size_t		start = 0;
	while (start < zone.size())
	{
		size_t		end = zone.find(' ', start);
		std::string	word = zone.substr(start, end == std::string::npos ? std::string::npos : end - start);
		start = end == std::string::npos ? zone.size() : end + 1;
		if (word.size() < 4)
			continue;
		int	hits = 0;
		for (const trigger_t &trigger : editing)
			hits += Contains(trigger.group, word);
		if (hits > best_hits)
		{
			best_hits = hits;
			best = word;
		}
	}
	return best;
}

void TriggerList ()
{
	if (!current_zone.empty())
	{
		ImGui::TextColored(color_dim, "Zone: %s", current_zone.c_str());
		std::string	word = ZoneSearchWord(current_zone);
		if (!word.empty())
		{
			ImGui::SameLine();
			if (ImGui::SmallButton("find its triggers"))
				search = word;
		}
	}
	ImGui::SetNextItemWidth(-1);
	ImGui::InputTextWithHint("##search", "search names, patterns, folders", &search);

	if (!search.empty())
	{
		// switch everything the search shows on or off at once
		bool	all_on = ImGui::SmallButton("all shown on");
		ImGui::SameLine();
		bool	all_off = ImGui::SmallButton("all shown off");
		if (all_on || all_off)
		{
			for (trigger_t &trigger : editing)
			{
				if (Contains(trigger.name, search) || Contains(trigger.pattern, search) || Contains(trigger.group, search))
					trigger.enabled = all_on;
			}
			dirty = true;
			tree_stale = true;
		}

		int	shown = 0;
		for (int i = 0; i < (int)editing.size() && shown < 500; i++)
		{
			const trigger_t	&trigger = editing[i];
			if (!Contains(trigger.name, search) && !Contains(trigger.pattern, search) && !Contains(trigger.group, search))
				continue;
			TriggerRow(i);
			if (ImGui::IsItemHovered() && !trigger.group.empty())
				ImGui::SetTooltip("%s", trigger.group.c_str());
			shown++;
		}
		return;
	}

	if (tree_stale)
		BuildTree();
	for (auto &[name, kid] : tree.kids)
		FolderNode(name, kid, name);
	for (int i : tree.triggers)
		TriggerRow(i);
}

bool Field (const char *label, std::string *value, const char *hint = nullptr)
{
	ImGui::SetNextItemWidth(-1);
	bool	changed = ImGui::InputTextWithHint(label, hint ? hint : "", value);
	dirty |= changed;
	return changed;
}

// a sound path box with a file picker and a play button
void SoundField (const char *label, std::string *value, int field)
{
	ImGui::PushID(label);
	ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 70);
	dirty |= ImGui::InputTextWithHint("##path", "/path/to/sound.wav", value);
	ImGui::SameLine();
	if (ImGui::SmallButton("..."))
	{
		sound_for_trigger = picked;
		sound_for_key = editing[picked].name + "\t" + editing[picked].pattern;
		sound_for_field = field;
		App_ShowOpenDialog(SDL_GetKeyboardFocus(), PICK_SOUND);
	}
	ImGui::SameLine();
	ImGui::BeginDisabled(value->empty());
	if (ImGui::SmallButton("play"))
		Speech_PlaySound(*value);
	ImGui::EndDisabled();
	ImGui::PopID();
}

void Row (const char *label)
{
	ImGui::TableNextRow();
	ImGui::TableNextColumn();
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted(label);
	ImGui::TableNextColumn();
}

void EndEarlyList (trigger_t &trigger)
{
	for (int k = 0; k < (int)trigger.end_early.size(); k++)
	{
		ImGui::PushID(k);
		ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 90);
		dirty |= ImGui::InputText("##ee", &trigger.end_early[k].pattern);
		ImGui::SameLine();
		dirty |= ImGui::Checkbox("re", &trigger.end_early[k].regex);
		ImGui::SameLine();
		bool	gone = ImGui::SmallButton("x");
		ImGui::PopID();
		if (gone)
		{
			trigger.end_early.erase(trigger.end_early.begin() + k);
			dirty = true;
			break;
		}
	}
	if (ImGui::SmallButton("+ line that ends it early"))
	{
		trigger.end_early.push_back({});
		dirty = true;
	}
}

void TriggerForm (trigger_t &trigger)
{
	if (ImGui::BeginTable("form", 2, ImGuiTableFlags_SizingStretchProp))
	{
		ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, 110.0f);
		ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);

		Row("Name");		Field("##name", &trigger.name);
		Row("Group");
		if (Field("##group", &trigger.group, "Raids / PoP / Time"))
			tree_stale = true;
		Row("Pattern");		Field("##pattern", &trigger.pattern, "{S} tells you, '{S1}'");
		Row("Line before");
		ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 60);
		dirty |= ImGui::InputTextWithHint("##previous", "optional: the line just before must match this", &trigger.previous_pattern);
		ImGui::SameLine();
		dirty |= ImGui::Checkbox("re##previous", &trigger.previous_regex);
		Row("");
		dirty |= ImGui::Checkbox("Regex", &trigger.regex);
		ImGui::SameLine();
		if (ImGui::Checkbox("Enabled", &trigger.enabled))
		{
			dirty = true;
			tree_stale = true;
		}
		ImGui::SameLine();
		ImGui::TextColored(color_dim, "{C} you  {S} {S1} text  {N} {N>=50} number  {TS} time");
		Row("Show");		Field("##display", &trigger.display, "text on the alerts overlay");
		Row("Say");			Field("##speak", &trigger.speak, "text to speech");
		Row("Sound");		SoundField("##sound", &trigger.sound, SOUND_MAIN);
		Row("Window");
		{
			std::vector<alert_window_t>	windows = AlertWindows_Get();
			std::string	current = AlertWindows_Resolve(trigger.window);
			ImGui::SetNextItemWidth(220);
			if (ImGui::BeginCombo("##window", current.empty() ? "Alerts (main)" : current.c_str()))
			{
				if (ImGui::Selectable("Alerts (main)", current.empty()))
				{
					trigger.window.clear();
					dirty = true;
				}
				for (const alert_window_t &window : windows)
				{
					if (ImGui::Selectable(window.name.c_str(), current == window.name))
					{
						trigger.window = window.name;
						dirty = true;
					}
				}
				ImGui::EndCombo();
			}
			ImGui::SameLine();
			if (ImGui::SmallButton("windows..."))
				alert_windows_open = true;
		}
		Row("Characters");	Field("##characters", &trigger.characters, "only for: Rizilla, Fennick (empty = everyone)");
		Row("Variable");
		{
			static const char	*const actions[] = { "none", "set", "add (count)", "clear" };
			ImGui::SetNextItemWidth(120);
			dirty |= ImGui::Combo("##varaction", &trigger.var_action, actions, NUM_VAR_ACTIONS);
			if (trigger.var_action != VAR_NONE)
			{
				ImGui::SameLine();
				ImGui::SetNextItemWidth(120);
				dirty |= ImGui::InputTextWithHint("##varname", "name", &trigger.var_name);
				if (trigger.var_action != VAR_CLEAR)
				{
					ImGui::SameLine();
					ImGui::SetNextItemWidth(-1);
					dirty |= ImGui::InputTextWithHint("##varvalue", trigger.var_action == VAR_ADD ? "step (1)" : "value, codes work",
						&trigger.var_value);
				}
			}
		}
		Row("Only if");		Field("##condition", &trigger.condition, "adds >= 3   phase == two   (empty = always; texts can show {var:adds})");
		Row("Webhook");		Field("##webhook", &trigger.webhook_url, "https://discord.com/api/webhooks/... (optional)");
		if (!trigger.webhook_url.empty())
		{
			Row("Post text");	Field("##webhooktext", &trigger.webhook_text, "empty = the Show text; codes work");
		}
		Row("Priority");
		ImGui::SetNextItemWidth(120);
		dirty |= ImGui::SliderInt("##priority", &trigger.priority, 1, 5);
		ImGui::SameLine();
		ImGui::TextColored(color_dim, "1 cuts off other speech");
		Row("Lockout");
		ImGui::SetNextItemWidth(120);
		dirty |= ImGui::InputFloat("##lockout", &trigger.lockout, 1, 5, "%.1f s");
		Row("Notes");
		dirty |= ImGui::InputTextMultiline("##notes", &trigger.comments, ImVec2(-1, ImGui::GetTextLineHeight() * 2.5f));
		ImGui::EndTable();
	}

	bool	timed = trigger.timer_seconds > 0 || trigger.pattern.find("{TS}") != std::string::npos || trigger.pattern.find("{ts}") != std::string::npos;
	if (ImGui::CollapsingHeader("Timer", timed ? ImGuiTreeNodeFlags_DefaultOpen : 0))
	{
		if (ImGui::BeginTable("timer", 2, ImGuiTableFlags_SizingStretchProp))
		{
			ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, 110.0f);
			ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);

			Row("Seconds");
			ImGui::SetNextItemWidth(120);
			dirty |= ImGui::InputFloat("##secs", &trigger.timer_seconds, 1, 10, "%.1f");
			ImGui::SameLine();
			ImGui::TextColored(color_dim, "0 = no timer ({TS} in the pattern sets it)");
			Row("Bar name");	Field("##tname", &trigger.timer_name, "trigger name; codes work");
			Row("Fires again");
			static const char	*const again[] =
			{
				"Start another bar", "Restart all its bars", "Restart the bar with this name",
				"Do nothing while any bar runs", "Do nothing while this name runs",
			};
			ImGui::SetNextItemWidth(260);
			dirty |= ImGui::Combo("##again", &trigger.timer_again, again, NUM_TIMER_AGAIN);
			Row("Repeats");
			ImGui::SetNextItemWidth(120);
			dirty |= ImGui::InputInt("##loops", &trigger.timer_loops);
			ImGui::SameLine();
			ImGui::TextColored(color_dim, "times it starts over by itself");
			Row("Warn at");
			ImGui::SetNextItemWidth(120);
			dirty |= ImGui::InputFloat("##warn", &trigger.warning_seconds, 1, 5, "%.1f s left");
			Row("Warn show");	Field("##wshow", &trigger.warning_display);
			Row("Warn say");	Field("##wsay", &trigger.warning_speak);
			Row("End show");	Field("##eshow", &trigger.end_display);
			Row("End say");		Field("##esay", &trigger.end_speak);
			Row("End sound");	SoundField("##esound", &trigger.end_sound, SOUND_END);
			Row("Ends early");	EndEarlyList(trigger);
			ImGui::EndTable();
		}
	}

	// test box
	ImGui::SeparatorText("Test");
	if (!trigger.previous_pattern.empty())
	{
		ImGui::SetNextItemWidth(-1);
		ImGui::InputTextWithHint("##testprevious", "paste the line before", &test_previous_line);
	}
	ImGui::SetNextItemWidth(-1);
	ImGui::InputTextWithHint("##testline", "paste a log line", &test_line);
	// compiling a pattern every frame adds up: test again only when the
	// trigger, the line or the player changed
	static std::string		tested_key;
	static trigger_test_t	result;
	std::string	key = trigger.pattern + '\x1f' + (trigger.regex ? "1" : "0") + '\x1f' + trigger.display + '\x1f' + trigger.speak + '\x1f'
		+ trigger.name + '\x1f' + trigger.timer_name + '\x1f' + std::to_string(trigger.timer_seconds) + '\x1f' + test_line + '\x1f' + Log_Player()
		+ '\x1f' + trigger.previous_pattern + (trigger.previous_regex ? "1" : "0") + '\x1f' + test_previous_line;
	if (key != tested_key)
	{
		result = Trig_Test(trigger, Log_Player(), test_line.c_str(), test_previous_line.c_str());
		tested_key = key;
	}
	if (!result.error.empty())
		ImGui::TextColored(color_bad, "Pattern error: %s", result.error.c_str());
	else if (!result.matched)
		ImGui::TextColored(color_dim, "No match.");
	else
	{
		ImGui::TextColored(color_good, "Match.");
		if (!result.display.empty())
			ImGui::Text("Show: %s", result.display.c_str());
		if (!result.speak.empty())
			ImGui::Text("Say: %s", result.speak.c_str());
		if (!result.timer_name.empty())
			ImGui::Text("Timer: %s", result.timer_name.c_str());
		if (ImGui::Button("Play it"))
			Alerts_Test(result.display, result.speak, trigger.sound, trigger.priority);
	}

	// every line of the log it would have fired on
	if (log_hits_for != picked)
	{
		log_hits.clear();
		log_matches = -1;
		log_hits_for = picked;
	}
	// a finished test: its results, if it was for this trigger. The thread's
	// "running" is read ONCE here: reading it again below could see it end
	// between the reads and start a new thread over one not yet joined
	bool	test_running = log_test_running;
	if (!test_running && log_test_thread.joinable())
	{
		log_test_thread.join();
		if (log_test_for == std::to_string(trigger.id) + "|" + trigger.name + "|" + trigger.pattern)
		{
			log_hits.swap(log_test_hits);
			log_matches = log_test_matches;
			log_error = log_test_error;
		}
	}
	ImGui::BeginDisabled(current_log.empty() || test_running);
	if (ImGui::Button(test_running ? "Searching your log..." : "Test on my log") && !log_test_thread.joinable())
	{
		log_test_for = std::to_string(trigger.id) + "|" + trigger.name + "|" + trigger.pattern;
		log_test_running = true;
		log_test_stop = false;
		log_test_error.clear();		// an earlier run's error mustn't show for this one
		log_test_thread = std::thread([copy = trigger, player = std::string(Log_Player()), path = current_log]
		{
			Trig_TestLog(copy, player.c_str(), path.c_str(), 200, &log_test_hits, &log_test_matches, &log_test_error, &log_test_stop);
			log_test_running = false;
		});
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	if (test_running)
		ImGui::TextColored(color_dim, "reading the whole log; the window keeps working");
	else if (log_matches < 0)
		ImGui::TextColored(color_dim, "every line of the log it would fire on");
	else if (!log_error.empty() && log_hits.empty() && log_matches == 0)
		ImGui::TextColored(color_bad, "%s", log_error.c_str());
	else
		ImGui::Text("%d lines matched%s", log_matches, log_matches > (int)log_hits.size() ? " (newest 200 shown)" : "");
	if (!log_hits.empty() && ImGui::BeginTable("loghits", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY
		| ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable, ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 10)))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 70);
		ImGui::TableSetupColumn("Line", ImGuiTableColumnFlags_WidthStretch, 3.0f);
		ImGui::TableSetupColumn("Shows / says", ImGuiTableColumnFlags_WidthStretch, 2.0f);
		ImGui::TableHeadersRow();
		for (auto it = log_hits.rbegin(); it != log_hits.rend(); ++it)
		{
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(it->line.size() > 20 ? it->line.substr(12, 8).c_str() : "");
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(it->line.size() > 27 ? it->line.c_str() + 27 : it->line.c_str());
			ImGui::TableNextColumn();
			std::string	out = it->display;
			if (!it->speak.empty())
				out += (out.empty() ? "" : " / ") + std::string("\"") + it->speak + "\"";
			ImGui::TextUnformatted(out.c_str());
		}
		ImGui::EndTable();
	}
}

// everything the automatic mob spell alerts have learned, with mutes
void MobSpellsTab ()
{
	ImGui::Checkbox("Speak and show named mobs' spells automatically", &cfg.auto_cast);
	ImGui::TextColored(color_dim, "Timers are learned from the gaps between casts in your log; set a fixed one to override. "
		"Your own triggers win when both match.");
	static std::string	filter;
	ImGui::SetNextItemWidth(260);
	ImGui::InputTextWithHint("##mobfilter", "search mobs and spells", &filter);

	ImGuiTableFlags	flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV
		| ImGuiTableFlags_SizingStretchProp;
	if (!ImGui::BeginTable("mobspells", 6, flags))
		return;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Mute", ImGuiTableColumnFlags_WidthFixed, 40);
	ImGui::TableSetupColumn("Mob", ImGuiTableColumnFlags_WidthStretch, 2.0f);
	ImGui::TableSetupColumn("Spell", ImGuiTableColumnFlags_WidthStretch, 2.0f);
	ImGui::TableSetupColumn("Casts", ImGuiTableColumnFlags_WidthFixed, 50);
	ImGui::TableSetupColumn("Learned", ImGuiTableColumnFlags_WidthFixed, 70);
	ImGui::TableSetupColumn("Fixed timer", ImGuiTableColumnFlags_WidthFixed, 110);
	ImGui::TableHeadersRow();

	int	row = 0;
	for (auto &[key, m] : MobSpells())
	{
		if (!filter.empty() && !Contains(m.mob, filter) && !Contains(m.spell, filter))
			continue;
		ImGui::PushID(row++);
		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		if (ImGui::Checkbox("##mute", &m.muted))
			AutoCast_SetDirty();
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(m.mob.c_str());
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(m.spell.c_str());
		ImGui::TableNextColumn();
		ImGui::Text("%d", m.casts);
		ImGui::TableNextColumn();
		int	learned = MobSpell_Learned(m);
		if (learned > 0)
			ImGui::Text("%d s", learned);
		else if (MobSpell_Irregular(m))
			ImGui::TextColored(color_dim, "no pace");
		else if (m.saved_interval > 0)
			ImGui::TextColored(color_dim, "%d s", m.saved_interval);
		else
			ImGui::TextColored(color_dim, "-");
		ImGui::TableNextColumn();
		ImGui::SetNextItemWidth(-1);
		if (ImGui::InputInt("##fixed", &m.fixed_interval, 0, 0))
		{
			m.fixed_interval = std::max(0, m.fixed_interval);
			AutoCast_SetDirty();
		}
		ImGui::PopID();
	}
	ImGui::EndTable();
}

// every buff seen on you, with bar / voice choices
void BuffsTab ()
{
	ImGui::Checkbox("Alert when a buff is fading", &cfg.buff_alerts);
	ImGui::SameLine();
	ImGui::SetNextItemWidth(120);
	ImGui::SliderInt("before it fades", &cfg.buff_warn_seconds, 5, 120, "%d s");
	ImGui::SameLine(0, 30);
	ImGui::Checkbox("Show buff bars on the alerts window", &cfg.buff_bars);
	if (!Buffs_Ready())
		ImGui::TextColored(color_bad, "No spells_us.txt next to the log's EverQuest folder, so buffs can't be timed.");
	ImGui::TextColored(color_dim, "Buffs appear here once they land on you. Length is learned when one runs its course (focus items and AAs stretch them).");

	static std::string	filter;
	ImGui::SetNextItemWidth(260);
	ImGui::InputTextWithHint("##bufffilter", "search buffs", &filter);

	// your spells on others: timers
	if (ImGui::CollapsingHeader("Timers for your spells on others", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Checkbox("Show bars for your spells on others", &cfg.target_timers);
		ImGui::SameLine(0, 30);
		ImGui::SetNextItemWidth(120);
		ImGui::SliderInt("warn before it fades##target", &cfg.target_warn_seconds, 2, 60, "%d s");
		ImGui::TextColored(color_dim, "Mez, slow, roots and DoTs on mobs warn by default; buffs you cast on players just get bars.");
		if (Buffs_TargetPrefs().empty())
			ImGui::TextColored(color_dim, "None seen yet: cast something on a mob or a player.");
		for (auto &[spell, p] : Buffs_TargetPrefs())
		{
			if (!filter.empty() && !Contains(spell, filter))
				continue;
			ImGui::PushID(spell.c_str());
			if (ImGui::Checkbox("bar", &p.bar))
				Buffs_SetDirty();
			ImGui::SameLine();
			if (ImGui::Checkbox("warn", &p.warn))
				Buffs_SetDirty();
			ImGui::SameLine();
			char	length[16];
			int		s = Buffs_DataLength(spell);
			snprintf(length, sizeof(length), "%d:%02d", s / 60, s % 60);
			ImGui::Text("%s", spell.c_str());
			ImGui::SameLine();
			ImGui::TextColored(color_dim, "(%s)", length);
			ImGui::PopID();
		}
	}

	// your spells wearing off others
	if (ImGui::CollapsingHeader("Your spells wearing off others", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::TextColored(color_dim, "\"Your <spell> spell has worn off of <target>.\"  On by default when it was on a player, off on a mob.");
		if (Buffs_WornPrefs().empty())
			ImGui::TextColored(color_dim, "None seen yet.");
		for (auto &[spell, w] : Buffs_WornPrefs())
		{
			if (!filter.empty() && !Contains(spell, filter))
				continue;
			ImGui::PushID(spell.c_str());
			if (ImGui::Checkbox("##worn", &w.alert))
				Buffs_SetDirty();
			ImGui::SameLine();
			ImGui::Text("%s", spell.c_str());
			ImGui::PopID();
		}
	}
	ImGui::SeparatorText("Buffs on you");

	ImGuiTableFlags	flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV
		| ImGuiTableFlags_SizingStretchProp;
	if (!ImGui::BeginTable("buffs", 5, flags))
		return;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Alert", ImGuiTableColumnFlags_WidthFixed, 40);
	ImGui::TableSetupColumn("Bar", ImGuiTableColumnFlags_WidthFixed, 34);
	ImGui::TableSetupColumn("Buff", ImGuiTableColumnFlags_WidthStretch, 3.0f);
	ImGui::TableSetupColumn("Spell file", ImGuiTableColumnFlags_WidthFixed, 80);
	ImGui::TableSetupColumn("On you", ImGuiTableColumnFlags_WidthFixed, 80);
	ImGui::TableHeadersRow();

	auto	clock = [](int s, char *buf, int size)
	{
		if (s < 0)
			snprintf(buf, size, "until gone");
		else if (s >= 3600)
			snprintf(buf, size, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
		else if (s > 0)
			snprintf(buf, size, "%d:%02d", s / 60, s % 60);
		else
			snprintf(buf, size, "-");
	};
	int	row = 0;
	for (auto &[name, p] : Buffs_Prefs())
	{
		if (!filter.empty() && !Contains(name, filter))
			continue;
		ImGui::PushID(row++);
		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		if (ImGui::Checkbox("##say", &p.speak))
			Buffs_SetDirty();
		ImGui::TableNextColumn();
		ImGui::BeginDisabled(!cfg.buff_bars);
		if (ImGui::Checkbox("##bar", &p.bar))
			Buffs_SetDirty();
		ImGui::EndDisabled();
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(name.c_str());
		char	buf[32];
		ImGui::TableNextColumn();
		clock(Buffs_DataLength(name), buf, sizeof(buf));
		ImGui::TextColored(color_dim, "%s", buf);
		ImGui::TableNextColumn();
		clock(p.learned, buf, sizeof(buf));
		ImGui::TextUnformatted(buf);
		ImGui::PopID();
	}
	ImGui::EndTable();
}

// Export...: which triggers go into a pack to share, then where it's saved
std::vector<trigger_t>	export_list;		// chosen, waiting for the save dialog

void ExportPopup ()
{
	if (!ImGui::BeginPopup("Export triggers###exportpack"))
		return;
	static int	scope = 0;			// 0 everything, 1 switched on, 2 the picked trigger's folder
	std::string	folder = picked >= 0 && picked < (int)editing.size() ? editing[picked].group : "";
	ImGui::TextUnformatted("Share triggers as a pack (EQLogParser's .tgf.gz: it imports in both).");
	ImGui::RadioButton("Everything", &scope, 0);
	ImGui::RadioButton("Only the switched-on ones", &scope, 1);
	ImGui::BeginDisabled(folder.empty());
	ImGui::RadioButton(folder.empty() ? "The picked trigger's folder (pick a trigger in a folder)"
		: ("The folder \"" + folder + "\" and the folders in it").c_str(), &scope, 2);
	ImGui::EndDisabled();
	if (scope == 2 && folder.empty())
		scope = 0;
	std::vector<trigger_t>	chosen;
	for (const trigger_t &trigger : editing)
	{
		bool	in_folder = !folder.empty() && (trigger.group == folder || trigger.group.rfind(folder + " / ", 0) == 0);
		if (scope == 0 || (scope == 1 && trigger.enabled) || (scope == 2 && in_folder))
			chosen.push_back(trigger);
	}
	ImGui::TextDisabled("%zu triggers. Left out: webhook addresses, sound folders (names are kept), character limits.",
		chosen.size());
	ImGui::BeginDisabled(chosen.empty());
	if (ImGui::Button("Save pack..."))
	{
		export_list = chosen;
		std::string	name = scope == 2 ? folder.substr(folder.rfind(" / ") == std::string::npos ? 0 : folder.rfind(" / ") + 3) : "my-triggers";
		for (char &ch : name)
		{
			if (!isalnum((unsigned char)ch) && ch != '-' && ch != '_')
				ch = '-';
		}
		App_ShowSaveDialog(SDL_GetKeyboardFocus(), PICK_TRIGGER_EXPORT, name + ".tgf.gz");
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndDisabled();
	ImGui::EndPopup();
}

void SpeechBar ()
{
	static const char	*const engines[] = { "Off", "Piper (natural)", "espeak-ng (robotic)" };
	ImGui::SetNextItemWidth(170);
	if (ImGui::Combo("Voice", &cfg.tts_engine, engines, NUM_TTS))
		Speech_Start();
	ImGui::SameLine();
	ImGui::SetNextItemWidth(110);
	ImGui::SliderFloat("Volume", &cfg.tts_volume, 0.0f, 1.0f, "%.2f");
	ImGui::SameLine();
	ImGui::SetNextItemWidth(90);
	if (cfg.tts_engine == TTS_ESPEAK)
		ImGui::SliderInt("Speed", &cfg.espeak_speed, 80, 400);
	else
	{
		ImGui::SliderFloat("Speed", &cfg.piper_speed, 0.5f, 2.0f, "%.2fx");
		if (cfg.tts_engine == TTS_PIPER && ImGui::IsItemDeactivatedAfterEdit())
			Speech_Start();		// Piper takes its speed when it starts
	}
	ImGui::SameLine();
	if (ImGui::Button("Say hello"))
		Speech_Say("Hello " + std::string(Log_Player()) + ", triggers are ready.", true);
	ImGui::SameLine();
	if (ImGui::Button("Silence"))
	{
		Speech_Silence();
		Trig_StopAll(&trigger_engine);
	}
	std::string	problem = Speech_Problem();
	if (!problem.empty())
	{
		ImGui::SameLine();
		ImGui::TextColored(color_bad, "%s", problem.c_str());
	}
}
}

// the voice row, for the settings window too
void UI_SpeechSettings ()
{
	SpeechBar();
}

// at exit: a "Test on my log" still reading is told to stop, then waited for
void Triggers_Shutdown ()
{
	log_test_stop = true;
	if (log_test_thread.joinable())
		log_test_thread.join();
}

void Triggers_Import (const char *path)
{
	if (!loaded)
		Load();
	trigger_import_t	result;
	if (!Trig_Import(path, &result))
	{
		status = "Import failed: " + result.error;
		trigger_editor_open = true;
		return;
	}
	editing.insert(editing.end(), result.triggers.begin(), result.triggers.end());
	dirty = true;
	tree_stale = true;
	char	buf[256];
	snprintf(buf, sizeof(buf), "Imported %zu triggers in %d folders, all off. Tick the folders you want, then Save.%s",
		result.triggers.size(), result.folders,
		result.missing_sounds ? "  (Some played GINA sound files, which aren't in the pack: pick sounds for them.)" : "");
	status = buf;
	trigger_editor_open = true;
}

void UI_TriggerEditor (bool *open)
{
	if (!loaded)
		Load();

	// a pack to write: where the save dialog said
	std::string	export_to = App_TakePicked(PICK_TRIGGER_EXPORT);
	if (!export_to.empty() && !export_list.empty())
	{
		std::string	picked_export = export_to;		// what the save dialog already asked about
		// "test", "test.gz", "test.tgf" and "test.tgf.gz" all become test.tgf.gz
		for (const char *ending : { ".gz", ".tgf" })
		{
			size_t	length = strlen(ending);
			if (export_to.size() > length && export_to.compare(export_to.size() - length, length, ending) == 0)
				export_to.resize(export_to.size() - length);
		}
		export_to += ".tgf.gz";
		// the dialog asked about the name as typed; a different final name gets its own check
		std::error_code	exists_error;
		if (export_to != picked_export && std::filesystem::exists(export_to, exists_error))
			status = "Export failed: " + export_to + " already exists; export again and pick that name to replace it";
		else
		{
			std::string	error;
			int			ends_dropped = 0;
			status = Trig_ExportEqlp(export_list, export_to, &error, &ends_dropped)
				? "Exported " + std::to_string(export_list.size()) + " triggers to " + export_to
					+ (ends_dropped ? " (" + std::to_string(ends_dropped) + " had more than 3 \"ends early\" lines; EQLogParser keeps the first 3)" : "")
				: "Export failed: " + error;
		}
		export_list.clear();
		trigger_editor_open = true;
	}
	std::string	pack = App_TakePicked(PICK_TRIGGER_PACK);
	if (!pack.empty())
		Triggers_Import(pack.c_str());

	std::string	sound = App_TakePicked(PICK_SOUND);
	if (!sound.empty())
	{
		sound_for_trigger = -1;
		for (int i = 0; i < (int)editing.size(); i++)
		{
			if (editing[i].name + "\t" + editing[i].pattern == sound_for_key)
				sound_for_trigger = i;
		}
	}
	if (!sound.empty() && sound_for_trigger >= 0)
	{
		trigger_t	&trigger = editing[sound_for_trigger];
		(sound_for_field == SOUND_END ? trigger.end_sound : trigger.sound) = sound;
		dirty = true;
	}

	ImGui::SetNextWindowSize(ImVec2(1000, 640), ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowPos(ImVec2(40, 40), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin(dirty ? "Triggers *###triggers" : "Triggers###triggers", open))
	{
		ImGui::End();
		return;
	}

	if (ImGui::Button("New"))
	{
		trigger_t	trigger;
		trigger.name = "New trigger";
		trigger.group = picked >= 0 ? editing[picked].group : "General";
		editing.push_back(trigger);
		picked = (int)editing.size() - 1;
		dirty = true;
		tree_stale = true;
	}
	ImGui::SameLine();
	ImGui::BeginDisabled(picked < 0);
	if (ImGui::Button("Copy"))
	{
		trigger_t	trigger = editing[picked];
		trigger.name += " copy";
		trigger.id = 0;		// its own trigger: a new id at the next compile
		editing.push_back(trigger);
		picked = (int)editing.size() - 1;
		dirty = true;
		tree_stale = true;
	}
	ImGui::SameLine();
	if (ImGui::Button("Delete"))
	{
		editing.erase(editing.begin() + picked);
		picked = -1;
		dirty = true;
		tree_stale = true;
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	if (ImGui::Button("Import..."))
		App_ShowOpenDialog(SDL_GetKeyboardFocus(), PICK_TRIGGER_PACK);
	ImGui::SameLine();
	if (ImGui::Button("Export..."))
		ImGui::OpenPopup("Export triggers###exportpack");
	ExportPopup();
	ImGui::SameLine();
	ImGui::BeginDisabled(!dirty);
	if (ImGui::Button("Save"))
		Save();
	ImGui::SameLine();
	if (ImGui::Button("Undo all"))
		Load();
	ImGui::EndDisabled();
	ImGui::SameLine(0, 30);
	SpeechBar();
	if (!status.empty())
		ImGui::TextColored(status.rfind("Import failed", 0) == 0 || status.rfind("Export failed", 0) == 0 ? color_bad : color_good,
			"%s", status.c_str());
	ImGui::Separator();

	if (ImGui::BeginTabBar("editor_tabs"))
	{
		if (ImGui::BeginTabItem("Triggers"))
		{
			ImGui::BeginChild("list", ImVec2(330, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
			TriggerList();
			ImGui::EndChild();
			ImGui::SameLine();
			ImGui::BeginChild("form", ImVec2(0, 0));
			if (picked >= 0 && picked < (int)editing.size())
				TriggerForm(editing[picked]);
			else
				ImGui::TextColored(color_dim, "Pick a trigger on the left, or New.");
			ImGui::EndChild();
			ImGui::EndTabItem();
		}
		char	label[64];
		snprintf(label, sizeof(label), "Mob spells (%zu)###mobspells", MobSpells().size());
		if (ImGui::BeginTabItem(label))
		{
			MobSpellsTab();
			ImGui::EndTabItem();
		}
		snprintf(label, sizeof(label), "Buffs (%zu)###buffs", Buffs_Prefs().size());
		if (ImGui::BeginTabItem(label))
		{
			BuffsTab();
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}

	ImGui::End();
}
