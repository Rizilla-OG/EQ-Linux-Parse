// ui_replay.cpp -- the Replay tab: the shown fight, second by second.
//
// Play or scrub through it (1x to 10x); at any second: the meter so far
// (damage, healing or damage taken), each player's rate over the last 10 s
// and how their place changed since then, the last few seconds of events,
// and who was engaged (a hit or heal in the last 6 s). Marks under the scrub
// bar show deaths and the mob's casts: click one to jump there.
//
// Built once per fight from the open log's records (src/replay.cpp), so
// scrubbing is a lookup. Fights from history days keep totals only: no
// replay for those.

#include "app.h"
#include "files.h"
#include "imgui.h"
#include "replay.h"
#include "replay_export.h"

#include <algorithm>
#include <cmath>

namespace
{
const int RATE_SECONDS = 10;  // "last 10 s" rate and rank change
const int ENGAGED_SECONDS = 6;
const int FEED_SECONDS = 5;
const int FEED_MOST = 16;

replay_t replay;
view_cache_t cache;
double replay_time;  // seconds into the fight
bool playing;
int speed = 1;
const int MODE_DOING = NUM_REPLAY_MODES;  // "What each did": after the meters in the combo
const int MODE_CASTS = NUM_REPLAY_MODES + 1;  // "Casts": who cast what, and when
int mode = REPLAY_DAMAGE;
uint64_t last_tick_ms;
std::string export_status;  // what the last Export replay did

// a pet's owner: the log's pet list first (pets learned from "/pet who
// leader" and the like), then warders by their name ("Glaze`s warder")
std::string OwnerOf (const std::string &name)
{
	auto known = app_session.log.pets.find(name);
	return known != app_session.log.pets.end() ? known->second : Fight_OwnerOf(name.c_str());
}

// a player: one capitalised word the log hasn't shown to be an NPC
bool IsPlayer (const std::string &name)
{
	return Fight_IsPlayerName(name.c_str());
}

std::string Clock (double seconds)
{
	char text[16];
	int whole = (int)seconds;
	snprintf(text, sizeof(text), "%d:%02d", whole / 60, whole % 60);
	return text;
}

// one record as a line of the feed, and its color
// one player's second in words: "slash x2 1680, casts Glacial Lance, heals Tester 2489"
std::string DoingText (const replay_t &shown_replay, const record_store_t &store, int player, int second)
{
	std::vector<std::pair<std::string, std::pair<int, int64_t>>> swings;  // verb: count, damage (in order)
	std::string rest;
	int misses = 0;
	auto add = [&] (const std::string &part)
	{ rest += (rest.empty() ? "" : ", ") + part; };
	auto first = std::lower_bound(shown_replay.acts.begin(), shown_replay.acts.end(), second,
		[] (const replay_act_t &act, int at)
		{ return act.second < at; });
	for (auto it = first; it != shown_replay.acts.end() && it->second == second; ++it)
	{
		if (it->player != player || it->record >= store.events.size())
			continue;
		const event_record_t &record = store.events[it->record];
		std::string spell = record.spell ? store.Name(record.spell) : "?";
		switch (it->kind)
		{
		case ACT_MELEE:
		{
			auto found = std::find_if(swings.begin(), swings.end(), [&] (const auto &swing)
				{ return swing.first == spell; });
			if (found == swings.end())
				swings.push_back({ spell, { 1, record.amount } });
			else
			{
				found->second.first++;
				found->second.second += record.amount;
			}
			break;
		}
		case ACT_MISS:
			misses++;
			break;
		case ACT_CAST:
			add("casts " + spell);
			break;
		case ACT_NUKE:
			add(spell + " " + std::to_string(record.amount));
			break;
		case ACT_HEAL:
			add("heals " + store.Name(record.target) + " " + std::to_string(record.amount) + " (" + spell + ")");
			break;
		case ACT_PET:
			add("pet " + spell + " " + std::to_string(record.amount));
			break;
		case ACT_DOT:
			add(spell + " ticks " + std::to_string(record.amount));
			break;
		}
	}
	std::string melee;
	for (auto &[verb, counted] : swings)
	{
		melee += (melee.empty() ? "" : ", ") + verb + (counted.first > 1 ? " x" + std::to_string(counted.first) : "") + " " + std::to_string(counted.second);
	}
	if (misses)
		melee += (melee.empty() ? "" : ", ") + std::to_string(misses) + (misses > 1 ? " misses" : " miss");
	if (!melee.empty() && !rest.empty())
		return melee + ", " + rest;
	return melee + rest;
}

// "What each did": each player's last seconds as a strip (melee, spell, heal
// bands) and this second in words, or how long they've done nothing
void DrawDoing (const replay_t &shown_replay, const record_store_t &store, int second)
{
	const int STRIP_SECONDS = 20;
	const ImU32 band_colors[] = { IM_COL32(224, 137, 74, 255), IM_COL32(90, 155, 232, 255), IM_COL32(111, 208, 122, 255) };
	const uint8_t band_bits[] = { DID_MELEE, DID_SPELL, DID_HEAL };
	std::vector<int> order;
	for (int player = 0; player < (int)shown_replay.players.size(); player++)
		order.push_back(player);
	std::sort(order.begin(), order.end(), [&] (int a, int b)
		{ return shown_replay.players[a] < shown_replay.players[b]; });

	ImGui::TextColored(ImVec4(0.88f, 0.54f, 0.29f, 1), "melee");
	ImGui::SameLine();
	ImGui::TextColored(ImVec4(0.35f, 0.61f, 0.91f, 1), "spell");
	ImGui::SameLine();
	ImGui::TextColored(ImVec4(0.44f, 0.82f, 0.48f, 1), "heal");
	ImGui::SameLine();
	ImGui::TextColored(ImVec4(0.35f, 0.61f, 0.91f, 0.5f), "DoT ticking");
	ImGui::SameLine();
	ImGui::TextDisabled("  the last %d s, now at the right", STRIP_SECONDS);
	if (!ImGui::BeginTable("replaydoing", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY))
		return;
	float cell = 6;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Who", ImGuiTableColumnFlags_WidthFixed, 110);
	ImGui::TableSetupColumn("Last 20s", ImGuiTableColumnFlags_WidthFixed, STRIP_SECONDS * cell + 4);
	ImGui::TableSetupColumn("This second", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableHeadersRow();
	for (int player : order)
	{
		const std::string &name = shown_replay.players[player];
		const std::vector<uint8_t> &doing = shown_replay.doing[player];
		int cls = Class_Of(name);
		class_color_t color = cls >= 0 ? Class_Color(cls) : class_color_t{ 170, 180, 200 };
		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		ImGui::TextColored(ImVec4(color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, 1), "%s", name.c_str());
		ImGui::TableNextColumn();
		ImVec2 at = ImGui::GetCursorScreenPos();
		float height = ImGui::GetTextLineHeight();
		ImDrawList *draw = ImGui::GetWindowDrawList();
		for (int back = 0; back < STRIP_SECONDS; back++)
		{
			int at_second = second - (STRIP_SECONDS - 1) + back;
			float x = at.x + back * cell;
			draw->AddRectFilled(ImVec2(x, at.y), ImVec2(x + cell - 1, at.y + height), IM_COL32(40, 44, 52, 255));
			if (at_second < 0 || at_second >= (int)doing.size())
				continue;
			for (int band = 0; band < 3; band++)
			{
				ImU32 band_color = band_colors[band];
				if (!(doing[at_second] & band_bits[band]))
				{
					if (band != 1 || !(doing[at_second] & DID_DOT))
						continue;
					band_color = IM_COL32(90, 155, 232, 110);  // only a DoT ticking: a dim spell band
				}
				float top = at.y + height * band / 3;
				draw->AddRectFilled(ImVec2(x, top), ImVec2(x + cell - 1, top + height / 3 - 1), band_color);
			}
		}
		ImGui::Dummy(ImVec2(STRIP_SECONDS * cell, height));
		ImGui::TableNextColumn();
		std::string text = DoingText(shown_replay, store, player, second);
		if (!text.empty())
			ImGui::TextUnformatted(text.c_str());
		else
		{
			// how long since they last did anything themselves
			int idle = 0;
			while (second - idle >= 0 && second - idle < (int)doing.size() && !(doing[second - idle] & (DID_MELEE | DID_SPELL | DID_HEAL)))
				idle++;
			if (second - idle < 0)
				ImGui::TextDisabled("no action yet");
			else
				ImGui::TextDisabled("no action (%d s)", idle);
		}
	}
	ImGui::EndTable();
}

// "Casts": each player's casts up to this second on a lane across the whole
// fight (hover a tick for the spell), and their latest spells with how long
// ago. Players whose casting the log doesn't show ("begins casting" is
// filtered off in game) get the spells that landed instead.
void DrawCasts (const replay_t &shown_replay, const record_store_t &store, int second)
{
	struct cast_t
	{
		int second = 0;
		std::string spell;
	};
	std::vector<std::vector<cast_t>> casts(shown_replay.players.size()), landed(shown_replay.players.size());
	for (const replay_act_t &act : shown_replay.acts)
	{
		if (act.second > second)
			break;
		if (act.record >= store.events.size())
			continue;
		const event_record_t &record = store.events[act.record];
		std::string spell = record.spell ? store.Name(record.spell) : "?";
		if (act.kind == ACT_CAST)
			casts[act.player].push_back({ act.second, spell });
		else if (act.kind == ACT_NUKE || act.kind == ACT_HEAL)
		{
			std::vector<cast_t> &list = landed[act.player];
			if (list.empty() || list.back().second != act.second || list.back().spell != spell)  // one per spell per second
				list.push_back({ act.second, spell });
		}
	}
	std::vector<int> order;
	for (int player = 0; player < (int)shown_replay.players.size(); player++)
	{
		if (casts[player].empty())
			casts[player] = landed[player];
		if (!casts[player].empty())
			order.push_back(player);
	}
	// most recent caster first
	std::sort(order.begin(), order.end(), [&] (int a, int b)
		{
		if (casts[a].back().second != casts[b].back().second)
			return casts[a].back().second > casts[b].back().second;
		return shown_replay.players[a] < shown_replay.players[b]; });

	ImGui::TextDisabled("%zu casting so far; hover a tick for the spell, newest spells on the right", order.size());
	if (!ImGui::BeginTable("replaycasts", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY))
		return;
	const float lane_width = 180;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Who", ImGuiTableColumnFlags_WidthFixed, 100);
	ImGui::TableSetupColumn("Whole fight", ImGuiTableColumnFlags_WidthFixed, lane_width + 4);
	ImGui::TableSetupColumn("Latest first (how long ago)", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableHeadersRow();
	for (int player : order)
	{
		const std::string &name = shown_replay.players[player];
		const std::vector<cast_t> &list = casts[player];
		int cls = Class_Of(name);
		class_color_t color = cls >= 0 ? Class_Color(cls) : class_color_t{ 170, 180, 200 };
		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		ImGui::TextColored(ImVec4(color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, 1), "%s", name.c_str());

		// the lane: the whole fight, a tick per cast, the playhead
		ImGui::TableNextColumn();
		ImVec2 at = ImGui::GetCursorScreenPos();
		float height = ImGui::GetTextLineHeight();
		ImDrawList *draw = ImGui::GetWindowDrawList();
		float per_second = lane_width / std::max(1, shown_replay.seconds - 1);
		draw->AddRectFilled(at, ImVec2(at.x + lane_width, at.y + height), IM_COL32(40, 44, 52, 255));
		for (const cast_t &cast : list)
		{
			float x = at.x + cast.second * per_second;
			bool fresh = second - cast.second < 2;
			draw->AddRectFilled(ImVec2(x, at.y + 2), ImVec2(x + 2, at.y + height - 2),
				fresh ? IM_COL32(255, 216, 137, 255) : IM_COL32(90, 155, 232, 255));
		}
		float playhead = at.x + second * per_second;
		draw->AddLine(ImVec2(playhead, at.y), ImVec2(playhead, at.y + height), IM_COL32(232, 170, 64, 200));
		ImGui::InvisibleButton("lane", ImVec2(lane_width, height));
		if (ImGui::IsItemHovered())
		{
			// the casts near the mouse
			float mouse_second = (ImGui::GetIO().MousePos.x - at.x) / per_second;
			ImGui::BeginTooltip();
			int shown = 0;
			for (const cast_t &cast : list)
			{
				if (std::fabs(cast.second - mouse_second) <= 4 / per_second + 1 && shown < 8)
				{
					ImGui::Text("%s  %s", Clock(cast.second).c_str(), cast.spell.c_str());
					shown++;
				}
			}
			if (!shown)
				ImGui::TextDisabled("no casts here");
			ImGui::EndTooltip();
		}

		// their latest spells, newest first
		ImGui::TableNextColumn();
		std::string text;
		int listed = 0;
		for (auto it = list.rbegin(); it != list.rend() && listed < 6; ++it, listed++)
		{
			int ago = second - it->second;
			text += (text.empty() ? "" : ",  ") + it->spell + (ago == 0 ? " (now)" : " (" + std::to_string(ago) + "s)");
		}
		bool now = second - list.back().second < 2;
		if (now)
			ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.54f, 1), "%s", text.c_str());
		else
			ImGui::TextUnformatted(text.c_str());
	}
	ImGui::EndTable();
}

std::string EventText (const record_store_t &store, const event_record_t &record, ImVec4 *color)
{
	std::string source = record.source ? store.Name(record.source) : std::string("?");
	std::string target = record.target ? store.Name(record.target) : std::string("?");
	std::string what = record.spell ? store.Name(record.spell) : std::string();
	char amount[32];
	snprintf(amount, sizeof(amount), "%d", record.amount);
	*color = ImVec4(0.85f, 0.86f, 0.89f, 1.0f);
	if (record.type == EV_DEATH)
	{
		*color = ImVec4(1.0f, 0.48f, 0.4f, 1.0f);
		return target + " died" + (record.source ? "  (" + source + ")" : "");
	}
	if (record.type == EV_CAST)
	{
		*color = ImVec4(0.78f, 0.61f, 0.95f, 1.0f);
		return source + " begins casting " + what + (record.flags & CASTING_INTERRUPTED ? " (interrupted)" : "");
	}
	if (record.type == EV_HEAL)
	{
		*color = ImVec4(0.5f, 0.88f, 0.54f, 1.0f);
		return source + " heals " + target + "  " + what + "  " + amount;
	}
	if (IsPlayer(target))
		*color = ImVec4(1.0f, 0.7f, 0.5f, 1.0f);  // a player hit
	return source + " -> " + target + "  " + what + "  " + amount;
}
}

