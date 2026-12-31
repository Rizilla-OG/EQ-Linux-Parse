// session.cpp -- reads and follows one log file, see session.h.

#include "session.h"
#include "names.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <string_view>

namespace fs = std::filesystem;

namespace
{
// a line without its time and line end
std::string_view Body (const char *line, int len)
{
	while (len > 27 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
		len--;
	return std::string_view(line + 27, len - 27);
}

void FeedLine (session_t *session, const char *line, int len)
{
	// parsed once here; the hook (triggers, buffs, classes...) shares it
	log_event_t event;
	if (!Log_ParseLine(line, len, &event))
		return;
	std::string player;
	if (len > 27 && Names_ProvesPlayer(Body(line, len), &player))
		Fight_ProvePlayer(player);
	if (session->on_new_line)
		session->on_new_line(line, len, !session->reading_backlog, &event, session->on_new_line_user);

	session->lines++;
	session->last_log_time = event.when;
	if (len > 27)
		Charm_Line(&session->log.charms, Body(line, len), event);
	if (Session_MineToCount(session, event))
		Fight_Feed(&session->log, &event);
}

bool IsBoxed (const session_t *session, const char *name)
{
	return std::any_of(session->boxed.begin(), session->boxed.end(), [&] (const std::string &box)
		{ return box == name; });
}

// pets.txt is written when a pet was added or got a new owner
void SavePetsIfChanged (session_t *session)
{
	if (!session->log.pets_changed || session->pets_path.empty())
		return;
	std::error_code ec;
	fs::create_directories(fs::path(session->pets_path).parent_path(), ec);
	if (Fight_SavePets(session->log.pets, session->pets_path.c_str()))
		session->log.pets_changed = false;
}

// reads from the current offset to end of file (or about `limit` bytes), feeding whole lines
bool ReadNew (session_t *session, long long limit = -1)
{
	char buf[64 * 1024];
	bool any = false;

	fseeko(session->file, session->offset, SEEK_SET);
	size_t got;
	long long read = 0;
	while ((limit < 0 || read < limit) && (got = fread(buf, 1, limit < 0 ? sizeof(buf) : (size_t)std::min<long long>((long long)sizeof(buf), limit - read), session->file)) > 0)
	{
		read += (long long)got;
		session->offset += got;
		const char *p = buf;
		const char *end = buf + got;
		while (p < end)
		{
			const char *nl = static_cast<const char *>(memchr(p, '\n', end - p));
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

bool Session_Start (session_t *session, const char *path, const char *pets_path)
{
	// a log that won't open leaves the one being followed alone
	FILE *file = fopen(path, "rb");
	if (!file)
		return false;
	Session_Close(session);
	session->file = file;

	session->path = path;
	session->pets_path = pets_path ? pets_path : "";
	Fight_Init(&session->log);
	if (!session->pets_path.empty())
		Fight_LoadPets(&session->log.pets, session->pets_path.c_str());
	Fight_DropFixedPets(&session->log.pets);
	session->log.pets_changed = false;  // just read from pets.txt

	char player[LOG_NAME_LEN];
	if (Log_PlayerFromPath(path, player, sizeof(player)))
		Log_SetPlayer(player);

	// big logs: start near the end, at a line start
	fseek(session->file, 0, SEEK_END);
	long long size = ftell(session->file);
	session->offset = 0;
	if (size > SESSION_BACKLOG_BYTES)
	{
		session->offset = size - SESSION_BACKLOG_BYTES;
		fseek(session->file, (long)session->offset, SEEK_SET);
		int c;
		while ((c = fgetc(session->file)) != EOF && c != '\n')
			session->offset++;
		session->offset++;
	}

	session->opens++;
	session->reading_backlog = true;
	session->log.reading_old = true;
	// opened part way: the zone the backlog starts in goes first
	std::string zone_line;
	if (session->offset > 0 && session->on_new_line && Session_FindZoneBefore(session->file, session->offset, &zone_line))
	{
		log_event_t event;
		if (Log_ParseLine(zone_line.c_str(), (int)zone_line.size(), &event))
			session->on_new_line(zone_line.c_str(), (int)zone_line.size(), false, &event, session->on_new_line_user);
	}
	fseeko(session->file, session->offset, SEEK_SET);
	// eqlp: about one record per 105-130 bytes of log: room up front, so the backlog doesn't double the store
	// (and briefly need twice the memory) as it grows
	session->log.records.events.reserve(session->log.records.events.size() + (size_t)((size - session->offset) / 130));
	session->backlog_from = session->offset;
	session->backlog_end = size;
	return true;
}

bool Session_Open (session_t *session, const char *path, const char *pets_path)
{
	if (!Session_Start(session, path, pets_path))
		return false;
	while (session->reading_backlog)
		Session_ReadBacklog(session, -1);
	return true;
}

void Session_ReadBacklog (session_t *session, long long max_bytes)
{
	if (!session->file || !session->reading_backlog)
		return;
	long long left = session->backlog_end - session->offset;
	if (left > 0)
		ReadNew(session, max_bytes < 0 ? left : std::min(left, max_bytes));
	session->version++;  // the fight list grows as it reads
	if (session->offset < session->backlog_end)
		return;
	// eqlp: lines EverQuest wrote while the backlog was read come after it, as live lines
	session->reading_backlog = false;
	session->log.reading_old = false;
	session->backlog_fights = session->log.done.size();
	SavePetsIfChanged(session);
}

float Session_BacklogDone (const session_t *session)
{
	long long total = session->backlog_end - session->backlog_from;
	return total > 0 ? std::clamp((float)(session->offset - session->backlog_from) / (float)total, 0.0f, 1.0f) : 1.0f;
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

// the last "You have entered <zone>." before offset (up to ZONE_LOOKBACK
// bytes back), so a log opened part way knows where its first lines were
const long long ZONE_LOOKBACK = 64LL * 1024 * 1024;

bool Session_FindZoneBefore (FILE *file, long long offset, std::string *line)
{
	static const char entered[] = "] You have entered ";
	const long long chunk = 1 << 20;
	long long floor = std::max(0LL, offset - ZONE_LOOKBACK);
	std::string buffer;
	for (long long end = offset; end > floor;)
	{
		long long start = std::max(floor, end - chunk);
		buffer.resize((size_t)(end - start));
		fseeko(file, start, SEEK_SET);
		if (fread(&buffer[0], 1, buffer.size(), file) != buffer.size())
			return false;
		// newest first: the last match in this piece wins
		for (size_t at = buffer.rfind(entered); at != std::string::npos; at = at ? buffer.rfind(entered, at - 1) : std::string::npos)
		{
			size_t newline_before = buffer.rfind('\n', at);
			size_t line_end = buffer.find('\n', at);
			bool file_start = newline_before == std::string::npos && start == 0;  // the file's first line
			if ((newline_before == std::string::npos && !file_start) || line_end == std::string::npos)
				continue;  // cut by the piece's edge: the next piece reads it whole
			size_t line_start = file_start ? 0 : newline_before + 1;
			std::string found = buffer.substr(line_start, line_end - line_start);
			if (found.find("] You have entered an area") != std::string::npos)
				continue;  // "...an area where levitation effects do not function."
			*line = found;
			return true;
		}
		if (start == floor)
			break;
		end = start + 512;  // step back, overlapping so a line across the edge is read whole
	}
	return false;
}

bool Session_MineToCount (const session_t *session, const log_event_t &event)
{
	if (session->boxed.empty() || session->reading_backlog)
		return true;  // box logs only follow live lines: the backlog stays whole
	if (IsBoxed(session, event.source))
		return false;  // their log has it, every hit of it
	if (IsBoxed(session, event.target) && strcmp(event.source, Log_Player()) != 0)
		return false;  // done to them: their log has it (but what you did is yours)
	return true;
}

void Session_FeedBoxLine (session_t *session, const std::string &box, const char *line, int len)
{
	// parsed as that character: "You" is them
	std::string you = Log_Player();
	Log_SetPlayer(box.c_str());
	log_event_t event;
	bool parsed = Log_ParseLine(line, len, &event);
	Log_SetPlayer(you.c_str());
	if (!parsed)
		return;
	bool theirs = box == event.source;
	bool done_to_them = box == event.target && !IsBoxed(session, event.source) && you != event.source;
	if (theirs || done_to_them)
		Fight_Feed(&session->log, &event);
}

bool Session_Shrank (const session_t *session)
{
	std::error_code ec;
	long long size = (long long)fs::file_size(session->path, ec);
	return session->file && !ec && size < session->offset;
}

bool Session_Poll (session_t *session, uint64_t now_ms)
{
	if (!session->file)
		return false;
	if (session->reading_backlog)
	{
		Session_ReadBacklog(session, SESSION_BACKLOG_SLICE);
		return true;
	}

	// file shrank: it was cleared or swapped, start over
	std::error_code ec;
	long long size = (long long)fs::file_size(session->path, ec);
	if (!ec && size < session->offset)
	{
		std::string path = session->path, pets = session->pets_path;
		return Session_Start(session, path.c_str(), pets.c_str());  // read again, a slice at a time
	}

	bool changed = false;
	if (!ec && size > session->offset && ReadNew(session))
	{
		session->last_line_ms = now_ms;
		SavePetsIfChanged(session);
		changed = true;
	}

	// age open fights by the clock, since a quiet log writes no stamps (an
	// old or idle log's last fight must still close and reach history)
	if (!session->log.open.empty())
	{
		time_t now = std::max(Log_Now(), session->last_log_time);
		size_t before = session->log.done.size();
		Fight_Tick(&session->log, now, false);
		changed |= session->log.done.size() != before;
	}

	if (changed)
		session->version++;
	return changed;
}

std::string Session_FindLiveLog ()
{
	const char *home = getenv("HOME");
	if (!home)
		return "";

	const std::string roots[] = {
		std::string(home) + "/.local/share/Steam/steamapps/common/Everquest F2P/Logs",
		std::string(home) + "/.steam/steam/steamapps/common/Everquest F2P/Logs",
	};

	std::string best;
	fs::file_time_type best_time;
	std::error_code ec;
	for (const std::string &root : roots)
	{
		// increment(ec), not a range-for: a folder that fails mid-scan must
		// not throw out of here
		fs::directory_iterator it(root, ec), end;
		for (; !ec && it != end; it.increment(ec))
		{
			const fs::directory_entry &entry = *it;
			std::string name = entry.path().filename().string();
			if (name.rfind("eqlog_", 0) != 0 || entry.path().extension() != ".txt")
				continue;
			fs::file_time_type t = entry.last_write_time(ec);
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
