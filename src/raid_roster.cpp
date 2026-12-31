// raid_roster.cpp -- raid spans per person from join and leave lines. See raid_roster.h.

#include "raid_roster.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

namespace
{
// "<Name><tail>": a one-word name (letters only) before the exact tail
bool NameBefore (const char *text, int len, const char *tail, std::string *name)
{
	int tail_len = (int)strlen(tail);
	if (len <= tail_len || memcmp(text + len - tail_len, tail, tail_len) != 0)
		return false;
	int name_len = len - tail_len;
	for (int i = 0; i < name_len; i++)
	{
		if (!isalpha((unsigned char)text[i]))
			return false;
	}
	name->assign(text, name_len);
	return name_len >= 3;
}
}

bool Roster_ParseLine (const char *text, int len, const std::string &you, time_t when, roster_event_t *out)
{
	while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r'))
		len--;
	std::string whole(text, len);
	out->when = when;
	out->name.clear();
	out->you = false;
	if (whole == "You have joined the raid.")
	{
		out->kind = ROSTER_JOIN;
		out->name = you;
		out->you = true;
		return !you.empty();
	}
	if (whole == "You were removed from the raid." || whole == "You have left the raid.")
	{
		out->kind = ROSTER_YOU_OUT;
		return true;
	}
	if (NameBefore(text, len, " joined the raid.", &out->name))
	{
		out->kind = ROSTER_JOIN;
		return true;
	}
	if (NameBefore(text, len, " has left the raid.", &out->name))
	{
		out->kind = ROSTER_LEAVE;
		return true;
	}
	if (NameBefore(text, len, " has gone Linkdead.", &out->name))
	{
		out->kind = ROSTER_LINKDEAD;
		return true;
	}
	return false;
}

std::vector<attendee_t> Roster_Attendance (const std::vector<roster_event_t> &events, time_t from, time_t to, time_t log_end)
{
	std::map<std::string, attendee_t> people;
	std::map<std::string, time_t> open;  // in the raid since
	std::vector<std::string> away_open;  // in the raid when you went away
	time_t away_since = 0;
	time_t last_event = 0;  // the raid line before this one
	// a span into the list, cut to the window
	auto close = [&] (const std::string &name, time_t start, time_t end)
	{
		start = std::max(start, from);
		end = std::min(end, to);
		if (end <= start)
			return;
		attendee_t &person = people[name];
		person.name = name;
		person.spans.push_back({ start, end });
		person.seconds += (int)(end - start);
	};

	for (const roster_event_t &event : events)
	{
		if (event.when >= to)
			break;
		switch (event.kind)
		{
		case ROSTER_JOIN:
			// eqlp: you join a raid while people are still open from an older one the log never saw you leave
			// (camped, crashed, the app wasn't running): that raid ended at its last line
			if (event.you && !open.empty() && event.when - last_event > ROSTER_REJOIN_SECONDS)
			{
				for (const auto &[name, since] : open)
					close(name, since, last_event);
				open.clear();
			}
			if (!open.count(event.name))
				open[event.name] = event.when;
			// eqlp: back from a crash or restart: those in when you went away are taken as still in
			if (event.you && !away_open.empty() && event.when - away_since <= ROSTER_REJOIN_SECONDS)
			{
				for (const std::string &name : away_open)
				{
					if (!open.count(name))
						open[name] = event.when;
				}
			}
			if (event.you)
				away_open.clear();
			break;
		case ROSTER_LEAVE:
		{
			auto found = open.find(event.name);
			if (found != open.end())
			{
				close(found->first, found->second, event.when);
				open.erase(found);
			}
			break;
		}
		case ROSTER_LINKDEAD:
			if (event.when >= from)
			{
				people[event.name].name = event.name;
				people[event.name].linkdead.push_back(event.when);
			}
			break;
		case ROSTER_YOU_OUT:
		case ROSTER_YOU_AWAY:
			away_open.clear();
			for (const auto &[name, since] : open)
			{
				close(name, since, event.when);
				if (event.kind == ROSTER_YOU_AWAY)
					away_open.push_back(name);
			}
			open.clear();
			away_since = event.when;
			break;
		}
		last_event = event.when;
	}
	// still in when the window or the log ends
	time_t end = std::min(to, std::max(from, log_end));
	for (const auto &[name, since] : open)
	{
		close(name, since, end);
		auto found = people.find(name);
		if (found != people.end())
			found->second.still_in = true;
	}

	std::vector<attendee_t> out;
	for (auto &[name, person] : people)
	{
		if (!person.spans.empty())
			out.push_back(person);
	}
	std::sort(out.begin(), out.end(), [] (const attendee_t &a, const attendee_t &b)
		{ return a.spans[0].first != b.spans[0].first ? a.spans[0].first < b.spans[0].first : a.name < b.name; });
	return out;
}

