// session.cpp -- reads and follows one log file, see session.h.

#include "session.h"

#include <algorithm>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

namespace
{
void FeedLine (session_t *session, const char *line, int len)
{
	// parsed once here; the hook (triggers, buffs, classes...) shares it
	log_event_t	event;
	if (!Log_ParseLine(line, len, &event))
		return;
	if (session->on_new_line)
		session->on_new_line(line, len, !session->reading_backlog, &event, session->on_new_line_user);

	session->lines++;
	session->last_log_time = event.when;
	if (Session_MineToCount(session, event))
		Fight_Feed(&session->log, &event);
}

bool IsBoxed (const session_t *session, const char *name)
{
	for (const std::string &box : session->boxed)
	{
		if (box == name)
			return true;
	}
	return false;
}

void SavePetsIfGrown (session_t *session)
{
	if (session->log.pets.size() == session->pets_saved || session->pets_path.empty())
		return;
	std::error_code	ec;
	fs::create_directories(fs::path(session->pets_path).parent_path(), ec);
	if (Fight_SavePets(session->log.pets, session->pets_path.c_str()))
		session->pets_saved = session->log.pets.size();
}

// reads from the current offset to end of file, feeding whole lines
bool ReadNew (session_t *session)
{
	char	buf[64 * 1024];
	bool	any = false;

	fseek(session->file, (long)session->offset, SEEK_SET);
	size_t	got;
	while ((got = fread(buf, 1, sizeof(buf), session->file)) > 0)
	{
		session->offset += got;
		const char	*p = buf;
		const char	*end = buf + got;
		while (p < end)
		{
			const char	*nl = (const char *)memchr(p, '\n', end - p);
			if (!nl)
			{
				session->partial.append(p, end - p);
				break;
			}
			if (!session->partial.empty())
			{
				session->partial.append(p, nl - p);
				FeedLine(session, session->partial.data(), (int)session->partial.size());
				session->partial.clear();
			}
			else
				FeedLine(session, p, (int)(nl - p));
			any = true;
			p = nl + 1;
		}
	}
	clearerr(session->file);
	return any;
}
}

bool Session_Open (session_t *session, const char *path, const char *pets_path)
{
	// a log that won't open leaves the one being followed alone
	FILE	*file = fopen(path, "rb");
	if (!file)
		return false;
	Session_Close(session);
	session->file = file;

	session->path = path;
	session->pets_path = pets_path ? pets_path : "";
	Fight_Init(&session->log);
	if (!session->pets_path.empty())
		Fight_LoadPets(&session->log.pets, session->pets_path.c_str());
	session->pets_saved = session->log.pets.size();

	char	player[LOG_NAME_LEN];
	if (Log_PlayerFromPath(path, player, sizeof(player)))
		Log_SetPlayer(player);

	// big logs: start near the end, at a line start
	fseek(session->file, 0, SEEK_END);
	long long	size = ftell(session->file);
	session->offset = 0;
	if (size > SESSION_BACKLOG_BYTES)
	{
		session->offset = size - SESSION_BACKLOG_BYTES;
		fseek(session->file, (long)session->offset, SEEK_SET);
		int	c;
		while ((c = fgetc(session->file)) != EOF && c != '\n')
			session->offset++;
		session->offset++;
	}

	session->opens++;
	session->reading_backlog = true;
	ReadNew(session);
	session->reading_backlog = false;
	SavePetsIfGrown(session);
	session->version++;
	return true;
}

void Session_Close (session_t *session)
{
	if (session->file)
		fclose(session->file);
	session->file = nullptr;
	session->offset = 0;
	session->partial.clear();
	session->lines = 0;
	session->last_log_time = 0;
	session->last_line_ms = 0;
}

bool Session_MineToCount (const session_t *session, const log_event_t &event)
{
	if (session->boxed.empty() || session->reading_backlog)
		return true;		// box logs only follow live lines: the backlog stays whole
	if (IsBoxed(session, event.source))
		return false;		// their log has it, every hit of it
	if (IsBoxed(session, event.target) && strcmp(event.source, Log_Player()) != 0)
		return false;		// done to them: their log has it (but what you did is yours)
	return true;
}

void Session_FeedBoxLine (session_t *session, const std::string &box, const char *line, int len)
{
	// parsed as that character: "You" is them
	std::string	you = Log_Player();
	Log_SetPlayer(box.c_str());
	log_event_t	event;
	bool		parsed = Log_ParseLine(line, len, &event);
	Log_SetPlayer(you.c_str());
	if (!parsed)
		return;
	bool	theirs = box == event.source;
	bool	done_to_them = box == event.target && !IsBoxed(session, event.source) && you != event.source;
	if (theirs || done_to_them)
		Fight_Feed(&session->log, &event);
}

bool Session_Shrank (const session_t *session)
{
	std::error_code	ec;
	long long		size = (long long)fs::file_size(session->path, ec);
	return session->file && !ec && size < session->offset;
}

bool Session_Poll (session_t *session, uint64_t now_ms)
{
	if (!session->file)
		return false;

	// file shrank: it was cleared or swapped, start over
	std::error_code	ec;
	long long		size = (long long)fs::file_size(session->path, ec);
	if (!ec && size < session->offset)
	{
		std::string	path = session->path, pets = session->pets_path;
		return Session_Open(session, path.c_str(), pets.c_str());
	}

	bool	changed = false;
	if (!ec && size > session->offset && ReadNew(session))
	{
		session->last_line_ms = now_ms;
		SavePetsIfGrown(session);
		changed = true;
	}

	// age open fights by the clock, since a quiet log writes no stamps (an
	// old or idle log's last fight must still close and reach history)
	if (!session->log.open.empty())
	{
		time_t	now = std::max(Log_Now(), session->last_log_time);
		size_t	before = session->log.done.size();
		Fight_Tick(&session->log, now, false);
		changed |= session->log.done.size() != before;
	}

	if (changed)
		session->version++;
	return changed;
}

std::string Session_FindLiveLog ()
{
	const char	*home = getenv("HOME");
	if (!home)
		return "";

	const std::string	roots[] =
	{
		std::string(home) + "/.local/share/Steam/steamapps/common/Everquest F2P/Logs",
		std::string(home) + "/.steam/steam/steamapps/common/Everquest F2P/Logs",
	};

	std::string				best;
	fs::file_time_type		best_time;
	std::error_code			ec;
	for (const std::string &root : roots)
	{
		// increment(ec), not a range-for: a folder that fails mid-scan must
		// not throw out of here
		fs::directory_iterator	it(root, ec), end;
		for (; !ec && it != end; it.increment(ec))
		{
			const fs::directory_entry	&entry = *it;
			std::string	name = entry.path().filename().string();
			if (name.rfind("eqlog_", 0) != 0 || entry.path().extension() != ".txt")
				continue;
			fs::file_time_type	t = entry.last_write_time(ec);
			if (best.empty() || t > best_time)
			{
				best = entry.path().string();
				best_time = t;
			}
		}
		if (!best.empty())
			break;
	}
	return best;
}
