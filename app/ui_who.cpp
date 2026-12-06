// ui_who.cpp -- the "who" side of the Healing and Tanking breakdowns.
//
// Healing: whom the picked healer healed (amount, share, heals, overheal).
// Tanking: who hit the picked player (damage, hits, biggest hit, and the
// swings at them that missed or were avoided). From the open log's event
// records, rebuilt when the fight, the person or the records change.

#include "app.h"
#include "imgui.h"

#include <algorithm>
#include <map>
#include <numeric>
#include <unordered_set>

namespace
{
struct who_row_t
{
	std::string	name;
	int64_t		amount = 0;		// healed, or damage dealt to the person
	int			count = 0;		// heals, or hits
	int64_t		extra = 0;		// overheal, or biggest hit
	int			avoided = 0;	// tanking: swings that missed or were avoided
};

bool IsDamage (uint8_t type)
{
	return type == EV_MELEE || type == EV_NUKE || type == EV_DOT || type == EV_DS;
}

std::string OwnerOf (const std::string &name, const pet_map_t &pets)
{
	auto	owner = pets.find(name);
	return owner == pets.end() ? name : owner->second;
}
}

void UI_WhoTable (const session_t *session, const view_t *view, meter_mode_t mode)
{
	if (view->fight.Serials().empty() || view->fight.Serials()[0] == 0)
	{
		ImGui::TextDisabled("Per-target detail is kept for fights in the open log.");
		return;
	}

	static std::vector<who_row_t>	rows;
	static view_cache_t				cache;
	const record_store_t			&store = session->log.records;
	std::string	key = view->fight.name + "|" + std::to_string(view->fight.start) + "|" + std::to_string(view->fight.end)
		+ "|" + view->person + "|" + std::to_string(mode);
	if (View_Stale(session, view, key, &cache))
	{
		rows.clear();
		std::vector<uint32_t>			serials = view->fight.Serials();
		std::unordered_set<uint32_t>	wanted(serials.begin(), serials.end());
		std::map<std::string, who_row_t>	by_name;
		for (size_t record_index = store.First(view->fight.start); record_index < store.events.size(); record_index++)
		{
			const event_record_t	&record = store.events[record_index];
			if (record_store_t::Past(record, view->fight.end))
				break;
			if (!wanted.count(record.fight))
				continue;
			if (mode == MODE_HEALING && record.type == EV_HEAL
				&& OwnerOf(store.Name(record.source), session->log.pets) == view->person)
			{
				who_row_t	&row = by_name[store.Name(record.target)];
				row.amount += record.amount;
				row.count++;
				row.extra += record.full - record.amount;
			}
			if (mode == MODE_TANKING && OwnerOf(store.Name(record.target), session->log.pets) == view->person)
			{
				std::string	attacker = record.source ? store.Name(record.source) : std::string("(unknown)");
				if (IsDamage(record.type))
				{
					who_row_t	&row = by_name[attacker];
					row.amount += record.amount;
					row.count++;
					row.extra = std::max<int64_t>(row.extra, record.amount);
				}
				else if (record.type == EV_MISS)
					by_name[attacker].avoided++;
			}
		}
		for (auto &[name, row] : by_name)
		{
			row.name = name;
			rows.push_back(row);
		}
		std::sort(rows.begin(), rows.end(), [](const who_row_t &a, const who_row_t &b) { return a.amount > b.amount; });
	}

	int64_t	total = std::accumulate(rows.begin(), rows.end(), int64_t(0),
		[](int64_t sum, const who_row_t &row) { return sum + row.amount; });
	ImGui::Text(mode == MODE_HEALING ? "%s healed" : "%s was hit by", view->person.c_str());

	ImGuiTableFlags	flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV
		| ImGuiTableFlags_SizingStretchProp;
	if (!ImGui::BeginTable("who", mode == MODE_HEALING ? 5 : 6, flags))
		return;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn(mode == MODE_HEALING ? "Target" : "Attacker", ImGuiTableColumnFlags_WidthStretch, 2.5f);
	ImGui::TableSetupColumn(mode == MODE_HEALING ? "Healed" : "Damage");
	ImGui::TableSetupColumn("%");
	ImGui::TableSetupColumn(mode == MODE_HEALING ? "Heals" : "Hits");
	ImGui::TableSetupColumn(mode == MODE_HEALING ? "Overheal" : "Max");
	if (mode == MODE_TANKING)
		ImGui::TableSetupColumn("Avoided");
	ImGui::TableHeadersRow();
	for (const who_row_t &row : rows)
	{
		ImGui::TableNextRow();
		ImGui::TableNextColumn();	ImGui::TextUnformatted(row.name.c_str());
		ImGui::TableNextColumn();	ImGui::TextUnformatted(Fmt_Num((double)row.amount));
		ImGui::TableNextColumn();	ImGui::Text("%.1f", total ? 100.0 * row.amount / total : 0.0);
		ImGui::TableNextColumn();	ImGui::Text("%d", row.count);
		ImGui::TableNextColumn();	ImGui::TextUnformatted(Fmt_Num((double)row.extra));
		if (mode == MODE_TANKING)
		{
			ImGui::TableNextColumn();
			ImGui::Text("%d", row.avoided);
		}
	}
	ImGui::EndTable();
}
