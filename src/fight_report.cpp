// fight_report.cpp -- fights as a web page report. See fight_report.h.
//
// Totals come from the fight itself (the same numbers as the meters);
// charts, who hit whom, casts and deaths from the event records. Combined
// fights share one clock that only runs while one of them does, so a chart
// has no empty hours between pulls and its width is the time DPS is over.

#include "fight_report.h"
#include "cast_count.h"
#include "seconds.h"
#include "damage_kind.h"
#include "files.h"
#include "json.h"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <unordered_set>

namespace
{
typedef std::vector<std::pair<time_t, time_t>> spans_t;

// seconds of fighting before `when`; -1 = between fights
int FightSecond (const spans_t &spans, time_t when)
{
	int before = 0;
	for (const auto &[start, end] : spans)
	{
		if (when < start)
			return -1;
		if (when <= end)
			return before + (int)(when - start);
		before += (int)(end - start) + 1;
	}
	return -1;
}

// the same, for something just outside the fights: the pull before the first hit is 0:00
int NearestSecond (const spans_t &spans, time_t when)
{
	int before = 0;
	for (const auto &[start, end] : spans)
	{
		if (when < start)
			break;
		before += (int)(std::min(when, end) - start) + (when > end ? 1 : 0);
	}
	return before;
}

int SpanSeconds (const spans_t &spans)
{
	int seconds = 0;
	for (const auto &[start, end] : spans)
		seconds += (int)(end - start) + 1;
	return seconds;
}

// "8:15:38 PM", "Nov 28, 2026": raiders read a 12-hour clock
std::string ClockText (time_t when)
{
	tm date;
	char text[24];
	gmtime_r(&when, &date);
	strftime(text, sizeof(text), "%I:%M:%S %p", &date);
	return text[0] == '0' ? text + 1 : text;
}

std::string DateText (time_t when)
{
	tm date;
	char text[32];
	gmtime_r(&when, &date);
	strftime(text, sizeof(text), "%b %e, %Y", &date);
	return text;
}

// everyone the page names, each once; rows refer to them by number
struct players_t
{
	const fight_report_input_t &input;
	std::vector<std::string> names;
	std::unordered_map<std::string, int> ids;

