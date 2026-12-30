// ui_timeline.cpp -- the Timeline tab: one strip per player across the
// shown fight, with a tick for every spell, song and ability they started
// and a mark where they died.
//
// Casts are picked by time (between the fight's start and end), not by
// fight: a cast isn't aimed at a mob, so it counts for whatever was going
// on. Abilities (disciplines, "activates") get tall gold ticks, songs short
// ones; spells take a color from their name, so the same spell always
// looks the same. A search box lights up one spell or ability.

#include "app.h"
#include "files.h"
#include "imgui.h"
#include "imgui_stdlib.h"

#include <algorithm>

namespace
{
struct mark_t
{
	int second;  // into the fight
	uint32_t spell;  // name id
	uint8_t kind;  // cast_kind_t, or 255 = death
	bool interrupted;
};

struct strip_t
{
	std::string name;
	std::vector<mark_t> marks;
};

struct timeline_t
{
	time_t start = 0;
	int seconds = 0;
	std::vector<strip_t> strips;
};

std::string highlight;  // spell name filter, lower case

ImU32 SpellColor (uint32_t spell)
{
	// a fixed color per spell id: spread the hue around the wheel
	float hue = (spell * 0.618034f) - (int)(spell * 0.618034f);
	ImVec4 rgb;
	ImGui::ColorConvertHSVtoRGB(hue, 0.55f, 0.95f, rgb.x, rgb.y, rgb.z);
	return ImGui::ColorConvertFloat4ToU32(ImVec4(rgb.x, rgb.y, rgb.z, 1.0f));
}

std::string OwnerOf (const std::string &name, const pet_map_t &pets)
{
	auto owner = pets.find(name);
	return owner == pets.end() ? name : owner->second;
}

void BuildTimeline (const session_t *session, const view_t *view, timeline_t *timeline)
{
	*timeline = timeline_t();
	timeline->start = view->fight.start;
	timeline->seconds = std::max(1, (int)(view->fight.end - view->fight.start) + 1);
	time_t end = view->fight.end;

	// players in the fight, by damage
	std::unordered_map<std::string, size_t> row_of;
	std::vector<std::pair<int64_t, std::string>> ranked;
	for (auto &[name, person] : view->fight.people)
	{
		if (!person.is_npc)
			ranked.push_back({ view->fight.DamageOut(person), name });
	}
	std::sort(ranked.rbegin(), ranked.rend());
	for (const auto &[damage, name] : ranked)
	{
		row_of[name] = timeline->strips.size();
		timeline->strips.push_back({ name, {} });
	}

	const record_store_t &store = session->log.records;
	for (size_t record_index = store.First(view->fight.start); record_index < store.events.size(); record_index++)
	{
		const event_record_t &record = store.events[record_index];
		if (record_store_t::Past(record, view->fight.end))
			break;
		if (record.when < timeline->start || record.when > end)
			continue;
		bool cast = record.type == EV_CAST;
		bool died = record.type == EV_DEATH;
		if (!cast && !died)
			continue;
		std::string who = OwnerOf(store.Name(cast ? record.source : record.target), session->log.pets);
		if (!Fight_IsPlayerName(who.c_str()))
			continue;
		auto row = row_of.find(who);
		if (row == row_of.end())
		{
			// casters who did no damage (healers, bards) still get a strip
			row = row_of.emplace(who, timeline->strips.size()).first;
			timeline->strips.push_back({ who, {} });
		}
		timeline->strips[row->second].marks.push_back(
			{ (int)(record.when - timeline->start), record.spell, died ? (uint8_t)255 : record.miss, cast && (record.flags & CASTING_INTERRUPTED) != 0 });
	}
}
}

