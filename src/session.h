// session.h -- one open log file, read once and then followed live.
//
// Session_Open reads the file (its last SESSION_BACKLOG_BYTES, 128 MB, when bigger)
// into fights, then Session_Poll picks up whatever EverQuest has appended
// since. Half-written lines wait until their newline shows up. When the file
// shrinks (log cleared or replaced) it is read again from the top.
//
// Pet owners are loaded from and saved to pets.txt as they are learned.

#pragma once

#include "fight.h"

#include <cstdio>
#include <string>
#include <vector>

#define SESSION_BACKLOG_BYTES	(128ll * 1024 * 1024)

struct session_t
{
	std::string	path;
	std::string	pets_path;
	FILE		*file;
	long long	offset;			// bytes consumed so far
	std::string	partial;		// tail of a line still being written

	fight_log_t	log;
	size_t		pets_saved;		// pets in pets.txt, so we only save when it grows

	time_t		last_log_time;	// stamp of the newest line read
	uint64_t	last_line_ms;	// SDL ticks when that line arrived, to age the live fight
	long long	lines;
	int			version;		// bumps whenever fights change, so views know to refresh
	int			opens;			// bumps on every Session_Open: fight indexes start over

	// called for every stamped line read, with the line already parsed;
	// live is false for the backlog read when the file opens (triggers only
	// fire on live lines)
	void		(*on_new_line) (const char *line, int len, bool live, const log_event_t *event, void *user);
	void		*on_new_line_user;
	bool		reading_backlog;

	// boxing: characters whose own logs are merged in (Session_FeedBoxLine).
	// Live lines in this log about them are left to their logs, so nothing
	// counts twice.
	std::vector<std::string>	boxed;
};

// false (and the open log untouched) when path can't be opened
bool	Session_Open (session_t *session, const char *path, const char *pets_path);
void	Session_Close (session_t *session);

// reads new lines; returns true when anything changed. now_ms is SDL_GetTicks().
bool	Session_Poll (session_t *session, uint64_t now_ms);
bool	Session_Shrank (const session_t *session);
// the last "You have entered <zone>." line before offset (up to 64 MB back)
bool	Session_FindZoneBefore (FILE *file, long long offset, std::string *line);

// a line from a boxed character's log: what they did, and what was done to
// them (unless one of yours did it, which that log has), goes into the fights
void	Session_FeedBoxLine (session_t *session, const std::string &box, const char *line, int len);
// should this log's own event go to the fights? (no when a boxed log has it)
bool	Session_MineToCount (const session_t *session, const log_event_t &event);		// the log is now shorter than what was read (cleared, archived)

// newest eqlog_*.txt under EverQuest's Logs folder in the usual Steam spots, "" if none
std::string	Session_FindLiveLog ();
