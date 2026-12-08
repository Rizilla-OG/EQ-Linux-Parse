// ui_overlay.cpp -- the small always-on-top meter that sits over the game.
//
// Shows the live fight (or the last one) as ranked bars. The window has
// no border; while unlocked the title strip drags it and the bottom-right
// corner resizes it (see the hit test in main.cpp). Only the background
// fades with the opacity setting, so text stays readable over the game.

#include "app.h"
#include "imgui.h"

#include <cstdio>
#include <functional>

namespace
{
const ImU32 bar_colors[NUM_MODES] = {
	IM_COL32(190, 60, 50, 200),  // damage, red
	IM_COL32(50, 170, 80, 200),  // healing, green
	IM_COL32(60, 110, 200, 200),  // tanking, blue
};
const ImU32 bar_color_self = IM_COL32(215, 160, 40, 220);
const int OVERLAY_IDLE_SECONDS = 30;  // locked meter hides this long after the last fight
}

void UI_Overlay (const session_t *session, view_t *view)
{
	View_Update(view, session);

	const ImGuiViewport *vp = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(vp->Pos);
	ImGui::SetNextWindowSize(vp->Size);

	// locked and idle (no fight for a while): draw nothing at all, so the
	// game shows through untouched until the next fight
	bool idle = !view->has_fight || (!view->built_live && Log_Now() - view->fight.end > OVERLAY_IDLE_SECONDS);
	if (cfg.overlay_locked && cfg.overlay_autohide && idle)
	{
		ImGui::SetNextWindowBgAlpha(0.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
		ImGui::Begin("##overlay", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs);
		ImGui::End();
		ImGui::PopStyleVar();
		return;
	}
	ImGui::SetNextWindowBgAlpha(cfg.overlay_opacity);
	ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 3));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 4.0f);
	ImGui::Begin("##overlay", nullptr, flags);

	ImDrawList *draw = ImGui::GetWindowDrawList();
	meter_mode_t mode = (meter_mode_t)cfg.overlay_mode;

	// title strip: mode (click to cycle), fight, time
	static const char *const mode_names[] = { "DPS", "HEAL", "TANK" };
	if (ImGui::SmallButton(mode_names[mode]))
		cfg.overlay_mode = (cfg.overlay_mode + 1) % NUM_MODES;
	ImGui::SameLine();
	if (!view->has_fight)
		ImGui::TextDisabled("waiting for a fight");
	else
	{
		const fight_t &fight = view->fight;
		int seconds = fight.Seconds();
		ImGui::Text("%s%s", view->built_live ? "" : "last: ", fight.name.empty() ? "..." : fight.name.c_str());
		char length[16];
		snprintf(length, sizeof(length), "%d:%02d", seconds / 60, seconds % 60);
		float width = ImGui::CalcTextSize(length).x;
		ImGui::SameLine(ImGui::GetWindowWidth() - width - 8);
		ImGui::TextUnformatted(length);
	}
	std::string best_line = Bests_OverlayLine(view);
	if (!best_line.empty())
		ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.35f, 1.0f), "%s", best_line.c_str());
	if (cfg.exp_overlay)
	{
		std::string exp_line = Exp_OverlayLine();
		if (!exp_line.empty())
			ImGui::TextColored(ImVec4(0.75f, 0.85f, 1.0f, 1.0f), "%s", exp_line.c_str());
	}
	if (!cfg.overlay_locked)
	{
		// corner grip so it's clear where to resize
		ImVec2 br(vp->Pos.x + vp->Size.x - 2, vp->Pos.y + vp->Size.y - 2);
		draw->AddTriangleFilled(ImVec2(br.x - 12, br.y), br, ImVec2(br.x, br.y - 12), IM_COL32(200, 200, 200, 140));
	}

	if (view->has_fight)
	{
		static std::vector<meter_row_t> rows;
		Meter_Rows(view->fight, mode, &rows);

		float line = ImGui::GetTextLineHeight() + 3;
		// eqlp: class icons need taller rows to read (dark ones muddy at text height)
		float icon_h = cfg.class_tags && cfg.class_icons ? ImGui::GetTextLineHeight() * 2.0f : 0.0f;
		if (icon_h > 0)
			line = icon_h + 2;
		float text_y = (line - 1 - ImGui::GetTextLineHeight()) / 2;  // text centered in the bar
		float left = ImGui::GetCursorScreenPos().x;
		float width = ImGui::GetContentRegionAvail().x;
		float y = ImGui::GetCursorScreenPos().y;
		double top = rows.empty() ? 1 : (double)rows[0].total;

		// the logging character always gets a line, even when ranked low
		int shown = (int)rows.size() < cfg.overlay_rows ? (int)rows.size() : cfg.overlay_rows;
		int self_rank = -1;
		for (int i = 0; i < (int)rows.size(); i++)
		{
			if (rows[i].name == Log_Player())
				self_rank = i;
		}

		for (int n = 0; n < shown; n++)
		{
			int i = n;
			if (n == shown - 1 && self_rank >= shown)
				i = self_rank;
			const meter_row_t &row = rows[i];
			bool self = i == self_rank;

			float fill = (float)(row.total / top);
			ImU32 color = self ? bar_color_self : bar_colors[mode];
			int cls = cfg.class_colors ? Class_Of(row.name) : -1;
			int row_class = Class_Of(row.name);
			if (cls >= 0)
			{
				class_color_t c = Class_Color(cls);
				color = IM_COL32(c.r, c.g, c.b, 215);
			}
			ImVec2 bar_end(left + width * fill, y + line - 1);
			draw->AddRectFilled(ImVec2(left, y), bar_end, color, 2.0f);
			if (self && cls >= 0)  // your class color, with a gold edge
				draw->AddRect(ImVec2(left, y), bar_end, IM_COL32(240, 190, 60, 255), 2.0f, 0, 2.0f);

			char text[96], value[48];
			// "1. SHM Sillow": rank, class tag (when known), name
			char rank[16];
			snprintf(rank, sizeof(rank), "%d. ", i + 1);
			const char *tag = cfg.class_tags ? Class_Short(Class_Of(row.name)) : "";
			snprintf(text, sizeof(text), "%s", row.name.c_str());
			double rate = cfg.overlay_own_dps ? row.own_per_second : row.per_second;
			snprintf(value, sizeof(value), "%s  %s  %.0f%%", Fmt_Num(rate), Fmt_Num((double)row.total), row.share * 100);
			float value_width = ImGui::CalcTextSize(value).x;

			// dark shadow under the text so it reads on any bar or game background
			ImU32 shadow = IM_COL32(0, 0, 0, 220);
			ImU32 ink = IM_COL32(255, 255, 255, 255);
			float x = left + 3;
			draw->AddText(ImVec2(x + 1, y + text_y + 1), shadow, rank);
			draw->AddText(ImVec2(x, y + text_y), ink, rank);
			x += ImGui::CalcTextSize(rank).x;
			if (icon_h > 0)
			{
				// eqlp: animated, each name starting on its own frame so rows don't move in lockstep
				int phase = (int)(std::hash<std::string>{}(row.name) % 64);
				float drawn = ClassIcons_Draw(draw, row_class, x, y, icon_h, true, phase);
				if (drawn > 0)
					x += drawn + 3;
			}
			if (tag[0])
			{
				draw->AddText(ImVec2(x + 1, y + text_y + 1), shadow, tag);
				draw->AddText(ImVec2(x, y + text_y), IM_COL32(215, 215, 225, 255), tag);
				x += ImGui::CalcTextSize(tag).x + ImGui::CalcTextSize(" ").x;
			}
			draw->AddText(ImVec2(x + 1, y + text_y + 1), shadow, text);
			draw->AddText(ImVec2(x, y + text_y), ink, text);
			draw->AddText(ImVec2(left + width - value_width - 2, y + text_y + 1), shadow, value);
			draw->AddText(ImVec2(left + width - value_width - 3, y + text_y), ink, value);
			y += line;
		}
	}

	ImGui::End();
	ImGui::PopStyleVar(2);
}
