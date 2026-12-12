// ui_logs.cpp -- the "Hits & deaths" tab.
//
// Deaths: every player death in the shown fight, with what killed them.
// Clicking one opens its recap: everything that hit, missed or healed
// them in the DEATH_RECAP_SECONDS before, newest last, so a raid leader can
// see whether it was a big hit, a DoT or a missing heal.
//
// Hits: every swing and spell by (or on) the picked person in the fight.
// Built from the open log's event records; long lists draw only the rows
// on screen.

#include "app.h"
#include "imgui.h"

#include <algorithm>
#include <unordered_set>

namespace
{
// a death inside one of the picked fights (a few seconds of slack for the death line)
bool InPickedFight (const std::vector<std::pair<time_t, time_t>> &spans, time_t when)
{
	if (spans.empty())
		return true;
	for (const auto &[start, end] : spans)
	{
		if (when >= start && when <= end + 5)
			return true;
	}
	return false;
}

const int DEATH_RECAP_SECONDS = 20;

struct death_t
{
	time_t when = 0;
	std::string who;
	std::string killer;  // last thing that damaged them
	size_t record = 0;  // index of the death record
};

bool IsDamage (uint8_t type)
{
	return type == EV_MELEE || type == EV_NUKE || type == EV_DOT || type == EV_DS;
}

std::string OwnerOf (const std::string &name, const pet_map_t &pets)
{
	auto owner = pets.find(name);
	return owner == pets.end() ? name : owner->second;
}

// "1:23" into the fight
void Clock (time_t when, time_t start, char *text, int size)
{
	int second = (int)(when - start);
	if (second < 0)
		snprintf(text, size, "-%d:%02d", -second / 60, -second % 60);
	else
		snprintf(text, size, "%d:%02d", second / 60, second % 60);
}

// one record as table cells: what it was and any notes
void Describe (const event_record_t &record, const record_store_t &store, std::string *what, std::string *note)
{
	static const char *const misses[] = { "miss", "parry", "dodge", "riposte", "block", "invulnerable", "absorbed" };
	*what = store.Name(record.spell);
	note->clear();
	if (record.type == EV_MISS)
		*note = misses[std::min<int>(record.miss, 6)];
	else if (record.type == EV_DS)
		*what = "damage shield";
	else if (record.type == EV_HEAL && record.full > record.amount)
		*note = std::to_string(record.full - record.amount) + " over";
	if (record.flags & HIT_CRIT)
		*note += note->empty() ? "crit" : " crit";
	if (record.flags & HIT_RIPOSTE)
		*note += note->empty() ? "riposte" : " riposte";
	if (record.flags & HIT_RAMPAGE)
		*note += note->empty() ? "rampage" : " rampage";
	if (record.flags & HIT_FLURRY)
		*note += note->empty() ? "flurry" : " flurry";
}

// a table of records: time, from, to, what, amount, notes
void RecordTable (const char *id, const std::vector<size_t> &rows, const record_store_t &store, time_t start, float height)
{
	ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable;
	if (!ImGui::BeginTable(id, 6, flags, ImVec2(0, height)))
		return;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 60);
	ImGui::TableSetupColumn("From", ImGuiTableColumnFlags_WidthStretch, 1.6f);
	ImGui::TableSetupColumn("To", ImGuiTableColumnFlags_WidthStretch, 1.6f);
	ImGui::TableSetupColumn("What", ImGuiTableColumnFlags_WidthStretch, 2.0f);
	ImGui::TableSetupColumn("Amount", ImGuiTableColumnFlags_WidthFixed, 70);
	ImGui::TableSetupColumn("Notes", ImGuiTableColumnFlags_WidthStretch, 1.2f);
	ImGui::TableHeadersRow();

	ImGuiListClipper clipper;
	clipper.Begin((int)rows.size());
	while (clipper.Step())
	{
		for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
		{
			if (rows[row] >= store.events.size())  // built from the log before a reopen
				continue;
			const event_record_t &record = store.events[rows[row]];
			std::string what, note;
			Describe(record, store, &what, &note);
			char clock[16];
			Clock(record.when, start, clock, sizeof(clock));

			ImVec4 color = record.type == EV_HEAL    ? ImVec4(0.5f, 1.0f, 0.55f, 1.0f)
						   : record.type == EV_DEATH ? ImVec4(1.0f, 0.4f, 0.35f, 1.0f)
						   : record.type == EV_MISS  ? ImVec4(0.6f, 0.62f, 0.66f, 1.0f)
													 : ImVec4(1, 1, 1, 1);
			ImGui::PushStyleColor(ImGuiCol_Text, color);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(clock);
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(store.Name(record.source).c_str());
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(store.Name(record.target).c_str());
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(record.type == EV_DEATH ? "died" : what.c_str());
			ImGui::TableNextColumn();
			if (record.type != EV_MISS && record.type != EV_DEATH)
				ImGui::Text("%d", record.amount);
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(note.c_str());
			ImGui::PopStyleColor();
		}
	}
	ImGui::EndTable();
}
}