bool Roster_ParseDump (const std::string &file_name, const std::string &text, time_t *when, std::vector<raid_member_t> *members)
{
	// eqlp: the time is in the name: RaidRoster_<server>-YYYYMMDD-HHMMSS.txt
	int year, month, day, hour, minute, second;
	size_t dash = file_name.find('-');
	bool dated = false;
	while (dash != std::string::npos && !dated)
	{
		dated = sscanf(file_name.c_str() + dash, "-%4d%2d%2d-%2d%2d%2d", &year, &month, &day, &hour, &minute, &second) == 6;
		dash = file_name.find('-', dash + 1);
	}
	if (!dated)
		return false;
	tm date = {};
	date.tm_year = year - 1900;
	date.tm_mon = month - 1;
	date.tm_mday = day;
	date.tm_hour = hour;
	date.tm_min = minute;
	date.tm_sec = second;
	*when = timegm(&date);  // the log's clock: local time read as UTC

	// one member a line, tab-separated: group, name, level, class, ...
	members->clear();
	size_t start = 0;
	while (start < text.size())
	{
		size_t end = text.find('\n', start);
		if (end == std::string::npos)
			end = text.size();
		std::string line = text.substr(start, end - start);
		start = end + 1;
		size_t first_tab = line.find('\t');
		if (first_tab == std::string::npos)
			continue;
		size_t second_tab = line.find('\t', first_tab + 1);
		std::string name = line.substr(first_tab + 1, second_tab == std::string::npos ? std::string::npos : second_tab - first_tab - 1);
		bool letters = name.size() >= 3 && std::all_of(name.begin(), name.end(), [] (unsigned char ch)
											   { return isalpha(ch); });
		if (letters && isupper((unsigned char)name[0]))
			members->push_back({ name, atoi(line.c_str()) });
	}
	return !members->empty();
}

void Roster_AddDump (std::vector<roster_event_t> *events, const std::string &you, time_t when, const std::vector<raid_member_t> &members)
{
	// who the log has in the raid at the dump, and when your own time in it began
	std::map<std::string, bool> in_raid;
	time_t stint_start = when;
	time_t last_event = 0;
	for (const roster_event_t &event : *events)
	{
		if (event.when > when)
			break;
		if (event.kind == ROSTER_JOIN)
		{
			// eqlp: your join long after the last raid line: an older raid's names are stale (as Roster_Attendance)
			if (event.you && event.when - last_event > ROSTER_REJOIN_SECONDS)
				in_raid.clear();
			in_raid[event.name] = true;
			if (event.name == you)
				stint_start = event.when;
		}
		else if (event.kind == ROSTER_LEAVE)
			in_raid[event.name] = false;
		else if (event.kind == ROSTER_YOU_OUT || event.kind == ROSTER_YOU_AWAY)
		{
			in_raid.clear();
			stint_start = when;
		}
		last_event = event.when;
	}
	for (const raid_member_t &member : members)
	{
		auto found = in_raid.find(member.name);
		if (found != in_raid.end() && found->second)
			continue;
		// eqlp: never seen joining since you did: they were in before you (EQ
		// doesn't always list everyone when you join). Seen leaving: back
		// without a line, so from the dump on.
		time_t since = found == in_raid.end() ? stint_start : when;
		events->push_back({ since, ROSTER_JOIN, member.name });
	}
	std::stable_sort(events->begin(), events->end(), [] (const roster_event_t &a, const roster_event_t &b)
		{ return a.when < b.when; });
}
