// ui_casts.cpp -- the Casts tab: who cast what, how often, in the shown fight.
//
// The grid has a row per spell (songs and abilities too) and a column per
// player, busiest casters first; each cell is how many times they started
// it, and how many were interrupted or fizzled. Pick a player (here or in
// the Damage tab) for their own list with first and last cast times. Mobs
// have a list of their own: what each cast, and how much of it was stopped.
// Casts are picked by time, as in the timeline.

#include "app.h"
#include "files.h"
#include "imgui.h"
#include "imgui_stdlib.h"

#include <algorithm>
#include <map>

namespace
{
// what the Casts tab lists
enum casts_mode_t
{
	CASTS_PLAYERS,
	CASTS_MOBS,
	CASTS_DISCS,
};
int casts_mode = CASTS_PLAYERS;

const ImVec4 color_failed(1.0f, 0.7f, 0.35f, 1.0f);  // interrupts and fizzles

struct cast_count_t
{
	int count = 0;  // started ("begins casting"), interrupted ones included
	int interrupted = 0;
	int fizzled = 0;  // never started, so not in count
	time_t first = 0;
	time_t last = 0;
	uint8_t kind = CAST_SPELL;  // cast_kind_t

	void Add (const event_record_t &record)
	{
		if (!first)
			first = record.when;
		last = record.when;
		if (record.type == EV_CAST_FAIL)
		{
			fizzled++;
			return;
		}
		count++;
		interrupted += (record.flags & CASTING_INTERRUPTED) != 0;
		kind = record.miss;
	}
};

struct casts_t
{
	std::vector<std::string> casters;  // busiest first
	std::vector<std::string> spells;  // most cast first
	std::map<std::pair<std::string, std::string>, cast_count_t> cells;  // (spell, caster)
	std::map<std::string, cast_count_t> by_spell;
	std::map<std::string, cast_count_t> by_caster;
	std::map<std::pair<std::string, std::string>, cast_count_t> mobs;  // (mob, spell): the shown fights' NPCs
};

// "Myconid reaver" and "myconid reaver" are one mob (a sentence start capitalises it)
bool SameMob (const std::string &a, const std::string &b)
{
	return a.size() == b.size() && !a.empty() && tolower((unsigned char)a[0]) == tolower((unsigned char)b[0]) && a.compare(1, std::string::npos, b, 1, std::string::npos) == 0;
}

void BuildCasts (const session_t *session, const view_t *view, casts_t *casts)
{
	*casts = casts_t();
	const record_store_t &store = session->log.records;
	std::vector<std::string> npcs;  // the mobs in the shown fights
	for (const auto &[name, person] : view->fight.people)
	{
		if (person.is_npc)
			npcs.push_back(name);
	}
	for (size_t record_index = store.First(view->fight.start); record_index < store.events.size(); record_index++)
	{
		const event_record_t &record = store.events[record_index];
		if (record_store_t::Past(record, view->fight.end))
			break;
		if ((record.type != EV_CAST && record.type != EV_CAST_FAIL) || record.when < view->fight.start || record.when > view->fight.end)
			continue;
		std::string caster = store.Name(record.source);
		auto owner = session->log.pets.find(caster);
		if (owner != session->log.pets.end())
			caster = owner->second;
		const std::string &spell = store.Name(record.spell);
		if (!Fight_IsPlayerName(caster.c_str()))
		{
			auto mob = std::find_if(npcs.begin(), npcs.end(), [&] (const std::string &npc)
				{ return SameMob(npc, caster); });
			if (mob != npcs.end())
				casts->mobs[{ *mob, spell }].Add(record);
			continue;
		}
		casts->cells[{ spell, caster }].Add(record);
		casts->by_spell[spell].Add(record);
		casts->by_caster[caster].Add(record);
	}
	for (auto &[caster, count] : casts->by_caster)
		casts->casters.push_back(caster);
	std::sort(casts->casters.begin(), casts->casters.end(),
		[&] (const std::string &a, const std::string &b)
		{ return casts->by_caster[a].count > casts->by_caster[b].count; });
	for (auto &[spell, count] : casts->by_spell)
		casts->spells.push_back(spell);
	std::sort(casts->spells.begin(), casts->spells.end(),
		[&] (const std::string &a, const std::string &b)
		{ return casts->by_spell[a].count > casts->by_spell[b].count; });
}

// "12", and in orange behind it "2i" interrupted, "1f" fizzled
void CountCell (const cast_count_t &count)
{
	ImGui::Text("%d", count.count);
	bool hovered = ImGui::IsItemHovered();
	if (!count.interrupted && !count.fizzled)
		return;
	std::string failed = count.interrupted ? std::to_string(count.interrupted) + "i" : "";
	if (count.fizzled)
		failed += (failed.empty() ? "" : " ") + std::to_string(count.fizzled) + "f";
	ImGui::SameLine(0, 6);
	ImGui::TextColored(color_failed, "%s", failed.c_str());
	if (hovered || ImGui::IsItemHovered())
		ImGui::SetTooltip("%d started, %d of them interrupted\n%d more fizzled (a fizzle never starts)", count.count, count.interrupted, count.fizzled);
}

// a count that's blank when 0 and orange when not
void FailedCell (int failed)
{
	ImGui::TableNextColumn();
	if (failed)
		ImGui::TextColored(color_failed, "%d", failed);
}

// "1:05" into the fight
void ClockCell (time_t when, time_t start)
{
	int second = (int)(when - start);
	ImGui::TableNextColumn();
	ImGui::Text("%d:%02d", second / 60, second % 60);
}

// eqlp: the spells each mob in the shown fights cast, and how many were stopped
void MobTable (const casts_t &casts, const view_t *view, const std::string &filter)
{
	int started = 0, interrupted = 0;
	for (const auto &[key, count] : casts.mobs)
	{
		started += count.count;
		interrupted += count.interrupted;
	}
	if (casts.mobs.empty())
	{
		ImGui::TextDisabled("No mob in this fight was seen casting.");
		return;
	}
	ImGui::TextDisabled("%d casts, %d interrupted (%d%%).", started, interrupted, started ? (int)(100.0 * interrupted / started + 0.5) : 0);

	// a mob's rows together, its most cast spell first
	std::vector<const std::pair<const std::pair<std::string, std::string>, cast_count_t> *> rows;
	for (const auto &row : casts.mobs)
	{
		if (filter.empty() || Str_Lower(row.first.second).find(Str_Lower(filter)) != std::string::npos)
			rows.push_back(&row);
	}
	std::stable_sort(rows.begin(), rows.end(), [] (const auto *a, const auto *b)
		{ return a->first.first != b->first.first ? a->first.first < b->first.first : a->second.count > b->second.count; });

	ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
	if (!ImGui::BeginTable("mobcasts", 7, flags, ImVec2(0, ImGui::GetContentRegionAvail().y)))
		return;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Mob", ImGuiTableColumnFlags_WidthStretch, 2.0f);
	ImGui::TableSetupColumn("Spell", ImGuiTableColumnFlags_WidthStretch, 2.5f);
	ImGui::TableSetupColumn("Casts");
	ImGui::TableSetupColumn("Interrupted");
	ImGui::TableSetupColumn("Fizzled");
	ImGui::TableSetupColumn("First");
	ImGui::TableSetupColumn("Last");
	ImGui::TableHeadersRow();
	const std::string *last_mob = nullptr;
	for (const auto *row : rows)
	{
		const auto &[mob, spell] = row->first;
		const cast_count_t &count = row->second;
		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		if (!last_mob || *last_mob != mob)
			ImGui::TextUnformatted(mob.c_str());
		last_mob = &mob;
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(spell.c_str());
		ImGui::TableNextColumn();
		ImGui::Text("%d", count.count);
		FailedCell(count.interrupted);
		FailedCell(count.fizzled);
		ClockCell(count.first, view->fight.start);
		ClockCell(count.last, view->fight.start);
	}
	ImGui::EndTable();
}

// eqlp: everyone's disciplines in the fight: times started, how long they were up, and their DPS
// then against the rest of the fight
void DiscTable (const session_t *session, view_t *view)
{
	struct disc_row_t
	{
		std::string player, disc;
		std::vector<time_t> starts;
		int seconds = 0;
		int64_t damage = 0;
	};
	std::map<std::pair<std::string, std::string>, disc_row_t> rows;
	for (const disc_use_t &use : Discs_InFight(session, view))
	{
		disc_row_t &row = rows[{ use.player, use.disc }];
		row.player = use.player;
		row.disc = use.disc;
		row.starts.push_back(use.start);
		row.seconds += Discs_SecondsInFight(use, view->fight);
		row.damage += use.damage;
	}
	ImGui::TextDisabled("%zu used. How long each lasts comes from the game's spell file; click a name to pick them.", rows.size());
	if (rows.empty())
		return;
	ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
	if (!ImGui::BeginTable("discs", 7, flags, ImVec2(0, ImGui::GetContentRegionAvail().y)))
		return;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Player", ImGuiTableColumnFlags_WidthStretch, 1.5f);
	ImGui::TableSetupColumn("Discipline", ImGuiTableColumnFlags_WidthStretch, 2.0f);
	ImGui::TableSetupColumn("Times");
	ImGui::TableSetupColumn("Started");
	ImGui::TableSetupColumn("Up");
	ImGui::TableSetupColumn("DPS while up");
	ImGui::TableSetupColumn("DPS the rest");
	ImGui::TableHeadersRow();
	for (auto &[key, row] : rows)
	{
		auto person = view->fight.people.find(row.player);
		int64_t all_damage = person != view->fight.people.end() ? fight_t::DamageOut(person->second) : 0;
		int rest_seconds = view->fight.Seconds() - row.seconds;
		std::string when;
		for (time_t start : row.starts)
		{
			long at = (long)(start - view->fight.start);
			char clock[24];
			snprintf(clock, sizeof(clock), "%s%s%ld:%02ld", when.empty() ? "" : ", ", at < 0 ? "-" : "", labs(at) / 60, labs(at) % 60);
			when += clock;
		}
		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		const char *tag = Class_Short(Class_Of(row.player));
		std::string label = (tag[0] ? std::string(tag) + "  " : std::string()) + row.player + "##" + row.disc;
		if (ImGui::Selectable(label.c_str(), view->person == row.player, ImGuiSelectableFlags_SpanAllColumns))
			view->person = row.player;
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(row.disc.c_str());
		ImGui::TableNextColumn();
		ImGui::Text("%d", (int)row.starts.size());
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(when.c_str());
		ImGui::TableNextColumn();
		ImGui::Text("%d:%02d", row.seconds / 60, row.seconds % 60);
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(row.damage > 0 ? Fmt_Num((double)row.damage / std::max(1, row.seconds)) : "-");
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(rest_seconds > 0 && all_damage > 0 ? Fmt_Num((double)(all_damage - row.damage) / rest_seconds) : "-");
	}
	ImGui::EndTable();
}
}

