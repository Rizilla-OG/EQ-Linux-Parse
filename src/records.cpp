// records.cpp -- the open log's event records, see records.h.

#include "records.h"

#include <algorithm>

uint32_t record_store_t::Id (const std::string &text)
{
	auto known = ids.find(text);
	if (known != ids.end())
		return known->second;
	uint32_t id = (uint32_t)names.size();
	names.push_back(text);
	ids.emplace(text, id);
	return id;
}

void record_store_t::Clear ()
{
	events.clear();
	names.clear();
	ids.clear();
	Id("");  // id 0 is "nobody / nothing"
}

size_t record_store_t::First (time_t start) const
{
	time_t from = start - 3600;
	auto found = std::lower_bound(events.begin(), events.end(), from,
		[] (const event_record_t &record, time_t when)
		{ return record.when < when; });
	return (size_t)(found - events.begin());
}
