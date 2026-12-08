// ui_npcs.cpp -- the NPCs tab: each mob in the shown fight from its side.
//
// One row per NPC: damage and hits it took, how players' swings at it went
// (missed, parried, dodged, riposted, blocked), spells it resisted, taunts
// on it, and the damage it did. Picking a mob lists the spells and
// abilities that hurt it (total, count, average, biggest, crits), the
// spells it resisted, and who taunted it how well.

#include "app.h"
#include "damage_kind.h"
#include "spells.h"
#include "imgui.h"

#include <algorithm>
#include <array>
#include <map>
#include <unordered_set>

namespace
{
struct npc_row_t
{
	std::string name;
	int64_t taken = 0;
	int hits_taken = 0;
	int swings_avoided[MISS_ABSORB + 1] = {};
	int resisted = 0;
	int taunts[3] = {};  // taunt_result_t
	int64_t dealt = 0;
	bool killed = false;
};

struct spell_on_npc_t
{
	int64_t total;
	int count;
	int max;
	int crits;
};

struct npc_detail_t
{
	std::map<std::string, spell_on_npc_t> spells;  // what hurt it
	std::map<std::string, int> resisted;  // spell -> times
	std::map<std::string, std::array<int, 3>> taunts;  // taunter -> results
	// eqlp: your (and your pets') spells on it by resist type: landed, resisted (EQLogParser's spell resist stats)
	int landed[NUM_RESISTS] = {};
	int resisted_by[NUM_RESISTS] = {};
};

// you, or a pet of yours
bool IsMine (const session_t *session, const std::string &name)
{
	if (name == Log_Player())
		return true;
	auto pet = session->log.pets.find(name);
	return Fight_OwnerOf(name.c_str()) == Log_Player() || (pet != session->log.pets.end() && pet->second == Log_Player());
}

// a spell's resist type from the spell file ("" names and unknown spells: RESIST_UNKNOWN)
int ResistOf (const std::string &spell)
{
	std::string lower = spell;
	std::transform(lower.begin(), lower.end(), lower.begin(), [] (unsigned char c)
		{ return (char)tolower(c); });
	const spell_db_t &db = Spells_Db();
	auto found = db.by_name.find(lower);
	return found != db.by_name.end() && !found->second.empty() ? db.spells[found->second[0]].resist : RESIST_UNKNOWN;
}

bool IsDamage (uint8_t type)
{
	return type == EV_MELEE || type == EV_NUKE || type == EV_DOT || type == EV_DS;
}

void BuildNpcs (const session_t *session, const view_t *view, std::vector<npc_row_t> *rows,
	const std::string &picked, npc_detail_t *detail)
{
	rows->clear();
	*detail = npc_detail_t();
	const record_store_t &store = session->log.records;
	std::vector<uint32_t> serials = view->fight.Serials();
	std::unordered_set<uint32_t> wanted(serials.begin(), serials.end());
	std::map<std::string, npc_row_t> by_name;

	auto row_for = [&] (const std::string &npc) -> npc_row_t &
	{
		npc_row_t &row = by_name[npc];
		row.name = npc;
		return row;
	};

	for (size_t record_index = store.First(view->fight.start); record_index < store.events.size(); record_index++)
	{
		const event_record_t &record = store.events[record_index];
		if (record_store_t::Past(record, view->fight.end))
			break;
		if (!wanted.count(record.fight))
			continue;
		const std::string &source = store.Name(record.source);
		const std::string &target = store.Name(record.target);
		bool target_npc = !target.empty() && !Fight_IsPlayerName(target.c_str());
		bool source_npc = !source.empty() && !Fight_IsPlayerName(source.c_str());

		if (IsDamage(record.type) && target_npc)
		{
			npc_row_t &row = row_for(target);
			row.taken += record.amount;
			row.hits_taken++;
			if (target == picked)
			{
				// eqlp: "Punch (Melee)", "Damage shield (Damage Shield)": kind with each row
				bool plain_ds = record.type == EV_DS && record.miss == DMG_DS;
				std::string name = plain_ds ? std::string("damage shield") : store.Name(record.spell);
				damage_kind_t kind = Damage_Resolve((damage_kind_t)record.miss, name, !source.empty() && !source_npc);
				spell_on_npc_t &spell = detail->spells[Damage_RowLabel(name, kind)];
				spell.total += record.amount;
				spell.count++;
				spell.max = std::max(spell.max, record.amount);
				spell.crits += (record.flags & HIT_CRIT) != 0;
				if (record.type == EV_NUKE && record.resist != RESIST_UNKNOWN && record.resist < NUM_RESISTS && IsMine(session, source))
					detail->landed[record.resist]++;
			}
		}
		if (IsDamage(record.type) && source_npc)
			row_for(source).dealt += record.amount;
		if (record.type == EV_MISS && target_npc)
			row_for(target).swings_avoided[std::min<int>(record.miss, MISS_ABSORB)]++;
		if (record.type == EV_RESIST && target_npc)
		{
			row_for(target).resisted++;
			if (target == picked)
			{
				detail->resisted[store.Name(record.spell)]++;
				// eqlp: only your own spells' resists are in your log
				int resist = ResistOf(store.Name(record.spell));
				if (resist != RESIST_UNKNOWN && (source.empty() || IsMine(session, source)))
					detail->resisted_by[resist]++;
			}
		}
		if (record.type == EV_TAUNT && target_npc)
		{
			row_for(target).taunts[std::min<int>(record.miss, 2)]++;
			if (target == picked)
				detail->taunts[source][std::min<int>(record.miss, 2)]++;
		}
		if (record.type == EV_DEATH && target_npc)
			row_for(target).killed = true;
	}
	for (auto &[name, row] : by_name)
	{
		if (row.taken > 0 || row.dealt > 0)
			rows->push_back(row);
	}
	std::sort(rows->begin(), rows->end(), [] (const npc_row_t &a, const npc_row_t &b)
		{ return a.taken > b.taken; });
}
}

