// ui_charts.cpp -- the Charts tab: damage, healing or damage taken per
// second across the shown fight, and how big one player's hits were.
//
// Built from the open log's event records (records.h) for the fights the
// view shows, folded the same way the meters are (pets into owners). Each
// line is a rolling average over a few seconds, so bursts read as bumps
// rather than spikes. Results are cached until the view, the chart choice
// or the records change.

#include "app.h"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <unordered_set>

namespace
{
enum chart_kind_t
{
	CHART_DAMAGE,
	CHART_HEALING,
	CHART_TAKEN,
	NUM_CHARTS
};

// one player's line
struct chart_line_t
{
	std::string name;
	ImU32 color;
	std::vector<float> per_second;  // smoothed, one per point (a point is `step` seconds)
	int64_t total = 0;
	bool shown = false;
};

struct chart_t
{
	time_t start = 0;  // first second on the chart
	int seconds = 0;
	int step = 0;  // seconds per point: 1, or more for a long span
	int points = 0;  // at most MOST_POINTS
	std::vector<chart_line_t> lines;  // biggest first
	float peak = 0.0f;  // highest smoothed value
};

struct hit_sizes_t
{
	std::string name;
	std::vector<int> normal;  // hits per size bucket
	std::vector<int> crits;
	int low = 0, high = 0;  // size range the buckets cover
	int hits = 0;
};

const ImU32 fallback_colors[] = {
	IM_COL32(230, 110, 90, 255),
	IM_COL32(90, 170, 230, 255),
	IM_COL32(120, 210, 110, 255),
	IM_COL32(230, 190, 70, 255),
	IM_COL32(190, 120, 230, 255),
	IM_COL32(90, 210, 200, 255),
	IM_COL32(230, 140, 190, 255),
	IM_COL32(170, 170, 170, 255),
};

int chart_kind = CHART_DAMAGE;
int smoothing = 6;  // seconds in the rolling average
// a long span ("all" on a raid night) is drawn in buckets of several seconds:
// a line of hundreds of thousands of points would use too much memory and
// overflow the renderer's 16-bit vertex indices
const int MOST_POINTS = 2000;
int line_count = 5;  // biggest players drawn

ImU32 LineColor (const std::string &name, int index)
{
	int cls = Class_Of(name);
	if (cls >= 0)
	{
		class_color_t color = Class_Color(cls);
		// class colors are made for bars; lift them a little for thin lines
		return IM_COL32(std::min(255, color.r + 50), std::min(255, color.g + 50), std::min(255, color.b + 50), 255);
	}
	return fallback_colors[index % (int)(sizeof(fallback_colors) / sizeof(fallback_colors[0]))];
}

// a pet's records count for its owner, as in the meters
std::string Owner (const std::string &name, const pet_map_t &pets)
{
	auto owner = pets.find(name);
	return owner == pets.end() ? name : owner->second;
}

bool IsDamage (uint8_t type)
{
	return type == EV_MELEE || type == EV_NUKE || type == EV_DOT || type == EV_DS;
}

// the player a record counts for in this chart, "" when it doesn't count
std::string WhoCounts (const event_record_t &record, const record_store_t &store, const pet_map_t &pets, int kind)
{
	if (kind == CHART_HEALING && record.type == EV_HEAL)
		return Owner(store.Name(record.source), pets);
	if (!IsDamage(record.type))
		return "";
	std::string who = Owner(store.Name(kind == CHART_TAKEN ? record.target : record.source), pets);
	return kind == CHART_HEALING ? "" : who;
}

void BuildChart (const session_t *session, const view_t *view, chart_t *chart)
{
	*chart = chart_t();
	const record_store_t &store = session->log.records;
	const pet_map_t &pets = session->log.pets;
	std::vector<uint32_t> serials = view->fight.Serials();
	std::unordered_set<uint32_t> wanted(serials.begin(), serials.end());
	wanted.erase(0);

	chart->start = view->fight.start;
	chart->seconds = std::max(1, (int)(view->fight.end - view->fight.start) + 1);
	chart->step = (chart->seconds + MOST_POINTS - 1) / MOST_POINTS;
	chart->points = (chart->seconds + chart->step - 1) / chart->step;

	// per second sums by player
	std::unordered_map<std::string, std::vector<double>> sums;
	std::unordered_map<std::string, int64_t> totals;
	for (size_t record_index = store.First(view->fight.start); record_index < store.events.size(); record_index++)
	{
		const event_record_t &record = store.events[record_index];
		if (record_store_t::Past(record, view->fight.end))
			break;
		if (!wanted.count(record.fight))
			continue;
		std::string who = WhoCounts(record, store, pets, chart_kind);
		if (who.empty() || !Fight_IsPlayerName(who.c_str()))
			continue;
		int second = (int)(record.when - chart->start);
		if (second < 0 || second >= chart->seconds)
			continue;
		std::vector<double> &row = sums[who];
		if (row.empty())
			row.assign(chart->points, 0.0);
		row[second / chart->step] += record.amount;
		totals[who] += record.amount;
	}

	// biggest first, plus the picked person and you
	std::vector<std::pair<int64_t, std::string>> ranked;
	for (auto &[who, total] : totals)
		ranked.push_back({ total, who });
	std::sort(ranked.rbegin(), ranked.rend());
	for (size_t rank = 0; rank < ranked.size(); rank++)
	{
		const std::string &who = ranked[rank].second;
		bool wanted_line = (int)rank < line_count || who == view->person || who == Log_Player();
		if (!wanted_line)
			continue;

		// rolling average over `smoothing` seconds (in points: at least one),
		// as an amount per second
		const std::vector<double> &row = sums[who];
		chart_line_t line;
		line.name = who;
		line.total = ranked[rank].first;
		line.shown = true;
		line.per_second.resize(chart->points);
		int window_points = std::max(1, smoothing / chart->step);
		double window = 0;
		for (int point = 0; point < chart->points; point++)
		{
			window += row[point];
			if (point >= window_points)
				window -= row[point - window_points];
			line.per_second[point] = (float)(window / std::min(point + 1, window_points) / chart->step);
			chart->peak = std::max(chart->peak, line.per_second[point]);
		}
		chart->lines.push_back(std::move(line));
	}
}

void BuildHitSizes (const session_t *session, const view_t *view, const std::string &who, hit_sizes_t *sizes)
{
	const int buckets = 24;
	*sizes = hit_sizes_t();
	sizes->name = who;
	const record_store_t &store = session->log.records;
	std::vector<uint32_t> serials = view->fight.Serials();
	std::unordered_set<uint32_t> wanted(serials.begin(), serials.end());

	std::vector<std::pair<int, bool>> hits;  // size, crit
	for (size_t record_index = store.First(view->fight.start); record_index < store.events.size(); record_index++)
	{
		const event_record_t &record = store.events[record_index];
		if (record_store_t::Past(record, view->fight.end))
			break;
		if (!wanted.count(record.fight) || !IsDamage(record.type) || record.amount <= 0)
			continue;
		if (Owner(store.Name(record.source), session->log.pets) != who)
			continue;
		hits.push_back({ record.amount, (record.flags & HIT_CRIT) != 0 });
	}
	sizes->hits = (int)hits.size();
	if (hits.empty())
		return;
	sizes->low = hits[0].first;
	sizes->high = hits[0].first;
	for (auto &[size, crit] : hits)
	{
		sizes->low = std::min(sizes->low, size);
		sizes->high = std::max(sizes->high, size);
	}
	sizes->normal.assign(buckets, 0);
	sizes->crits.assign(buckets, 0);
	double width = std::max(1.0, (sizes->high - sizes->low + 1) / (double)buckets);
	for (auto &[size, crit] : hits)
	{
		int bucket = std::min(buckets - 1, (int)((size - sizes->low) / width));
		(crit ? sizes->crits : sizes->normal)[bucket]++;
	}
}

// class colors, with players of one class in lighter and darker shades
// of it so two wizards' lines can be told apart
void PickColors (chart_t &chart)
{
	std::unordered_map<int, int> seen;  // class -> lines so far
	for (size_t index = 0; index < chart.lines.size(); index++)
	{
		chart_line_t &line = chart.lines[index];
		int cls = Class_Of(line.name);
		ImU32 base = LineColor(line.name, (int)index);
		int nth = cls >= 0 ? seen[cls]++ : 0;
		if (nth == 0)
		{
			line.color = base;
			continue;
		}
		// 2nd lighter, 3rd darker, 4th lighter still...
		float shift = (nth % 2 ? 0.45f : -0.35f) * ((nth + 1) / 2);
		int red = (int)((base >> IM_COL32_R_SHIFT) & 0xFF);
		int green = (int)((base >> IM_COL32_G_SHIFT) & 0xFF);
		int blue = (int)((base >> IM_COL32_B_SHIFT) & 0xFF);
		auto move = [shift] (int channel)
		{ return shift > 0 ? channel + (int)((255 - channel) * shift) : (int)(channel * (1 + shift)); };
		line.color = IM_COL32(std::max(0, std::min(255, move(red))), std::max(0, std::min(255, move(green))),
			std::max(0, std::min(255, move(blue))), 255);
	}
}

// bands: disciplines to shade behind the lines (one player's)
void DrawChart (chart_t &chart, const std::vector<disc_use_t> &bands)
{
	ImVec2 origin = ImGui::GetCursorScreenPos();
	ImVec2 size(ImGui::GetContentRegionAvail().x, std::max(160.0f, ImGui::GetContentRegionAvail().y * 0.55f));
	ImDrawList *draw = ImGui::GetWindowDrawList();
	float label_width = ImGui::CalcTextSize("000.0k").x + 6;
	ImVec2 plot_min(origin.x + label_width, origin.y + 4);
	ImVec2 plot_max(origin.x + size.x - 4, origin.y + size.y - ImGui::GetTextLineHeight() - 6);
	float plot_width = plot_max.x - plot_min.x;
	float plot_height = plot_max.y - plot_min.y;
	float peak = chart.peak > 0 ? chart.peak * 1.08f : 1.0f;

	draw->AddRectFilled(plot_min, plot_max, IM_COL32(20, 22, 27, 255));
	ImU32 grid = IM_COL32(255, 255, 255, 25);
	ImU32 label = IM_COL32(170, 175, 185, 255);
	for (int step = 0; step <= 4; step++)
	{
		float y = plot_max.y - plot_height * step / 4.0f;
		draw->AddLine(ImVec2(plot_min.x, y), ImVec2(plot_max.x, y), grid);
		const char *value = Fmt_Num(peak * step / 4.0f);
		draw->AddText(ImVec2(plot_min.x - ImGui::CalcTextSize(value).x - 4, y - ImGui::GetTextLineHeight() / 2), label, value);
	}
	// time marks every 30 s (or 60, 120... on long charts)
	int every = 30;
	while (chart.seconds / every > 10)
		every *= 2;
	for (int second = 0; second < chart.seconds; second += every)
	{
		float x = plot_min.x + plot_width * second / std::max(1, chart.seconds - 1);
		draw->AddLine(ImVec2(x, plot_min.y), ImVec2(x, plot_max.y), grid);
		char clock[16];
		snprintf(clock, sizeof(clock), "%d:%02d", second / 60, second % 60);
		float clock_width = ImGui::CalcTextSize(clock).x;
		float clock_x = std::min(x - clock_width / 2, plot_max.x - clock_width);  // keep the last one inside
		draw->AddText(ImVec2(clock_x, plot_max.y + 3), label, clock);
	}

	// eqlp: the picked player's disciplines as shaded bands while each was up
	for (size_t band = 0; band < bands.size(); band++)
	{
		const disc_use_t &use = bands[band];
		float span = (float)std::max(1, chart.seconds - 1);
		float from = std::max(0.0f, (float)(use.start - chart.start) / span);
		float to = std::min(1.0f, (float)(use.end - chart.start) / span);
		if (to <= from)
			continue;
		ImVec2 band_min(plot_min.x + plot_width * from, plot_min.y);
		ImVec2 band_max(plot_min.x + plot_width * to, plot_max.y);
		draw->AddRectFilled(band_min, band_max, IM_COL32(90, 200, 110, 34));
		draw->AddLine(ImVec2(band_min.x, plot_min.y), ImVec2(band_min.x, plot_max.y), IM_COL32(90, 200, 110, 140));
		std::string name = use.disc;
		size_t cut = name.rfind(" Discipline");
		if (cut != std::string::npos)
			name.erase(cut);
		float row = (float)(band % 3) * ImGui::GetTextLineHeight();  // stagger labels that would sit on each other
		draw->PushClipRect(band_min, band_max, true);
		draw->AddText(ImVec2(band_min.x + 3, plot_min.y + 2 + row), IM_COL32(150, 230, 160, 230), name.c_str());
		draw->PopClipRect();
	}

	// the lines
	for (size_t index = 0; index < chart.lines.size(); index++)
	{
		const chart_line_t &line = chart.lines[index];
		if (!line.shown || chart.points < 2)
			continue;
		std::vector<ImVec2> points(chart.points);
		for (int point = 0; point < chart.points; point++)
		{
			points[point].x = plot_min.x + plot_width * point / (chart.points - 1);
			points[point].y = plot_max.y - plot_height * line.per_second[point] / peak;
		}
		bool you = line.name == Log_Player();
		draw->AddPolyline(points.data(), (int)points.size(), line.color, 0, you ? 2.5f : 1.6f);
	}

	// hover: a line down the chart and each player's value there
	ImGui::InvisibleButton("##plot", size);
	if (ImGui::IsItemHovered() && chart.points > 1)
	{
		float mouse_x = ImGui::GetIO().MousePos.x;
		int point = (int)std::lround((mouse_x - plot_min.x) / plot_width * (chart.points - 1));
		point = std::max(0, std::min(chart.points - 1, point));
		int second = point * chart.step;
		float x = plot_min.x + plot_width * point / (chart.points - 1);
		draw->AddLine(ImVec2(x, plot_min.y), ImVec2(x, plot_max.y), IM_COL32(255, 255, 255, 120));
		ImGui::BeginTooltip();
		ImGui::Text("%d:%02d into the fight", second / 60, second % 60);
		std::vector<std::pair<float, const chart_line_t *>> at;
		for (const chart_line_t &line : chart.lines)
		{
			if (line.shown && point < (int)line.per_second.size())
				at.push_back({ line.per_second[point], &line });
		}
		std::sort(at.begin(), at.end(), [] (const auto &a, const auto &b)
			{ return a.first > b.first; });
		for (auto &[value, line] : at)
			ImGui::Text("%-16s %s", line->name.c_str(), Fmt_Num(value));
		ImGui::EndTooltip();
	}

	// legend: click a name to hide or show its line
	for (size_t index = 0; index < chart.lines.size(); index++)
	{
		chart_line_t &line = chart.lines[index];
		if (index)
			ImGui::SameLine();
		ImVec2 swatch = ImGui::GetCursorScreenPos();
		float box = ImGui::GetTextLineHeight() * 0.7f;
		draw->AddRectFilled(ImVec2(swatch.x, swatch.y + box * 0.25f), ImVec2(swatch.x + box, swatch.y + box * 1.25f),
			line.shown ? line.color : IM_COL32(80, 80, 80, 255), 2.0f);
		ImGui::Dummy(ImVec2(box + 2, box));
		ImGui::SameLine();
		ImGui::PushID((int)index);
		if (ImGui::Selectable(line.name.c_str(), false, 0, ImVec2(ImGui::CalcTextSize(line.name.c_str()).x, 0)))
			line.shown = !line.shown;
		ImGui::PopID();
	}
}

void DrawHitSizes (const hit_sizes_t &sizes)
{
	if (sizes.hits == 0)
	{
		ImGui::TextDisabled("No hits by %s in this fight.", sizes.name.c_str());
		return;
	}
	ImGui::Text("Hit sizes: %s, %d hits, %s to %s  (crits in gold)", sizes.name.c_str(), sizes.hits,
		Fmt_Num(sizes.low), Fmt_Num(sizes.high));

	ImVec2 origin = ImGui::GetCursorScreenPos();
	ImVec2 size(ImGui::GetContentRegionAvail().x, std::max(90.0f, ImGui::GetContentRegionAvail().y - 8));
	ImDrawList *draw = ImGui::GetWindowDrawList();
	draw->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(20, 22, 27, 255));

