// trigger_import.h -- loads trigger packs from other tools into trigger_t.
//
// Reads EQLogParser exports (.tgf, or gzipped .tgf.gz), GINA packages
// (.gtp, a zip holding ShareData.xml, or that ShareData.xml on its own) and
// EQ Nag's (a shared .nag, or its own trigger-database.json; see nag.h).

#pragma once

#include "trigger.h"

#include <string>
#include <vector>

struct trigger_import_t
{
	std::vector<trigger_t> triggers;  // all come in turned off
	int folders = 0;
	int skipped_overlays = 0;
	int missing_sounds = 0;  // GINA and NAG triggers that played sound files (not brought along)
	int partly = 0;  // NAG triggers that lost something on the way (their comments say what)
	int skipped = 0;  // NAG triggers that do nothing we can do
	std::string error;
};

bool Trig_Import (const char *path, trigger_import_t *result);
