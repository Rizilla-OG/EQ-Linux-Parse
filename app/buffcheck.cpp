// buffcheck.cpp -- Log > Buff check: who's missing your raid's key buffs.
//
// The key buffs are groups of spells (cfg.buff_check, "Haste=Celerity,Swift
// Like the Wind;SoW=Spirit of Wolf"): any spell in a group counts. When one
// lands on someone, EverQuest writes its "lands on someone else" text
// ("Brakka feels much faster."), which the game's spell file ties to the
// spell. Spells in a group can share that text but last different times: a
// "begins casting" line just before says which; otherwise the shortest is
// assumed, so a buff is never shown up after it may have dropped.
//
// Who: everyone who fought or healed in the last 30 minutes, and you. The
// log never says when a buff leaves someone else, so this is an estimate:
// "not seen" means no landing was seen (out of range, filtered, or before
// you logged in), not that they surely lack it.

#include "app.h"
#include "files.h"
#include "imgui.h"
#include "imgui_stdlib.h"
#include "speech.h"
#include "spells.h"

#include <algorithm>
#include <deque>
#include <map>
#include <set>

bool	buff_check_open;

namespace
{
const int	ROSTER_SECONDS = 30 * 60;		// who counts as here
const int	LOW_SECONDS = 5 * 60;			// "running low" under this

struct group_t
{
	std::string					label;		// "Haste"
	std::vector<std::string>	spells;		// as typed
	std::vector<int>			found;		// their indexes in the spell data
};

struct landing_t
{
	std::string	tail;			// " feels much faster." (on you: the whole line, "You feel much faster.")
	int			group = 0;
	std::vector<int>	spells;	// the group's spells that land with it
	bool		on_you = false;
};

struct seen_t
{
	time_t	landed = 0;
	time_t	ends = 0;
};

std::vector<group_t>	groups;
std::vector<landing_t>	landings;
std::string				built_from;			// cfg.buff_check the lookups were built from
size_t					built_spells;		// spell count then (the data loads later)
std::map<std::string, std::map<std::string, seen_t>>	seen;	// player -> group label -> last landing
// (by label, not position: editing the groups never moves a time into the wrong column)

struct cast_t
{
	std::string	spell;		// lower-case
	time_t		when = 0;
};
std::deque<cast_t>	casts;			// others' recent casts, to tell same-text spells apart

std::string Trim (const std::string &text)
{
	size_t	first = text.find_first_not_of(' '), last = text.find_last_not_of(' ');
	return first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
}

// "Haste=Celerity,Swift Like the Wind;SoW=Spirit of Wolf"
void Build ()
{
	const spell_db_t	&db = Spells_Db();
	if (built_from == cfg.buff_check && built_spells == db.spells.size())
		return;
	built_from = cfg.buff_check;
	built_spells = db.spells.size();
	groups.clear();
	landings.clear();
	size_t	start = 0;
	while (start < cfg.buff_check.size())
	{
		size_t		semicolon = cfg.buff_check.find(';', start);
		std::string	part = cfg.buff_check.substr(start, semicolon == std::string::npos ? std::string::npos : semicolon - start);
		size_t		equals = part.find('=');
		if (equals != std::string::npos && !Trim(part.substr(0, equals)).empty())
		{
			group_t		group;
			group.label = Trim(part.substr(0, equals));
			std::string	list = part.substr(equals + 1);
			size_t		at = 0;
			while (at <= list.size())
			{
				size_t		comma = list.find(',', at);
				std::string	spell = Trim(list.substr(at, comma == std::string::npos ? std::string::npos : comma - at));
				if (!spell.empty())
				{
					group.spells.push_back(spell);
					auto	found = db.by_name.find(Str_Lower(spell));
					if (found != db.by_name.end())
					{
						// the first spell of that name that lands on others and lasts
						auto	lasting = std::find_if(found->second.begin(), found->second.end(),
							[&db](int index) { return !db.spells[index].land_other.empty() && db.spells[index].seconds > 0; });
						if (lasting != found->second.end())
							group.found.push_back(*lasting);
					}
				}
				if (comma == std::string::npos)
					break;
				at = comma + 1;
			}
			groups.push_back(group);
		}
		if (semicolon == std::string::npos)
			break;
		start = semicolon + 1;
	}
	for (int g = 0; g < (int)groups.size(); g++)
	{
		for (int index : groups[g].found)
		{
			for (bool on_you : { false, true })
			{
				const std::string	&text = on_you ? db.spells[index].land_you : db.spells[index].land_other;
				if (text.empty())
					continue;
				auto	same = std::find_if(landings.begin(), landings.end(),
					[&](const landing_t &l) { return l.tail == text && l.on_you == on_you; });
				if (same == landings.end())
					landings.push_back({ text, g, { index }, on_you });
				else
					same->spells.push_back(index);
			}
		}
	}
}

// how long the landing lasts: the spell just cast at them if seen, else the shortest that lands this way
int Length (const landing_t &landing, time_t when)
{
	const spell_db_t	&db = Spells_Db();
	for (auto it = casts.rbegin(); it != casts.rend(); ++it)
	{
		if (when - it->when > 12)
			break;
		auto	cast = std::find_if(landing.spells.begin(), landing.spells.end(),
			[&](int index) { return Str_Lower(db.spells[index].name) == it->spell; });
		if (cast != landing.spells.end())
			return db.spells[*cast].seconds;
	}
	int	shortest = 0;
	for (int index : landing.spells)
	{
		if (!shortest || db.spells[index].seconds < shortest)
			shortest = db.spells[index].seconds;
	}
	return shortest;
}

std::vector<std::string> RosterNow ();

// who's here: rebuilt at most once a second (it reads 30 minutes of records)
std::vector<std::string> Roster ()
{
	static std::vector<std::string>	cached;
	static uint64_t					built_at;
	static int						built_opens = -1;
	if (built_opens == app_session.opens && SDL_GetTicks() - built_at < 1000)
		return cached;
	built_at = SDL_GetTicks();
	built_opens = app_session.opens;
	cached = RosterNow();
	return cached;
}

std::vector<std::string> RosterNow ()
{
	std::set<std::string>		names = { Log_Player() };
	const record_store_t		&store = app_session.log.records;
	time_t						since = Log_Now() - ROSTER_SECONDS;
	for (size_t index = store.First(since); index < store.events.size(); index++)
	{
		const event_record_t	&record = store.events[index];
		if (record.when < since)
			continue;
		for (uint32_t id : { record.source, record.target })
		{
			if (!id)
				continue;
			const std::string	&name = store.Name(id);
			if (Fight_IsPlayerName(name.c_str()) && (Fight_IsKnownPlayer(name) || Class_Of(name) >= 0)
				&& !app_session.log.pets.count(name))
				names.insert(name);
		}
	}
	for (const auto &[name, buffs] : seen)
	{
		for (const auto &[label, entry] : buffs)
		{
			if (entry.landed >= since)
			{
				names.insert(name);		// a buff landed on them lately: they're here
				break;
			}
		}
	}
	return std::vector<std::string>(names.begin(), names.end());
}
}

