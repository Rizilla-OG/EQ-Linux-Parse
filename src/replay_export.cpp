// replay_export.cpp -- a fight's replay as one web page. See replay_export.h.
//
// The data is compact: every name and spell is listed once and events refer
// to them by number, and each player's amounts are kept only for the
// seconds that had any. The page works the running totals out itself.

#include "replay_export.h"
#include "eq_log.h"
#include "files.h"
#include "json.h"

#include <unordered_map>

namespace
{
json_t Text (const std::string &text)
{
	json_t value;
	value.type = JSON_STRING;
	value.text = text;
	return value;
}

json_t Number (double number)
{
	json_t value;
	value.type = JSON_NUMBER;
	value.number = number;
	return value;
}

json_t Array ()
{
	json_t value;
	value.type = JSON_ARRAY;
	return value;
}

json_t Object ()
{
	json_t value;
	value.type = JSON_OBJECT;
	return value;
}

enum event_kind_t
{
	KIND_HIT,
	KIND_HEAL,
	KIND_DEATH,
	KIND_CAST,
};

bool IsDamage (uint8_t type)
{
	return type == EV_MELEE || type == EV_NUKE || type == EV_DOT || type == EV_DS;
}

// the player page: plain DOM, every log name set with textContent
const char *const PAGE_TOP = R"PAGE(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Fight replay</title>
<style>
body{margin:0;background:#17191e;color:#d8dbe2;font:13px/1.4 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
.wrap{max-width:1100px;margin:0 auto;padding:14px}
h1{font-size:18px;margin:0 0 2px}
.sub{color:#8b909a;margin-bottom:12px}
.bar{display:flex;flex-wrap:wrap;align-items:center;gap:8px;background:#1f2228;border:1px solid #2b2f37;padding:8px}
button{background:#2a3442;color:#d8dbe2;border:0;padding:6px 10px;cursor:pointer;font:inherit;border-radius:3px}
button.on{background:#2d5fa8;color:#fff}
button.play{background:#e8aa40;color:#17191e;font-weight:700;min-width:72px}
select{background:#2a3442;color:#d8dbe2;border:0;padding:5px;font:inherit}
.clock{margin-left:auto;font-variant-numeric:tabular-nums;font-weight:600;color:#fff}
input[type=range]{width:100%;accent-color:#e8aa40;margin:10px 0 2px}
.marks{position:relative;height:14px;margin:0 8px}
.marks button{position:absolute;top:0;width:7px;height:13px;padding:0;margin-left:-3px;border-radius:1px}
.legend{color:#8b909a;font-size:11px;margin:4px 0 10px}
.cols{display:flex;flex-wrap:wrap;gap:12px}
.meter{flex:999 1 520px;min-width:0}
.side{flex:1 1 320px;min-width:0;display:flex;flex-direction:column;gap:10px}
.row{display:grid;grid-template-columns:24px minmax(0,1fr) 70px 64px 30px;align-items:center;padding:1px 4px;font-variant-numeric:tabular-nums}
.head{color:#8b909a;background:#23262d;padding:3px 4px}
.name{position:relative;height:18px}
.name div{position:absolute;left:0;top:0;bottom:0}
.name span{position:relative;padding-left:4px;line-height:18px;white-space:nowrap;color:#fff}
.box{background:#1f2228;border:1px solid #2b2f37;padding:6px 8px}
#feed > div{display:flex;gap:8px;font-size:12px}
.feed .at{color:#6f7580;width:34px;flex:none}
.dim{color:#8b909a;font-size:12px}
.chips span{display:inline-block;font-size:11px;padding:1px 6px;margin:2px;color:#fff;border-radius:2px}
.foot{color:#6f7580;font-size:11px;margin-top:14px}
</style>
</head>
<body>
<div class="wrap">
<h1 id="title"></h1>
<div class="sub" id="sub"></div>
<div class="bar">
<button id="back" aria-label="One second back">&#9664; 1s</button>
<button id="play" class="play">Play</button>
<button id="fwd" aria-label="One second forward">1s &#9654;</button>
<span id="speeds"></span>
<label class="dim" for="mode">Show</label>
<select id="mode"><option value="0">Damage</option><option value="1">Healing</option><option value="2">Damage taken</option><option value="3">Damage by ability</option><option value="4">Healing by spell</option><option value="5">What each did</option><option value="6">Casts</option></select>
<span class="clock" id="clock"></span>
</div>
<label class="dim" for="scrub" style="position:absolute;left:-9999px">Fight time</label>
<input id="scrub" type="range" min="0" step="1">
<div class="marks" id="marks"></div>
<div class="legend"><span style="color:#e8604f">&#9646;</span> a death &nbsp; <span style="color:#b07ae8">&#9646;</span> the mob casting &nbsp; <span style="color:#5fc98a">&#9646;</span> your discipline &nbsp; (click a mark to jump)</div>
<div class="cols">
<div class="meter"><div class="row head" id="head"><span>#</span><span id="what">Damage so far</span><span>Total</span><span>Last 10s</span><span></span></div><div id="rows"></div></div>
<div class="side">
<div class="box feed"><div class="dim">The last 5 seconds, newest first</div><div id="feed"></div></div>
<div class="box"><div class="dim" id="engagedTitle"></div><div class="chips" id="engaged"></div></div>
</div>
</div>
<div class="foot">Made with EQ-Linux-Parse (github.com/Rizilla-OG/EQ-Linux-Parse). Times are whole seconds from the log.</div>
</div>
<script type="application/json" id="data">)PAGE";

const char *const PAGE_BOTTOM = R"PAGE(</script>
<script>
(function () {
	var data = JSON.parse(document.getElementById('data').textContent);
	var last = data.seconds - 1;
	var modeNames = ['Damage', 'Healing', 'Damage taken', 'Damage by ability', 'Healing by spell', 'What each did', 'Casts'];
	var DOING = 5, CASTS = 6;
	// what each did: bits per player per second (1 melee, 2 spell, 4 heal, 8 pet, 16 DoT)
	var actBits = [1, 1, 2, 2, 4, 8, 16];
	var doing = data.players.map(function () { return new Array(data.seconds).fill(0); });
	data.acts.forEach(function (a) { if (a[0] >= 0 && a[0] < data.seconds) doing[a[1]][a[0]] |= actBits[a[2]]; });
	function doingText(player, s) {
		var swings = [], misses = 0, rest = [];
		data.acts.forEach(function (a) {
			if (a[0] !== s || a[1] !== player) return;
			var spell = data.spells[a[3]];
			if (a[2] === 0) {
				var found = swings.find(function (w) { return w.verb === spell; });
				if (found) { found.count++; found.sum += a[4]; } else swings.push({ verb: spell, count: 1, sum: a[4] });
			}
			else if (a[2] === 1) misses++;
			else if (a[2] === 2) rest.push('casts ' + spell);
			else if (a[2] === 3) rest.push(spell + ' ' + a[4]);
			else if (a[2] === 4) rest.push('heals ' + name(a[5]) + ' ' + a[4] + ' (' + spell + ')');
			else if (a[2] === 5) rest.push('pet ' + spell + ' ' + a[4]);
			else if (a[2] === 6) rest.push(spell + ' ticks ' + a[4]);
		});
		var parts = swings.map(function (w) { return w.verb + (w.count > 1 ? ' x' + w.count : '') + ' ' + w.sum; });
		if (misses) parts.push(misses + (misses > 1 ? ' misses' : ' miss'));
		return parts.concat(rest).join(', ');
	}
	// Casts: who cast what and when, up to this second. Players whose casting
	// the log doesn't show get the spells of theirs that landed instead.
	function drawCasts(s) {
		var list = el('rows'); list.textContent = '';
		var casts = data.players.map(function () { return []; }), landed = data.players.map(function () { return []; });
		data.acts.forEach(function (a) {
			if (a[0] > s) return;
			var spell = data.spells[a[3]];
			if (a[2] === 2) casts[a[1]].push([a[0], spell]);
			else if (a[2] === 3 || a[2] === 4) {
				var l = landed[a[1]], prev = l[l.length - 1];
				if (!prev || prev[0] !== a[0] || prev[1] !== spell) l.push([a[0], spell]);
			}
		});
		var order = [];
		data.players.forEach(function (p, i) { if (!casts[i].length) casts[i] = landed[i]; if (casts[i].length) order.push(i); });
		order.sort(function (a, b) {
			var d = casts[b][casts[b].length - 1][0] - casts[a][casts[a].length - 1][0];
			return d || (data.players[a].name < data.players[b].name ? -1 : 1);
		});
		add(list, 'div', order.length + ' casting so far; hover a tick for the spell, newest spells on the right', 'font-size:12px;color:#8b909a;padding:2px 4px 6px');
		order.forEach(function (i) {
			var p = data.players[i], mine = casts[i];
			var row = add(list, 'div', undefined, 'display:grid;grid-template-columns:100px 184px minmax(0,1fr);align-items:center;gap:6px;padding:1px 4px;font-size:13px');
			add(row, 'span', p.name, 'color:' + p.color + ';filter:brightness(1.4)' + (p.name === data.you ? ';font-weight:600' : ''));
			var lane = add(row, 'span', undefined, 'position:relative;height:15px;background:#282c34');
			mine.forEach(function (c) {
				var tick = add(lane, 'span', undefined, 'position:absolute;top:2px;bottom:2px;width:2px;left:' + (100 * c[0] / Math.max(1, last)) + '%;background:' + (s - c[0] < 2 ? '#ffd889' : '#5a9be8'));
				tick.title = clock(c[0]) + '  ' + c[1];
			});
			add(lane, 'span', undefined, 'position:absolute;top:0;bottom:0;width:1px;left:' + (100 * s / Math.max(1, last)) + '%;background:#e8aa40');
			var latest = mine.slice(-6).reverse().map(function (c) { var ago = s - c[0]; return c[1] + (ago === 0 ? ' (now)' : ' (' + ago + 's)'); }).join(',  ');
			add(row, 'span', latest, 'white-space:nowrap;overflow:hidden;text-overflow:ellipsis' + (s - mine[mine.length - 1][0] < 2 ? ';color:#ffd889' : ''));
		});
	}
	function drawDoing(s) {
		var list = el('rows'); list.textContent = '';
		var key = add(list, 'div', undefined, 'font-size:12px;padding:2px 4px 6px');
		add(key, 'span', 'melee  ', 'color:#e0894a'); add(key, 'span', 'spell  ', 'color:#5a9be8');
		add(key, 'span', 'heal  ', 'color:#6fd07a'); add(key, 'span', 'DoT ticking  ', 'color:#5a9be8;opacity:.5');
		add(key, 'span', 'the last 20 s, now at the right', 'color:#8b909a');
		var order = data.players.map(function (p, i) { return i; }).sort(function (a, b) { return data.players[a].name < data.players[b].name ? -1 : 1; });
		order.forEach(function (i) {
			var p = data.players[i];
			var row = add(list, 'div', undefined, 'display:grid;grid-template-columns:110px 124px minmax(0,1fr);align-items:center;gap:6px;padding:1px 4px;font-size:13px');
			add(row, 'span', p.name, 'color:' + p.color + ';filter:brightness(1.4)' + (p.name === data.you ? ';font-weight:600' : ''));
			var strip = add(row, 'span', undefined, 'display:flex;gap:1px;height:15px');
			for (var back = 0; back < 20; back++) {
				var at = s - 19 + back, bits = at >= 0 && at < data.seconds ? doing[i][at] : 0;
				var c = add(strip, 'span', undefined, 'display:flex;flex-direction:column;gap:1px;width:5px;background:#282c34');
				[[1, '#e0894a'], [2, '#5a9be8'], [4, '#6fd07a']].forEach(function (band) {
					var on = bits & band[0], dot = band[0] === 2 && !on && (bits & 16);
					add(c, 'span', undefined, 'flex:1;background:' + (on ? band[1] : dot ? 'rgba(90,155,232,.45)' : 'transparent'));
				});
			}
			var text = doingText(i, s);
			if (!text) {
				var idle = 0;
				while (s - idle >= 0 && !(doing[i][s - idle] & 7)) idle++;
				add(row, 'span', s - idle < 0 ? 'no action yet' : 'no action (' + idle + ' s)', 'color:#8b909a');
			}
			else add(row, 'span', text);
		});
	}
	// running totals per mode, player and second, from the per-second amounts
	var totals = data.amounts.map(function (players) {
		return players.map(function (pairs) {
			var running = new Array(data.seconds).fill(0);
			pairs.forEach(function (p) { if (p[0] >= 0 && p[0] < data.seconds) running[p[0]] += p[1]; });
			for (var s = 1; s < data.seconds; s++) running[s] += running[s - 1];
			return running;
		});
	});
	var t = last, playing = false, speed = 1, mode = 0, lastTick = 0;
	function el(id) { return document.getElementById(id); }
	function clock(s) { s = Math.floor(s); return Math.floor(s / 60) + ':' + String(s % 60).padStart(2, '0'); }
	function fmt(v) { return v >= 1000000 ? (v / 1000000).toFixed(2) + 'M' : v >= 1000 ? (v / 1000).toFixed(1) + 'k' : String(Math.round(v)); }
	function total(m, p, s) { s = Math.max(0, Math.min(last, Math.floor(s))); return s < 0 ? 0 : totals[m][p][s]; }
	function name(i) { return i >= 0 ? data.names[i] : '?'; }
	function add(parent, tag, text, style) {
		var node = document.createElement(tag);
		if (text !== undefined) node.textContent = text;
		if (style) node.setAttribute('style', style);
		parent.appendChild(node);
		return node;
	}
	el('title').textContent = data.fight;
	el('sub').textContent = data.when + '  ·  ' + clock(last) + ' long';
	el('scrub').max = last;
	[1, 2, 5, 10].forEach(function (x) {
		var b = add(el('speeds'), 'button', x + '×');
		b.onclick = function () { speed = x; draw(); };
		b.dataset.speed = x;
	});
	data.marks.forEach(function (m) {
		var b = add(el('marks'), 'button');
		b.style.left = (100 * m[0] / Math.max(1, last)) + '%';
		b.style.background = m[1] === 0 ? '#e8604f' : m[1] === 2 ? '#5fc98a' : '#b07ae8';
		b.title = clock(m[0]) + '  ' + m[2];
		b.setAttribute('aria-label', b.title);
		b.onclick = function () { t = m[0]; playing = false; draw(); };
	});
	el('back').onclick = function () { t = Math.max(0, Math.floor(t) - 1); playing = false; draw(); };
	el('fwd').onclick = function () { t = Math.min(last, Math.floor(t) + 1); playing = false; draw(); };
	el('play').onclick = function () {
		if (!playing && t >= last) t = 0;
		playing = !playing; lastTick = performance.now(); draw();
		if (playing) requestAnimationFrame(tick);
	};
	el('scrub').oninput = function () { t = Number(this.value); playing = false; draw(); };
	el('mode').onchange = function () { mode = Number(this.value); draw(); };
	function tick(now) {
		if (!playing) return;
		t += (now - lastTick) / 1000 * speed; lastTick = now;
		if (t >= last) { t = last; playing = false; }
		draw();
		if (playing) requestAnimationFrame(tick);
	}
	function draw() {
		var s = Math.floor(t);
		el('clock').textContent = clock(t) + ' / ' + clock(last);
		el('play').textContent = playing ? 'Pause' : 'Play';
		el('scrub').value = s;
		el('what').textContent = modeNames[mode] + ' so far';
		Array.prototype.forEach.call(el('speeds').children, function (b) { b.className = Number(b.dataset.speed) === speed ? 'on' : ''; });
		// the meter, and places 10 s ago for the arrows
		el('head').style.display = mode >= DOING ? 'none' : '';
		if (mode === DOING) drawDoing(s);
		if (mode === CASTS) drawCasts(s);
		if (mode < DOING) {
		// rows: players, or in a by-spell mode [player, spell] pairs
		var bySpell = data.spellRows[mode].length > 0;
		var rows = (bySpell ? data.spellRows[mode] : data.players).map(function (p, i) { return { i: i, now: total(mode, i, s), then: s >= 10 ? total(mode, i, s - 10) : 0 }; })
			.filter(function (r) { return r.now > 0; });
		var before = rows.slice().sort(function (a, b) { return b.then - a.then; }).map(function (r) { return r.i; });
		rows.sort(function (a, b) { return b.now - a.now; });
		var top = rows.length ? Math.max(1, rows[0].now) : 1;
		var list = el('rows'); list.textContent = '';
		rows.forEach(function (r, place) {
			var p = data.players[bySpell ? data.spellRows[mode][r.i][0] : r.i];
			var row = add(list, 'div'); row.className = 'row';
			add(row, 'span', String(place + 1), 'color:#8b909a');
			var cell = add(row, 'div'); cell.className = 'name';
			add(cell, 'div', undefined, 'width:' + (100 * r.now / top) + '%;background:' + p.color +
				(p.name === data.you ? ';outline:2px solid #e8aa40;outline-offset:-2px' : ''));
			var label = add(cell, 'span', bySpell ? data.spellRows[mode][r.i][1] + '  ' : (p.tag ? p.tag + '  ' : '') + p.name, p.name === data.you ? 'color:#ffd889' : '');
			if (bySpell) add(label, 'span', p.name, 'opacity:.65');
			add(row, 'span', fmt(r.now));
			add(row, 'span', fmt((r.now - r.then) / 10));
			var moved = before.indexOf(r.i) - place;
			add(row, 'span', moved > 0 ? '+' + moved : moved < 0 ? String(moved) : '', 'font-size:11px;color:' + (moved > 0 ? '#5fd36a' : '#e8604f'));
		});
		}
		// the last 5 seconds, newest first, and who was engaged (6 s)
		var feed = el('feed'); feed.textContent = '';
		var shown = 0, engaged = {};
		for (var k = data.events.length - 1; k >= 0; k--) {
			var e = data.events[k];
			if (e[0] > s) continue;
			if (e[0] <= s - 6) break;
			if ((e[1] === 0 || e[1] === 1) && e[2] >= 0) engaged[name(e[2])] = true;
			if (e[0] <= s - 5 || shown >= 16) continue;
			var line = add(feed, 'div');
			add(line, 'span', clock(e[0])).className = 'at';
			var text, color = '#d8dbe2';
			if (e[1] === 2) { text = name(e[3]) + ' died' + (e[2] >= 0 ? '  (' + name(e[2]) + ')' : ''); color = '#ff7a66'; }
			else if (e[1] === 3) { text = name(e[2]) + ' begins casting ' + data.spells[e[4]]; color = '#c79cf2'; }
			else if (e[1] === 1) { text = name(e[2]) + ' heals ' + name(e[3]) + '  ' + data.spells[e[4]] + '  ' + e[5]; color = '#7fe08a'; }
			else text = name(e[2]) + ' → ' + name(e[3]) + '  ' + data.spells[e[4]] + '  ' + e[5];
			add(line, 'span', text, 'color:' + color);
			shown++;
		}
		var people = Object.keys(engaged).filter(function (n) { return data.players.some(function (p) { return p.name === n; }); });
		el('engagedTitle').textContent = 'Engaged in the last 6 s (' + people.length + ')';
		var chips = el('engaged'); chips.textContent = '';
		people.sort().forEach(function (n) {
			var p = data.players.filter(function (x) { return x.name === n; })[0];
			add(chips, 'span', (p.tag ? p.tag + ' ' : '') + n, 'background:' + p.color);
		});
	}
	draw();
})();
</script>
</body>
</html>
)PAGE";
}

std::string Replay_ExportData (const replay_t &replay, const record_store_t &store, const replay_look_t &look)
{
	json_t root = Object();
	auto set = [&] (const char *key, json_t value)
	{ root.members.push_back({ key, value }); };
	set("fight", Text(replay.fight));
	set("when", Text(look.when));
	set("you", Text(look.you));
	set("seconds", Number(replay.seconds));

	json_t players = Array();
	for (size_t i = 0; i < replay.players.size(); i++)
	{
		json_t player = Object();
		player.members = { { "name", Text(replay.players[i]) },
			{ "tag", Text(i < look.tags.size() ? look.tags[i] : "") },
			{ "color", Text(i < look.colors.size() ? look.colors[i] : "#465a82") } };
		players.items.push_back(player);
	}
	set("players", players);

	// per mode, per player: [second, amount] for the seconds that had any
	json_t amounts = Array();
	for (int mode = 0; mode < NUM_REPLAY_MODES; mode++)
	{
		json_t by_player = Array();
		for (const std::vector<int64_t> &running : replay.totals[mode])
		{
			json_t pairs = Array();
			for (int second = 0; second < replay.seconds; second++)
			{
				int64_t landed = running[second] - (second ? running[second - 1] : 0);
				if (landed == 0)
					continue;
				json_t pair = Array();
				pair.items = { Number(second), Number((double)landed) };
				pairs.items.push_back(pair);
			}
			by_player.items.push_back(pairs);
		}
		amounts.items.push_back(by_player);
	}
	set("amounts", amounts);

	// per mode: the by-spell rows as [player, spell] (empty for player modes)
	json_t spell_rows = Array();
	for (int mode = 0; mode < NUM_REPLAY_MODES; mode++)
	{
		json_t rows = Array();
		for (const replay_spell_row_t &row : replay.spell_rows[mode])
		{
			json_t pair = Array();
			pair.items = { Number(row.player), Text(row.spell) };
			rows.items.push_back(pair);
		}
		spell_rows.items.push_back(rows);
	}
	set("spellRows", spell_rows);

	// events: [second, kind, source, target, spell, amount], names and spells by number
	std::vector<std::string> names, spells;
	std::unordered_map<std::string, int> name_index, spell_index;
	auto index_of = [] (const std::string &text, std::vector<std::string> &list, std::unordered_map<std::string, int> &index)
	{
		auto found = index.find(text);
		if (found != index.end())
			return found->second;
		index[text] = (int)list.size();
		list.push_back(text);
		return (int)list.size() - 1;
	};
	json_t events = Array();
	for (const replay_event_t &event : replay.events)
	{
		if (event.record >= store.events.size())
			continue;
		const event_record_t &record = store.events[event.record];
		int kind = record.type == EV_HEAL ? KIND_HEAL : record.type == EV_DEATH ? KIND_DEATH
													: record.type == EV_CAST    ? KIND_CAST
																				: KIND_HIT;
		if (kind == KIND_HIT && !IsDamage(record.type))
			continue;
		json_t row = Array();
		row.items = { Number(event.second), Number(kind),
			Number(record.source ? index_of(store.Name(record.source), names, name_index) : -1),
			Number(record.target ? index_of(store.Name(record.target), names, name_index) : -1),
			Number(index_of(record.spell ? store.Name(record.spell) : "", spells, spell_index)),
			Number(record.amount) };
		events.items.push_back(row);
	}
	// what each player did: [second, player, kind (replay_act_kind_t), spell, amount, target]
	json_t acts = Array();
	for (const replay_act_t &act : replay.acts)
	{
		if (act.record >= store.events.size())
			continue;
		const event_record_t &record = store.events[act.record];
		json_t row = Array();
		row.items = { Number(act.second), Number(act.player), Number(act.kind),
			Number(index_of(record.spell ? store.Name(record.spell) : "?", spells, spell_index)),
			Number(record.amount),
			Number(record.target ? index_of(store.Name(record.target), names, name_index) : -1) };
		acts.items.push_back(row);
	}
	set("acts", acts);
	json_t name_list = Array(), spell_list = Array();
	for (const std::string &name : names)
		name_list.items.push_back(Text(name));
	for (const std::string &spell : spells)
		spell_list.items.push_back(Text(spell));
	set("names", name_list);
	set("spells", spell_list);
	set("events", events);

	json_t marks = Array();
	for (const replay_mark_entry_t &mark : replay.marks)
	{
		json_t row = Array();
		row.items = { Number(mark.second), Number(mark.kind), Text(mark.label) };
		marks.items.push_back(row);
	}
	set("marks", marks);
	return Json_Write(root);
}

bool Replay_ExportHtml (const replay_t &replay, const record_store_t &store, const replay_look_t &look,
	const std::string &path, std::string *error)
{
	std::string data = Replay_ExportData(replay, store, look);
	// inside a <script> element "</" could end it early: "<\/" means the same in JSON
	std::string safe;
	safe.reserve(data.size());
	for (size_t i = 0; i < data.size(); i++)
	{
		if (data[i] == '<' && i + 1 < data.size() && data[i + 1] == '/')
			safe += "<\\";
		else
			safe += data[i];
	}
	if (!File_WriteAtomic(path, [&] (FILE *out)
			{ fputs(PAGE_TOP, out); fputs(safe.c_str(), out); fputs(PAGE_BOTTOM, out); }))
	{
		*error = "can't write " + path;
		return false;
	}
	return true;
}