	int tallest = 1;
	for (size_t bucket = 0; bucket < sizes.normal.size(); bucket++)
		tallest = std::max(tallest, sizes.normal[bucket] + sizes.crits[bucket]);
	float bar_width = size.x / sizes.normal.size();
	for (size_t bucket = 0; bucket < sizes.normal.size(); bucket++)
	{
		float x = origin.x + bar_width * bucket;
		float normal = size.y * sizes.normal[bucket] / tallest;
		float crit = size.y * sizes.crits[bucket] / tallest;
		float bottom = origin.y + size.y;
		draw->AddRectFilled(ImVec2(x + 1, bottom - normal), ImVec2(x + bar_width - 1, bottom), IM_COL32(70, 130, 200, 230));
		draw->AddRectFilled(ImVec2(x + 1, bottom - normal - crit), ImVec2(x + bar_width - 1, bottom - normal), IM_COL32(220, 170, 50, 230));
	}
	ImGui::InvisibleButton("##hits", size);
	if (ImGui::IsItemHovered())
	{
		int bucket = (int)((ImGui::GetIO().MousePos.x - origin.x) / bar_width);
		bucket = std::max(0, std::min((int)sizes.normal.size() - 1, bucket));
		double width = std::max(1.0, (sizes.high - sizes.low + 1) / (double)sizes.normal.size());
		int from = sizes.low + (int)(bucket * width);
		int to = sizes.low + (int)((bucket + 1) * width) - 1;
		ImGui::SetTooltip("%d to %d: %d hits, %d crits", from, to, sizes.normal[bucket] + sizes.crits[bucket], sizes.crits[bucket]);
	}
}
}

