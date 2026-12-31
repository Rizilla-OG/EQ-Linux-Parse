// ui_main.cpp -- the main window: fight list on the left, meters on the
// right (damage, healing, tanking), and a per-ability breakdown for the
// row picked in the meter.

#include "app.h"
#include "damage_kind.h"
#include "files.h"
#include "speech.h"
#include "imgui.h"
#include "pulls.h"
#include "raid_groups.h"
#include "seconds.h"
#include "imgui_stdlib.h"

#include <algorithm>
#include <iterator>
#include <numeric>
#include <set>
#include <unordered_set>
#include <cstdio>
#include <cstring>

namespace
{
const ImVec4 color_self(1.00f, 0.80f, 0.30f, 1.0f);  // the logging character, gold
const ImVec4 color_dim(0.60f, 0.62f, 0.66f, 1.0f);
const ImVec4 color_warn(0.95f, 0.55f, 0.35f, 1.0f);  // out of range, can't see
const ImU32 bar_color = IM_COL32(60, 110, 190, 120);
const ImU32 bar_color_self = IM_COL32(200, 150, 40, 140);

bool IsSelf (const std::string &name)
{
	return name == Log_Player();
}

void FormatClock (time_t t, char *buf, int size)
{
	tm parts;
	gmtime_r(&t, &parts);
	strftime(buf, size, "%H:%M:%S", &parts);
}

void FormatLength (int seconds, char *buf, int size)
{
	snprintf(buf, size, "%d:%02d", seconds / 60, seconds % 60);
}

// a player's bar color: their class when known and wanted, else the default
ImU32 BarColor (const std::string &name, bool self, int alpha)
{
	int cls = cfg.class_colors ? Class_Of(name) : -1;
	if (cls >= 0)
	{
		class_color_t c = Class_Color(cls);
		return IM_COL32(c.r, c.g, c.b, alpha);
	}
	return self ? bar_color_self : bar_color;
}

// fills the current table cell with a player's bar; you get a gold edge
void PlayerBar (double share, const std::string &name, bool self)
{
	ImVec2 min = ImGui::GetCursorScreenPos();
	float width = ImGui::GetContentRegionAvail().x;
	float height = ImGui::GetTextLineHeight();
	ImVec2 max(min.x + width * (float)share, min.y + height);
	ImGui::GetWindowDrawList()->AddRectFilled(min, max, BarColor(name, self, 150), 2.0f);
	if (self && cfg.class_colors && Class_Of(name) >= 0)
		ImGui::GetWindowDrawList()->AddRect(min, max, IM_COL32(230, 180, 50, 255), 2.0f, 0, 1.5f);
}

// next table cell, its text pushed down `pad` to sit centered in a tall row
void NextCell (float pad)
{
	ImGui::TableNextColumn();
	if (pad > 0)
		ImGui::SetCursorPosY(ImGui::GetCursorPosY() + pad);
}

// fills the current table cell with a bar `share` wide behind its text
void CellBar (double share, bool self)
{
	ImVec2 min = ImGui::GetCursorScreenPos();
	float width = ImGui::GetContentRegionAvail().x;
	float height = ImGui::GetTextLineHeight();
	ImGui::GetWindowDrawList()->AddRectFilled(min, ImVec2(min.x + width * (float)share, min.y + height),
		self ? bar_color_self : bar_color, 2.0f);
}

// one selectable fight row; returns true when clicked. Right-click: *mob_casts = show what its mob cast.
// `opened`: a pull's row, with an arrow that opens and closes it (null: one fight)
bool FightRow (const char *label, const fight_t &fight, bool selected, bool live, int64_t total, bool *mob_casts, bool *opened = nullptr)
{
	char clock[16], length[16];
	FormatClock(fight.start, clock, sizeof(clock));
	FormatLength(fight.Seconds(), length, sizeof(length));

	ImGui::TableNextRow();
	ImGui::TableNextColumn();
	// picked rows stand out with a bright fill (the default highlight is too faint to see)
	if (selected)
		ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, IM_COL32(45, 95, 170, 255));
	bool clicked;
	if (opened)
	{
		ImGui::SetNextItemOpen(*opened);
		*opened = ImGui::TreeNodeEx(label, ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_NoTreePushOnOpen);
		clicked = ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen();
	}
	else
		clicked = ImGui::Selectable(label, selected, ImGuiSelectableFlags_SpanAllColumns);
	if (ImGui::BeginPopupContextItem())
	{
		const std::vector<uint32_t> serials = fight.Serials();
		bool has_events = !serials.empty() && serials[0] != 0;  // history days keep only totals
		if (ImGui::MenuItem(has_events ? "Spells it cast" : "Spells it cast (open log only)", nullptr, false, has_events))
			*mob_casts = true;
		// a mob with a one-word name may be a player or a pet the log took for one
		if (isupper((unsigned char)fight.name[0]) && fight.name.find_first_of(" `'") == std::string::npos && ImGui::BeginMenu((fight.name + " is...").c_str()))
		{
			UI_NameFixItems(fight, fight.name);
			ImGui::EndMenu();
		}
		ImGui::EndPopup();
	}
	if (live)
	{
		ImGui::SameLine();
		ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "LIVE");
	}
	else if (fight.killed)
	{
		ImGui::SameLine();
		ImGui::TextColored(color_dim, "(killed)");
	}
	ImGui::TableNextColumn();
	ImGui::TextUnformatted(clock);
	ImGui::TableNextColumn();
	ImGui::TextUnformatted(length);
	ImGui::TableNextColumn();
	ImGui::TextUnformatted(Fmt_Num((double)total));
	return clicked;
}

char fight_search[64];  // the search box over the fight list
std::string fight_zone;  // the zone picker over the fight list ("" = every zone)
const char *const UNKNOWN_ZONE = "(zone not in the log)";

// the zone a fight was in, from "You have entered" lines in the open log
std::string FightZone (const fight_t &fight)
{
	std::string zone = Zone_At(fight.start);
	return zone.empty() ? UNKNOWN_ZONE : zone;
}
std::string fight_search_lower;  // what it says, lowercased (empty: show all)

// a fight the search box lets through: its NPC's name holds the text, any case
bool SearchMatches (const fight_t &fight)
{
	return fight_search_lower.empty() || Str_Lower(fight.name).find(fight_search_lower) != std::string::npos;
}

// one row of the fight list: a fight, or a pull and all of its fights
struct list_row_t
{
	int fight = -1;  // index into the list; -1 = a whole pull
	const pull_t *pull = nullptr;  // the pull it is, or is in (null: the list isn't by pull)

	std::vector<int> Fights () const { return fight >= 0 ? std::vector<int>{ fight } : pull->fights; }
};

// clicking a row: plain picks its fights, Ctrl adds them or takes them away, Shift picks every row from the last one clicked
void ClickRow (view_t *view, const std::vector<list_row_t> &rows, int clicked)
{
	static std::vector<int> anchor;  // the fights of the last row clicked: a Shift range starts there
	const ImGuiIO &io = ImGui::GetIO();
	const std::vector<int> fights = rows[clicked].Fights();
	std::vector<int> &picks = view->picks;
	auto is_picked = [&picks] (int fight)
	{ return std::find(picks.begin(), picks.end(), fight) != picks.end(); };

	if (io.KeyShift && !io.KeyCtrl && view->pick >= 0)
	{
		if (std::find(anchor.begin(), anchor.end(), view->pick) == anchor.end())
			anchor = { view->pick };  // picked some other way
		auto from = std::find_if(rows.begin(), rows.end(), [] (const list_row_t &row)
			{ return row.Fights() == anchor; });
		if (from != rows.end())
		{
			const int first = (int)(from - rows.begin());
			std::set<int> range;  // an opened pull's fights have rows of their own too
			for (int row = std::min(first, clicked); row <= std::max(first, clicked); row++)
			{
				const std::vector<int> in_row = rows[row].Fights();
				range.insert(in_row.begin(), in_row.end());
			}
			picks.assign(range.begin(), range.end());
			return;  // the range keeps its first end as the anchor
		}
	}

	if (io.KeyCtrl)
	{
		if (picks.empty() && view->pick >= 0)
			picks.push_back(view->pick);
		if (std::all_of(fights.begin(), fights.end(), is_picked))
		{
			// dropped: the anchor moves to a fight still picked (none: back to live)
			for (int fight : fights)
				picks.erase(std::remove(picks.begin(), picks.end(), fight), picks.end());
		}
		else
		{
			std::copy_if(fights.begin(), fights.end(), std::back_inserter(picks), [&] (int fight)
				{ return !is_picked(fight); });
		}
	}
	else
		picks = fights;
	anchor = fights;
	view->pick = picks.empty() ? -1 : picks.back();
	if (picks.size() == 1)
		picks.clear();
}

