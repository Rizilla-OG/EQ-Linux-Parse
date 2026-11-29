// trigger_import.h -- loads trigger packs from other tools into trigger_t.
//
// Reads EQLogParser exports (.tgf, or gzipped .tgf.gz) and GINA packages
// (.gtp, a zip holding ShareData.xml, or that ShareData.xml on its own).

#pragma once

#include "trigger.h"

#include <string>
#include <vector>

struct trigger_import_t
{
	std::vector<trigger_t>	triggers;	// all come in turned off
	int						folders = 0;
	int						skipped_overlays = 0;
	int						missing_sounds = 0;		// GINA triggers that played sound files (not in the pack)
	std::string				error;
};

bool	Trig_Import (const char *path, trigger_import_t *result);
