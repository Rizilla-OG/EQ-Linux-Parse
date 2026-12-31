// share.cpp -- turns a fight into text to paste elsewhere.
//
// Share_ChatLine: one line short enough for EQ chat, e.g.
//   Xerkizh The Creator 9:35 | 1.06M dmg @1.8k dps | 1. Marrow 100.5k@175 9% | 2. ...
// Players are added best first until the next one would go past the limit.
// Only plain ASCII goes in: EQ chat drops or mangles anything else.
//
// Share_Table: every player and column, tab separated with a header row,
// which pastes straight into a spreadsheet.

#include "app.h"

#include <cstdio>
#include <numeric>

namespace
{
const char *const mode_words[NUM_MODES] = { "dmg", "healed", "taken" };
const char *const rate_words[NUM_MODES] = { "dps", "hps", "dtps" };

void Clock (int seconds, char *buf, int size)
{
	snprintf(buf, size, "%d:%02d", seconds / 60, seconds % 60);
}

// drops anything EQ chat can't show
std::string Ascii (const std::string &s)
{
	std::string out;
	for (char c : s)
	{
		if ((unsigned char)c >= 32 && (unsigned char)c < 127)
			out += c;
	}
	return out;
}
}

// fills {codes} in a share format from values; unknown codes stay as written
std::string Fill (const std::string &format, const std::vector<std::pair<const char *, std::string>> &values)
{
	std::string out;
	for (size_t at = 0; at < format.size();)
	{
		size_t close = format[at] == '{' ? format.find('}', at) : std::string::npos;
		if (close != std::string::npos)
		{
			std::string code = format.substr(at + 1, close - at - 1);
			bool found = false;
			for (auto &[name, value] : values)
			{
				if (code == name)
				{
					out += value;
					found = true;
					break;
				}
			}
			if (found)
			{
				at = close + 1;
				continue;
			}
		}
		out += format[at++];
	}
	return out;
}

std::string Share_ChatLine (const fight_t &fight, meter_mode_t mode, int max_chars)
{
	std::vector<meter_row_t> rows;
	Meter_Rows(fight, mode, &rows);

	int64_t total = std::accumulate(rows.begin(), rows.end(), int64_t(0),
		[] (int64_t sum, const meter_row_t &row)
		{ return sum + row.total; });

	char clock[16];
	Clock(fight.Seconds(), clock, sizeof(clock));
	std::string head = Fill(cfg.share_head, {
												{ "fight", fight.name + (fight.killed ? " (killed)" : "") },
												{ "name", fight.name },
												{ "killed", fight.killed ? "killed" : "" },
												{ "time", clock },
												{ "total", Fmt_Num((double)total) },
												{ "what", mode_words[mode] },
												{ "rate", Fmt_Num((double)total / fight.Seconds()) },
												{ "per", rate_words[mode] },
												{ "players", std::to_string(rows.size()) },
											});

	std::string line = Ascii(head);
	for (int i = 0; i < (int)rows.size() && i < cfg.share_top; i++)
	{
		const meter_row_t &row = rows[i];
		char percent[16];
		snprintf(percent, sizeof(percent), "%.0f", row.share * 100);
		std::string piece = Ascii(cfg.share_between + Fill(cfg.share_player, {
																				 { "n", std::to_string(i + 1) },
																				 { "name", row.name },
																				 { "class", Class_Short(Class_Of(row.name)) },
																				 { "total", Fmt_Num((double)row.total) },
																				 { "dps", Fmt_Num(row.per_second) },
																				 { "rate", Fmt_Num(row.per_second) },
																				 { "pct", percent },
																			 }));
		if ((int)(line.size() + piece.size()) > max_chars)
			break;
		line += piece;
	}
	return line;
}

std::string Share_Table (const fight_t &fight, meter_mode_t mode, bool seconds)
{
	std::vector<meter_row_t> rows;
	Meter_Rows(fight, mode, &rows);

	char clock[16];
	Clock(fight.Seconds(), clock, sizeof(clock));
	std::string out = fight.name + "\t" + clock + "\n";

	static const char *const headers[NUM_MODES] = {
		"Rank\tName\tDamage\tDPS\tSDPS\tPercent\tMelee\tNuke\tDoT\tDamage shield\tCrits\tMax hit\tMax hit with",
		"Rank\tName\tHealed\tHPS\tPercent\tOverheal\tHealed in",
		"Rank\tName\tTaken\tTaken per sec\tPercent\tMelee taken\tSpell taken\tHits taken\tMisses\tParries\tDodges\tRipostes\tBlocks\tDeaths",
	};
	// after the others: spreadsheets made for the older columns keep working
	static const char *const second_headers[NUM_MODES] = { "\tBest second\tBusy seconds", "\tBest second\tBusy seconds", "\tWorst second" };
	out += headers[mode];
	if (seconds)
		out += second_headers[mode];
	out += "\n";

	char buf[512];
	for (int i = 0; i < (int)rows.size(); i++)
	{
		const meter_row_t &row = rows[i];
		const combatant_t &person = fight.people.at(row.name);
		switch (mode)
		{
		case MODE_DAMAGE:
			snprintf(buf, sizeof(buf), "%d\t%s\t%lld\t%.0f\t%.0f\t%.1f\t%lld\t%lld\t%lld\t%lld\t%d\t%d\t%s", i + 1, row.name.c_str(),
				(long long)row.total, row.own_per_second, row.per_second, row.share * 100, (long long)person.dmg_melee, (long long)person.dmg_nuke,
				(long long)person.dmg_dot, (long long)person.dmg_ds, person.crits, person.max_hit, person.max_hit_with.c_str());
			break;
		case MODE_HEALING:
			snprintf(buf, sizeof(buf), "%d\t%s\t%lld\t%.0f\t%.1f\t%lld\t%lld", i + 1, row.name.c_str(), (long long)row.total,
				row.per_second, row.share * 100, (long long)person.overheal_out, (long long)person.heal_in);
			break;
		default:
			snprintf(buf, sizeof(buf), "%d\t%s\t%lld\t%.0f\t%.1f\t%lld\t%lld\t%d\t%d\t%d\t%d\t%d\t%d\t%d", i + 1, row.name.c_str(),
				(long long)row.total, row.per_second, row.share * 100, (long long)person.taken_melee, (long long)person.taken_spell,
				person.hits_taken, person.avoided[MISS_MISS], person.avoided[MISS_PARRY], person.avoided[MISS_DODGE], person.avoided[MISS_RIPOSTE],
				person.avoided[MISS_BLOCK], person.deaths);
			break;
		}
		out += buf;
		if (seconds)
		{
			if (mode == MODE_TANKING)
				out += "\t" + std::to_string(person.worst_taken.amount);
			else
				out += "\t" + std::to_string(mode == MODE_DAMAGE ? person.best_damage.amount : person.best_healing.amount) + "\t" + std::to_string(mode == MODE_DAMAGE ? person.busy_damage : person.busy_healing);
		}
		out += "\n";
	}
	return out;
}
