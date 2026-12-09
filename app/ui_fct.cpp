// ui_fct.cpp -- floating combat text: numbers that rise and fade over the game.
//
// Live lines only (never the backlog): your damage floats up the middle
// (crits bigger, in gold), damage you take on the left in red, heals on
// you on the right in green. Each number lives FCT_SECONDS. While the
// overlays are unlocked the window shows a frame and sample numbers so it
// can be placed.

#include "app.h"
#include "imgui.h"

#include <algorithm>
#include <deque>

namespace
{
const float FCT_SECONDS = 1.6f;
const size_t FCT_MOST = 80;  // numbers on screen at once
const uint64_t STAGGER_MS = 150;  // numbers in one lane start this far apart
const uint64_t MOST_BEHIND_MS = 1500;  // a lane waits at most this long (a big burst shares the last slot)

enum fct_lane_t
{
	LANE_TAKEN,  // left
	LANE_DEALT,  // middle
	LANE_HEALED,  // right
};

struct floater_t
{
	std::string text;
	int lane = 0;
	bool big = false;  // crits
	uint64_t born_ms = 0;
	float drift = 0.0f;  // sideways jitter so numbers don't stack exactly
};

std::deque<floater_t> floaters;
unsigned jitter_seed = 1;
uint64_t lane_next_ms[3];  // when each lane may start its next number
unsigned lane_count[3];  // numbers per lane, to alternate sides

float Jitter ()
{
	jitter_seed = jitter_seed * 1103515245 + 12345;
	return ((jitter_seed >> 16) % 1000) / 1000.0f - 0.5f;
}

// EverQuest writes a second's hits together: numbers in one lane start
// STAGGER_MS apart, alternating sides, so each rises on its own
void Add (const std::string &text, int lane, bool big, uint64_t now_ms)
{
	uint64_t born = std::min(std::max(now_ms, lane_next_ms[lane]), now_ms + MOST_BEHIND_MS);
	lane_next_ms[lane] = born + STAGGER_MS;
	float side = (lane_count[lane]++ % 2 ? 1.0f : -1.0f) * (0.25f + 0.25f * (Jitter() + 0.5f));
	floaters.push_back({ text, lane, big, born, side });
	while (floaters.size() > FCT_MOST)
		floaters.pop_front();
}

bool IsDamage (uint8_t type)
{
	return type == EV_MELEE || type == EV_NUKE || type == EV_DOT || type == EV_DS;
}
}

void Fct_Event (const log_event_t &event, uint64_t now_ms)
{
	if (!cfg.fct_on)
		return;
	const char *you = Log_Player();
	bool crit = (event.flags & HIT_CRIT) != 0;
	char text[32];
	if (IsDamage(event.type) && !strcmp(event.source, you) && event.amount > 0)
	{
		snprintf(text, sizeof(text), "%d%s", event.amount, crit ? "!" : "");
		Add(text, LANE_DEALT, crit, now_ms);
	}
	else if (IsDamage(event.type) && !strcmp(event.target, you) && event.amount > 0)
	{
		snprintf(text, sizeof(text), "-%d", event.amount);
		Add(text, LANE_TAKEN, crit, now_ms);
	}
	else if (event.type == EV_HEAL && !strcmp(event.target, you) && event.amount > 0)
	{
		snprintf(text, sizeof(text), "+%d", event.amount);
		Add(text, LANE_HEALED, crit, now_ms);
	}
	else if (event.type == EV_MISS && !strcmp(event.target, you))
		Add(event.miss == MISS_MISS ? "miss" : event.miss == MISS_PARRY ? "parry"
										   : event.miss == MISS_DODGE   ? "dodge"
										   : event.miss == MISS_RIPOSTE ? "riposte"
																		: "block",
			LANE_TAKEN, false, now_ms);
}

bool Fct_Busy ()
{
	return !floaters.empty();
}

void UI_Fct ()
{
	uint64_t now = SDL_GetTicks();
	bool placing = !cfg.overlay_locked;

	const ImGuiViewport *viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(viewport->Pos);
	ImGui::SetNextWindowSize(viewport->Size);
	ImGui::SetNextWindowBgAlpha(placing ? 0.35f : 0.0f);
	ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoInputs;
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, placing ? 1.0f : 0.0f);  // locked: only the numbers
	ImGui::Begin("##fct", nullptr, flags);
	ImDrawList *draw = ImGui::GetWindowDrawList();
	ImVec2 origin = viewport->Pos;
	ImVec2 size = viewport->Size;

	// while placing: a frame, a title and steady samples in each lane
	if (placing)
	{
		draw->AddRect(ImVec2(origin.x + 1, origin.y + 1), ImVec2(origin.x + size.x - 1, origin.y + size.y - 1),
			IM_COL32(255, 200, 60, 255), 4.0f, 0, 2.0f);
		ImVec2 corner(origin.x + size.x - 2, origin.y + size.y - 2);
		draw->AddTriangleFilled(ImVec2(corner.x - 14, corner.y), corner, ImVec2(corner.x, corner.y - 14), IM_COL32(255, 200, 60, 255));
		draw->AddText(ImVec2(origin.x + 6, origin.y + 4), IM_COL32(255, 205, 70, 255), "COMBAT TEXT -- drag to move, corner to resize");
		if (floaters.empty() || now - floaters.back().born_ms > 400)
		{
			static const char *const samples[] = { "412", "1288!", "-356", "+1640", "dodge", "97" };
			static const int lanes[] = { LANE_DEALT, LANE_DEALT, LANE_TAKEN, LANE_HEALED, LANE_TAKEN, LANE_DEALT };
			static int next;
			Add(samples[next % 6], lanes[next % 6], next % 6 == 1, now);
			next++;
		}
	}

	// drop the old, draw the rest rising and fading
	while (!floaters.empty() && floaters.front().born_ms <= now && (now - floaters.front().born_ms) / 1000.0f > FCT_SECONDS)
		floaters.pop_front();
	ImFont *font = ImGui::GetFont();
	for (const floater_t &floater : floaters)
	{
		if (floater.born_ms > now)
			continue;  // waiting for its turn in the lane
		float age = (now - floater.born_ms) / 1000.0f / FCT_SECONDS;  // 0..1
		float lane_x = floater.lane == LANE_TAKEN ? 0.2f : floater.lane == LANE_HEALED ? 0.8f
																					   : 0.5f;
		float font_size = ImGui::GetFontSize() * (floater.big ? 2.2f : 1.5f) * (1.0f + 0.15f * (1.0f - age));
		ImVec2 text_size = font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, floater.text.c_str());
		float x = origin.x + size.x * lane_x + floater.drift * size.x * 0.14f - text_size.x / 2;
		float y = origin.y + size.y * 0.8f - age * size.y * 0.65f;
		if (age >= 1.0f)
			continue;  // already faded (held behind a staggered number)
		int alpha = (int)(255 * std::min(1.0f, std::max(0.0f, (1.0f - age) * 2.0f)));
		ImU32 color = floater.lane == LANE_TAKEN    ? IM_COL32(255, 90, 70, alpha)
					  : floater.lane == LANE_HEALED ? IM_COL32(110, 255, 120, alpha)
					  : floater.big                 ? IM_COL32(255, 210, 60, alpha)
													: IM_COL32(255, 255, 255, alpha);
		draw->AddText(font, font_size, ImVec2(x + 2, y + 2), IM_COL32(0, 0, 0, alpha), floater.text.c_str());
		draw->AddText(font, font_size, ImVec2(x, y), color, floater.text.c_str());
	}
	ImGui::End();
	ImGui::PopStyleVar();
}