void UI_Charts (const session_t *session, view_t *view)
{
	if (view->fight.Serials().empty() || view->fight.Serials()[0] == 0)
	{
		ImGui::TextDisabled("Charts need the event details, which are kept for fights in the open log.");
		ImGui::TextDisabled("Past days in history keep totals only.");
		return;
	}

	static const char *const kinds[NUM_CHARTS] = { "Damage per second", "Healing per second", "Damage taken per second" };
	ImGui::SetNextItemWidth(220);
	bool changed = ImGui::Combo("##kind", &chart_kind, kinds, NUM_CHARTS);
	ImGui::SameLine();
	ImGui::SetNextItemWidth(140);
	changed |= ImGui::SliderInt("smoothing", &smoothing, 1, 30, "%d s");
	ImGui::SameLine();
	ImGui::SetNextItemWidth(120);
	changed |= ImGui::SliderInt("players", &line_count, 1, 15);

	// rebuild when the shown fight, the choices or the records change
	static chart_t chart;
	static hit_sizes_t sizes;
	static view_cache_t cache;
	std::string who = view->person.empty() ? std::string(Log_Player()) : view->person;
	std::string key = view->fight.name + "|" + std::to_string(view->fight.start) + "|" + std::to_string(view->fight.end) + "|" + std::to_string(view->fight.Serials().size()) + "|" + std::to_string(chart_kind) + "|" + std::to_string(smoothing) + "|" + std::to_string(line_count) + "|" + who;
	bool stale = View_Stale(session, view, key, &cache);
	if (stale || changed)
	{
		std::vector<bool> hidden;
		std::transform(chart.lines.begin(), chart.lines.end(), std::back_inserter(hidden),
			[] (const chart_line_t &line)
			{ return !line.shown; });
		std::vector<std::string> hidden_names;
		for (size_t i = 0; i < chart.lines.size(); i++)
		{
			if (hidden[i])
				hidden_names.push_back(chart.lines[i].name);
		}
		BuildChart(session, view, &chart);
		PickColors(chart);
		for (chart_line_t &line : chart.lines)
			line.shown = std::find(hidden_names.begin(), hidden_names.end(), line.name) == hidden_names.end();
		BuildHitSizes(session, view, who, &sizes);
	}

	// the picked player's disciplines (you when nobody is picked)
	static std::vector<disc_use_t> bands;
	bands.clear();
	const std::vector<disc_use_t> &uses = Discs_InFight(session, view);
	std::copy_if(uses.begin(), uses.end(), std::back_inserter(bands), [&] (const disc_use_t &use)
		{ return use.player == who; });
	if (!bands.empty())
	{
		ImGui::SameLine(0, 20);
		ImGui::TextColored(ImVec4(0.55f, 0.85f, 0.6f, 1.0f), "green bands: %s's disciplines", who.c_str());
	}
	DrawChart(chart, bands);
	ImGui::Separator();
	DrawHitSizes(sizes);
}