void UI_Timeline (const session_t *session, view_t *view)
{
	if (view->fight.Serials().empty() || view->fight.Serials()[0] == 0)
	{
		ImGui::TextDisabled("The timeline needs the event details, which are kept for fights in the open log.");
		return;
	}

	ImGui::SetNextItemWidth(260);
	ImGui::InputTextWithHint("##highlight", "light up a spell or ability", &highlight);
	ImGui::SameLine();
	ImGui::TextDisabled("gold = disciplines and abilities, short = songs, red = death");

	static timeline_t timeline;
	static view_cache_t cache;
	std::string key = view->fight.name + "|" + std::to_string(view->fight.start) + "|" + std::to_string(view->fight.end);
	if (View_Stale(session, view, key, &cache))
	{
		BuildTimeline(session, view, &timeline);
	}

	std::string wanted;
	for (char ch : highlight)
		wanted += (char)tolower((unsigned char)ch);

	const record_store_t &store = session->log.records;
	float name_width = 130;
	float row_height = ImGui::GetTextLineHeight() + 6;
	float axis_height = ImGui::GetTextLineHeight() + 4;

	ImGui::BeginChild("timeline", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_AlwaysVerticalScrollbar);
	ImDrawList *draw = ImGui::GetWindowDrawList();
	ImVec2 origin = ImGui::GetCursorScreenPos();
	float strip_left = origin.x + name_width;
	float strip_width = ImGui::GetContentRegionAvail().x - name_width - 6;
	auto x_of = [&] (int second)
	{ return strip_left + strip_width * second / std::max(1, timeline.seconds - 1); };

	// time axis
	int every = 30;
	while (timeline.seconds / every > 10)
		every *= 2;
	for (int second = 0; second < timeline.seconds; second += every)
	{
		char clock[16];
		snprintf(clock, sizeof(clock), "%d:%02d", second / 60, second % 60);
		float width = ImGui::CalcTextSize(clock).x;
		draw->AddText(ImVec2(std::min(x_of(second) - width / 2, strip_left + strip_width - width), origin.y),
			IM_COL32(170, 175, 185, 255), clock);
	}
	ImGui::Dummy(ImVec2(0, axis_height));

	const mark_t *hovered = nullptr;
	const strip_t *hovered_strip = nullptr;
	ImVec2 mouse = ImGui::GetIO().MousePos;
	for (size_t row = 0; row < timeline.strips.size(); row++)
	{
		const strip_t &strip = timeline.strips[row];
		ImVec2 top = ImGui::GetCursorScreenPos();
		float middle = top.y + row_height / 2;

		draw->AddRectFilled(ImVec2(strip_left, top.y + 1), ImVec2(strip_left + strip_width, top.y + row_height - 1),
			row % 2 ? IM_COL32(255, 255, 255, 8) : IM_COL32(255, 255, 255, 16));
		for (int second = every; second < timeline.seconds; second += every)
			draw->AddLine(ImVec2(x_of(second), top.y), ImVec2(x_of(second), top.y + row_height), IM_COL32(255, 255, 255, 18));

		const char *tag = cfg.class_tags ? Class_Short(Class_Of(strip.name)) : "";
		ImGui::Text("%s%s%s", tag, tag[0] ? " " : "", strip.name.c_str());

		for (const mark_t &mark : strip.marks)
		{
			float x = x_of(mark.second);
			bool lit = wanted.empty() || (mark.kind != 255 && Str_Lower(store.Name(mark.spell)).find(wanted) != std::string::npos);
			int alpha = lit ? 255 : 45;
			if (mark.kind == 255)
			{
				// death: a red cross
				float size = row_height * 0.32f;
				draw->AddLine(ImVec2(x - size, middle - size), ImVec2(x + size, middle + size), IM_COL32(255, 70, 60, 255), 2.5f);
				draw->AddLine(ImVec2(x - size, middle + size), ImVec2(x + size, middle - size), IM_COL32(255, 70, 60, 255), 2.5f);
			}
			else if (mark.kind == CAST_ABILITY)
				draw->AddRectFilled(ImVec2(x - 2, top.y + 2), ImVec2(x + 2, top.y + row_height - 2), IM_COL32(240, 190, 60, alpha));
			else
			{
				float reach = mark.kind == CAST_SONG ? row_height * 0.2f : row_height * 0.36f;
				ImU32 color = (SpellColor(mark.spell) & ~IM_COL32_A_MASK) | ((ImU32)alpha << IM_COL32_A_SHIFT);
				draw->AddLine(ImVec2(x, middle - reach), ImVec2(x, middle + reach), color, 2.0f);
			}
			if (std::abs(mouse.x - x) <= 3 && mouse.y >= top.y && mouse.y < top.y + row_height)
			{
				hovered = &mark;
				hovered_strip = &strip;
			}
		}
		ImGui::SetCursorScreenPos(ImVec2(top.x, top.y + row_height));
	}
	ImGui::Dummy(ImVec2(0, 4));

	if (hovered && ImGui::IsWindowHovered())
	{
		ImGui::BeginTooltip();
		static const char *const kinds[] = { "cast", "sang", "used" };
		if (hovered->kind == 255)
			ImGui::Text("%d:%02d  %s died", hovered->second / 60, hovered->second % 60, hovered_strip->name.c_str());
		else
			ImGui::Text("%d:%02d  %s %s %s%s", hovered->second / 60, hovered->second % 60, hovered_strip->name.c_str(),
				kinds[std::min<int>(hovered->kind, 2)], store.Name(hovered->spell).c_str(), hovered->interrupted ? " (interrupted)" : "");
		ImGui::EndTooltip();
	}
	ImGui::EndChild();
}
