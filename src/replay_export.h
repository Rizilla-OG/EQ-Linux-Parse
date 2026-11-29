// replay_export.h -- a fight's replay as one web page, to share.
//
// One self-contained .html: the fight's data (players, per-second amounts,
// events, marks) as JSON inside it, and a small player that draws it like
// the Replay tab: play, scrub, speeds, marks, the meter so far, the last
// seconds of events and who was engaged. Opens in any browser, offline,
// nothing to install, nothing uploaded anywhere. Every name and spell goes
// in as data and is shown as text, never as markup.

#pragma once

#include "replay.h"

#include <string>
#include <vector>

struct replay_look_t
{
	std::vector<std::string>	tags;		// per replay player: "ENC" ("" = class not known)
	std::vector<std::string>	colors;		// per replay player: "#7b54b3"
	std::string					you;		// the logging character, outlined
	std::string					when;		// "2026-11-28 20:15:38"
};

bool	Replay_ExportHtml (const replay_t &replay, const record_store_t &store, const replay_look_t &look,
	const std::string &path, std::string *error);

// the JSON the page carries (also what the tests read back)
std::string	Replay_ExportData (const replay_t &replay, const record_store_t &store, const replay_look_t &look);
