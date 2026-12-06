// raid_roster.cpp -- raid spans per person from join and leave lines. See raid_roster.h.

#include "raid_roster.h"

#include <algorithm>
#include <cstring>
#include <map>

namespace
{
// "<Name><tail>": a one-word name (letters only) before the exact tail
bool NameBefore (const char *text, int len, const char *tail, std::string *name)
{
	int	tail_len = (int)strlen(tail);
	if (len <= tail_len || memcmp(text + len - tail_len, tail, tail_len) != 0)
		return false;
	int	name_len = len - tail_len;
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
	std::string	whole(text, len);
	out->when = when;
	out->name.clear();
	if (whole == "You have joined the raid.")
	{
		out->kind = ROSTER_JOIN;
		out->name = you;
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
	std::map<std::string, attendee_t>	people;
	std::map<std::string, time_t>		open;		// in the raid since
	// a span into the list, cut to the window
	auto	close = [&](const std::string &name, time_t start, time_t end)
	{
		start = std::max(start, from);
		end = std::min(end, to);
		if (end <= start)
			return;
		attendee_t	&person = people[name];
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
			if (!open.count(event.name))
				open[event.name] = event.when;
			break;
		case ROSTER_LEAVE:
		{
			auto	found = open.find(event.name);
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
			for (const auto &[name, since] : open)
				close(name, since, event.when);
			open.clear();
			break;
		}
	}
	// still in when the window or the log ends
	time_t	end = std::min(to, std::max(from, log_end));
	for (const auto &[name, since] : open)
	{
		close(name, since, end);
		auto	found = people.find(name);
		if (found != people.end())
			found->second.still_in = true;
	}

	std::vector<attendee_t>	out;
	for (auto &[name, person] : people)
	{
		if (!person.spans.empty())
			out.push_back(person);
	}
	std::sort(out.begin(), out.end(), [](const attendee_t &a, const attendee_t &b)
	{
		return a.spans[0].first != b.spans[0].first ? a.spans[0].first < b.spans[0].first : a.name < b.name;
	});
	return out;
}