// the "By pull" switch over the fight list
void PullSwitch ()
{
	const float width = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize("By pull").x;
	ImGui::SameLine();
	if (ImGui::GetContentRegionAvail().x < width)
		ImGui::NewLine();  // a narrow list: on its own line
	ImGui::Checkbox("By pull", &cfg.by_pull);
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("One row for a boss and its adds: mobs fought together, or up to %d s apart, add up.\nThe arrow shows each mob. The gap is in File > Settings > General.", cfg.pull_gap);
}

void DayPicker (view_t *view)
{
	const std::vector<std::string> &days = History_Days();
	std::string label = view->day.empty() ? "Open log (live)" : History_DayLabel(view->day);
	ImGui::SetNextItemWidth(-1);
	if (!ImGui::BeginCombo("##day", label.c_str()))
		return;
	if (ImGui::Selectable("Open log (live)", view->day.empty()))
	{
		view->day.clear();
		view->pick = -1;
		view->picks.clear();
	}
	for (const std::string &day : days)
	{
		if (ImGui::Selectable((History_DayLabel(day) + "##" + day).c_str(), view->day == day))
		{
			view->day = day;
			view->pick = -1;
			view->picks.clear();
		}
	}
	ImGui::EndCombo();
}

void FightList (const session_t *session, view_t *view)
{
	DayPicker(view);
	// a night's summary: every fight shown (or every kill) combined in one
	enum
	{
		COMBINE_NONE,
		COMBINE_ALL,
		COMBINE_KILLS
	};
	int combine = COMBINE_NONE;
	// search the fight list by NPC name; "all" and "kills" then combine just those
	ImGui::SetNextItemWidth(fight_search[0] ? -ImGui::GetFrameHeightWithSpacing() : -1);
	ImGui::InputTextWithHint("##fightsearch", "Search NPCs...", fight_search, sizeof(fight_search));
	if (fight_search[0])
	{
		ImGui::SameLine(0, 4);
		if (ImGui::Button("x##clearsearch", ImVec2(ImGui::GetFrameHeight(), 0)))
			fight_search[0] = 0;
	}
	fight_search_lower = Str_Lower(fight_search);

	// eqlp: pick a zone, then "all" or "kills" combines just that zone's fights (a night's DPS there)
	const std::vector<fight_t> &zone_list = View_Fights(view, session);
	static std::vector<std::string> zones;
	static size_t zones_for_size;
	static std::string zones_for_key;
	std::string zones_key = view->day + " " + std::to_string(session->opens) + " " + std::to_string(History_DayVersion(view->day));
	if (zones_for_key != zones_key || zones_for_size != zone_list.size())
	{
		zones_for_key = zones_key;
		zones_for_size = zone_list.size();
		zones.clear();
		for (const fight_t &fight : zone_list)
		{
			std::string zone = FightZone(fight);
			if (std::find(zones.begin(), zones.end(), zone) == zones.end())
				zones.push_back(zone);
		}
		if (!fight_zone.empty() && std::find(zones.begin(), zones.end(), fight_zone) == zones.end())
			fight_zone.clear();  // a day without that zone
	}
	if (zones.size() > 1 || (zones.size() == 1 && zones[0] != UNKNOWN_ZONE) || !fight_zone.empty())
	{
		ImGui::SetNextItemWidth(-1);
		if (ImGui::BeginCombo("##fightzone", fight_zone.empty() ? "Every zone" : fight_zone.c_str()))
		{
			if (ImGui::Selectable("Every zone", fight_zone.empty()))
				fight_zone.clear();
			for (const std::string &zone : zones)
			{
				if (ImGui::Selectable(zone.c_str(), zone == fight_zone))
					fight_zone = zone;
			}
			ImGui::EndCombo();
		}
	}
	if (view->picks.size() > 1)
	{
		ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "%zu fights picked", view->picks.size());
		ImGui::SameLine();
		if (ImGui::SmallButton("clear"))
		{
			view->picks.clear();
			view->pick = -1;
		}
		ImGui::SameLine();
	}
	ImGui::TextDisabled("Ctrl/Shift-click to combine");
	ImGui::SameLine();
	if (ImGui::SmallButton("all"))
		combine = COMBINE_ALL;
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Combine every fight in the list: a summary of the whole log or day");
	ImGui::SameLine();
	if (ImGui::SmallButton("kills"))
		combine = COMBINE_KILLS;
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Combine every fight in the list that ended in a kill");

	ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
	if (!ImGui::BeginTable("fights", 4, flags))
		return;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Fight", ImGuiTableColumnFlags_WidthStretch, 3.0f);
	ImGui::TableSetupColumn("Start", ImGuiTableColumnFlags_WidthStretch, 1.1f);
	ImGui::TableSetupColumn("Len", ImGuiTableColumnFlags_WidthStretch, 0.8f);
	ImGui::TableSetupColumn("Damage", ImGuiTableColumnFlags_WidthStretch, 1.1f);
	ImGui::TableHeadersRow();

	// a row's right-click pick: show that fight, on the Casts tab's mob list
	auto show_mob_casts = [view] (const std::vector<int> &fights)
	{
		view->pick = fights.empty() ? -1 : fights.back();
		view->picks = fights.size() > 1 ? fights : std::vector<int>();
		view->tab = NUM_MODES + 3;
		view->force_tab = true;
		UI_CastsShowMobs();
	};
	bool mob_casts = false;

	// the open log: what's being fought now (or the last pull) on top
	if (view->day.empty())
	{
		bool fighting;
		const fight_t &live = Meter_LiveFight(session, &fighting);
		bool on_live = view->pick < 0 && view->picks.empty();
		if (fighting)
		{
			std::string label = (live.name.empty() ? "(starting)" : live.name) + "##live";
			if (FightRow(label.c_str(), live, on_live, true, Meter_PlayerTotal(live), &mob_casts))
			{
				view->pick = -1;
				view->picks.clear();
			}
		}
		else if (!live.people.empty())
		{
			std::string label = "Last pull: " + live.name + "##lastpull";
			if (FightRow(label.c_str(), live, on_live, false, Meter_PlayerTotal(live), &mob_casts))
			{
				view->pick = -1;
				view->picks.clear();
			}
		}
		if (mob_casts)
			show_mob_casts({});
	}

	// each fight's player damage, worked out once per list (finished fights
	// don't change; the list only grows or is swapped)
	const std::vector<fight_t> &list = View_Fights(view, session);
	static std::string totals_for;  // which list: open log + reopen count, or day + version
	static std::vector<int64_t> totals;
	std::string list_key = view->day.empty() ? "log " + std::to_string(session->opens)
											 : view->day + " " + std::to_string(History_DayVersion(view->day));
	if (totals_for != list_key || totals.size() > list.size())
	{
		totals_for = list_key;
		totals.clear();
	}
	while (totals.size() < list.size())
		totals.push_back(Meter_PlayerTotal(list[totals.size()]));

	const std::unordered_set<int> picked_set(view->picks.begin(), view->picks.end());
	auto is_picked = [&] (int i)
	{ return view->picks.empty() ? view->pick == i : picked_set.count(i) > 0; };
	auto is_wanted = [&] (int i)
	{ return (!cfg.hide_small_fights || totals[i] >= SMALL_FIGHT_DAMAGE) && (fight_zone.empty() || FightZone(list[i]) == fight_zone); };

	// by pull: put together again only when the list or what's shown of it changes
	static std::vector<pull_t> pulls;
	if (cfg.by_pull)
	{
		static std::string pulls_for;
		const std::string key = list_key + " " + std::to_string(list.size()) + " " + std::to_string(cfg.pull_gap) + (cfg.hide_small_fights ? " big " : " all ") + fight_zone;
		if (pulls_for != key)
		{
			pulls_for = key;
			std::vector<int> wanted;
			for (int i = 0; i < (int)list.size(); i++)
			{
				if (is_wanted(i))
					wanted.push_back(i);
			}
			pulls = Pulls_Find(list, wanted, cfg.pull_gap);
		}
	}

	// rows to show, newest first; only the ones on screen are drawn. A
	// picked fight always shows; the search box keeps NPCs whose name matches
	// (by pull: every pull that has one)
	static std::vector<list_row_t> rows;
	std::vector<int> shown;  // every fight in them, for "all" and "kills"
	rows.clear();
	if (cfg.by_pull)
	{
		for (auto pull = pulls.rbegin(); pull != pulls.rend(); ++pull)
		{
			if (std::none_of(pull->fights.begin(), pull->fights.end(), [&list] (int i)
					{ return SearchMatches(list[i]); }))
				continue;
			const bool single = pull->fights.size() == 1;
			rows.push_back({ single ? pull->fights[0] : -1, &*pull });
			if (!single && view->open_pulls.count(pull->header.start))
				std::transform(pull->fights.begin(), pull->fights.end(), std::back_inserter(rows), [&] (int i)
					{ return list_row_t{ i, &*pull }; });
			if (combine != COMBINE_NONE)
				shown.insert(shown.end(), pull->fights.begin(), pull->fights.end());
		}
	}
	else
	{
		for (int i = (int)list.size() - 1; i >= 0; i--)
		{
			if (!is_picked(i) && !(is_wanted(i) && SearchMatches(list[i])))
				continue;
			rows.push_back({ i, nullptr });
			if (combine != COMBINE_NONE)
				shown.push_back(i);
		}
	}
	if (combine != COMBINE_NONE)
	{
		view->picks.clear();
		std::copy_if(shown.begin(), shown.end(), std::back_inserter(view->picks), [&] (int i)
			{ return combine == COMBINE_ALL || list[i].killed; });
		view->pick = view->picks.empty() ? -1 : view->picks.back();
		if (view->picks.size() == 1)
			view->picks.clear();
	}

	const float step = ImGui::GetTreeNodeToLabelSpacing();  // the room an arrow takes
	int clicked = -1;
	ImGuiListClipper clipper;
	clipper.Begin((int)rows.size());
	while (clipper.Step())
	{
		for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; r++)
		{
			const list_row_t &row = rows[r];
			mob_casts = false;
			char label[96];
			if (row.fight >= 0)
			{
				const fight_t &fight = list[row.fight];
				const float indent = !row.pull ? 0 : row.pull->fights.size() == 1 ? step
																				  : 2 * step;
				snprintf(label, sizeof(label), "%s##%d", fight.name.empty() ? "?" : fight.name.c_str(), row.fight);
				if (indent > 0)
					ImGui::Indent(indent);
				if (FightRow(label, fight, is_picked(row.fight), false, totals[row.fight], &mob_casts))
					clicked = r;
				if (indent > 0)
					ImGui::Unindent(indent);
			}
			else
			{
				const pull_t &pull = *row.pull;
				bool open = view->open_pulls.count(pull.header.start) > 0;
				// all of it picked; closed, it also stands in for the ones picked inside
				const bool selected = open ? std::all_of(pull.fights.begin(), pull.fights.end(), is_picked)
										   : std::any_of(pull.fights.begin(), pull.fights.end(), is_picked);
				const int64_t total = std::accumulate(pull.fights.begin(), pull.fights.end(), int64_t(0), [] (int64_t sum, int i)
					{ return sum + totals[i]; });
				snprintf(label, sizeof(label), "%s##pull%lld", pull.header.name.c_str(), (long long)pull.header.start);
				if (FightRow(label, pull.header, selected, false, total, &mob_casts, &open))
					clicked = r;
				if (open)
					view->open_pulls.insert(pull.header.start);
				else
					view->open_pulls.erase(pull.header.start);
			}
			if (mob_casts)
				show_mob_casts(row.Fights());
		}
	}
	if (clicked >= 0)
		ClickRow(view, rows, clicked);
	ImGui::EndTable();
}

