// trigger_export.h -- triggers as an EQLogParser pack (.tgf.gz), to share.
//
// The same shape EQLogParser exports and imports: gzipped JSON, a list of
// nodes, folders holding folders and triggers ("Raids / PoP / Time" becomes
// three nested folders). Anyone with EQLogParser or EQ-Linux-Parse can
// import it. What could be private stays out: webhook URLs are never
// written, sound files go by name only (no folder path), and per-character
// limits are left off.

#pragma once

#include "trigger.h"

#include <string>
#include <vector>

// *ends_dropped: triggers that had more than the three "ends early" lines EQLogParser keeps
bool	Trig_ExportEqlp (const std::vector<trigger_t> &triggers, const std::string &path, std::string *error,
	int *ends_dropped = nullptr);
