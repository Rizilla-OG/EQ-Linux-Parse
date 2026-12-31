// raid_roster.h -- who was in the raid when, from the log's raid lines.
//
// EQ writes "X joined the raid." for each member (and for some of those
// already there when you join), "X has left the raid.", "You have joined the raid.",
// "You were removed from the raid." and "X has gone Linkdead.". From those,
// each person gets spans of time in the raid: leaving and coming back (a
// disconnect, a camp to another character) makes a gap. When you leave the
// raid, everyone's span ends there (the log can't see past it).
//
// EQ drops you from the raid when you camp or go linkdead, and the log goes
// quiet, so no line says so: alerts.cpp adds ROSTER_YOU_AWAY there. If you're
// back in the raid ("You have joined the raid.") within ROSTER_REJOIN_SECONDS
// (a crash or a restart), everyone who was in when you went away is taken as
// still there, from your rejoin on; the time you were gone counts for nobody.
// Longer away (gone for the night) and the raid starts fresh.
//
// EQ doesn't always list everyone already in the raid when you join, so a
// raid roster dump (/outputfile raidlist: RaidRoster_<server>-<date>-<time>.txt
// in the EverQuest folder) fills in whoever the log never saw join.

#pragma once

#include <ctime>
#include <string>
#include <utility>
#include <vector>

enum roster_kind_t
{
	ROSTER_JOIN,  // name joined
	ROSTER_LEAVE,  // name left
	ROSTER_LINKDEAD,  // name went linkdead (still in the raid)
	ROSTER_YOU_OUT,  // you left or were removed: every span ends
	ROSTER_YOU_AWAY,  // you camped, crashed or went linkdead: every span ends, back on a quick rejoin
};

const int ROSTER_REJOIN_SECONDS = 30 * 60;  // back within this: the same raid goes on

struct roster_event_t
{
	time_t when = 0;
	int kind = 0;  // roster_kind_t
	std::string name;  // "" for ROSTER_YOU_OUT and ROSTER_YOU_AWAY
	bool you = false;  // ROSTER_JOIN: "You have joined the raid."
};

struct attendee_t
{
	std::string name;
	std::vector<std::pair<time_t, time_t>> spans;  // in the raid, from..to
	std::vector<time_t> linkdead;
	int seconds = 0;  // all spans added up
	bool still_in = false;  // in the raid when the window (or the log) ends
};

// a line's text after the "[timestamp] " part; false when it's not a raid line.
// `you` is the log's character (for "You have joined the raid.")
bool Roster_ParseLine (const char *text, int len, const std::string &you, time_t when, roster_event_t *out);

// everyone in the raid between from and to (events in time order). Spans
// are cut to the window; one still open ends at `log_end` (or `to`).
// Sorted by first join.
std::vector<attendee_t> Roster_Attendance (const std::vector<roster_event_t> &events, time_t from, time_t to, time_t log_end);

struct raid_member_t
{
	std::string name;
	int group = 0;  // raid group, 0 = in none
};

// a /outputfile raidlist file: its time (from the file name, log clock) and
// members; false when it isn't one
bool Roster_ParseDump (const std::string &file_name, const std::string &text, time_t *when, std::vector<raid_member_t> *members);

// adds a dump to the events (kept in time order): anyone in it the log
// doesn't have in the raid joins at the start of your time in it (never seen
// joining) or at the dump (seen leaving earlier). `you` is the log's character.
void Roster_AddDump (std::vector<roster_event_t> *events, const std::string &you, time_t when, const std::vector<raid_member_t> &members);