// a raid group's row: a click shows or hides its players
void GroupCell (view_t *view, const std::string &group, const std::string &specials, const std::string &specials_tip)
{
	const bool open = view->open_groups.count(group) > 0;
	if (ImGui::Selectable(((open ? "- " : "+ ") + group + specials + "##" + group).c_str(), false, ImGuiSelectableFlags_SpanAllColumns))
	{
		if (open)
			view->open_groups.erase(group);
		else
			view->open_groups.insert(group);
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Click to %s its players%s", open ? "hide" : "show", specials_tip.c_str());
}

// a player's row: a click picks them for the breakdown, a right-click sets their class or says who they are
void PlayerCell (view_t *view, const std::string &player, const std::string &label, const std::string &specials_tip, bool whole)
{
	if (ImGui::Selectable((label + "##" + player).c_str(), !whole && view->person == player, ImGuiSelectableFlags_SpanAllColumns))
		view->person = player;
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("%s  (right-click: class, or who this is)%s", Class_Long(Class_Of(player)), specials_tip.c_str());
	if (!ImGui::BeginPopupContextItem())
		return;
	if (player != Log_Player() && ImGui::BeginMenu((player + " is...").c_str()))
	{
		UI_NameFixItems(view->fight, player);
		ImGui::EndMenu();
	}
	UI_PetsOfItems(view->fight, player);
	if (player.find(' ') != std::string::npos || Fight_IsUnclaimedPet(player) || app_session.log.pets.count(player))
	{
		ImGui::EndPopup();
		return;  // a pet has no class
	}
	ImGui::Separator();
	ImGui::TextDisabled("Class:");
	for (int class_id = 0; class_id < NUM_CLASSES; class_id++)
	{
		if (ImGui::MenuItem(Class_Long(class_id), nullptr, Class_Of(player) == class_id))
			Class_Set(player, class_id);
	}
	ImGui::Separator();
	if (ImGui::MenuItem("Don't know (guess again)"))
		Class_Set(player, -1);
	ImGui::EndPopup();
}

// eqlp: the "By raid group" switch over the meter tables; only for fights with more players than one group holds
void GroupSwitch (const view_t &view)
{
	const int players = (int)std::count_if(view.fight.people.begin(), view.fight.people.end(), [] (const auto &entry)
		{ return !entry.second.is_npc; });
	if (players <= 6)
		return;
	const bool known = view.group_count >= 2;
	bool shown = known && cfg.raid_groups;
	ImGui::BeginDisabled(!known);
	if (ImGui::Checkbox("By raid group", &shown))
		cfg.raid_groups = shown;
	ImGui::EndDisabled();
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
		ImGui::SetTooltip("Adds the players up by raid group. The groups come from /who raid (or /outputfile raidlist):\neach fight uses the list nearest to it that night, so do it again when groups change.");
	ImGui::SameLine();
	if (known)
		ImGui::TextColored(color_dim, "%d of %d in a known group", view.grouped_players, players);
	else
		ImGui::TextColored(color_dim, "groups not known: type /who raid in game");
}

// "4210 at 1:23 (20:16:01)"
std::string PeakText (const fight_t &fight, const peak_second_t &peak)
{
	char clock[32], length[16];
	FormatClock(peak.at, clock, sizeof(clock));
	FormatLength((int)std::max<time_t>(0, peak.at - fight.start), length, sizeof(length));
	return std::string(Fmt_Num((double)peak.amount)) + " at " + length + " (" + clock + ")";
}

std::string BusyText (const fight_t &fight, int busy)
{
	char busy_length[16], length[16];
	FormatLength(busy, busy_length, sizeof(busy_length));
	FormatLength(fight.Seconds(), length, sizeof(length));
	return std::string(busy_length) + " of " + length;
}

int BusyPercent (const fight_t &fight, int busy)
{
	return std::min(100, (int)(100.0 * busy / std::max(1, fight.Seconds()) + 0.5));
}

// the best (or worst) second, and with `busy` the busy time: two table cells, or one
void SecondCells (float pad, const fight_t &fight, const peak_second_t &peak, const int32_t *busy)
{
	NextCell(pad);
	if (peak.amount > 0)
	{
		ImGui::TextUnformatted(Fmt_Num((double)peak.amount));
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("The most in one second: %s", PeakText(fight, peak).c_str());
	}
	if (!busy)
		return;
	NextCell(pad);
	ImGui::Text("%d%%", BusyPercent(fight, *busy));
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Busy for %s\n(up to %d s of quiet between two actions counts as busy)", BusyText(fight, *busy).c_str(), BUSY_GAP);
}

// the same as lines for the tooltip on a name
std::string SecondsTip (const fight_t &fight, const combatant_t &person, meter_mode_t mode)
{
	const peak_second_t &peak = mode == MODE_DAMAGE ? person.best_damage : mode == MODE_HEALING ? person.best_healing
																								: person.worst_taken;
	if (peak.amount <= 0)
		return "";
	std::string tip = std::string(mode == MODE_TANKING ? "\nWorst second: " : "\nBest second: ") + PeakText(fight, peak);
	if (mode != MODE_TANKING)
	{
		const int busy = mode == MODE_DAMAGE ? person.busy_damage : person.busy_healing;
		tip += "\nBusy: " + BusyText(fight, busy) + " (" + std::to_string(BusyPercent(fight, busy)) + "%)";
	}
	return tip;
}

// people ranked for one meter mode, with the extra columns that mode needs
ImVec2 meter_rect_min, meter_rect_max;  // the meter table on screen, last frame

// whole: every row, no scrolling, nothing picked (the picture Post to Discord sends)
void MeterTable (view_t *view, meter_mode_t mode, bool whole = false)
{
	const bool by_group = Groups_Shown(*view);
	static std::vector<meter_row_t> ranked;
	Meter_Rows(Groups_TableFight(*view), mode, &ranked);
	const double top_share = ranked.empty() ? 1 : ranked[0].share;

	// eqlp: by raid group: an opened group has its players under it, best first
	struct table_row_t
	{
		meter_row_t meter;
		const combatant_t *person = nullptr;
		int place = 0;  // in the raid, or in the group
		bool member = false;  // a player under their group
	};
	static std::vector<table_row_t> rows;
	rows.clear();
	static std::vector<meter_row_t> players;
	players.clear();
	if (by_group && !view->open_groups.empty())
		Meter_Rows(view->fight, mode, &players);
	for (int i = 0; i < (int)ranked.size(); i++)
	{
		rows.push_back({ ranked[i], &Groups_TableFight(*view).people.at(ranked[i].name), i + 1, false });
		if (!by_group || !view->open_groups.count(ranked[i].name))
			continue;
		int place = 0;
		for (const meter_row_t &player : players)
		{
			if (RaidGroups_Name(view->groups, player.name) == ranked[i].name)
				rows.push_back({ player, &view->fight.people.at(player.name), ++place, true });
		}
	}

	// eqlp: DPS over each player's own damage time, SDPS over the whole fight (EQLogParser's names)
	static const std::vector<const char *> all_headers[NUM_MODES] = {
		{ "Total", "DPS", "SDPS", "%", "Best sec", "Busy", "Melee", "Spell/DoT", "DS", "Max hit" },
		{ "Healed", "HPS", "%", "Best sec", "Busy", "Overheal", "OH %", "Top heal" },
		{ "Taken", "Worst sec", "Melee", "Spell", "Hits", "Avoid %", "Healed in", "Deaths" },
	};
	const std::vector<const char *> &headers = all_headers[mode];
	const int columns = (int)headers.size() + 2;

	ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
	if (!whole)
		flags |= ImGuiTableFlags_ScrollY;
	const float table_width = ImGui::GetContentRegionAvail().x;
	if (!ImGui::BeginTable("meter_fit", columns, flags, ImVec2(0, whole ? 0.0f : ImGui::GetContentRegionAvail().y * 0.6f)))
		return;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 24.0f);
	// eqlp: numbers only as wide as they need, Name room for a long name and its bar, the last column takes the rest
	float name_width = ImGui::CalcTextSize("MNK  Abcdefghijklmnop").x + 60.0f;
	if (cfg.class_tags && cfg.class_icons)
		name_width += ImGui::GetTextLineHeight() * 1.6f + 4;
	ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, name_width);
	float number_width = ImGui::CalcTextSize("888.8k").x + ImGui::GetStyle().CellPadding.x * 2 + 16.0f;
	// eqlp: best second and busy time need the open log's records, and room: a narrow window keeps the other columns
	// readable, and hovering a name still tells both
	const bool seconds = view->has_seconds && table_width > 24.0f + name_width + number_width * (float)headers.size();
	for (int i = 0; i < columns - 2; i++)
	{
		const char *header = headers[i];
		const bool needs_seconds = !strcmp(header, "Best sec") || !strcmp(header, "Busy") || !strcmp(header, "Worst sec");
		if (needs_seconds)
			ImGui::TableSetupColumn(header, ImGuiTableColumnFlags_WidthFixed | (seconds ? 0 : ImGuiTableColumnFlags_Disabled), number_width);
		else if (i == columns - 3)
			ImGui::TableSetupColumn(header, ImGuiTableColumnFlags_WidthStretch);
		else
			ImGui::TableSetupColumn(header, ImGuiTableColumnFlags_WidthFixed, std::max(number_width, ImGui::CalcTextSize(header).x + 16.0f));
	}
	ImGui::TableHeadersRow();

	// eqlp: class icons get taller rows, everything else centered in them
	float line = ImGui::GetTextLineHeight();
	float icon_h = cfg.class_tags && cfg.class_icons ? line * 2.0f : 0.0f;
	float pad = icon_h > 0 ? (icon_h - line) / 2 : 0.0f;
	float icon_slot = icon_h * 0.8f + 4;  // fixed, so the bars and names line up
	for (int i = 0; i < (int)rows.size(); i++)
	{
		const meter_row_t &row = rows[i].meter;
		const combatant_t &person = *rows[i].person;
		const bool group = by_group && !rows[i].member;
		const bool self = !group && IsSelf(row.name);

		ImGui::TableNextRow(ImGuiTableRowFlags_None, icon_h > 0 ? icon_h + ImGui::GetStyle().CellPadding.y * 2 : 0.0f);
		NextCell(pad);
		if (rows[i].member)
			ImGui::TextColored(color_dim, "%d", rows[i].place);
		else
			ImGui::Text("%d", rows[i].place);
		NextCell(pad);
		if (rows[i].member)
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 14);  // under their group
		if (icon_h > 0 && !group)
		{
			// eqlp: the icon on the plain background left of the bar, where it reads best
			int cls = Class_Of(row.name);
			ImVec2 at = ImGui::GetCursorScreenPos();
			float icon_w = ClassIcons_Width(cls, icon_h);
			if (icon_w > 0)
				ClassIcons_Draw(ImGui::GetWindowDrawList(), cls, at.x + (icon_slot - icon_w) / 2, at.y - pad, icon_h, false);
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + icon_slot);
		}
		PlayerBar(row.share / top_share, row.name, self);
		if (self)
			ImGui::PushStyleColor(ImGuiCol_Text, color_self);
		const char *tag = cfg.class_tags ? Class_Short(Class_Of(row.name)) : "";
		// eqlp: Harm Touch, Mana Burn, Life Burn landed, marked after the name as EQLogParser marks them
		std::string specials;
		std::string specials_tip;
		if (mode == MODE_DAMAGE)
		{
			for (int special = 0; special < NUM_SPECIALS; special++)
			{
				int times = person.specials[special];
				if (!times)
					continue;
				specials += std::string("  ") + Fight_SpecialShort(special) + (times > 1 ? "x" + std::to_string(times) : "");
				specials_tip += std::string("\n") + Fight_SpecialName(special) + " x" + std::to_string(times);
			}
		}
		if (view->has_seconds)
			specials_tip += SecondsTip(view->fight, person, mode);
		if (group)
			GroupCell(view, row.name, specials, specials_tip);
		else
			PlayerCell(view, row.name, (tag[0] ? std::string(tag) + "  " : std::string()) + row.name + specials, specials_tip, whole);
		if (self)
			ImGui::PopStyleColor();

		switch (mode)
		{
		case MODE_DAMAGE:
			NextCell(pad);
			ImGui::TextUnformatted(Fmt_Num((double)row.total));
			NextCell(pad);
			ImGui::TextUnformatted(Fmt_Num(row.own_per_second));
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("DPS over %s's own time: %d:%02d from first to last hit\n(fights 6 s or less apart count as one)",
					row.name.c_str(), row.own_seconds / 60, row.own_seconds % 60);
			NextCell(pad);
			ImGui::TextUnformatted(Fmt_Num(row.per_second));
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("SDPS: DPS over the whole fight");
			NextCell(pad);
			ImGui::Text("%.1f", row.share * 100);
			SecondCells(pad, view->fight, person.best_damage, &person.busy_damage);
			NextCell(pad);
			ImGui::TextUnformatted(Fmt_Num((double)person.dmg_melee));
			NextCell(pad);
			ImGui::TextUnformatted(Fmt_Num((double)(person.dmg_nuke + person.dmg_dot)));
			NextCell(pad);
			ImGui::TextUnformatted(Fmt_Num((double)person.dmg_ds));
			NextCell(pad);
			ImGui::Text("%d %s", person.max_hit, person.max_hit_with.c_str());
			break;

		case MODE_HEALING:
		{
			std::string top;
			int64_t best = 0;
			for (auto &[spell, ability] : person.heals_by)
			{
				if (ability.total > best)
				{
					best = ability.total;
					top = spell;
				}
			}
			double full = (double)(person.heal_out + person.overheal_out);
			NextCell(pad);
			ImGui::TextUnformatted(Fmt_Num((double)row.total));
			NextCell(pad);
			ImGui::TextUnformatted(Fmt_Num(row.per_second));
			NextCell(pad);
			ImGui::Text("%.1f", row.share * 100);
			SecondCells(pad, view->fight, person.best_healing, &person.busy_healing);
			NextCell(pad);
			ImGui::TextUnformatted(Fmt_Num((double)person.overheal_out));
			NextCell(pad);
			ImGui::Text("%.0f", full > 0 ? 100.0 * person.overheal_out / full : 0.0);
			NextCell(pad);
			ImGui::TextUnformatted(top.c_str());
			break;
		}

		case MODE_TANKING:
		{
			// eqlp: a rune absorbing the blow (or INVULNERABLE) isn't avoidance: the hit landed (EQLogParser counts it so)
			int avoided = 0;
			for (int k = 0; k < MISS_INVULN; k++)
				avoided += person.avoided[k];
			int swings = avoided + person.hits_taken + person.avoided[MISS_INVULN] + person.avoided[MISS_ABSORB];
			NextCell(pad);
			ImGui::TextUnformatted(Fmt_Num((double)row.total));
			SecondCells(pad, view->fight, person.worst_taken, nullptr);
			NextCell(pad);
			ImGui::TextUnformatted(Fmt_Num((double)person.taken_melee));
			NextCell(pad);
			ImGui::TextUnformatted(Fmt_Num((double)person.taken_spell));
			NextCell(pad);
			ImGui::Text("%d", person.hits_taken);
			NextCell(pad);
			ImGui::Text("%.0f", swings ? 100.0 * avoided / swings : 0.0);
			NextCell(pad);
			ImGui::TextUnformatted(Fmt_Num((double)person.heal_in));
			NextCell(pad);
			ImGui::Text("%d", person.deaths);
			break;
		}

		default:
			break;
		}
	}
	ImGui::EndTable();
	// where the table sits, for Copy image
	meter_rect_min = ImGui::GetItemRectMin();
	meter_rect_max = ImGui::GetItemRectMax();
}