void BuffCheck_Line (const char *line, int len, const log_event_t &event)
{
	if (cfg.buff_check.empty())
		return;
	Build();
	if (event.type == EV_CAST && event.source[0])
	{
		casts.push_back({ Str_Lower(event.spell), event.when });
		while (!casts.empty() && event.when - casts.front().when > 30)
			casts.pop_front();
		return;
	}
	while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
		len--;
	if (len <= 27 || landings.empty())
		return;
	std::string	body(line + 27, len - 27);
	for (const landing_t &landing : landings)
	{
		if (landing.on_you)
		{
			if (body == landing.tail)
			{
				seen_t	&entry = seen[Log_Player()][groups[landing.group].label];
				entry.landed = event.when;
				entry.ends = event.when + Length(landing, event.when);
				return;
			}
			continue;
		}
		if (body.size() <= landing.tail.size() || body.compare(body.size() - landing.tail.size(), landing.tail.size(), landing.tail) != 0)
			continue;
		std::string	who = body.substr(0, body.size() - landing.tail.size());
		if (who.empty() || who.find(' ') != std::string::npos || !Fight_IsPlayerName(who.c_str()))
			continue;		// players only: one capitalised word
		seen_t	&entry = seen[who][groups[landing.group].label];
		entry.landed = event.when;
		entry.ends = event.when + Length(landing, event.when);
		return;
	}
}

void BuffCheck_Clear ()
{
	seen.clear();
	casts.clear();
}

