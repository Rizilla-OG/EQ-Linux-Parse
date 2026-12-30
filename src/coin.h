// coin.h -- the coin you got, from the log.
//
// "You receive 12 platinum, 3 gold and 4 copper as your split." comes with
// each kill that carried coin while you share it (group or raid), and "...
// from the corpse." when you loot it yourself. The split line doesn't say
// which mob paid. EverQuest prints it just before the mob's death line, in
// the same second, so the next mob to die is the one; now and then the
// death comes first, or isn't in the log at all.
//
// What a merchant pays ("... from Fennick Coppervein for the Fish Scales(s).")
// isn't counted, nor what others looted.

#pragma once

#include <ctime>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct coin_gain_t
{
	time_t when = 0;
	int64_t copper = 0;  // all of it, in copper: 1 platinum = 10 gold = 100 silver = 1000 copper
	bool split = false;  // your share; else looted off a corpse
	std::string mob;  // who died for it ("" = the log doesn't show)
};

struct coin_log_t
{
	std::vector<coin_gain_t> gains;  // in log order
	std::vector<size_t> waiting;  // splits whose mob's death line may still come, oldest first
	std::string last_dead;  // the last mob that died with no split of its own yet
	time_t last_dead_at = 0;
};

// coin in the line (its text after the "[stamp] "), in copper; 0 = not coin you got off a mob
int64_t Coin_Parse (const char *body, int len, bool *split);

void Coin_Line (coin_log_t *log, const char *body, int len, time_t when);  // every line
void Coin_MobDied (coin_log_t *log, const std::string &mob, time_t when);  // every mob's death

struct coin_total_t
{
	std::string name;
	int64_t copper = 0;
	int count = 0;  // times it paid
	int64_t best = 0;
	time_t last = 0;
};

// gains since `from`, added up under the name `name_of` gives each; biggest total first
std::vector<coin_total_t> Coin_Group (const coin_log_t &log, time_t from,
	const std::function<std::string(const coin_gain_t &gain)> &name_of);
coin_total_t Coin_Total (const coin_log_t &log, time_t from);

// "1,234p 5g", "3g 4s", "7c": the biggest coin and the one below it
std::string Coin_Text (int64_t copper);