// abilities of the picked person: damage (or heals on the healing tab),
// or for tanking, how the hits on them went
void Breakdown (const session_t *session, view_t *view, meter_mode_t mode)
{
	auto it = view->fight.people.find(view->person);
	if (it == view->fight.people.end())
	{
		ImGui::TextColored(color_dim, "Click a name above to see its abilities.");
		return;
	}
	const combatant_t &person = it->second;

	// healing and tanking: abilities (or avoids) on the left, who on the right
	bool split = mode == MODE_HEALING || mode == MODE_TANKING;
	if (split)
		ImGui::BeginChild("breakdown_left", ImVec2(ImGui::GetContentRegionAvail().x * 0.52f, 0));

	if (mode == MODE_TANKING)
	{
		static const char *const kinds[] = { "Miss", "Parry", "Dodge", "Riposte", "Block", "Invulnerable", "Absorb" };
		ImGui::Text("%s -- hits taken %d", view->person.c_str(), person.hits_taken);
		for (int k = 0; k <= MISS_ABSORB; k++)
		{
			if (person.avoided[k])
				ImGui::BulletText("%s: %d", kinds[k], person.avoided[k]);
		}
		if (person.resisted)
		{
			ImGui::BulletText("Spells resisted: %d", person.resisted);
		}
		ImGui::EndChild();
		ImGui::SameLine();
		ImGui::BeginChild("breakdown_right", ImVec2(0, 0));
		UI_WhoTable(session, view, mode);
		ImGui::EndChild();
		return;
	}

	// eqlp: damage rows read "Punch (Melee)", "Envenomed Bolt (DoT Tick)"; "By type"
	// folds them into one row per kind, the way EQLogParser groups damage
	static bool damage_by_type;
	std::vector<std::pair<std::string, ability_stats_t>> sorted;
	if (mode == MODE_HEALING)
		sorted.assign(person.heals_by.begin(), person.heals_by.end());
	else
	{
		std::unordered_map<std::string, ability_stats_t> rows;
		for (auto &[key, ability] : person.damage_by)
		{
			std::string name;
			damage_kind_t kind;
			Damage_SplitKey(key, &name, &kind);
			kind = Damage_Resolve(kind, name, !person.is_npc);
			std::string label = damage_by_type ? std::string(Damage_KindLabel(kind)) : Damage_RowLabel(name, kind);
			ability_stats_t &row = rows[label];
			row.total += ability.total;
			row.count += ability.count;
			row.crits += ability.crits;
			if (ability.max > row.max)
				row.max = ability.max;
		}
		sorted.assign(rows.begin(), rows.end());
	}
	std::sort(sorted.begin(), sorted.end(), [] (const auto &a, const auto &b)
		{ return a.second.total > b.second.total; });
	int64_t sum = std::accumulate(sorted.begin(), sorted.end(), int64_t(0),
		[] (int64_t subtotal, const auto &ability)
		{ return subtotal + ability.second.total; });

	ImGui::Text("%s -- %s", view->person.c_str(), mode == MODE_HEALING ? "heals" : "damage");
	if (mode != MODE_HEALING)
	{
		ImGui::SameLine();
		ImGui::Checkbox("By type", &damage_by_type);
		// eqlp: melee uptime, and how often the swing failed for range or sight
		if (person.melee_seconds > 0)
		{
			int fight_seconds = std::max(1, view->fight.Seconds());
			ImGui::SameLine(0, 20);
			ImGui::TextColored(color_dim, "melee %d%% of the fight", std::min(100, 100 * person.melee_seconds / fight_seconds));
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%d s swinging of %d s (gaps of up to %d s between swings count)", person.melee_seconds, fight_seconds, MELEE_GAP);
		}
		if (person.too_far || person.no_sight)
		{
			ImGui::SameLine(0, 20);
			ImGui::TextColored(color_warn, "too far %d, can't see %d", person.too_far, person.no_sight);
		}
		if (person.feign_fails)
		{
			ImGui::SameLine(0, 20);
			ImGui::TextColored(color_warn, "feign failed %d", person.feign_fails);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("\"%s has fallen to the ground.\" %d time%s this fight", view->person.c_str(), person.feign_fails, person.feign_fails == 1 ? "" : "s");
		}
		if (person.mez_breaks)
		{
			ImGui::SameLine(0, 20);
			ImGui::TextColored(color_warn, "broke mez %d", person.mez_breaks);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("\"... has been awakened by %s.\" %d time%s this fight", view->person.c_str(), person.mez_breaks, person.mez_breaks == 1 ? "" : "s");
		}

		// eqlp: hits by tag (crits are in the table): "Riposte 12  Flurry 40  Double Bow Shot 200"
		int all_hits = std::max(1, std::accumulate(sorted.begin(), sorted.end(), 0, [] (int count, const auto &ability)
									   { return count + ability.second.count; }));
		bool first_tag = true;
		for (int bit = 1; bit < NUM_HIT_TAGS; bit++)
		{
			if (!person.tag_hits[bit])
				continue;
			if (!first_tag)
				ImGui::SameLine(0, 16);
			first_tag = false;
			ImGui::TextColored(color_dim, "%s %d", Fight_TagName(bit), person.tag_hits[bit]);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s: %d hits (%.1f%% of their hits), %s damage (%.1f%%)", Fight_TagName(bit), person.tag_hits[bit],
					100.0 * person.tag_hits[bit] / all_hits, Fmt_Num((double)person.tag_damage[bit]),
					sum > 0 ? 100.0 * person.tag_damage[bit] / sum : 0.0);
		}

		// eqlp: their disciplines: times started, and their DPS while each was up against the rest of the fight
		struct disc_total_t
		{
			std::vector<time_t> starts;
			int seconds = 0;
			int64_t damage = 0;
		};
		std::map<std::string, disc_total_t> discs;
		for (const disc_use_t &use : Discs_InFight(session, view))
		{
			if (use.player != view->person)
				continue;
			disc_total_t &total = discs[use.disc];
			total.starts.push_back(use.start);
			total.seconds += Discs_SecondsInFight(use, view->fight);
			total.damage += use.damage;
		}
		int64_t all_damage = fight_t::DamageOut(person);
		for (auto &[disc, total] : discs)
		{
			std::string when;
			for (time_t start : total.starts)
			{
				long at = (long)(start - view->fight.start);
				char clock[24];
				snprintf(clock, sizeof(clock), "%s%s%ld:%02ld", when.empty() ? "" : ", ", at < 0 ? "-" : "", labs(at) / 60, labs(at) % 60);
				when += clock;
			}
			double during = (double)total.damage / std::max(1, total.seconds);
			int rest_seconds = view->fight.Seconds() - total.seconds;
			double rest = rest_seconds > 0 ? (double)(all_damage - total.damage) / rest_seconds : 0;
			std::string name = disc;
			size_t cut = name.rfind(" Discipline");
			if (cut != std::string::npos)
				name.erase(cut);
			ImGui::TextColored(ImVec4(0.55f, 0.85f, 0.55f, 1.0f), "%s x%d (%s)", name.c_str(), (int)total.starts.size(), when.c_str());
			ImGui::SameLine(0, 12);
			if (rest_seconds > 0)
				ImGui::TextColored(color_dim, "%s DPS while up, %s the rest", Fmt_Num(during), Fmt_Num(rest));
			else
				ImGui::TextColored(color_dim, "%s DPS while up", Fmt_Num(during));
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s: up %d s of the fight, %s damage then\n(started at: %s; a minus time is before the fight started)\nHow long it lasts comes from the game's spell file.",
					disc.c_str(), total.seconds, Fmt_Num((double)total.damage), when.c_str());
		}
	}
	ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
	if (!ImGui::BeginTable("abilities", 7, flags))
	{
		if (split)
			ImGui::EndChild();
		return;
	}
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Ability", ImGuiTableColumnFlags_WidthStretch, 3.0f);
	ImGui::TableSetupColumn("Total");
	ImGui::TableSetupColumn("%");
	ImGui::TableSetupColumn("Count");
	ImGui::TableSetupColumn("Avg");
	ImGui::TableSetupColumn("Max");
	ImGui::TableSetupColumn("Crits");
	ImGui::TableHeadersRow();
	for (auto &[what, ability] : sorted)
	{
		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		CellBar(sum ? (double)ability.total / sorted[0].second.total : 0, false);
		ImGui::TextUnformatted(what.c_str());
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(Fmt_Num((double)ability.total));
		ImGui::TableNextColumn();
		ImGui::Text("%.1f", sum ? 100.0 * ability.total / sum : 0.0);
		ImGui::TableNextColumn();
		ImGui::Text("%d", ability.count);
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(Fmt_Num(ability.count ? (double)ability.total / ability.count : 0));
		ImGui::TableNextColumn();
		ImGui::Text("%d", ability.max);
		ImGui::TableNextColumn();
		ImGui::Text("%d", ability.crits);
	}
	ImGui::EndTable();
	if (split)
	{
		ImGui::EndChild();
		ImGui::SameLine();
		ImGui::BeginChild("breakdown_right", ImVec2(0, 0));
		UI_WhoTable(session, view, mode);
		ImGui::EndChild();
	}
}

