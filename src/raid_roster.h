// raid_roster.h -- who was in the raid when, from the log's raid lines.
//
// EQ writes "X joined the raid." for each member, including everyone already
// there when you join, "X has left the raid.", "You have joined the raid.",
// "You were removed from the raid." and "X has gone Linkdead.". From those,
// each person gets spans of time in the raid: leaving and coming back (a
// disconnect, a camp to another character) makes a gap. When you leave the
// raid, everyone's span ends there (the log can't see past it).

#pragma once

#include <ctime>
#include <string>
#include <utility>
#include <vector>

enum roster_kind_t
{
	ROSTER_JOIN,		// name joined
	ROSTER_LEAVE,		// name left
	ROSTER_LINKDEAD,	// name went linkdead (still in the raid)
	ROSTER_YOU_OUT,		// you left or were removed: every span ends
};

struct roster_event_t
{
	time_t		when = 0;
	int			kind = 0;		// roster_kind_t
	std::string	name;		// "" for ROSTER_YOU_OUT
};

struct attendee_t
{
	std::string	name;
	std::vector<std::pair<time_t, time_t>>	spans;		// in the raid, from..to
	std::vector<time_t>	linkdead;
	int			seconds = 0;		// all spans added up
	bool		still_in = false;	// in the raid when the window (or the log) ends
};

// a line's text after the "[timestamp] " part; false when it's not a raid line.
// `you` is the log's character (for "You have joined the raid.")
bool	Roster_ParseLine (const char *text, int len, const std::string &you, time_t when, roster_event_t *out);

// everyone in the raid between from and to (events in time order). Spans
// are cut to the window; one still open ends at `log_end` (or `to`).
// Sorted by first join.
std::vector<attendee_t>	Roster_Attendance (const std::vector<roster_event_t> &events, time_t from, time_t to, time_t log_end);