void UI_BuffCheckWindow (bool *open)
{
	ImGui::SetNextWindowSize(ImVec2(720, 460), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Buff check###buffcheck", open))
	{
		ImGui::End();
		return;
	}
	Build();
	static bool	editing = false;
	ImGui::TextWrapped("Who's missing your key buffs, from buffs seen landing (yours, and everyone's near you). "
		"The log never says when a buff leaves someone else, so times are estimates, and \"not seen\" may just mean "
		"it landed out of range or before you logged in.");
	if (ImGui::SmallButton(editing ? "done" : "Key buffs..."))
		editing = !editing;
	if (editing)
	{
		ImGui::TextDisabled("Groups: label=spell,spell;label=spell. Any spell in a group counts.");
		ImGui::SetNextItemWidth(-1);
		if (ImGui::InputText("##buffcheck", &cfg.buff_check))
			Cfg_Save();
		for (const group_t &group : groups)
		{
			for (const std::string &spell : group.spells)
			{
				bool	known = std::any_of(group.found.begin(), group.found.end(),
					[&](int index) { return Str_Lower(Spells_Db().spells[index].name) == Str_Lower(spell); });
				if (!known)
					ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.4f, 1.0f), "%s: \"%s\" isn't a buff in the spell file", group.label.c_str(), spell.c_str());
			}
		}
	}
	if (groups.empty())
	{
		ImGui::TextDisabled("No key buffs set: press Key buffs... to add some.");
		ImGui::End();
		return;
	}

	time_t						now = Log_Now();
	std::vector<std::string>	roster = Roster();
	std::vector<int>			missing(groups.size()), low(groups.size());
	// sorted by class (not known yet: last), then name
	std::sort(roster.begin(), roster.end(), [](const std::string &a, const std::string &b)
	{
		int	class_a = Class_Of(a), class_b = Class_Of(b);
		class_a = class_a < 0 ? 1000 : class_a;
		class_b = class_b < 0 ? 1000 : class_b;
		return class_a != class_b ? class_a < class_b : a < b;
	});
	ImGuiTableFlags	flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV;
	if (ImGui::BeginTable("buffs", 1 + (int)groups.size(), flags, ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 1.5f)))
	{
		ImGui::TableSetupScrollFreeze(1, 1);
		ImGui::TableSetupColumn("Player", ImGuiTableColumnFlags_WidthFixed, 150);
		for (const group_t &group : groups)
			ImGui::TableSetupColumn(group.label.c_str());
		ImGui::TableHeadersRow();
		for (const std::string &name : roster)
		{
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			int	cls = Class_Of(name);
			if (cls >= 0)
			{
				ImGui::TextDisabled("%s", Class_Short(cls));
				ImGui::SameLine();
			}
			ImGui::TextUnformatted(name.c_str());
			auto	theirs = seen.find(name);
			for (int g = 0; g < (int)groups.size(); g++)
			{
				ImGui::TableNextColumn();
				const seen_t	*entry = nullptr;
				if (theirs != seen.end())
				{
					auto	found = theirs->second.find(groups[g].label);
					if (found != theirs->second.end())
						entry = &found->second;
				}
				long	left = entry ? (long)(entry->ends - now) : 0;
				if (!entry || left <= 0)
				{
					ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), entry ? "ran out" : "not seen");
					missing[g]++;
				}
				else
				{
					bool	running_low = left < LOW_SECONDS;
					low[g] += running_low;
					ImGui::TextColored(running_low ? ImVec4(1.0f, 0.8f, 0.3f, 1.0f) : ImVec4(0.45f, 1.0f, 0.5f, 1.0f),
						"%ld:%02ld", left / 60, left % 60);
				}
			}
		}
		ImGui::EndTable();
	}

	// "3 missing Haste, 2 low on Clarity"
	std::string	summary;
	for (int g = 0; g < (int)groups.size(); g++)
	{
		if (missing[g])
			summary += (summary.empty() ? "" : ", ") + std::to_string(missing[g]) + " missing " + groups[g].label;
		if (low[g])
			summary += (summary.empty() ? "" : ", ") + std::to_string(low[g]) + " low on " + groups[g].label;
	}
	if (summary.empty())
		summary = "everyone has every key buff";
	ImGui::Text("%zu here: %s", roster.size(), summary.c_str());
	ImGui::SameLine();
	if (ImGui::SmallButton("Say it"))
		Speech_Say(summary, true);
	ImGui::End();
}
