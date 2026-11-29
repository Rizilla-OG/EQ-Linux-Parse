// exp_track.h -- experience and AA rates from the log.
//
// EverQuest logs a line for every kill that gives experience ("You gain party
// experience (with a bonus)!"), with how much only now and then ("... (0.12%)"),
// and one for every ability point ("You have gained an ability point!  You now
// have 2 ability points."). From those: gains and AA points an hour, the
// percent gained where shown, and when the next AA should come at this pace.
//
// A session starts after SESSION_GAP seconds of no log lines (time away), or
// when reset by hand. Times are log times.

#pragma once

#include <ctime>
#include <vector>

const int	SESSION_GAP = 30 * 60;

enum exp_kind_t
{
	EXP_GAIN,		// a kill that gave experience (solo, party or raid)
	EXP_AA,			// an ability point
	EXP_LEVEL,		// a level gained
};

struct exp_event_t
{
	time_t	when;
	int		kind;			// exp_kind_t
	float	percent;		// EXP_GAIN: the "(0.12%)" when shown, else -1
};

struct exp_tracker_t
{
	std::vector<exp_event_t>	events;			// this session's
	time_t						session_start = 0;
	time_t						last_line = 0;
	int							aa_banked = -1;	// "You now have N ability points", -1 = not seen
};

struct exp_stats_t
{
	double	hours;				// session length so far
	int		gains;
	double	percent;			// summed from the gains that showed one
	int		percent_shown;		// how many gains showed one
	int		aa;
	int		levels;
	double	gains_per_hour, aa_per_hour;
	double	minutes_per_aa;		// average gap between AA points, 0 = fewer than 2
	long	next_aa_in;			// seconds until the next AA at that pace (may be < 0), when minutes_per_aa > 0
	bool	away;				// no log lines for SESSION_GAP: the session stopped at the last line
};

// every log line (body after the "[stamp] "), at its time
void	Exp_Line (exp_tracker_t *tracker, const char *body, int len, time_t when);
void	Exp_Reset (exp_tracker_t *tracker, time_t now);
exp_stats_t	Exp_Stats (const exp_tracker_t &tracker, time_t now);
