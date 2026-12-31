// groups.cpp -- raid groups for the meter: gathers every look at the raid
// ("/who raid" lines in the log, raid roster dumps in the EverQuest folder;
// src/raid_groups.cpp) and keeps the shown fight added up by group.

#include "app.h"
#include "files.h"
#include "raid_groups.h"
#include "seconds.h"

#include <algorithm>
#include <filesystem>

namespace
{
std::vector<raid_look_t> who_looks;  // from the open log
int looks_version = 1;  // bumps on every new list

struct dump_file_t
{
	uintmax_t size = 0;
	raid_dump_t dump;  // when 0: not a roster dump
};

void LooksChanged ()
{
	looks_version++;
}
}

// eqlp: the EverQuest folder holds thousands of files, so it's listed again only when one was added
// (its own time changes), and for a few seconds after, while EverQuest may still be writing the dump
const std::vector<raid_dump_t> &RaidDumps (const session_t *session)
{
	static std::map<std::string, dump_file_t> files;
	static std::vector<raid_dump_t> dumps;
	static std::filesystem::path listed_dir;
	static std::filesystem::file_time_type listed_at;
	static uint64_t next_look;

	const std::filesystem::path eq_dir = std::filesystem::path(session->path).parent_path().parent_path();
	const uint64_t now = SDL_GetTicks();
	if (eq_dir == listed_dir && now < next_look)
		return dumps;
	next_look = now + 1000;
	std::error_code error;
	const auto changed_at = std::filesystem::last_write_time(eq_dir, error);
	if (error || (eq_dir == listed_dir && listed_at > changed_at + std::chrono::seconds(3)))
		return dumps;
	if (eq_dir != listed_dir)
		files.clear();
	listed_dir = eq_dir;
	listed_at = std::filesystem::file_time_type::clock::now();

	bool changed = dumps.empty() != files.empty();
	for (const auto &entry : std::filesystem::directory_iterator(eq_dir, error))
	{
		const std::string file_name = entry.path().filename().string();
		if (file_name.compare(0, 10, "RaidRoster") != 0 || entry.path().extension() != ".txt")
			continue;
		std::error_code size_error;
		const uintmax_t size = entry.file_size(size_error);
		dump_file_t &file = files[file_name];
		if (file.size == size)
			continue;
		file = dump_file_t();
		file.size = size;
		if (!Roster_ParseDump(file_name, File_ReadAll(entry.path().string()), &file.dump.when, &file.dump.members))
			file.dump.when = 0;
		for (const raid_member_t &member : file.dump.members)
			Fight_ProvePlayer(member.name);
		changed = true;
	}
	if (!changed)
		return dumps;
	dumps.clear();
	for (const auto &[file_name, file] : files)
	{
		if (file.dump.when)
			dumps.push_back(file.dump);
	}
	std::sort(dumps.begin(), dumps.end(), [] (const raid_dump_t &a, const raid_dump_t &b)
		{ return a.when < b.when; });
	LooksChanged();
	return dumps;
}

void Groups_Line (const char *line, int len, time_t when)
{
	if (len > 27 && RaidGroups_Line(&who_looks, line + 27, len - 27, when))
		LooksChanged();
}

void Groups_Clear ()
{
	who_looks.clear();
	LooksChanged();
}

void Groups_Update (view_t *view, const session_t *session)
{
	if (!view->has_fight)
		return;
	const std::vector<raid_dump_t> &dumps = RaidDumps(session);
	if (view->groups_for_build == view->build && view->groups_for_looks == looks_version)
		return;
	view->groups_for_build = view->build;
	view->groups_for_looks = looks_version;

	std::vector<raid_look_t> looks = who_looks;
	for (const raid_dump_t &dump : dumps)
	{
		raid_look_t look = { dump.when, {} };
		for (const raid_member_t &member : dump.members)
			look.groups[member.name] = member.group;
		looks.push_back(look);
	}
	view->groups = RaidGroups_At(looks, Raid_Events(), view->fight.end);
	RaidGroups_Count(view->fight, view->groups, &view->grouped_players, &view->group_count);
	view->by_group = view->group_count >= 2 ? RaidGroups_Fold(view->fight, view->groups) : fight_t();
	if (view->has_seconds && view->group_count >= 2)
		Seconds_Measure(session->log.records, session->log.pets, Fight_Spans(Fight_Parts(session->log, view->fight)), view->fight, [&] (const std::string &player)
			{ return RaidGroups_Name(view->groups, player); }, &view->by_group);
}

bool Groups_Shown (const view_t &view)
{
	return cfg.raid_groups && view.group_count >= 2 && view.tab < NUM_MODES;
}

const fight_t &Groups_TableFight (const view_t &view)
{
	return Groups_Shown(view) ? view.by_group : view.fight;
}
