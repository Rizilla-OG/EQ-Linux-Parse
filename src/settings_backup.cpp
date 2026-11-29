// settings_backup.cpp -- settings backups as one zip. See settings_backup.h.

#include "settings_backup.h"
#include "files.h"

#include <filesystem>
#include <unordered_set>
#include <zip.h>

namespace fs = std::filesystem;

namespace
{
// every plain file in dir, into the zip under prefix/
bool AddFolder (zip_t *archive, const std::string &dir, const std::string &prefix)
{
	std::error_code	ec;
	if (!fs::is_directory(dir, ec))
		return true;		// nothing there yet
	for (const fs::directory_entry &entry : fs::directory_iterator(dir, ec))
	{
		if (!entry.is_regular_file(ec))
			continue;
		std::string	name = entry.path().filename().string();
		if (name.size() > 5 && name.compare(name.size() - 5, 5, ".part") == 0)
			continue;
		zip_source_t	*source = zip_source_file(archive, entry.path().c_str(), 0, -1);		// -1: to the end (libzip 1.7 has no ZIP_LENGTH_TO_END)
		if (!source || zip_file_add(archive, (prefix + "/" + name).c_str(), source, ZIP_FL_OVERWRITE) < 0)
		{
			if (source)
				zip_source_free(source);
			return false;
		}
	}
	return true;
}

// a name inside the zip that's safe to write: "config/<name>" or "history/<name>",
// one plain file name, no folders, no ".."
bool SafeEntry (const std::string &entry, std::string *folder, std::string *name)
{
	size_t	slash = entry.find('/');
	if (slash == std::string::npos)
		return false;
	*folder = entry.substr(0, slash);
	*name = entry.substr(slash + 1);
	if (*folder != "config" && *folder != "history")
		return false;
	return !name->empty() && name->find('/') == std::string::npos && name->find('\\') == std::string::npos
		&& *name != "." && *name != ".." && (*name)[0] != '.';
}
}

bool Backup_Write (const std::string &path, const std::string &config_dir, const std::string &data_dir, std::string *error)
{
	int		code = 0;
	zip_t	*archive = zip_open(path.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &code);
	if (!archive)
	{
		*error = "can't write " + path;
		return false;
	}
	bool	ok = AddFolder(archive, config_dir, "config") && AddFolder(archive, data_dir + "/history", "history");
	if (!ok)
	{
		*error = zip_strerror(archive);
		zip_discard(archive);
		return false;
	}
	if (zip_close(archive) != 0)
	{
		*error = zip_strerror(archive);
		zip_discard(archive);
		return false;
	}
	return true;
}

// is it one of ours? (has config/ files, nothing unsafe)
bool Backup_Check (const std::string &path, int *files, std::string *error)
{
	int		code = 0;
	zip_t	*archive = zip_open(path.c_str(), ZIP_RDONLY, &code);
	if (!archive)
	{
		*error = "not a zip file";
		return false;
	}
	*files = 0;
	bool		has_config = false;
	zip_int64_t	count = zip_get_num_entries(archive, 0);
	for (zip_int64_t i = 0; i < count; i++)
	{
		std::string	folder, name;
		const char	*entry = zip_get_name(archive, i, 0);
		if (entry && SafeEntry(entry, &folder, &name))
		{
			(*files)++;
			has_config |= folder == "config";
		}
	}
	zip_close(archive);
	if (!has_config)
	{
		*error = "not an EQ-Linux-Parse backup (no config/ files in it)";
		return false;
	}
	return true;
}

// after the app has closed: save what's there, then put the backup in place
bool Backup_Restore (const std::string &path, const std::string &config_dir, const std::string &data_dir,
	const std::string &stamp, std::string *saved_to, std::string *error)
{
	std::error_code	ec;
	fs::create_directories(data_dir + "/backups", ec);
	*saved_to = data_dir + "/backups/before-restore-" + stamp + ".zip";
	if (!Backup_Write(*saved_to, config_dir, data_dir, error))
		return false;

	int		code = 0;
	zip_t	*archive = zip_open(path.c_str(), ZIP_RDONLY, &code);
	if (!archive)
	{
		*error = "can't open " + path;
		return false;
	}
	fs::create_directories(config_dir, ec);
	fs::create_directories(data_dir + "/history", ec);
	zip_int64_t	count = zip_get_num_entries(archive, 0);
	bool		ok = true;

	// a restore replaces: plain files the backup doesn't have go (they're in the before-restore copy)
	std::unordered_set<std::string>	in_backup;
	for (zip_int64_t i = 0; i < count; i++)
	{
		std::string	folder, name;
		const char	*entry = zip_get_name(archive, i, 0);
		if (entry && SafeEntry(entry, &folder, &name))
			in_backup.insert(folder + "/" + name);
	}
	for (const auto &[folder, dir] : { std::pair<std::string, std::string>{ "config", config_dir },
		std::pair<std::string, std::string>{ "history", data_dir + "/history" } })
	{
		for (const fs::directory_entry &file : fs::directory_iterator(dir, ec))
		{
			if (file.is_regular_file(ec) && !in_backup.count(folder + "/" + file.path().filename().string()))
				fs::remove(file.path(), ec);
		}
	}
	for (zip_int64_t i = 0; i < count && ok; i++)
	{
		std::string	folder, name;
		const char	*entry = zip_get_name(archive, i, 0);
		if (!entry || !SafeEntry(entry, &folder, &name))
			continue;
		zip_stat_t	info;
		zip_file_t	*file = zip_fopen_index(archive, i, 0);
		if (!file || zip_stat_index(archive, i, 0, &info) != 0)
		{
			ok = false;
			*error = std::string("can't read ") + entry;
			break;
		}
		std::string	data((size_t)info.size, '\0');
		zip_int64_t	got = info.size ? zip_fread(file, &data[0], info.size) : 0;
		zip_fclose(file);
		if (got != (zip_int64_t)info.size)
		{
			ok = false;
			*error = std::string("can't read ") + entry;
			break;
		}
		std::string	target = (folder == "config" ? config_dir : data_dir + "/history") + "/" + name;
		if (!File_WriteAtomic(target, [&](FILE *out) { fwrite(data.data(), 1, data.size(), out); }))
		{
			ok = false;
			*error = "can't write " + target;
		}
	}
	zip_close(archive);
	return ok;
}