// the text above the posted picture: "**Lord Bob** (killed) 5:31 | 1.34M damage | 4.0k raid DPS"
std::string ParsePostText (const view_t &view, meter_mode_t mode)
{
	static const char *const words[NUM_MODES][2] = { { "damage", "raid DPS" }, { "healed", "raid HPS" }, { "taken", "DPS taken" } };
	std::vector<meter_row_t> rows;
	Meter_Rows(view.fight, mode, &rows);
	int64_t total = std::accumulate(rows.begin(), rows.end(), int64_t(0),
		[] (int64_t sum, const meter_row_t &row)
		{ return sum + row.total; });
	char length[16];
	FormatLength(view.fight.Seconds(), length, sizeof(length));
	// eqlp: Discord reads * _ ~ ` | as formatting; a mob name never has them, but keep it plain
	std::string name;
	for (char ch : view.fight.name)
	{
		if (!strchr("*_~`|\\<>@", ch))
			name += ch;
	}
	std::string text = "**" + name + "**" + (view.fight.killed ? " (killed)" : "") + " " + length + " | ";
	if (view.combined > 1)
	{
		// eqlp: a combined night: the zone picked (if any) and how many fights
		std::string where = fight_zone.empty() ? std::string() : fight_zone + ", ";
		text = "**" + where + std::to_string(view.combined) + " fights** " + length + " fighting | ";
	}
	text += Fmt_Num((double)total);
	text += std::string(" ") + words[mode][0] + " | ";
	text += Fmt_Num((double)total / std::max(1, view.fight.Seconds()));
	text += std::string(" ") + words[mode][1];
	return text;
}

