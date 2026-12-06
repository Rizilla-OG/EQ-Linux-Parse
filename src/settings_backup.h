// settings_backup.h -- EQ-Linux-Parse settings backups as one zip.
//
// config/ holds every plain file of the settings folder (settings, triggers,
// pets, classes, learned timers, spawns, bests), history/ the fight history
// (data_dir/history), data/ the loot record (data_dir/loot.txt). A restore
// reads the whole backup before it changes anything. Restoring saves what's there first to
// data_dir/backups/before-restore-<stamp>.zip, then replaces: files the
// backup doesn't have are removed. Only plain file names under
// config/ and history/ are ever written: nothing in a zip can reach outside.

#pragma once

#include <string>

bool Backup_Write (const std::string &path, const std::string &config_dir, const std::string &data_dir, std::string *error);
// one of ours? (*files: how many it would restore)
bool Backup_Check (const std::string &path, int *files, std::string *error);
bool Backup_Restore (const std::string &path, const std::string &config_dir, const std::string &data_dir,
	const std::string &stamp, std::string *saved_to, std::string *error);
