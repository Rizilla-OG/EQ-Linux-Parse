// nag.h -- reads EQ Nag triggers into trigger_t.
//
// EQ Nag (https://github.com/guildantix/eq-nag) is another EverQuest trigger program. Its players
// share .nag files (a zip with share.json inside); all of one player's triggers are in
// trigger-database.json. Trig_Import opens the file and hands the JSON over.

#pragma once

#include "json.h"
#include "trigger_import.h"

// is this JSON one of NAG's: a share, or its trigger database
bool Nag_IsNag (const json_t &root);

// files: NAG's files-database.json (sound names by id), or an empty json_t; a share brings its own list
bool Nag_Import (const json_t &root, const json_t &files, trigger_import_t *result);