// copy buttons at the right of the fight title; they copy the open tab
void ShareButtons (view_t *view)
{
	static uint64_t copied_until;
	static const char *copied_what;
	meter_mode_t mode = view->tab < NUM_MODES ? (meter_mode_t)view->tab : MODE_DAMAGE;  // charts tab: copy damage

	const char *chat_label = "Copy for chat";
	const char *format_label = "format...";
	const char *table_label = "Copy table";
	const char *image_label = "Copy image";
	const char *post_label = "Post to Discord";
	float width = ImGui::CalcTextSize(chat_label).x + ImGui::CalcTextSize(format_label).x + ImGui::CalcTextSize(table_label).x + ImGui::CalcTextSize(image_label).x + ImGui::CalcTextSize(post_label).x + ImGui::GetStyle().FramePadding.x * 10 + ImGui::GetStyle().ItemSpacing.x * 4;
	// eqlp: at the right of the fight line, or under it when a long line would run into them
	float line_end = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetStyle().ItemSpacing.x;
	float buttons_at = ImGui::GetContentRegionMax().x - width;
	if (line_end <= buttons_at)
		ImGui::SameLine(buttons_at);
	else
		ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), buttons_at));

	if (ImGui::SmallButton(chat_label))
	{
		SDL_SetClipboardText(Share_ChatLine(Groups_TableFight(*view), mode, cfg.share_max_chars).c_str());
		copied_until = SDL_GetTicks() + 2500;
		copied_what = "Copied. Paste in EQ chat: /rs then Ctrl+V";
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("%s", Share_ChatLine(Groups_TableFight(*view), mode, cfg.share_max_chars).c_str());
	ImGui::SameLine();
	if (ImGui::SmallButton(format_label))
		ImGui::OpenPopup("share_format");
	if (ImGui::BeginPopup("share_format"))
	{
		ImGui::TextUnformatted("Chat line format");
		ImGui::SetNextItemWidth(420);
		ImGui::InputText("fight part", &cfg.share_head);
		ImGui::TextDisabled("  {fight} {name} {killed} {time} {total} {what} {rate} {per} {players}");
		ImGui::SetNextItemWidth(420);
		ImGui::InputText("each player", &cfg.share_player);
		ImGui::TextDisabled("  {n} {name} {class} {total} {dps} {pct}");
		ImGui::SetNextItemWidth(120);
		ImGui::InputText("between", &cfg.share_between);
		ImGui::SetNextItemWidth(120);
		ImGui::SliderInt("players at most", &cfg.share_top, 1, 40);
		ImGui::SetNextItemWidth(120);
		ImGui::SliderInt("characters at most", &cfg.share_max_chars, 80, 2000);
		if (ImGui::SmallButton("back to the default"))
		{
			cfg.share_head = "{fight} {time} | {total} {what} @{rate} {per}";
			cfg.share_player = "{n}. {name} {total}@{dps} {pct}%";
			cfg.share_between = " | ";
			cfg.share_top = 40;
			cfg.share_max_chars = 450;
		}
		ImGui::SeparatorText("Preview");
		ImGui::PushTextWrapPos(560);
		ImGui::TextUnformatted(Share_ChatLine(Groups_TableFight(*view), mode, cfg.share_max_chars).c_str());
		ImGui::PopTextWrapPos();
		ImGui::EndPopup();
	}
	ImGui::SameLine();
	if (ImGui::SmallButton(table_label))
	{
		SDL_SetClipboardText(Share_Table(Groups_TableFight(*view), mode, view->has_seconds).c_str());
		copied_until = SDL_GetTicks() + 2500;
		copied_what = "Copied the whole table, tab separated, for a spreadsheet";
	}
	ImGui::SameLine();
	ImGui::BeginDisabled(view->tab >= NUM_MODES);  // the picture is of the meter table
	if (ImGui::SmallButton(image_label))
	{
		// grabbed from the screen after this frame is drawn (see main.cpp)
		App_RequestImageCopy((int)meter_rect_min.x, (int)meter_rect_min.y,
			(int)(meter_rect_max.x - meter_rect_min.x), (int)(meter_rect_max.y - meter_rect_min.y));
		copied_until = SDL_GetTicks() + 2500;
		copied_what = "Copied the table as a picture: paste it in Discord";
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(view->tab >= NUM_MODES || cfg.parse_webhook.empty());
	if (ImGui::SmallButton(post_label))
	{
		App_RequestParsePost(view, mode, ParsePostText(*view, mode));
		copied_until = SDL_GetTicks() + 2500;
		copied_what = "Posting the whole table to your Discord parse channel";
	}
	ImGui::EndDisabled();
	if (cfg.parse_webhook.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
		ImGui::SetTooltip("Add your parse channel's webhook in Settings > Sharing first.");
	if (SDL_GetTicks() < copied_until)
		ImGui::SetTooltip("%s", copied_what);
}

// the whole meter table, for the picture Post to Discord sends: the fight
// line on top, then every row (main.cpp draws this in a hidden window);
// gives the table's bottom edge, to cut the picture there
float MeterPicture (view_t *view, meter_mode_t mode)
{
	const ImGuiViewport *vp = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(vp->Pos);
	ImGui::SetNextWindowSize(vp->Size);
	ImGui::Begin("##picture", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
	const fight_t &fight = view->fight;
	char length[16];
	FormatLength(fight.Seconds(), length, sizeof(length));
	if (view->combined > 1)
		ImGui::Text("%s%d fights", fight_zone.empty() ? "" : (fight_zone + ", ").c_str(), view->combined);
	else
		ImGui::Text("%s", fight.name.c_str());
	ImGui::SameLine();
	ImGui::TextColored(color_dim, "  %s   %s damage   %s raid DPS", length, Fmt_Num((double)Meter_PlayerTotal(fight)),
		Fmt_Num((double)Meter_PlayerTotal(fight) / fight.Seconds()));
	MeterTable(view, mode, true);
	ImGui::End();
	return meter_rect_max.y;
}

void MenuBar (const view_t *view, bool *quit)
{
	if (!ImGui::BeginMenuBar())
		return;
	if (ImGui::BeginMenu("File"))
	{
		if (ImGui::MenuItem("Open log..."))
			App_ShowOpenDialog(SDL_GetKeyboardFocus(), PICK_LOG);
		if (ImGui::MenuItem("Follow newest live log"))
		{
			std::string live = Session_FindLiveLog();
			if (App_OpenLog(live, false))
				cfg.log_path.clear();  // keep following the newest one
		}
		ImGui::MenuItem("Setup...", nullptr, &setup_window_open);
		Backup_MenuItems();
		ImGui::MenuItem("Settings...", nullptr, &settings_window_open);
		ImGui::Separator();
		if (ImGui::MenuItem("Fight report as a web page...", nullptr, false, FightPage_Possible(view)))
			FightPage_Ask(view);
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("The fights shown on the right, on one page anyone can open in a browser:\ndamage, healing, tanking, casts and deaths, with charts. Needs fights from the open log.");
		ImGui::MenuItem("Raid night report...", nullptr, &report_window_open);
		ImGui::MenuItem("Archive old log...", nullptr, &archive_window_open);
		ImGui::Separator();
		if (ImGui::MenuItem("Quit"))
			*quit = true;
		ImGui::EndMenu();
	}
	if (ImGui::BeginMenu("Overlay"))
	{
		ImGui::MenuItem("Hide all overlays", nullptr, &cfg.overlays_hidden);  // eqlp: meter, alerts, FCT, voice in one go
		ImGui::Separator();
		ImGui::MenuItem("DPS meter", nullptr, &cfg.overlay_on);
		ImGui::MenuItem("Floating combat text", nullptr, &cfg.fct_on);
		ImGui::MenuItem("Discord voice", nullptr, &cfg.voice_on);
		ImGui::MenuItem("Class colors", nullptr, &cfg.class_colors);
		if (ImGui::BeginMenu("Class tags"))
		{
			if (ImGui::MenuItem("Off", nullptr, !cfg.class_tags))
				cfg.class_tags = false;
			if (ImGui::MenuItem("Text (SHM, WIZ...)", nullptr, cfg.class_tags && !cfg.class_icons))
			{
				cfg.class_tags = true;
				cfg.class_icons = false;
			}
			if (ImGui::MenuItem("Icons", nullptr, cfg.class_tags && cfg.class_icons))
			{
				cfg.class_tags = true;
				cfg.class_icons = true;
			}
			ImGui::EndMenu();
		}
		ImGui::MenuItem("Lock in place", nullptr, &cfg.overlay_locked);
		ImGui::MenuItem("Hide the meter when there's no fight", nullptr, &cfg.overlay_autohide);
		ImGui::TextDisabled("  locked: clicks go through to the game");
		static const char *const modes[] = { "Damage", "Healing", "Tanking" };
		ImGui::Combo("Meter", &cfg.overlay_mode, modes, NUM_MODES);
		ImGui::MenuItem("DPS over each player's own time", nullptr, &cfg.overlay_own_dps);
		ImGui::SliderInt("Rows", &cfg.overlay_rows, 3, 40);
		ImGui::SliderFloat("Background", &cfg.overlay_opacity, 0.0f, 1.0f, "%.2f");
		ImGui::EndMenu();
	}
	if (ImGui::BeginMenu("Log"))
	{
		ImGui::MenuItem("Chat and search...", nullptr, &log_window_open);
		ImGui::MenuItem("Spawn timers...", nullptr, &spawns_window_open);
		ImGui::MenuItem("Experience...", nullptr, &exp_window_open);
		ImGui::MenuItem("Personal bests...", nullptr, &bests_window_open);
		ImGui::MenuItem("Raid records...", nullptr, &records_window_open);
		ImGui::MenuItem("Buff check...", nullptr, &buff_check_open);
		ImGui::MenuItem("Loot helper...", nullptr, &loot_helper_open);
		ImGui::EndMenu();
	}
	if (ImGui::BeginMenu("Triggers"))
	{
		ImGui::MenuItem("Edit triggers...", nullptr, &trigger_editor_open);
		ImGui::MenuItem("Characters...", nullptr, &characters_window_open);
		ImGui::MenuItem("Alert windows...", nullptr, &alert_windows_open);
		ImGui::Separator();
		// voice and sound volume, also in the trigger editor
		ImGui::SetNextItemWidth(160);
		ImGui::SliderFloat("Voice volume", &cfg.tts_volume, 0.0f, 1.0f, "%.2f");
		if (ImGui::IsItemDeactivatedAfterEdit())
			Speech_Say("Volume check", 0);
		ImGui::MenuItem("Show alerts window", nullptr, &cfg.alerts_on);
		ImGui::MenuItem("Death recap when I die", nullptr, &cfg.death_recap);
		ImGui::MenuItem("Recast timers for my spells", nullptr, &cfg.recast_timers);
		ImGui::MenuItem("Say when they're ready", nullptr, &cfg.recast_speak, cfg.recast_timers);
		if (ImGui::MenuItem("Show my last death"))
		{
			cfg.alerts_on = true;
			DeathRecap_ShowLast(&app_session);
		}
		ImGui::SliderFloat("Alert text size", &cfg.alert_font_size, 12.0f, 72.0f, "%.0f");
		ImGui::SliderFloat("Alert text stays", &cfg.alert_seconds, 1.0f, 30.0f, "%.0f s");
		ImGui::EndMenu();
	}
	ImGui::EndMenuBar();
}
}

void UI_Main (session_t *session, view_t *view, bool *quit)
{
	View_Update(view, session);
	View_MeasureSeconds(view, session);
	Groups_Update(view, session);

	const ImGuiViewport *vp = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(vp->WorkPos);
	ImGui::SetNextWindowSize(vp->WorkSize);
	ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings;
	ImGui::Begin("##main", nullptr, flags);
	MenuBar(view, quit);

	float status_height = ImGui::GetFrameHeightWithSpacing();
	float body_height = ImGui::GetContentRegionAvail().y - status_height;

	ImGui::BeginChild("left", ImVec2(ImGui::GetContentRegionAvail().x * 0.32f, body_height), ImGuiChildFlags_ResizeX);
	ImGui::Checkbox("Hide fights under 1k damage", &cfg.hide_small_fights);
	PullSwitch();
	FightList(session, view);
	ImGui::EndChild();
	ImGui::SameLine();

	ImGui::BeginChild("right", ImVec2(0, body_height));
	if (!view->has_fight)
		ImGui::TextColored(color_dim, session->file ? "No fights yet. Go hit something." : "No log open. File > Open log...");
	else
	{
		const fight_t &fight = view->fight;
		char length[16];
		FormatLength(fight.Seconds(), length, sizeof(length));
		if (view->combined > 1)
			ImGui::Text("%d fights: %s", view->combined, fight.name.c_str());
		else
			ImGui::Text("%s", fight.name.empty() ? "(starting)" : fight.name.c_str());
		if (view->combined > 1 && ImGui::IsItemHovered())
			ImGui::SetTooltip("Combined: DPS is over the time spent fighting; gaps between fights don't count.");
		ImGui::SameLine();
		ImGui::TextColored(color_dim, "  %s   %s damage   %s raid DPS", length, Fmt_Num((double)Meter_PlayerTotal(fight)),
			Fmt_Num((double)Meter_PlayerTotal(fight) / fight.Seconds()));
		ShareButtons(view);

		if (ImGui::BeginTabBar("modes"))
		{
			static const char *const names[] = { "Damage", "Healing", "Tanking" };
			for (int m = 0; m < NUM_MODES; m++)
			{
				ImGuiTabItemFlags tab_flags = view->force_tab && view->tab == m ? ImGuiTabItemFlags_SetSelected : 0;
				if (ImGui::BeginTabItem(names[m], nullptr, tab_flags))
				{
					if (!view->force_tab)
						view->tab = m;
					GroupSwitch(*view);
					MeterTable(view, (meter_mode_t)m);
					ImGui::Separator();
					Breakdown(session, view, (meter_mode_t)m);
					ImGui::EndTabItem();
				}
			}
			// charts sit after the three meters (tab number NUM_MODES)
			ImGuiTabItemFlags chart_flags = view->force_tab && view->tab == NUM_MODES ? ImGuiTabItemFlags_SetSelected : 0;
			if (ImGui::BeginTabItem("Charts", nullptr, chart_flags))
			{
				if (!view->force_tab)
					view->tab = NUM_MODES;
				UI_Charts(session, view);
				ImGui::EndTabItem();
			}
			ImGuiTabItemFlags timeline_flags = view->force_tab && view->tab == NUM_MODES + 1 ? ImGuiTabItemFlags_SetSelected : 0;
			if (ImGui::BeginTabItem("Timeline", nullptr, timeline_flags))
			{
				if (!view->force_tab)
					view->tab = NUM_MODES + 1;
				UI_Timeline(session, view);
				ImGui::EndTabItem();
			}
			ImGuiTabItemFlags logs_flags = view->force_tab && view->tab == NUM_MODES + 2 ? ImGuiTabItemFlags_SetSelected : 0;
			if (ImGui::BeginTabItem("Hits & deaths", nullptr, logs_flags))
			{
				if (!view->force_tab)
					view->tab = NUM_MODES + 2;
				UI_Logs(session, view);
				ImGui::EndTabItem();
			}
			ImGuiTabItemFlags casts_flags = view->force_tab && view->tab == NUM_MODES + 3 ? ImGuiTabItemFlags_SetSelected : 0;
			if (ImGui::BeginTabItem("Casts", nullptr, casts_flags))
			{
				if (!view->force_tab)
					view->tab = NUM_MODES + 3;
				UI_Casts(session, view);
				ImGui::EndTabItem();
			}
			ImGuiTabItemFlags npcs_flags = view->force_tab && view->tab == NUM_MODES + 4 ? ImGuiTabItemFlags_SetSelected : 0;
			if (ImGui::BeginTabItem("NPCs", nullptr, npcs_flags))
			{
				if (!view->force_tab)
					view->tab = NUM_MODES + 4;
				UI_Npcs(session, view);
				ImGui::EndTabItem();
			}
			ImGuiTabItemFlags replay_flags = view->force_tab && view->tab == NUM_MODES + 5 ? ImGuiTabItemFlags_SetSelected : 0;
			if (ImGui::BeginTabItem("Replay", nullptr, replay_flags))
			{
				if (!view->force_tab)
					view->tab = NUM_MODES + 5;
				UI_Replay(session, view);
				ImGui::EndTabItem();
			}
			view->force_tab = false;
			ImGui::EndTabBar();
		}
	}
	ImGui::EndChild();

	// status line
	ImGui::Separator();
	if (session->reading_backlog)
	{
		// eqlp: a big log loads a slice a frame
		ImGui::ProgressBar(Session_BacklogDone(session), ImVec2(160, 0));
		ImGui::SameLine();
		ImGui::TextColored(color_dim, "reading the log...");
		ImGui::SameLine();
	}
	ImGui::TextColored(color_dim, "%s   %lld lines   %zu fights   %zu pets   you: %s",
		session->file ? session->path.c_str() : "(no log)", (long long)session->lines, session->log.done.size(), session->log.pets.size(), Log_Player());

	ImGui::End();

	if (trigger_editor_open)
		UI_TriggerEditor(&trigger_editor_open);
	if (log_window_open)
		UI_LogWindow(&log_window_open);
	if (archive_window_open)
		UI_ArchiveWindow(&archive_window_open);
	if (characters_window_open)
		UI_CharactersWindow(&characters_window_open);
	if (alert_windows_open)
		UI_AlertWindowsManager(&alert_windows_open);
	if (spawns_window_open)
		UI_SpawnsWindow(&spawns_window_open);
	if (exp_window_open)
		UI_ExpWindow(&exp_window_open);
	FightPage_Frame(session, view);
	if (report_window_open)
		UI_ReportWindow(session, &report_window_open);
	if (bests_window_open)
		UI_BestsWindow(&bests_window_open);
	if (records_window_open)
		UI_RecordsWindow(&records_window_open);
	if (settings_window_open)
		UI_SettingsWindow(&settings_window_open);
	if (setup_window_open)
		UI_SetupWindow(&setup_window_open);
	UI_Backup();
	if (buff_check_open)
		UI_BuffCheckWindow(&buff_check_open);
	if (loot_helper_open)
		UI_LootHelper(&loot_helper_open);
}

float UI_MeterPicture (view_t *view, meter_mode_t mode)
{
	return MeterPicture(view, mode);
}

void UI_SetFightZone (const std::string &zone)
{
	fight_zone = zone;
}