void UI_CastsShowMobs ()
{
	casts_mode = CASTS_MOBS;
}

void UI_Casts (const session_t *session, view_t *view)
{
	if (view->fight.Serials().empty() || view->fight.Serials()[0] == 0)
	{
		ImGui::TextDisabled("Casts need the event details, which are kept for fights in the open log.");
		return;
	}

	static casts_t casts;
	static view_cache_t cache;
	static std::string filter;
	std::string key = view->fight.name + "|" + std::to_string(view->fight.start) + "|" + std::to_string(view->fight.end);
	if (View_Stale(session, view, key, &cache))
	{
		BuildCasts(session, view, &casts);
	}

	ImGui::RadioButton("Players", &casts_mode, CASTS_PLAYERS);
	ImGui::SameLine();
	ImGui::RadioButton("Mobs", &casts_mode, CASTS_MOBS);
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("What the mobs in the shown fights cast, and how often it was interrupted.\nAlso: right-click a fight in the list.");
	ImGui::SameLine();
	ImGui::RadioButton("Disciplines", &casts_mode, CASTS_DISCS);
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Everyone's disciplines (\"Bob activates Innerflame Discipline.\"): how often, how long they were up\nand the damage done meanwhile. EQLogParser counts them as casts too.");
	ImGui::SameLine(0, 20);
	if (casts_mode == CASTS_DISCS)
	{
		DiscTable(session, view);
		return;
	}
	ImGui::SetNextItemWidth(240);
	ImGui::InputTextWithHint("##castfilter", "search spells", &filter);
	ImGui::SameLine(0, 20);
	if (casts_mode == CASTS_MOBS)
	{
		MobTable(casts, view, filter);
		return;
	}
	if (casts.casters.empty())
	{
		ImGui::TextDisabled("No player started a spell, song or ability in this fight.");
		return;
	}
	ImGui::TextColored(color_failed, "i = interrupted, f = fizzled");
	ImGui::SameLine(0, 20);
	ImGui::TextDisabled("%zu spells, %zu casters. Click a name for their own list.", casts.spells.size(), casts.casters.size());

	// one player's list
	bool picked = casts.by_caster.count(view->person) != 0;
	float grid_height = picked ? ImGui::GetContentRegionAvail().y * 0.55f : ImGui::GetContentRegionAvail().y;

	int columns = 1 + (int)casts.casters.size();
	ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
	if (ImGui::BeginTable("casts", std::min(columns, 512), flags, ImVec2(0, grid_height)))
	{
		ImGui::TableSetupScrollFreeze(1, 1);
		ImGui::TableSetupColumn("Spell", ImGuiTableColumnFlags_WidthFixed, 210);
		for (int c = 0; c + 1 < std::min(columns, 512); c++)
			ImGui::TableSetupColumn(casts.casters[c].c_str(), ImGuiTableColumnFlags_WidthFixed, 74);
		// header row: class tag and name, clickable
		ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
		ImGui::TableNextColumn();
		ImGui::TextUnformatted("Spell");
		for (int c = 0; c + 1 < std::min(columns, 512); c++)
		{
			ImGui::TableNextColumn();
			const std::string &caster = casts.casters[c];
			const char *tag = Class_Short(Class_Of(caster));
			std::string label = (tag[0] ? std::string(tag) + "\n" : std::string("\n")) + caster;
			if (ImGui::Selectable(label.c_str(), view->person == caster))
				view->person = caster;
		}
		for (const std::string &spell : casts.spells)
		{
			if (!filter.empty() && Str_Lower(spell).find(Str_Lower(filter)) == std::string::npos)
				continue;
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::Text("%s  (%d)", spell.c_str(), casts.by_spell[spell].count);
			for (int c = 0; c + 1 < std::min(columns, 512); c++)
			{
				ImGui::TableNextColumn();
				auto cell = casts.cells.find({ spell, casts.casters[c] });
				if (cell != casts.cells.end())
					CountCell(cell->second);
			}
		}
		ImGui::EndTable();
	}

	if (!picked)
		return;
	ImGui::Separator();
	const cast_count_t &mine = casts.by_caster[view->person];
	ImGui::Text("%s: %d casts, %d interrupted, %d fizzled", view->person.c_str(), mine.count, mine.interrupted, mine.fizzled);
	if (ImGui::BeginTable("mine", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp, ImVec2(0, ImGui::GetContentRegionAvail().y)))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Spell", ImGuiTableColumnFlags_WidthStretch, 3.0f);
		ImGui::TableSetupColumn("Kind");
		ImGui::TableSetupColumn("Casts");
		ImGui::TableSetupColumn("Interrupted");
		ImGui::TableSetupColumn("Fizzled");
		ImGui::TableSetupColumn("First");
		ImGui::TableSetupColumn("Last");
		ImGui::TableHeadersRow();
		static const char *const kinds[] = { "spell", "song", "ability" };
		for (const std::string &spell : casts.spells)
		{
			auto cell = casts.cells.find({ spell, view->person });
			if (cell == casts.cells.end())
				continue;
			const cast_count_t &count = cell->second;
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(spell.c_str());
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(kinds[std::min<int>(count.kind, 2)]);
			ImGui::TableNextColumn();
			ImGui::Text("%d", count.count);
			FailedCell(count.interrupted);
			FailedCell(count.fizzled);
			ClockCell(count.first, view->fight.start);
			ClockCell(count.last, view->fight.start);
		}
		ImGui::EndTable();
	}
}
