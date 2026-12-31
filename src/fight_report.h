// fight_report.h -- one or more fights as a web page report, to share.
//
// One self-contained .html, like the replay page (replay_export.h): the
// numbers as JSON inside it and a small script that shows them. Damage,
// healing and tanking (each with a chart and, per player, what it was made
// of; or a row per raid group, when they're known), who cast what and what was interrupted, every death with the seconds
// before it, and the fights themselves. Opens in any browser, offline,
// nothing to install, nothing uploaded. Every name goes in as data and is
// shown as text, never as markup.

#pragma once

#include "fight.h"
#include "raid_groups.h"

#include <string>
#include <unordered_map>

// what the report is made from
struct fight_report_input_t
{
	const fight_t *fight = nullptr;  // the fights combined, pets folded in: what the meters show
	std::vector<const fight_t *> parts;  // each of them (Fight_Parts)
	const record_store_t *store = nullptr;
	const pet_map_t *pets = nullptr;
	std::unordered_map<std::string, std::string> tags;  // player -> "MNK" (missing = class not known)
	std::string you;  // the logging character
	std::string zone;  // "" = not known
	raid_group_map_t groups;  // player -> raid group (RaidGroups_At); empty = not known, the page has no group view
	bool by_group = false;  // the page opens with a row per raid group
};

const int REPORT_DEATH_SECONDS = 20;  // how far back a death looks

// the JSON the page carries (also what the tests read back)
std::string FightReport_Data (const fight_report_input_t &input);

// false (and *error set) when the file can't be written
bool FightReport_ExportHtml (const fight_report_input_t &input, const std::string &path, std::string *error);
