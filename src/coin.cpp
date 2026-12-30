// coin.cpp -- see coin.h.

#include "coin.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <string_view>
#include <utility>

namespace
{
const time_t DEATH_LATE = 1;  // the mob's death line comes within a second of the split
}

int64_t Coin_Parse (const char *body, int len, bool *split)
{
	static const std::string_view start = "You receive ";
	std::string_view text(body, len);
	while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
		text.remove_suffix(1);
	if (text.substr(0, start.size()) != start)
		return 0;
	// the amounts end where it says how you got them; "as your split (with a lucky bonus)." too
	size_t end = text.find(" as your split");
	*split = end != std::string_view::npos;
	if (!*split)
		end = text.find(" from the corpse");
	if (end == std::string_view::npos)
		return 0;

	// "12 platinum, 3 gold and 4 copper"
	static const std::pair<std::string_view, int> coins[] = { { "platinum", 1000 }, { "gold", 100 }, { "silver", 10 }, { "copper", 1 } };
	int64_t total = 0, amount = -1;
	for (size_t at = start.size(); at < end;)
	{
		size_t stop = std::min(end, text.find_first_of(" ,", at));
		std::string_view word = text.substr(at, stop - at);
		at = stop + 1;
		if (word.empty() || word == "and")
			continue;
		if (std::all_of(word.begin(), word.end(), [] (unsigned char ch)
				{ return isdigit(ch); }))
		{
			if (word.size() > 12)
				return 0;
			amount = std::stoll(std::string(word));
			continue;
		}
		auto coin = std::find_if(std::begin(coins), std::end(coins), [&] (const auto &known)
			{ return known.first == word; });
		if (coin == std::end(coins) || amount < 0)
			return 0;  // not coin after all
		total += amount * coin->second;
		amount = -1;
	}
	return total;
}

void Coin_Line (coin_log_t *log, const char *body, int len, time_t when)
{
	bool split = false;
	const int64_t copper = Coin_Parse(body, len, &split);
	if (copper <= 0)
		return;
	coin_gain_t gain;
	gain.when = when;
	gain.copper = copper;
	gain.split = split;
	if (split)
	{
		// a mob that died this very second will do, until one dies after the split
		if (log->last_dead_at == when)
			gain.mob = log->last_dead;
		log->waiting.push_back(log->gains.size());
	}
	log->gains.push_back(gain);
}

void Coin_MobDied (coin_log_t *log, const std::string &mob, time_t when)
{
	while (!log->waiting.empty())
	{
		coin_gain_t &gain = log->gains[log->waiting.front()];
		log->waiting.erase(log->waiting.begin());
		if (when < gain.when || when - gain.when > DEATH_LATE)
			continue;  // its death never showed
		gain.mob = mob;
		return;
	}
	log->last_dead = mob;
	log->last_dead_at = when;
}

std::vector<coin_total_t> Coin_Group (const coin_log_t &log, time_t from,
	const std::function<std::string(const coin_gain_t &gain)> &name_of)
{
	std::map<std::string, coin_total_t> groups;
	for (const coin_gain_t &gain : log.gains)
	{
		if (gain.when < from)
			continue;
		const std::string name = name_of(gain);
		coin_total_t &total = groups[name];
		total.name = name;
		total.copper += gain.copper;
		total.count++;
		total.best = std::max(total.best, gain.copper);
		total.last = std::max(total.last, gain.when);
	}
	std::vector<coin_total_t> list;
	for (const auto &[name, total] : groups)
		list.push_back(total);
	std::stable_sort(list.begin(), list.end(), [] (const coin_total_t &a, const coin_total_t &b)
		{ return a.copper > b.copper; });
	return list;
}

coin_total_t Coin_Total (const coin_log_t &log, time_t from)
{
	const std::vector<coin_total_t> all = Coin_Group(log, from, [] (const coin_gain_t &)
		{ return std::string(); });
	return all.empty() ? coin_total_t() : all[0];
}

std::string Coin_Text (int64_t copper)
{
	const int64_t parts[] = { copper / 1000, copper / 100 % 10, copper / 10 % 10, copper % 10 };
	static const char letters[] = "pgsc";
	int first = 0;
	while (first < 3 && !parts[first])
		first++;
	std::string text = std::to_string(parts[first]);
	for (int at = (int)text.size() - 3; at > 0; at -= 3)
		text.insert(at, ",");
	text += letters[first];
	if (first < 3 && parts[first + 1])
		text += " " + std::to_string(parts[first + 1]) + letters[first + 1];
	return text;
}