	explicit players_t (const fight_report_input_t &from)
		: input(from)
	{
	}
	json_t Id (const std::string &name)
	{
		auto [entry, added] = ids.emplace(name, (int)names.size());
		if (added)
			names.push_back(name);
		return Json_Number(entry->second);
	}
	json_t List () const
	{
		json_t list = Json_Array();
		for (const std::string &name : names)
		{
			auto tag = input.tags.find(name);
			auto group = input.groups.find(name);
			list.items.push_back(Json_Array({ Json_Text(name), Json_Text(tag == input.tags.end() ? "" : tag->second), Json_Number(group == input.groups.end() ? 0 : group->second) }));
		}
		return list;
	}
};

// damage_by / heals_by as rows, biggest first: [name, total, hits, crits, biggest]
json_t Abilities (const std::unordered_map<std::string, ability_stats_t> &by, bool damage)
{
	std::vector<std::pair<std::string, const ability_stats_t *>> rows;
	for (const auto &[key, stats] : by)
	{
		std::string label = key;
		if (damage)
		{
			std::string ability;
			damage_kind_t kind;
			Damage_SplitKey(key, &ability, &kind);
			label = Damage_RowLabel(ability, Damage_Resolve(kind, ability, true));
		}
		rows.push_back({ label, &stats });
	}
	std::sort(rows.begin(), rows.end(), [] (const auto &a, const auto &b)
		{ return a.second->total != b.second->total ? a.second->total > b.second->total : a.first < b.first; });
	json_t list = Json_Array();
	for (const auto &[label, stats] : rows)
		list.items.push_back(Json_Array({ Json_Text(label), Json_Number((double)stats->total), Json_Number(stats->count), Json_Number(stats->crits), Json_Number(stats->max) }));
	return list;
}

enum chart_kind_t
{
	CHART_DAMAGE,
	CHART_HEALING,
	CHART_TAKEN,
	NUM_CHARTS
};

// what the records add to the totals: amounts over time, and who hit whom with what
struct from_records_t
{
	struct hits_t
	{
		int64_t total = 0;
		int count = 0;
		int max = 0;
	};
	int step = 6;  // seconds per chart point
	std::map<std::string, std::vector<int64_t>> amounts[NUM_CHARTS];  // meter row -> amount in each step
	std::map<std::string, std::map<std::pair<std::string, std::string>, hits_t>> taken;  // meter row -> (mob, attack)
};

void ReadRecords (const fight_report_input_t &input, const spans_t &spans, from_records_t *out)
{
	const int MOST_POINTS = 240;
	const int seconds = SpanSeconds(spans);
	out->step = std::max(6, (seconds + MOST_POINTS - 1) / MOST_POINTS);
	// a few seconds left over go with the last point: on their own they'd draw as a dip
	const size_t points = std::max(1, (seconds + out->step / 2) / out->step);

	const std::vector<uint32_t> serials = input.fight->Serials();
	const std::unordered_set<uint32_t> wanted(serials.begin(), serials.end());
	const record_store_t &store = *input.store;
	for (size_t index = store.First(input.fight->start); index < store.events.size(); index++)
	{
		const event_record_t &record = store.events[index];
		if (record_store_t::Past(record, input.fight->end))
			break;
		if (!record.fight || !wanted.count(record.fight) || record.amount <= 0)
			continue;
		// A fight's clock runs from the first to the last hit on the mob. What it did during the pull, or after
		// that last hit, is in the totals and in who hit whom, but has no place on the charts (nor on the app's).
		const int second = FightSecond(spans, record.when);
		auto add = [&] (chart_kind_t kind, const std::string &row)
		{
			if (second < 0)
				return;
			std::vector<int64_t> &line = out->amounts[kind][row];
			line.resize(points);
			line[std::min(points - 1, (size_t)(second / out->step))] += record.amount;
		};
		const std::string &source = store.Name(record.source), &target = store.Name(record.target);
		if (record.type == EV_HEAL)
		{
			const std::string healer = Fight_DoerRow(*input.fight, *input.pets, source);
			if (Fight_IsOurs(*input.fight, healer) && Fight_IsOurs(*input.fight, Fight_OwnRow(*input.fight, target)))
				add(CHART_HEALING, healer);
			continue;
		}
		if (!record.IsDamage())
			continue;
		const std::string doer = Fight_DoerRow(*input.fight, *input.pets, source), taker = Fight_OwnRow(*input.fight, target);
		if (Fight_IsOurs(*input.fight, doer))
			add(CHART_DAMAGE, doer);
		if (!Fight_IsOurs(*input.fight, taker))
			continue;
		add(CHART_TAKEN, taker);
		const std::string attack = Damage_RowLabel(store.Name(record.spell), Damage_Resolve((damage_kind_t)record.miss, store.Name(record.spell), false));
		from_records_t::hits_t &hits = out->taken[taker][{ source.empty() ? "(not named)" : source, attack }];
		hits.total += record.amount;
		hits.count++;
		hits.max = std::max(hits.max, record.amount);
	}
}

// { total: [..], lines: [[player, [..]], ..] }: everyone together, and the biggest five on their own
json_t Chart (const std::map<std::string, std::vector<int64_t>> &amounts, players_t *players)
{
	const size_t MOST_LINES = 5;
	std::vector<std::pair<int64_t, const std::string *>> ranked;
	std::vector<int64_t> together;
	for (const auto &[name, line] : amounts)
	{
		int64_t sum = 0;
		together.resize(line.size());
		for (size_t point = 0; point < line.size(); point++)
		{
			together[point] += line[point];
			sum += line[point];
		}
		ranked.push_back({ sum, &name });
	}
	std::sort(ranked.begin(), ranked.end(), [] (const auto &a, const auto &b)
		{ return a.first != b.first ? a.first > b.first : *a.second < *b.second; });
	if (ranked.size() > MOST_LINES)
		ranked.resize(MOST_LINES);
	auto numbers = [] (const std::vector<int64_t> &line)
	{
		json_t list = Json_Array();
		for (int64_t amount : line)
			list.items.push_back(Json_Number((double)amount));
		return list;
	};
	json_t lines = Json_Array();
	for (const auto &[sum, name] : ranked)
		lines.items.push_back(Json_Array({ players->Id(*name), numbers(amounts.at(*name)) }));
	return Json_Object({ { "total", numbers(together) }, { "lines", lines } });
}

// [what, casts, interrupted, fizzled, first, last, [the same per spell]]
json_t CastRow (const json_t &who, const std::vector<std::pair<std::string, cast_count_t>> &spells, const spans_t &spans)
{
	cast_count_t all;
	json_t list = Json_Array();
	auto row = [&] (const json_t &what, const cast_count_t &count)
	{
		return Json_Array({ what, Json_Number(count.count), Json_Number(count.interrupted), Json_Number(count.fizzled),
			Json_Number(FightSecond(spans, count.first)), Json_Number(FightSecond(spans, count.last)) });
	};
	for (const auto &[spell, count] : spells)
	{
		list.items.push_back(row(Json_Text(spell), count));
		all.count += count.count;
		all.interrupted += count.interrupted;
		all.fizzled += count.fizzled;
		all.first = !all.first ? count.first : std::min(all.first, count.first);
		all.last = std::max(all.last, count.last);
	}
	json_t whole = row(who, all);
	whole.items.push_back(list);
	return whole;
}

// { players: [CastRow..], mobs: [CastRow..] }
json_t Casts (const fight_report_input_t &input, const spans_t &spans, players_t *players)
{
	cast_counts_t counts;
	Casts_Count(*input.store, *input.fight, spans, *input.pets, &counts);
	auto most_first = [] (std::vector<std::pair<std::string, cast_count_t>> &spells)
	{
		std::stable_sort(spells.begin(), spells.end(), [] (const auto &a, const auto &b)
			{ return a.second.count > b.second.count; });
	};
	json_t ours = Json_Array(), mobs = Json_Array();
	for (const std::string &caster : counts.casters)
	{
		std::vector<std::pair<std::string, cast_count_t>> spells;
		for (const std::string &spell : counts.spells)
		{
			auto cell = counts.cells.find({ spell, caster });
			if (cell != counts.cells.end())
				spells.push_back({ spell, cell->second });
		}
		most_first(spells);
		ours.items.push_back(CastRow(players->Id(caster), spells, spans));
	}
	std::map<std::string, std::vector<std::pair<std::string, cast_count_t>>> by_mob;
	for (const auto &[key, count] : counts.mobs)
		by_mob[key.first].push_back({ key.second, count });
	for (auto &[mob, spells] : by_mob)
	{
		most_first(spells);
		mobs.items.push_back(CastRow(Json_Text(mob), spells, spans));
	}
	return Json_Object({ { "players", ours }, { "mobs", mobs } });
}

// every player's death: [player, second, clock, killer, [[seconds before, heal?, by, what, amount]..]]
json_t Deaths (const fight_report_input_t &input, const spans_t &spans, players_t *players)
{
	const record_store_t &store = *input.store;
	const std::vector<uint32_t> serials = input.fight->Serials();
	json_t list = Json_Array();
	for (size_t index = store.First(input.fight->start); index < store.events.size(); index++)
	{
		const event_record_t &death = store.events[index];
		if (record_store_t::Past(death, input.fight->end))
			break;
		const std::string &who = store.Name(death.target);
		if (death.type != EV_DEATH || !Fight_IsPlayerName(who.c_str()))
			continue;
		// during the fights, or one of theirs (a puller can die before the first hit on the mob)
		const bool theirs = death.fight && std::find(serials.begin(), serials.end(), death.fight) != serials.end();
		if (!theirs && FightSecond(spans, death.when) < 0)
			continue;
		std::vector<json_t> before;  // newest first
		std::string killer = store.Name(death.source);
		for (size_t back = index; back-- > 0;)
		{
			const event_record_t &record = store.events[back];
			if (record.when < death.when - REPORT_DEATH_SECONDS)
				break;
			// an earlier death ends it: what came before that was a life ago
			if (record.type == EV_DEATH && record.target == death.target)
				break;
			const bool heal = record.type == EV_HEAL;
			if (record.target != death.target || (!heal && !record.IsDamage()) || record.amount <= 0)
				continue;
			const std::string &by = store.Name(record.source);
			if (!heal && killer.empty())
				killer = by;
			const std::string &spell = store.Name(record.spell);
			before.push_back(Json_Array({ Json_Number((double)(death.when - record.when)), Json_Number(heal), Json_Text(by),
				Json_Text(heal ? spell : Damage_RowLabel(spell, Damage_Resolve((damage_kind_t)record.miss, spell, false))), Json_Number(record.amount) }));
		}
		std::reverse(before.begin(), before.end());
		list.items.push_back(Json_Array({ players->Id(who), Json_Number(NearestSecond(spans, death.when)), Json_Text(ClockText(death.when)), Json_Text(killer), Json_Array(before) }));
	}
	return list;
}

int64_t RaidDamage (const fight_t &fight, const pet_map_t &pets)
{
	const fight_t folded = Fight_FoldPets(fight, pets);
	int64_t total = 0;
	for (const auto &[name, person] : folded.people)
		total += person.is_npc ? 0 : fight_t::DamageOut(person);
	return total;
}

// the page: plain DOM, every log name set with textContent. Chart colors checked for
// color blindness on both backgrounds (five hues, always in this order)
const char *const PAGE_TOP = R"PAGE(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Fight report</title>
<style>
:root{color-scheme:dark;--page:#17191e;--panel:#1f2228;--line:#2f343d;--head:#262a32;--text:#d8dbe2;--strong:#fff;--dim:#9aa0ab;
--share:#2b4468;--on:#2d5fa8;--onText:#fff;--warn:#f0a050;--bad:#ff7a66;--good:#7fe08a;
--s1:#338ced;--s2:#e76624;--s3:#00a888;--s4:#d28e05;--s5:#e24d8b}
@media (prefers-color-scheme:light){:root{color-scheme:light;--page:#f3f4f7;--panel:#fff;--line:#dcdfe6;--head:#eceef3;--text:#23262c;--strong:#000;--dim:#5b616c;
--share:#cfe0f8;--on:#2370cd;--onText:#fff;--warn:#a04f00;--bad:#b3261e;--good:#1b7030;
--s1:#257de0;--s2:#f47230;--s3:#00b894;--s4:#f2a600;--s5:#ee7fac}}
*{box-sizing:border-box}
body{margin:0;background:var(--page);color:var(--text);font:14px/1.45 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
.wrap{max-width:1120px;margin:0 auto;padding:16px}
h1{font-size:22px;margin:0;color:var(--strong)}
h2{font-size:15px;margin:18px 0 6px;color:var(--strong)}
.dim{color:var(--dim)}
.tiles{display:flex;flex-wrap:wrap;gap:10px;margin:14px 0}
.tile{background:var(--panel);border:1px solid var(--line);border-radius:6px;padding:8px 14px;min-width:120px}
.tile b{display:block;font-size:22px;font-weight:600;color:var(--strong)}
.bar{display:flex;flex-wrap:wrap;gap:6px;align-items:center;margin-bottom:12px}
button{font:inherit;color:inherit;background:none;border:0;padding:0;cursor:pointer;text-align:inherit}
.tab{background:var(--panel);border:1px solid var(--line);border-radius:6px;padding:6px 12px}
.tab[aria-selected=true],.tab[aria-pressed=true]{background:var(--on);border-color:var(--on);color:var(--onText)}
input{font:inherit;color:var(--text);background:var(--panel);border:1px solid var(--line);border-radius:6px;padding:6px 10px;margin-left:auto;width:230px;max-width:100%}
:focus-visible{outline:2px solid var(--s1);outline-offset:1px}
.panel{background:var(--panel);border:1px solid var(--line);border-radius:6px;padding:10px 12px;margin-bottom:12px}
.scroll{overflow-x:auto}
table{border-collapse:collapse;width:100%;font-variant-numeric:tabular-nums}
th{background:var(--head);font-weight:500;color:var(--dim);text-align:right;white-space:nowrap;padding:0}
th button{padding:5px 9px;width:100%;text-align:inherit}
th[aria-sort] button{color:var(--strong)}
td{padding:4px 9px;text-align:right;white-space:nowrap;border-top:1px solid var(--line)}
th.left,td.left{text-align:left}
td.name{min-width:190px;position:relative}
td.name .share{position:absolute;left:0;top:2px;bottom:2px;background:var(--share);border-radius:0 4px 4px 0}
td.name button,td.name .label{position:relative;color:var(--strong)}
td.name button::before{content:"\25B8";display:inline-block;width:14px;color:var(--dim)}
td.name button[aria-expanded=true]::before{content:"\25BE"}
.tag{display:inline-block;width:34px;color:var(--dim);font-size:12px}
.you .label,.you button{font-weight:700}
.warn{color:var(--warn)}.bad{color:var(--bad)}.good{color:var(--good)}
tr.more>td{padding:6px 9px 12px 26px;text-align:left}
tr.more table{width:auto;min-width:55%}
.legend{display:flex;flex-wrap:wrap;gap:4px 16px;font-size:13px;margin-top:4px}
.legend i,.tip i{display:inline-block;width:14px;height:3px;border-radius:2px;vertical-align:middle;margin-right:6px}
.chart{position:relative}
svg{display:block;width:100%;touch-action:pan-y}
svg text{fill:var(--dim);font-size:11px}
.tip{position:absolute;top:4px;pointer-events:none;background:var(--head);border:1px solid var(--line);border-radius:6px;padding:6px 9px;font-size:12px;white-space:nowrap;z-index:2}
.tip b{color:var(--strong);font-weight:600;margin-right:6px}
.foot{color:var(--dim);font-size:12px;margin-top:20px}
</style>
</head>
<body>
<div class="wrap">
<h1 id="title"></h1>
<div class="dim" id="sub"></div>
<div class="tiles" id="tiles"></div>
<div class="bar"><span id="tabs" role="tablist" class="bar" style="margin:0"></span><input id="find" type="search" placeholder="Find a name, class or spell" aria-label="Find a name, class or spell"></div>
<div id="view" role="tabpanel"></div>
<div class="foot">DPS is over the time a player was doing damage, SDPS over the whole fight. Pets count for their owners. Fights that overlap count their time once. Time runs from the first to the last hit on a mob: what it did during the pull is in the totals, not on the charts.<br>
Made with EQ-Linux-Parse (github.com/Rizilla-OG/EQ-Linux-Parse).</div>
</div>
<script type="application/json" id="data">)PAGE";

const char *const PAGE_BOTTOM = R"PAGE(</script>
<script>
(function () {
	'use strict';
	var data = JSON.parse(document.getElementById('data').textContent);
	var SVG = 'http://www.w3.org/2000/svg';
	function el(id) { return document.getElementById(id); }
	function add(parent, tag, text, cls) {
		var node = document.createElement(tag);
		if (text !== undefined && text !== null) node.textContent = text;
		if (cls) node.className = cls;
		parent.appendChild(node);
		return node;
	}
	function draw(parent, tag, attributes, text) {
		var node = document.createElementNS(SVG, tag);
		Object.keys(attributes).forEach(function (key) { node.setAttribute(key, attributes[key]); });
		if (text !== undefined) node.textContent = text;
		parent.appendChild(node);
		return node;
	}
	function clock(s) { s = Math.max(0, Math.floor(s)); return Math.floor(s / 60) + ':' + String(s % 60).padStart(2, '0'); }
	function short(v) { return v >= 1e6 ? (v / 1e6).toFixed(2) + 'M' : v >= 1e4 ? (v / 1e3).toFixed(1) + 'k' : Math.round(v).toLocaleString('en-US'); }
	function percent(part, whole) { return part > 0 ? (100 * part / whole).toFixed(1) + '%' : ''; }
	function sum(rows, value) { return rows.reduce(function (all, row) { return all + value(row); }, 0); }
	function player(id) { return data.players[id][0]; }
	function blank(v) { return v ? short(v) : ''; }

	// A table you can sort by any column; `detail` fills the row that opens under a name.
	// columns: { head, value: what it sorts by, text: what it shows, left, cls, tip }. The first is the name.
	function table(parent, options) {
		var columns = options.columns, by = options.sort || 0, down = by > 0 && !options.oldest, opened = options.opened || [];
		var box = add(parent, 'div', null, 'scroll'), grid = add(box, 'table');
		var headRow = add(add(grid, 'thead'), 'tr'), body = add(grid, 'tbody');
		var heads = columns.map(function (column, i) {
			var head = add(headRow, 'th', null, column.left || i === 0 ? 'left' : '');
			var button = add(head, 'button', column.head);
			if (column.tip) button.title = column.tip;
			button.onclick = function () { down = by === i ? !down : !(column.left || i === 0); by = i; fill(); };
			return head;
		});
		var most = options.share ? Math.max.apply(null, options.rows.map(options.share).concat(1)) : 1;
		function fill() {
			var wanted = options.nofilter ? '' : el('find').value.trim().toLowerCase();
			heads.forEach(function (head, i) {
				if (i === by) head.setAttribute('aria-sort', down ? 'descending' : 'ascending'); else head.removeAttribute('aria-sort');
			});
			var rows = options.rows.filter(function (row) { return !wanted || options.words(row).toLowerCase().indexOf(wanted) >= 0; });
			rows.sort(function (a, b) {
				var x = columns[by].value(a), y = columns[by].value(b);
				var order = typeof x === 'string' ? x.localeCompare(y) : x - y;
				return down ? -order : order;
			});
			body.textContent = '';
			rows.forEach(function (row) {
				var line = add(body, 'tr');
				columns.forEach(function (column, i) {
					if (i > 0) { add(line, 'td', column.text ? column.text(row) : column.value(row), (column.left ? 'left ' : '') + (column.cls || '')); return; }
					var cell = add(line, 'td', null, 'left name' + (options.you && options.you(row) ? ' you' : ''));
					if (options.share) add(cell, 'div', null, 'share').style.width = 100 * options.share(row) / most + '%';
					var label = add(cell, options.detail ? 'button' : 'span', null, options.detail ? '' : 'label');
					if (options.tag) add(label, 'span', options.tag(row), 'tag');
					label.appendChild(document.createTextNode(column.text ? column.text(row) : column.value(row)));
					if (!options.detail) return;
					var open = opened.indexOf(row) >= 0 || !!(options.showFound && wanted);
					label.setAttribute('aria-expanded', open);
					label.onclick = function () { if (open) opened.splice(opened.indexOf(row), 1); else opened.push(row); fill(); };
					if (open) {
						var more = document.createElement('tr'); more.className = 'more';
						var inside = add(more, 'td'); inside.colSpan = columns.length;
						options.detail(row, inside);
						setTimeout(function () { line.after(more); }, 0);
					}
				});
			});
			if (!rows.length) { var none = add(add(body, 'tr'), 'td', options.rows.length ? 'Nothing matches the search.' : options.empty, 'left dim'); none.colSpan = columns.length; }
		}
		fill();
		if (!options.opened) refill.push(fill);  // one inside another is drawn again with it
	}
	var refill = [];  // the shown tables, drawn again when the search changes
	var redraw = [];  // the shown charts, drawn again when the window's width changes

	function plain(parent, heads, rows) {  // a small table inside an opened row; the first column is text
		var grid = add(parent, 'table'), top = add(add(grid, 'thead'), 'tr'), body = add(grid, 'tbody');
		heads.forEach(function (head) { var left = head[0] === '<'; var th = add(top, 'th', left ? head.slice(1) : head, left ? 'left' : ''); th.style.padding = '4px 9px'; });
		rows.forEach(function (row) {
			var line = add(body, 'tr');
			row.forEach(function (cell, i) {
				var left = heads[i][0] === '<';
				if (cell && cell.cls) add(line, 'td', cell.text, (left ? 'left ' : '') + cell.cls); else add(line, 'td', cell, left ? 'left' : '');
			});
		});
	}

	// ---- charts: amounts per step, drawn as per second
	function niceTop(v) {
		var unit = Math.pow(10, Math.floor(Math.log10(Math.max(1, v))));
		return [1, 2, 3, 4, 5, 6, 8, 10].map(function (m) { return m * unit; }).filter(function (top) { return top >= v; })[0];
	}
	function chart(parent, title, series) {
		var points = series.length ? series[0].amounts.length : 0;
		if (!points) return;
		add(parent, 'h2', title).style.marginTop = '4px';
		var box = add(parent, 'div', null, 'chart');
		var rates = series.map(function (line) {
			return line.amounts.map(function (amount, i) { return amount / (i < points - 1 ? data.step : data.seconds - i * data.step); });
		});
		function start(i) { return i * data.step; }
		function fightAt(second) {
			var name = '';
			data.fights.forEach(function (fight) { if (second >= fight.start - data.step && second < fight.start + fight.seconds) name = name || fight.name; });
			return name;
		}
		var at = -1;
		function paint() {
			box.textContent = '';
			var width = Math.max(320, box.clientWidth), height = series.length > 1 ? 210 : 150, left = 48, right = 10, top = 8, bottom = 20;
			var peak = niceTop(Math.max.apply(null, rates.map(function (r) { return Math.max.apply(null, r); })));
			function x(i) { return left + (width - left - right) * (points > 1 ? i / (points - 1) : 0.5); }
			function y(v) { return top + (height - top - bottom) * (1 - v / peak); }
			var svg = draw(box, 'svg', { viewBox: '0 0 ' + width + ' ' + height, height: height, tabindex: 0, role: 'img', 'aria-label': title + '. Arrow keys read the values.' });
			[0, 0.5, 1].forEach(function (part) {
				draw(svg, 'line', { x1: left, x2: width - right, y1: y(peak * part), y2: y(peak * part), stroke: 'var(--line)' });
				draw(svg, 'text', { x: left - 6, y: y(peak * part) + 4, 'text-anchor': 'end' }, short(peak * part));
			});
			var every = [30, 60, 120, 300, 600, 1200, 1800, 3600].filter(function (s) { return data.seconds / s <= width / 90; })[0] || 7200;
			for (var s = 0; s <= start(points - 1); s += every)
				draw(svg, 'text', { x: x(s / data.step), y: height - 5, 'text-anchor': !s ? 'start' : x(s / data.step) > width - right - 16 ? 'end' : 'middle' }, clock(s));
			if (data.fights.length > 1 && data.fights.length <= 40) data.fights.forEach(function (fight) {
				if (fight.start > 0) draw(svg, 'line', { x1: x(fight.start / data.step), x2: x(fight.start / data.step), y1: top, y2: height - bottom, stroke: 'var(--line)' });
			});
			rates.forEach(function (line, n) {
				var path = line.map(function (v, i) { return (i ? 'L' : 'M') + x(i).toFixed(1) + ' ' + y(v).toFixed(1); }).join('');
				if (rates.length === 1) draw(svg, 'path', { d: path + 'L' + x(points - 1) + ' ' + y(0) + 'L' + x(0) + ' ' + y(0) + 'Z', fill: series[n].color, opacity: 0.12 });
				draw(svg, 'path', { d: path, fill: 'none', stroke: series[n].color, 'stroke-width': 2, 'stroke-linejoin': 'round', 'stroke-linecap': 'round' });
			});
			var hair = draw(svg, 'line', { y1: top, y2: height - bottom, stroke: 'var(--dim)', visibility: 'hidden' });
			var dots = series.map(function (line) { return draw(svg, 'circle', { r: 4, fill: line.color, stroke: 'var(--panel)', 'stroke-width': 2, visibility: 'hidden' }); });
			var tip = add(box, 'div', null, 'tip'); tip.style.display = 'none';
			function show(i) {
				at = i;
				hair.setAttribute('x1', x(i)); hair.setAttribute('x2', x(i)); hair.setAttribute('visibility', 'visible');
				dots.forEach(function (dot, n) { dot.setAttribute('cx', x(i)); dot.setAttribute('cy', y(rates[n][i])); dot.setAttribute('visibility', 'visible'); });
				tip.textContent = ''; tip.style.display = '';
				var where = data.fights.length > 1 ? fightAt(start(i)) : '';
				add(tip, 'div', clock(start(i)) + (where ? '  ' + where : ''), 'dim');
				series.map(function (line, n) { return [rates[n][i], line]; }).sort(function (a, b) { return b[0] - a[0]; }).forEach(function (pair) {
					var row = add(tip, 'div');
					if (series.length > 1) add(row, 'i').style.background = pair[1].color;
					add(row, 'b', short(pair[0])); row.appendChild(document.createTextNode(pair[1].name));
				});
				var room = x(i) + 14 + tip.offsetWidth < width;
				tip.style.left = Math.max(0, room ? x(i) + 14 : x(i) - 14 - tip.offsetWidth) + 'px';
			}
			function hide() { at = -1; tip.style.display = 'none'; hair.setAttribute('visibility', 'hidden'); dots.forEach(function (dot) { dot.setAttribute('visibility', 'hidden'); }); }
			svg.onpointermove = function (event) {
				var place = (event.clientX - svg.getBoundingClientRect().left - left) / (width - left - right);
				show(Math.max(0, Math.min(points - 1, Math.round(place * (points - 1)))));
			};
			svg.onpointerleave = hide; svg.onblur = hide;
			svg.onkeydown = function (event) {
				var move = { ArrowLeft: -1, ArrowRight: 1 }[event.key];
				if (move) { event.preventDefault(); show(Math.max(0, Math.min(points - 1, at + move))); }
			};
		}
		paint(); redraw.push(paint);
		if (series.length < 2) return;
		var legend = add(parent, 'div', null, 'legend');
		series.forEach(function (line) { var key = add(legend, 'span'); add(key, 'i').style.background = line.color; key.appendChild(document.createTextNode(line.name)); });
	}
	function charts(parent, source, raid, each) {
		if (!source.total.length) return;
		var panel = add(parent, 'div', null, 'panel');
		chart(panel, raid, [{ name: 'raid', color: 'var(--s1)', amounts: source.total }]);
		if (source.lines.length < 2) return;
		chart(add(parent, 'div', null, 'panel'), each, source.lines.map(function (line, i) { return { name: player(line[0]), color: 'var(--s' + (i + 1) + ')', amounts: line[1] }; }));
	}

	// ---- the tabs
	var grouped = data.byGroup && !!data.groups;
	// the table of players, or one row per raid group that opens to its players. make: a tab's own columns and the rest
	function people(view, kind, make) {
		var box = add(view, 'div', null, 'panel');
		function players(rows) {
			var more = make();
			more.rows = rows;
			more.tag = function (row) { return data.players[row.p][1]; };
			more.you = function (row) { return player(row.p) === data.you; };
			more.words = function (row) { return player(row.p) + ' ' + data.players[row.p][1] + ' ' + row.by.map(function (b) { return typeof b[1] === 'string' ? b[0] + ' ' + b[1] : b[0]; }).join(' '); };
			more.columns.unshift({ head: 'Player', value: function (row) { return player(row.p); } });
			return more;
		}
		if (data.groups) {
			var button = add(add(box, 'div', null, 'bar'), 'button', 'By raid group', 'tab');
			button.setAttribute('aria-pressed', grouped);
			button.onclick = function () { grouped = !grouped; open(); };
		}
		if (!grouped) { table(box, players(data[kind])); return; }

		function inGroup(group) { return data[kind].filter(function (row) { return data.players[row.p][2] === group.p; }); }
		var groups = make(), words = players([]).words;
		groups.rows = data.groups[kind];
		groups.you = function (group) { return inGroup(group).some(function (row) { return player(row.p) === data.you; }); };
		groups.words = function (group) { return inGroup(group).map(words).join(' '); };
		groups.detail = function (group, cell) {
			var inside = players(inGroup(group));
			inside.opened = group.opened = group.opened || [];
			table(cell, inside);
		};
		groups.columns.unshift({ head: 'Raid group', value: function (group) { return group.p || 1000; }, text: function (group) { return group.p ? 'Group ' + group.p : 'No group'; } },
			{ head: 'Players', value: function (group) { return inGroup(group).length; } });
		groups.showFound = true;  // a search opens the groups it finds someone in
		groups.sort++;  // one more column in front
		table(box, groups);
	}
	function abilities(row, cell) {
		plain(cell, ['<Ability', 'Total', '%', 'Hits', 'Average', 'Biggest', 'Crit %'], row.by.map(function (b) {
			return [b[0], short(b[1]), percent(b[1], row.total), b[2], short(b[1] / Math.max(1, b[2])), short(b[4]), percent(b[3], b[2])];
		}));
	}
	function bestSecond(head, tip) {
		return { head: head, tip: tip + ', and when', value: function (r) { return r.best; }, text: function (r) { return r.best ? short(r.best) + '  at ' + clock(r.bestAt) : ''; } };
	}
	function busy() {
		return { head: 'Busy', tip: 'How much of the fight they were at it; up to 10 seconds of quiet between two actions counts as busy', value: function (r) { return r.busy; }, text: function (r) { return percent(Math.min(r.busy, data.seconds), data.seconds); } };
	}
	function damage(view) {
		var all = sum(data.damage, function (row) { return row.total; });
		charts(view, data.damageChart, 'Raid DPS', 'The five biggest, DPS');
		people(view, 'damage', function () { return { sort: 1, share: function (row) { return row.total; }, detail: abilities, empty: 'Nobody did damage in this fight.', columns: [
			{ head: 'Damage', value: function (r) { return r.total; }, text: function (r) { return short(r.total); } },
			{ head: 'DPS', tip: 'Over their own damage time', value: function (r) { return r.total / r.own; }, text: function (r) { return short(r.total / r.own); } },
			{ head: 'SDPS', tip: 'Over the whole fight', value: function (r) { return r.total / data.seconds; }, text: function (r) { return short(r.total / data.seconds); } },
			{ head: '%', value: function (r) { return r.total; }, text: function (r) { return percent(r.total, all); } },
			bestSecond('Best second', 'The most damage they did inside one second'), busy(),
			{ head: 'Hits', tip: 'Melee, spells and DoT ticks that landed', value: function (r) { return r.hits; } },
			{ head: 'Crit %', value: function (r) { return r.crits / Math.max(1, r.hits); }, text: function (r) { return percent(r.crits, r.hits); } },
			{ head: 'Missed', tip: 'Their swings that missed or were avoided', value: function (r) { return r.missed; }, text: function (r) { return r.missed || ''; } },
			{ head: 'Biggest hit', value: function (r) { return r.max; }, text: function (r) { return short(r.max) + (r.maxWith ? '  ' + r.maxWith : ''); } },
			{ head: 'Special', tip: 'Harm Touch, Mana Burn, Life Burn', left: true, value: function (r) { return r.specials; } }] }; });
	}
	function healing(view) {
		var all = sum(data.healing, function (row) { return row.total; });
		charts(view, data.healingChart, 'Raid healing per second', 'The five biggest healers, per second');
		people(view, 'healing', function () { return { sort: 1, share: function (row) { return row.total; }, detail: abilities, empty: 'Nobody healed in this fight.', columns: [
			{ head: 'Healed', value: function (r) { return r.total; }, text: function (r) { return short(r.total); } },
			{ head: 'HPS', value: function (r) { return r.total / data.seconds; }, text: function (r) { return short(r.total / data.seconds); } },
			{ head: '%', value: function (r) { return r.total; }, text: function (r) { return percent(r.total, all); } },
			bestSecond('Best second', 'The most they healed inside one second'), busy(),
			{ head: 'Overheal', value: function (r) { return r.over; }, text: function (r) { return blank(r.over); } },
			{ head: 'Overheal %', value: function (r) { return r.over / Math.max(1, r.over + r.total); }, text: function (r) { return percent(r.over, r.over + r.total); } }] }; });
	}
	function tanking(view) {
		charts(view, data.tankingChart, 'Damage taken by the raid, per second', 'The five hit hardest, damage taken per second');
		function taken(r) { return r.melee + r.spell; }
		people(view, 'tanking', function () { return { sort: 1, share: taken, empty: 'Nobody was hit in this fight.', detail: function (row, cell) {
			plain(cell, ['<From', '<Attack', 'Total', '%', 'Hits', 'Average', 'Biggest'], row.by.map(function (b) {
				return [b[0], b[1], short(b[2]), percent(b[2], taken(row)), b[3], short(b[2] / Math.max(1, b[3])), short(b[4])];
			}));
		}, columns: [
			{ head: 'Taken', value: taken, text: function (r) { return short(taken(r)); } },
			bestSecond('Worst second', 'The most damage they took inside one second'),
			{ head: 'Melee', value: function (r) { return r.melee; }, text: function (r) { return blank(r.melee); } },
			{ head: 'Spells', value: function (r) { return r.spell; }, text: function (r) { return blank(r.spell); } },
			{ head: 'Melee hits', value: function (r) { return r.hits; }, text: function (r) { return r.hits || ''; } },
			{ head: 'Avoided', tip: 'Swings that missed, or were parried, dodged, riposted or blocked', value: function (r) { return r.avoided / Math.max(1, r.swings); }, text: function (r) { return percent(r.avoided, r.swings); } },
			{ head: 'Healed for', value: function (r) { return r.healed; }, text: function (r) { return blank(r.healed); } },
			{ head: 'Deaths', value: function (r) { return r.deaths; }, text: function (r) { return r.deaths || ''; }, cls: 'bad' }] }; });
	}
	function casts(view) {
		function count(head, i, cls, tip) { return { head: head, tip: tip, cls: cls, value: function (r) { return r[i]; }, text: function (r) { return r[i] || (i === 1 ? '0' : ''); } }; }
		function columns() {
			return [count('Casts', 1, '', 'Started, interrupted ones included'), count('Interrupted', 2, 'warn'),
				{ head: 'Interrupted %', value: function (r) { return r[2] / Math.max(1, r[1]); }, text: function (r) { return r[2] ? percent(r[2], r[1]) : ''; } },
				count('Fizzled', 3, 'warn', 'Never started, so not counted as casts')];
		}
		function spells(row, cell) {
			plain(cell, ['<Spell', 'Casts', 'Interrupted', 'Fizzled', 'First', 'Last'], row[6].map(function (s) {
				return [s[0], s[1], { text: s[2] || '', cls: 'warn' }, { text: s[3] || '', cls: 'warn' }, clock(s[4]), clock(s[5])];
			}));
		}
		function words(row) { return row[6].map(function (s) { return s[0]; }).join(' '); }
		var panel = add(view, 'div', null, 'panel');
		add(panel, 'h2', 'What the mobs cast').style.marginTop = '4px';
		table(panel, { rows: data.casts.mobs, sort: 1, detail: spells, share: function (r) { return r[1]; }, empty: 'No mob was seen casting.', words: function (r) { return r[0] + ' ' + words(r); },
			columns: [{ head: 'Mob', value: function (r) { return r[0]; } }].concat(columns()) });
		panel = add(view, 'div', null, 'panel');
		add(panel, 'h2', 'What the players cast').style.marginTop = '4px';
		table(panel, { rows: data.casts.players, sort: 1, detail: spells, share: function (r) { return r[1]; }, empty: 'No player was seen casting.',
			tag: function (r) { return data.players[r[0]][1]; }, you: function (r) { return player(r[0]) === data.you; },
			words: function (r) { return player(r[0]) + ' ' + data.players[r[0]][1] + ' ' + words(r); },
			columns: [{ head: 'Player', value: function (r) { return player(r[0]); } }].concat(columns()) });
	}
	function deaths(view) {
		function hurt(row, heal) { return sum(row[4], function (line) { return (line[1] === 1) === heal ? line[4] : 0; }); }
		var panel = add(view, 'div', null, 'panel');
		add(panel, 'div', 'Open one for the ' + data.deathSeconds + ' seconds before it.', 'dim').style.marginBottom = '6px';
		table(panel, { rows: data.deaths, sort: 1, oldest: true, empty: 'Nobody died.', tag: function (r) { return data.players[r[0]][1]; }, you: function (r) { return player(r[0]) === data.you; },
			words: function (r) { return player(r[0]) + ' ' + data.players[r[0]][1] + ' ' + r[3]; }, detail: function (row, cell) {
				if (!row[4].length) { add(cell, 'span', 'Nothing hit or healed them in that time.', 'dim'); return; }
				plain(cell, ['Before', '<From', '<What', 'Damage', 'Healed'], row[4].map(function (line) {
					return [(line[0] ? '-' : '') + line[0] + ' s', line[2] || '(not named)', line[3], { text: line[1] ? '' : line[4].toLocaleString('en-US'), cls: 'bad' }, { text: line[1] ? '+' + line[4].toLocaleString('en-US') : '', cls: 'good' }];
				}));
			}, columns: [
				{ head: 'Player', value: function (r) { return player(r[0]); } },
				{ head: 'Into the fight', value: function (r) { return r[1]; }, text: function (r) { return clock(r[1]); } },
				{ head: 'Clock', value: function (r) { return r[1]; }, text: function (r) { return r[2]; } },
				{ head: 'Killed by', left: true, value: function (r) { return r[3] || '(not named)'; } },
				{ head: 'Damage before', value: function (r) { return hurt(r, false); }, text: function (r) { return blank(hurt(r, false)); } },
				{ head: 'Healing before', value: function (r) { return hurt(r, true); }, text: function (r) { return blank(hurt(r, true)); } }] });
	}
	function fights(view) {
		table(add(view, 'div', null, 'panel'), { rows: data.fights, sort: 1, oldest: true, empty: 'The fight list is empty.', words: function (r) { return r.name; }, columns: [
			{ head: 'Fight', value: function (r) { return r.name; } },
			{ head: 'Started', value: function (r) { return r.start; }, text: function (r) { return r.date + '  ' + r.clock; } },
			{ head: 'Length', value: function (r) { return r.seconds; }, text: function (r) { return clock(r.seconds); } },
			{ head: 'Raid damage', value: function (r) { return r.damage; }, text: function (r) { return short(r.damage); } },
			{ head: 'Raid DPS', value: function (r) { return r.damage / r.seconds; }, text: function (r) { return short(r.damage / r.seconds); } },
			{ head: 'Killed', left: true, value: function (r) { return r.killed ? 'yes' : ''; } }] });
	}

	// ---- the top of the page
	var total = sum(data.damage, function (row) { return row.total; }), healed = sum(data.healing, function (row) { return row.total; });
	var mobCasts = sum(data.casts.mobs, function (r) { return r[1]; }), stopped = sum(data.casts.mobs, function (r) { return r[2]; });
	document.title = data.title + ' - fight report';
	el('title').textContent = data.title;
	el('sub').textContent = [data.zone, data.date, data.clock, clock(data.seconds) + ' of fighting', data.fights.length > 1 ? data.fights.length + ' fights' : ''].filter(Boolean).join('  ·  ');
	[['Raid damage', short(total)], ['Raid DPS', short(total / data.seconds)], ['Healing', short(healed)], ['Deaths', String(data.deaths.length)],
		['Mob casts interrupted', mobCasts ? stopped + ' of ' + mobCasts : 'none seen']].forEach(function (tile) {
		var box = add(el('tiles'), 'div', null, 'tile'); add(box, 'b', tile[1]); add(box, 'span', tile[0], 'dim');
	});
	var pages = [['damage', 'Damage', damage], ['healing', 'Healing', healing], ['tanking', 'Tanking', tanking], ['casts', 'Casts', casts], ['deaths', 'Deaths', deaths]];
	if (data.fights.length > 1) pages.push(['fights', 'Fights', fights]);
	var tabs = pages.map(function (page) {
		var tab = add(el('tabs'), 'button', page[1], 'tab');
		tab.setAttribute('role', 'tab');
		tab.onclick = function () { location.hash = page[0]; };
		return tab;
	});
	function open() {
		var now = Math.max(0, pages.findIndex(function (page) { return '#' + page[0] === location.hash; }));
		tabs.forEach(function (tab, i) { tab.setAttribute('aria-selected', i === now); });
		refill = []; redraw = [];
		el('view').textContent = '';
		pages[now][2](el('view'));
	}
	el('find').oninput = function () { refill.forEach(function (fill) { fill(); }); };
	window.onhashchange = open;
	window.onresize = function () { redraw.forEach(function (paint) { paint(); }); };
	open();
})();
</script>
</body>
</html>
)PAGE";
}

namespace
{
// the three tables' rows
struct tables_t
{
	json_t damage = Json_Array(), healing = Json_Array(), tanking = Json_Array();
};

// a row for every player in `fight` (or raid group, when it's folded by group). who: what a row says it is ("p");
// made_of: where the attacks they took are, null = leave out what the totals are made of
tables_t Tables (const fight_t &fight, const spans_t &spans, const std::function<json_t(const std::string &name)> &who, from_records_t *made_of)
{
	tables_t out;
	// by name, so the same fight always writes the same page
	std::map<std::string, const combatant_t *> ours;
	for (const auto &[name, person] : fight.people)
	{
		if (!person.is_npc)
			ours[name] = &person;
	}
	for (const auto &[name, person] : ours)
	{
		const int64_t dealt = fight_t::DamageOut(*person);
		if (dealt > 0)
		{
			std::string specials;  // "HT 2, LB 1"
			for (int special = 0; special < NUM_SPECIALS; special++)
			{
				if (person->specials[special])
					specials += (specials.empty() ? "" : ", ") + std::string(Fight_SpecialShort(special)) + " " + std::to_string(person->specials[special]);
			}
			int hits = 0;  // everything that landed: person->hits is melee alone, person->crits is not
			for (const auto &[key, stats] : person->damage_by)
				hits += stats.count;
			const int own_seconds = Fight_DamageSeconds(*person);
			out.damage.items.push_back(Json_Object({ { "p", who(name) }, { "total", Json_Number((double)dealt) },
				{ "best", Json_Number((double)person->best_damage.amount) }, { "bestAt", Json_Number(NearestSecond(spans, person->best_damage.at)) },
				{ "busy", Json_Number(person->busy_damage) },
				{ "own", Json_Number(own_seconds > 0 ? own_seconds : fight.Seconds()) }, { "hits", Json_Number(hits) },
				{ "crits", Json_Number(person->crits) }, { "missed", Json_Number(person->swings_missed) },
				{ "max", Json_Number(person->max_hit) }, { "maxWith", Json_Text(person->max_hit_with) },
				{ "specials", Json_Text(specials) }, { "by", made_of ? Abilities(person->damage_by, true) : Json_Array() } }));
		}
		if (person->heal_out > 0 || person->overheal_out > 0)
			out.healing.items.push_back(Json_Object({ { "p", who(name) }, { "total", Json_Number((double)person->heal_out) },
				{ "best", Json_Number((double)person->best_healing.amount) }, { "bestAt", Json_Number(NearestSecond(spans, person->best_healing.at)) },
				{ "busy", Json_Number(person->busy_healing) },
				{ "over", Json_Number((double)person->overheal_out) }, { "by", made_of ? Abilities(person->heals_by, false) : Json_Array() } }));
		if (person->taken_melee + person->taken_spell > 0)
		{
			// as in the meter: a rune taking the blow (or INVULNERABLE) isn't avoidance, the hit landed
			int avoided = 0;
			for (int kind = 0; kind < MISS_INVULN; kind++)
				avoided += person->avoided[kind];
			const int swings = avoided + person->hits_taken + person->avoided[MISS_INVULN] + person->avoided[MISS_ABSORB];
			std::vector<std::pair<std::pair<std::string, std::string>, from_records_t::hits_t>> attacks;
			if (made_of)
			{
				const auto &taken = made_of->taken[name];
				attacks.assign(taken.begin(), taken.end());
			}
			std::stable_sort(attacks.begin(), attacks.end(), [] (const auto &a, const auto &b)
				{ return a.second.total > b.second.total; });
			json_t by = Json_Array();
			for (const auto &[what, hits] : attacks)
				by.items.push_back(Json_Array({ Json_Text(what.first), Json_Text(what.second), Json_Number((double)hits.total), Json_Number(hits.count), Json_Number(hits.max) }));
			out.tanking.items.push_back(Json_Object({ { "p", who(name) }, { "best", Json_Number((double)person->worst_taken.amount) },
				{ "bestAt", Json_Number(NearestSecond(spans, person->worst_taken.at)) }, { "melee", Json_Number((double)person->taken_melee) },
				{ "spell", Json_Number((double)person->taken_spell) }, { "hits", Json_Number(person->hits_taken) },
				{ "avoided", Json_Number(avoided) }, { "swings", Json_Number(swings) }, { "healed", Json_Number((double)person->heal_in) },
				{ "deaths", Json_Number(person->deaths) }, { "by", by } }));
		}
	}
	return out;
}
}

std::string FightReport_Data (const fight_report_input_t &input)
{
	spans_t spans = Fight_Spans(input.parts);
	if (spans.empty())
		spans.push_back({ input.fight->start, input.fight->end });
	fight_t fight = *input.fight;  // a copy: best seconds and busy times go in
	Seconds_Measure(*input.store, *input.pets, spans, fight, [] (const std::string &player)
		{ return player; }, &fight);
	from_records_t records;
	ReadRecords(input, spans, &records);
	players_t players(input);

	const tables_t tables = Tables(fight, spans, [&players] (const std::string &name)
		{ return players.Id(name); }, &records);
	json_t groups;  // null = not known
	if (!input.groups.empty())
	{
		// the same rows added up by raid group: best second and busy time are theirs together
		fight_t by_group = RaidGroups_Fold(fight, input.groups);
		Seconds_Measure(*input.store, *input.pets, spans, fight, [&input] (const std::string &player)
			{ return RaidGroups_Name(input.groups, player); }, &by_group);
		std::map<std::string, int> numbers;  // "Group 3" -> 3
		for (const auto &[player, group] : input.groups)
			numbers[RaidGroups_Name(input.groups, player)] = group;
		const tables_t added = Tables(by_group, spans, [&numbers] (const std::string &name)
			{ return Json_Number(numbers[name]); }, nullptr);
		groups = Json_Object({ { "damage", added.damage }, { "healing", added.healing }, { "tanking", added.tanking } });
	}

	json_t fights = Json_Array();
	for (const fight_t *part : input.parts)
		fights.items.push_back(Json_Object({ { "name", Json_Text(part->name) }, { "date", Json_Text(DateText(part->start)) },
			{ "clock", Json_Text(ClockText(part->start)) }, { "start", Json_Number(FightSecond(spans, part->start)) },
			{ "seconds", Json_Number(part->Seconds()) }, { "killed", Json_Bool(part->killed) },
			{ "damage", Json_Number((double)RaidDamage(*part, *input.pets)) } }));

	json_t root = Json_Object({ { "title", Json_Text(fight.name) }, { "date", Json_Text(DateText(fight.start)) },
		{ "clock", Json_Text(ClockText(fight.start)) }, { "zone", Json_Text(input.zone) }, { "you", Json_Text(input.you) },
		{ "seconds", Json_Number(fight.Seconds()) }, { "step", Json_Number(records.step) }, { "deathSeconds", Json_Number(REPORT_DEATH_SECONDS) },
		{ "fights", fights }, { "damage", tables.damage }, { "healing", tables.healing }, { "tanking", tables.tanking },
		{ "groups", groups }, { "byGroup", Json_Bool(input.by_group) },
		{ "damageChart", Chart(records.amounts[CHART_DAMAGE], &players) }, { "healingChart", Chart(records.amounts[CHART_HEALING], &players) },
		{ "tankingChart", Chart(records.amounts[CHART_TAKEN], &players) }, { "casts", Casts(input, spans, &players) },
		{ "deaths", Deaths(input, spans, &players) } });
	root.members.push_back({ "players", players.List() });  // last: everything above adds names to it
	return Json_Write(root);
}

bool FightReport_ExportHtml (const fight_report_input_t &input, const std::string &path, std::string *error)
{
	const std::string data = Json_ForScript(FightReport_Data(input));
	if (!File_WriteAtomic(path, [&] (FILE *out)
			{ fputs(PAGE_TOP, out); fputs(data.c_str(), out); fputs(PAGE_BOTTOM, out); }))
	{
		*error = "can't write " + path;
		return false;
	}
	return true;
}
