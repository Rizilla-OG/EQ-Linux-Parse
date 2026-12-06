// death_recap.cpp -- "why did I die": when you die (live), the main Alerts
// window shows the RECAP_SECONDS before it for SHOW_SECONDS: who killed you,
// how much you took, the hits and heals in order (newest first), and who hurt
// most. Built from the open log's event records.

#include "app.h"
#include "imgui.h"

#include <algorithm>
#include <map>

namespace
{
const int	RECAP_SECONDS = 10;
const int	SHOW_SECONDS = 20;
const int	MOST_LINES = 8;

struct recap_line_t
{
	time_t		when = 0;
	std::string	text;
	bool		heal = false;
};

struct recap_t
{
	time_t		died = 0;
	uint64_t	until_ms = 0;
	bool		built = false;
	std::string	killer;
	int64_t		taken = 0, healed = 0;
	std::vector<recap_line_t>	lines;		// newest first
	std::string	worst;					// "Emperor Ssraeshza 4,120 (62%)"
};

recap_t	recap;

bool IsDamage (uint8_t type)
{
	return type == EV_MELEE || type == EV_NUKE || type == EV_DOT || type == EV_DS;
}

// walks back from the newest record over the seconds before the death
void Build (const session_t *session)
{
	const record_store_t	&store = session->log.records;
	std::string				you = Log_Player();
	std::map<std::string, int64_t>	by_attacker;
	for (size_t index = store.events.size(); index-- > 0;)
	{
		const event_record_t	&record = store.events[index];
		if (record.when > recap.died)
			continue;
		if (record.when < recap.died - RECAP_SECONDS)
			break;
		if (store.Name(record.target) != you)
			continue;
		std::string	source = record.source ? store.Name(record.source) : std::string("?");
		std::string	what = record.spell ? store.Name(record.spell) : std::string();
		if (IsDamage(record.type) && record.amount > 0)
		{
			recap.taken += record.amount;
			by_attacker[source] += record.amount;
			if ((int)recap.lines.size() < MOST_LINES)
				recap.lines.push_back({ record.when, "-" + std::to_string(record.amount) + "  " + source + (what.empty() ? "" : " " + what), false });
		}
		else if (record.type == EV_HEAL && record.amount > 0)
		{
			recap.healed += record.amount;
			if ((int)recap.lines.size() < MOST_LINES)
				recap.lines.push_back({ record.when, "+" + std::to_string(record.amount) + "  " + source + (what.empty() ? "" : " " + what), true });
		}
		else if (record.type == EV_DEATH && recap.killer.empty() && record.source)
			recap.killer = source;
	}
	auto	worst = std::max_element(by_attacker.begin(), by_attacker.end(),
		[](const auto &a, const auto &b) { return a.second < b.second; });
	if (worst != by_attacker.end() && recap.taken > 0)
	{
		char	share[32];
		snprintf(share, sizeof(share), " (%d%%)", (int)(100 * worst->second / recap.taken));
		recap.worst = worst->first + " " + Fmt_Num((double)worst->second) + share;
	}
	recap.built = true;
}
}

void DeathRecap_Line (const log_event_t &event, bool live)
{
	if (!live || !cfg.death_recap || event.type != EV_DEATH || strcmp(event.target, Log_Player()) != 0)
		return;
	recap = recap_t();
	recap.died = event.when;
	recap.until_ms = SDL_GetTicks() + SHOW_SECONDS * 1000;
	recap.killer = event.source;
}

// your last death in the open log, or a sample when there is none
void DeathRecap_ShowLast (const session_t *session)
{
	const record_store_t	&store = session->log.records;
	std::string				you = Log_Player();
	for (size_t index = store.events.size(); index-- > 0;)
	{
		const event_record_t	&record = store.events[index];
		if (record.type == EV_DEATH && store.Name(record.target) == you)
		{
			recap = recap_t();
			recap.died = record.when;
			recap.until_ms = SDL_GetTicks() + SHOW_SECONDS * 1000;
			return;
		}
	}
	recap = recap_t();
	recap.died = Log_Now();
	recap.until_ms = SDL_GetTicks() + SHOW_SECONDS * 1000;
	recap.killer = "a sample mob";
	recap.taken = 5120;
	recap.healed = 1200;
	recap.worst = "a sample mob 4.1k (80%)";
	recap.lines = { { 0, "-2210  a sample mob Shadow Tempest", false }, { 0, "+1200  Hollis Radiant Mending", true },
		{ 0, "-1910  a sample mob crush", false }, { 0, "-1000  a sample mob crush", false } };
	recap.built = true;
}

// in the main Alerts window, under the timers; false when there's nothing to show
bool DeathRecap_Draw (const session_t *session, float width)
{
	if (!recap.died || SDL_GetTicks() > recap.until_ms)
		return false;
	if (!recap.built)
		Build(session);
	ImDrawList	*draw = ImGui::GetWindowDrawList();
	ImVec2		top = ImGui::GetCursorScreenPos();
	int			lines = 2 + (int)recap.lines.size() + (recap.worst.empty() ? 0 : 1);
	float		height = lines * ImGui::GetTextLineHeightWithSpacing() + 8;
	draw->AddRectFilled(top, ImVec2(top.x + width, top.y + height), IM_COL32(40, 0, 0, 170), 4.0f);
	draw->AddRect(top, ImVec2(top.x + width, top.y + height), IM_COL32(200, 60, 50, 220), 4.0f);
	ImGui::SetCursorScreenPos(ImVec2(top.x + 6, top.y + 4));
	ImGui::BeginGroup();
	ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "You died%s%s", recap.killer.empty() ? "" : " to ", recap.killer.c_str());
	ImGui::TextColored(ImVec4(0.85f, 0.85f, 0.85f, 1.0f), "last %d s: took %s, healed %s", RECAP_SECONDS,
		Fmt_Num((double)recap.taken), Fmt_Num((double)recap.healed));
	for (const recap_line_t &line : recap.lines)
	{
		ImGui::TextColored(line.heal ? ImVec4(0.45f, 1.0f, 0.5f, 1.0f) : ImVec4(1.0f, 0.65f, 0.55f, 1.0f), "%s", line.text.c_str());
	}
	if (!recap.worst.empty())
		ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.35f, 1.0f), "most from %s", recap.worst.c_str());
	ImGui::EndGroup();
	ImGui::SetCursorScreenPos(ImVec2(top.x, top.y + height + 4));
	ImGui::Dummy(ImVec2(width, 0));
	return true;
}