void UI_ReplaySetMode (int replay_mode)
{
	mode = replay_mode;
}

void UI_Replay (const session_t *session, const view_t *view)
{
	const fight_t &fight = view->fight;
	if (fight.Serials().empty() || fight.Serials()[0] == 0)
	{
		ImGui::TextDisabled("Replay works for fights in the open log; past days keep totals only.");
		return;
	}
	const record_store_t &store = session->log.records;
	std::string key = fight.name + "|" + std::to_string(fight.start) + "|" + std::to_string(fight.end);
	if (View_Stale(session, view, key, &cache))
	{
		std::string shown = replay.fight + "|" + std::to_string(replay.start);
		Replay_Build(store, { fight.name, fight.start, fight.end, fight.Serials() }, OwnerOf, IsPlayer, &replay);
		// eqlp: your disciplines as marks (log order, so stop past the end)
		for (const disc_mark_t &disc : Buffs_DiscMarks())
		{
			if (disc.when > fight.end)
				break;
			if (disc.when >= fight.start)
				replay.marks.push_back({ (int)(disc.when - fight.start), MARK_MY_DISC, disc.name });
		}
		if (shown != fight.name + "|" + std::to_string(fight.start))
		{
			replay_time = replay.seconds - 1;  // a new fight opens at its end; Play starts it over
			playing = false;
		}
	}
	if (replay.seconds <= 0)
		return;

	// playing: move along by the clock
	uint64_t now_ms = SDL_GetTicks();
	if (playing)
	{
		replay_time += (now_ms - last_tick_ms) / 1000.0 * speed;
		if (replay_time >= replay.seconds - 1)
		{
			replay_time = replay.seconds - 1;
			playing = false;
		}
	}
	last_tick_ms = now_ms;

	// controls
	if (ImGui::Button("< 1s"))
	{
		replay_time = std::max(0.0, std::floor(replay_time) - 1);
		playing = false;
	}
	ImGui::SameLine();
	if (ImGui::Button(playing ? "Pause" : "Play", ImVec2(70, 0)))
	{
		if (!playing && replay_time >= replay.seconds - 1)
			replay_time = 0;
		playing = !playing;
	}
	ImGui::SameLine();
	if (ImGui::Button("1s >"))
	{
		replay_time = std::min((double)replay.seconds - 1, std::floor(replay_time) + 1);
		playing = false;
	}
	ImGui::SameLine(0, 16);
	for (int choice : { 1, 2, 5, 10 })
	{
		char label[8];
		snprintf(label, sizeof(label), "%dx", choice);
		if (ImGui::RadioButton(label, speed == choice))
			speed = choice;
		ImGui::SameLine();
	}
	ImGui::SameLine(0, 16);
	static const char *const modes[] = { "Damage", "Healing", "Taken", "Damage by ability", "Healing by spell", "What each did", "Casts" };
	ImGui::SetNextItemWidth(ImGui::CalcTextSize("Damage by ability").x + 34);
	ImGui::Combo("##replaymode", &mode, modes, MODE_CASTS + 1);
	ImGui::SameLine(0, 16);
	ImGui::Text("%s / %s", Clock(replay_time).c_str(), Clock(replay.seconds - 1).c_str());
	ImGui::SameLine(0, 16);
	if (ImGui::SmallButton("Export replay..."))
	{
		std::string name = fight.name;
		std::replace_if(name.begin(), name.end(), [] (unsigned char ch)
			{ return !isalnum(ch); }, '-');
		App_ShowSaveDialog(SDL_GetKeyboardFocus(), PICK_REPLAY_EXPORT, "replay-" + name + ".html");
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("One web page anyone can open in a browser: no install, nothing uploaded.\n"
						  "It holds everyone's names and numbers from this fight.");
	// a page to write: where the save dialog said
	std::string export_to = App_TakePicked(PICK_REPLAY_EXPORT);
	if (!export_to.empty())
	{
		if (export_to.size() < 5 || export_to.compare(export_to.size() - 5, 5, ".html") != 0)
			export_to += ".html";
		replay_look_t look;
		for (const std::string &player : replay.players)
		{
			int cls = Class_Of(player);
			class_color_t color = cls >= 0 ? Class_Color(cls) : class_color_t{ 70, 90, 130 };
			char hex[8];
			snprintf(hex, sizeof(hex), "#%02x%02x%02x", color.r, color.g, color.b);
			look.tags.push_back(cls >= 0 ? Class_Short(cls) : "");
			look.colors.push_back(hex);
		}
		look.you = Log_Player();
		tm date;
		char when[32];
		gmtime_r(&replay.start, &date);
		strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &date);
		look.when = when;
		std::string error;
		export_status = Replay_ExportHtml(replay, store, look, export_to, &error) ? "Saved " + export_to : "Export failed: " + error;
	}
	if (!export_status.empty())
		ImGui::TextDisabled("%s", export_status.c_str());

	// the scrub bar, and the marks under it
	float bar_width = ImGui::GetContentRegionAvail().x;
	ImGui::SetNextItemWidth(bar_width);
	float scrub = (float)replay_time;
	if (ImGui::SliderFloat("##scrub", &scrub, 0.0f, (float)(replay.seconds - 1), ""))
	{
		replay_time = scrub;
		playing = false;
	}
	ImVec2 marks_at = ImGui::GetCursorScreenPos();
	ImDrawList *draw = ImGui::GetWindowDrawList();
	float grab = ImGui::GetStyle().GrabMinSize * 0.5f;
	for (size_t index = 0; index < replay.marks.size(); index++)
	{
		const replay_mark_entry_t &mark = replay.marks[index];
		float x = marks_at.x + grab + (bar_width - 2 * grab) * mark.second / std::max(1, replay.seconds - 1);
		ImU32 color = mark.kind == MARK_DEATH     ? IM_COL32(232, 96, 79, 255)
					  : mark.kind == MARK_MY_DISC ? IM_COL32(95, 201, 138, 255)
												  : IM_COL32(176, 122, 232, 255);
		draw->AddRectFilled(ImVec2(x - 3, marks_at.y), ImVec2(x + 3, marks_at.y + 12), color, 1.0f);
		ImGui::SetCursorScreenPos(ImVec2(x - 4, marks_at.y));
		ImGui::PushID((int)index);
		if (ImGui::InvisibleButton("##mark", ImVec2(8, 12)))
		{
			replay_time = mark.second;
			playing = false;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s  %s", Clock(mark.second).c_str(), mark.label.c_str());
		ImGui::PopID();
	}
	ImGui::SetCursorScreenPos(ImVec2(marks_at.x, marks_at.y + 16));
	ImGui::TextDisabled("marks: red a death, purple the mob casting, green your discipline (click one to jump)");

	int second = (int)replay_time;

	// the meter as of this second
	struct row_t
	{
		int player;
		int64_t total, earlier;
	};
	std::vector<row_t> rows;
	// rows: players, or in a by-spell mode each player's spells
	bool by_spell = Replay_BySpell(mode);
	int row_count = by_spell ? (int)replay.spell_rows[mode].size() : (int)replay.players.size();
	for (int player = 0; player < row_count; player++)
	{
		int64_t total = Replay_Total(replay, mode, player, second);
		if (total > 0)
			rows.push_back({ player, total, Replay_Total(replay, mode, player, second - RATE_SECONDS) });
	}
	std::sort(rows.begin(), rows.end(), [] (const row_t &a, const row_t &b)
		{ return a.total > b.total; });
	// places 10 s ago, for the arrows
	std::vector<row_t> before = rows;
	std::sort(before.begin(), before.end(), [] (const row_t &a, const row_t &b)
		{ return a.earlier > b.earlier; });

	float left_width = ImGui::GetContentRegionAvail().x * 0.55f;
	ImGui::BeginChild("replaymeter", ImVec2(left_width, 0));
	int64_t top = rows.empty() ? 1 : std::max<int64_t>(1, rows[0].total);
	if (mode == MODE_DOING)
		DrawDoing(replay, store, second);
	else if (mode == MODE_CASTS)
		DrawCasts(replay, store, second);
	else if (ImGui::BeginTable("replayrows", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 22);
		ImGui::TableSetupColumn(modes[mode], ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("So far", ImGuiTableColumnFlags_WidthFixed, 62);
		ImGui::TableSetupColumn("Last 10s", ImGuiTableColumnFlags_WidthFixed, 62);
		ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 30);
		ImGui::TableHeadersRow();
		for (size_t place = 0; place < rows.size(); place++)
		{
			const row_t &row = rows[place];
			int player_at = by_spell ? replay.spell_rows[mode][row.player].player : row.player;
			const std::string &name = replay.players[player_at];
			int cls = Class_Of(name);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%zu", place + 1);
			ImGui::TableNextColumn();
			ImVec2 cell = ImGui::GetCursorScreenPos();
			float width = ImGui::GetContentRegionAvail().x * (float)row.total / (float)top;
			class_color_t color = cls >= 0 ? Class_Color(cls) : class_color_t{ 70, 90, 130 };
			draw = ImGui::GetWindowDrawList();
			draw->AddRectFilled(cell, ImVec2(cell.x + width, cell.y + ImGui::GetTextLineHeight()), IM_COL32(color.r, color.g, color.b, 200));
			if (name == Log_Player())
				draw->AddRect(cell, ImVec2(cell.x + width, cell.y + ImGui::GetTextLineHeight()), IM_COL32(232, 170, 64, 255));
			if (by_spell)
			{
				ImGui::Text(" %s", replay.spell_rows[mode][row.player].spell.c_str());
				ImGui::SameLine(0, 8);
				ImGui::TextDisabled("%s", name.c_str());
			}
			else
				ImGui::Text(" %s%s%s", cls >= 0 ? Class_Short(cls) : "", cls >= 0 ? " " : "", name.c_str());
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(Fmt_Num((double)row.total));
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(Fmt_Num((double)(row.total - row.earlier) / RATE_SECONDS));
			ImGui::TableNextColumn();
			int was = 0;
			for (int i = 0; i < (int)before.size(); i++)
			{
				if (before[i].player == row.player)
					was = i;
			}
			int moved = was - (int)place;
			if (moved > 0)
				ImGui::TextColored(ImVec4(0.37f, 0.83f, 0.42f, 1.0f), "+%d", moved);
			else if (moved < 0)
				ImGui::TextColored(ImVec4(0.91f, 0.38f, 0.31f, 1.0f), "%d", moved);
		}
		ImGui::EndTable();
	}
	ImGui::EndChild();
	ImGui::SameLine();

	// what just happened, and who was engaged
	ImGui::BeginChild("replayside", ImVec2(0, 0));
	ImGui::TextDisabled("The last %d seconds, newest first", FEED_SECONDS);
	auto last = std::upper_bound(replay.events.begin(), replay.events.end(), second,
		[] (int at, const replay_event_t &event)
		{ return at < event.second; });
	int shown = 0;
	ImGui::BeginChild("replayfeed", ImVec2(0, -ImGui::GetTextLineHeightWithSpacing() * 5));
	for (auto it = last; it != replay.events.begin() && shown < FEED_MOST;)
	{
		--it;
		if (it->second <= second - FEED_SECONDS)
			break;
		if (it->record >= store.events.size())
			continue;
		ImVec4 color;
		std::string text = EventText(store, store.events[it->record], &color);
		ImGui::TextDisabled("%s", Clock(it->second).c_str());
		ImGui::SameLine();
		ImGui::TextColored(color, "%s", text.c_str());
		shown++;
	}
	ImGui::EndChild();
	std::vector<int> engaged = Replay_Active(replay, store, second, ENGAGED_SECONDS, OwnerOf);
	ImGui::Separator();
	ImGui::TextDisabled("Engaged in the last %d s (%zu)", ENGAGED_SECONDS, engaged.size());
	std::string names;
	for (int player : engaged)
		names += (names.empty() ? "" : ", ") + replay.players[player];
	ImGui::TextWrapped("%s", names.c_str());
	ImGui::EndChild();
}