void UI_Logs (const session_t *session, view_t *view)
{
	if (view->fight.Serials().empty() || view->fight.Serials()[0] == 0)
	{
		ImGui::TextDisabled("Hits and deaths need the event details, which are kept for fights in the open log.");
		return;
	}
	const record_store_t &store = session->log.records;
	const pet_map_t &pets = session->log.pets;

	// rebuild when the fight, the person or the records change (a live fight at most once a second)
	static std::vector<death_t> deaths;
	static std::vector<size_t> hits;
	static view_cache_t cache;
	static int picked_death = -1;
	static bool taken = false;  // hits on the person instead of by them
	static bool show_misses = true;
	std::string who = view->person.empty() ? std::string(Log_Player()) : view->person;

	ImGui::TextUnformatted("Deaths");
	ImGui::SameLine(0, 30);
	ImGui::TextDisabled("click one for what happened in the %d s before", DEATH_RECAP_SECONDS);

	// eqlp: failed feign deaths ("Bob has fallen to the ground."), most first
	std::vector<std::pair<int, std::string>> feigners;
	for (const auto &[name, person] : view->fight.people)
	{
		if (person.feign_fails)
			feigners.push_back({ person.feign_fails, name });
	}
	if (!feigners.empty())
	{
		std::sort(feigners.begin(), feigners.end(), [] (const auto &a, const auto &b)
			{ return a.first != b.first ? a.first > b.first : a.second < b.second; });
		std::string line;
		for (const auto &[count, name] : feigners)
			line += (line.empty() ? "" : ",  ") + name + " " + std::to_string(count);
		ImGui::SameLine(0, 30);
		ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.35f, 1.0f), "Feign failed: %s", line.c_str());
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("\"X has fallen to the ground.\": a feign death that didn't take");
	}

	// eqlp: broken mezzes ("A goblin has been awakened by Bob."), most first
	std::vector<std::pair<int, std::string>> breakers;
	for (const auto &[name, person] : view->fight.people)
	{
		if (person.mez_breaks)
			breakers.push_back({ person.mez_breaks, name });
	}
	if (!breakers.empty())
	{
		std::sort(breakers.begin(), breakers.end(), [] (const auto &a, const auto &b)
			{ return a.first != b.first ? a.first > b.first : a.second < b.second; });
		std::string line;
		for (const auto &[count, name] : breakers)
			line += (line.empty() ? "" : ",  ") + name + " " + std::to_string(count);
		ImGui::SameLine(0, 30);
		ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.35f, 1.0f), "Mez broken: %s", line.c_str());
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("\"A mob has been awakened by X.\": X woke a mezzed mob");
	}

	std::string key = view->fight.name + "|" + std::to_string(view->fight.start) + "|" + std::to_string(view->fight.end) + "|" + who + "|" + (taken ? "t" : "d") + (show_misses ? "m" : "");
	if (View_Stale(session, view, key, &cache))
	{
		std::vector<uint32_t> serials = view->fight.Serials();
		std::unordered_set<uint32_t> wanted(serials.begin(), serials.end());
		// each picked fight's own span: deaths in the hours between picks aren't theirs
		std::vector<std::pair<time_t, time_t>> spans;
		for (const std::vector<fight_t> *list : { &session->log.done, &session->log.open })
		{
			for (const fight_t &part : *list)
			{
				if (wanted.count(part.serial))
					spans.push_back({ part.start, part.end });
			}
		}
		std::string old_pick = picked_death >= 0 && picked_death < (int)deaths.size()
								   ? deaths[picked_death].who + std::to_string(deaths[picked_death].when)
								   : "";
		deaths.clear();
		hits.clear();
		std::unordered_map<std::string, std::string> last_hit_by;  // victim -> last damage source
		for (size_t index = store.First(view->fight.start - DEATH_RECAP_SECONDS); index < store.events.size(); index++)
		{
			const event_record_t &record = store.events[index];
			if (record_store_t::Past(record, view->fight.end))
				break;
			if (record.when < view->fight.start - DEATH_RECAP_SECONDS || record.when > view->fight.end)
				continue;
			if (IsDamage(record.type))
				last_hit_by[store.Name(record.target)] = store.Name(record.source);
			if (record.type == EV_DEATH && record.when >= view->fight.start && InPickedFight(spans, record.when) && Fight_IsPlayerName(store.Name(record.target).c_str()))
			{
				std::string victim = store.Name(record.target);
				auto killer = last_hit_by.find(victim);
				deaths.push_back({ record.when, victim, killer == last_hit_by.end() ? "?" : killer->second, index });
			}
			if (!wanted.count(record.fight))
				continue;
			bool mine = taken ? OwnerOf(store.Name(record.target), pets) == who : OwnerOf(store.Name(record.source), pets) == who;
			if (mine && (IsDamage(record.type) || (show_misses && record.type == EV_MISS)))
				hits.push_back(index);
		}
		picked_death = -1;
		for (size_t index = 0; index < deaths.size(); index++)
		{
			if (deaths[index].who + std::to_string(deaths[index].when) == old_pick)
				picked_death = (int)index;
		}
	}

	if (deaths.empty())
		ImGui::TextDisabled("Nobody died in this fight.");
	for (size_t index = 0; index < deaths.size(); index++)
	{
		const death_t &death = deaths[index];
		char clock[16];
		Clock(death.when, view->fight.start, clock, sizeof(clock));
		auto owner = pets.find(death.who);
		std::string dead_name = owner == pets.end() ? death.who : death.who + " (" + owner->second + "'s pet)";
		char label[200];
		snprintf(label, sizeof(label), "%s  %s, killed by %s##death%zu", clock, dead_name.c_str(), death.killer.c_str(), index);
		// as many to a line as fit
		float width = ImGui::CalcTextSize(label, nullptr, true).x + 8;
		if (index && ImGui::GetItemRectMax().x + 24 + width < ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x)
			ImGui::SameLine(0, 24);
		if (ImGui::Selectable(label, picked_death == (int)index, 0, ImVec2(width, 0)))
			picked_death = picked_death == (int)index ? -1 : (int)index;
	}
	ImGui::Separator();

	if (picked_death >= 0 && picked_death < (int)deaths.size())
	{
		// what hit, missed or healed them in the seconds before
		const death_t &death = deaths[picked_death];
		// records are in log order: walk back from the death to the window's start
		std::vector<size_t> recap;
		for (size_t index = std::min(death.record + 1, store.events.size()); index-- > 0;)
		{
			const event_record_t &record = store.events[index];
			if (record.when < death.when - DEATH_RECAP_SECONDS)
				break;
			bool on_them = store.Name(record.target) == death.who;
			if (on_them && (IsDamage(record.type) || record.type == EV_MISS || record.type == EV_HEAL || record.type == EV_DEATH))
				recap.push_back(index);
		}
		std::reverse(recap.begin(), recap.end());
		int64_t damage = 0, healing = 0;
		for (size_t index : recap)
		{
			const event_record_t &record = store.events[index];
			if (IsDamage(record.type))
				damage += record.amount;
			else if (record.type == EV_HEAL)
				healing += record.amount;
		}
		ImGui::Text("%s's last %d s: %s damage taken, %s healed", death.who.c_str(), DEATH_RECAP_SECONDS,
			Fmt_Num((double)damage), Fmt_Num((double)healing));
		RecordTable("recap", recap, store, view->fight.start, ImGui::GetContentRegionAvail().y);
		return;
	}

	ImGui::Text("Hits %s %s", taken ? "on" : "by", who.c_str());
	ImGui::SameLine(0, 20);
	if (ImGui::RadioButton("by them", !taken))
		taken = false;
	ImGui::SameLine();
	if (ImGui::RadioButton("on them", taken))
		taken = true;
	ImGui::SameLine(0, 20);
	ImGui::Checkbox("misses", &show_misses);
	ImGui::SameLine(0, 20);
	ImGui::TextDisabled("%zu  (pick someone in the Damage tab)", hits.size());
	RecordTable("hits", hits, store, view->fight.start, ImGui::GetContentRegionAvail().y);
}