void UI_Npcs (const session_t *session, view_t *view)
{
	if (view->fight.Serials().empty() || view->fight.Serials()[0] == 0)
	{
		ImGui::TextDisabled("NPC stats need the event details, which are kept for fights in the open log.");
		return;
	}

	static std::vector<npc_row_t> rows;
	static npc_detail_t detail;
	static std::string picked;
	static view_cache_t cache;
	if (picked.empty() && !view->person.empty() && !Fight_IsPlayerName(view->person.c_str()))
		picked = view->person;  // --person on a mob (screenshots)
	std::string key = view->fight.name + "|" + std::to_string(view->fight.start) + "|" + std::to_string(view->fight.end) + "|" + picked;
	if (View_Stale(session, view, key, &cache))
	{
		BuildNpcs(session, view, &rows, picked, &detail);
	}

	ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable;
	if (ImGui::BeginTable("npcs", 11, flags, ImVec2(0, ImGui::GetContentRegionAvail().y * 0.45f)))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("NPC", ImGuiTableColumnFlags_WidthStretch, 3.0f);
		static const char *const headers[] = { "Taken", "Hits", "Missed", "Parried", "Dodged", "Riposted", "Blocked",
			"Resisted", "Taunts", "It dealt" };
		for (const char *header : headers)
			ImGui::TableSetupColumn(header);
		ImGui::TableHeadersRow();
		for (const npc_row_t &row : rows)
		{
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			std::string label = row.name + (row.killed ? "  (killed)" : "");
			if (ImGui::Selectable(label.c_str(), picked == row.name, ImGuiSelectableFlags_SpanAllColumns))
				picked = picked == row.name ? "" : row.name;
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(Fmt_Num((double)row.taken));
			ImGui::TableNextColumn();
			ImGui::Text("%d", row.hits_taken);
			for (int kind : { MISS_MISS, MISS_PARRY, MISS_DODGE, MISS_RIPOSTE, MISS_BLOCK })
			{
				ImGui::TableNextColumn();
				ImGui::Text("%d", row.swings_avoided[kind]);
			}
			ImGui::TableNextColumn();
			ImGui::Text("%d", row.resisted);
			ImGui::TableNextColumn();
			if (row.taunts[0] + row.taunts[1] + row.taunts[2])
				ImGui::Text("%d/%d/%d", row.taunts[TAUNT_TOOK], row.taunts[TAUNT_PARTIAL], row.taunts[TAUNT_FAILED]);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("taunts that took / partly / failed");
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(Fmt_Num((double)row.dealt));
		}
		ImGui::EndTable();
	}

	if (picked.empty())
	{
		ImGui::TextDisabled("Click a mob for what hurt it, what it resisted and who taunted it.");
		return;
	}
	ImGui::Separator();
	ImGui::Text("%s", picked.c_str());

	// what hurt it
	if (ImGui::BeginTable("hurt", 6, flags, ImVec2(ImGui::GetContentRegionAvail().x * 0.6f, ImGui::GetContentRegionAvail().y)))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Spell / ability", ImGuiTableColumnFlags_WidthStretch, 3.0f);
		ImGui::TableSetupColumn("Total");
		ImGui::TableSetupColumn("Count");
		ImGui::TableSetupColumn("Avg");
		ImGui::TableSetupColumn("Max");
		ImGui::TableSetupColumn("Crits");
		ImGui::TableHeadersRow();
		std::vector<std::pair<std::string, spell_on_npc_t>> sorted(detail.spells.begin(), detail.spells.end());
		std::sort(sorted.begin(), sorted.end(), [] (const auto &a, const auto &b)
			{ return a.second.total > b.second.total; });
		for (auto &[what, spell] : sorted)
		{
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(what.c_str());
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(Fmt_Num((double)spell.total));
			ImGui::TableNextColumn();
			ImGui::Text("%d", spell.count);
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(Fmt_Num((double)spell.total / std::max(1, spell.count)));
			ImGui::TableNextColumn();
			ImGui::Text("%d", spell.max);
			ImGui::TableNextColumn();
			ImGui::Text("%d", spell.crits);
		}
		ImGui::EndTable();
	}
	ImGui::SameLine();
	ImGui::BeginChild("npcside", ImVec2(0, 0));
	ImGui::SeparatorText("Resisted");
	if (detail.resisted.empty())
		ImGui::TextDisabled("nothing (only your own spells' resists show in your log)");
	for (auto &[spell, times] : detail.resisted)
		ImGui::BulletText("%s x%d", spell.c_str(), times);
	ImGui::SeparatorText("Your spells by resist type");
	bool any_typed = false;
	for (int resist = 1; resist < NUM_RESISTS; resist++)
		any_typed |= detail.landed[resist] + detail.resisted_by[resist] > 0;
	if (!any_typed)
		ImGui::TextDisabled("none (your nukes name their type: \"points of fire damage\")");
	else if (ImGui::BeginTable("resists", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit))
	{
		ImGui::TableSetupColumn("Type");
		ImGui::TableSetupColumn("Landed");
		ImGui::TableSetupColumn("Resisted");
		ImGui::TableSetupColumn("Resist %");
		ImGui::TableHeadersRow();
		for (int resist = 1; resist < NUM_RESISTS; resist++)
		{
			int landed = detail.landed[resist], resisted = detail.resisted_by[resist];
			if (landed + resisted == 0)
				continue;
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(Log_ResistName(resist));
			ImGui::TableNextColumn();
			ImGui::Text("%d", landed);
			ImGui::TableNextColumn();
			ImGui::Text("%d", resisted);
			ImGui::TableNextColumn();
			ImGui::Text("%.0f%%", 100.0 * resisted / (landed + resisted));
		}
		ImGui::EndTable();
	}
	ImGui::SeparatorText("Taunts (took / partly / failed)");
	if (detail.taunts.empty())
		ImGui::TextDisabled("none");
	for (auto &[taunter, results] : detail.taunts)
		ImGui::BulletText("%s  %d / %d / %d", taunter.c_str(), results[0], results[1], results[2]);
	ImGui::EndChild();
}
