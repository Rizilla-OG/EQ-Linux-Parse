// settings_backup.cpp -- settings backups as one zip. See settings_backup.h.

#include "settings_backup.h"
#include "files.h"

#include <algorithm>
#include <filesystem>
#include <unordered_set>
#include <vector>
#include <zip.h>

namespace fs = std::filesystem;

namespace
{
// files straight in the data folder that a backup carries (the rest there,
// Piper, voices, archives, earlier backups, is never touched)
const char *const DATA_FILES[] = { "loot.txt" };
const zip_uint64_t MOST_BYTES = 256u << 20;  // no settings file is near this: bigger is a damaged or false backup

std::string FolderPath (const std::string &folder, const std::string &config_dir, const std::string &data_dir)
{
	return folder == "config" ? config_dir : folder == "history" ? data_dir + "/history"
																 : data_dir;
}

// every plain file in dir, into the zip under prefix/
bool AddFolder (zip_t *archive, const std::string &dir, const std::string &prefix)
{
	std::error_code ec;
	if (!fs::is_directory(dir, ec))
		return true;  // nothing there yet
	for (const fs::directory_entry &entry : fs::directory_iterator(dir, ec))
	{
		if (!entry.is_regular_file(ec))
			continue;
		std::string name = entry.path().filename().string();
		if (name.size() > 5 && name.compare(name.size() - 5, 5, ".part") == 0)
			continue;
		zip_source_t *source = zip_source_file(archive, entry.path().c_str(), 0, -1);  // -1: to the end (libzip 1.7 has no ZIP_LENGTH_TO_END)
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
	size_t slash = entry.find('/');
	if (slash == std::string::npos)
		return false;
	*folder = entry.substr(0, slash);
	*name = entry.substr(slash + 1);
	if (*folder == "data")  // only the data files a backup carries
		return std::any_of(std::begin(DATA_FILES), std::end(DATA_FILES), [&] (const char *file)
			{ return *name == file; });
	if (*folder != "config" && *folder != "history")
		return false;
	return !name->empty() && name->find('/') == std::string::npos && name->find('\\') == std::string::npos && *name != "." && *name != ".." && (*name)[0] != '.';
}
}

bool Backup_Write (const std::string &path, const std::string &config_dir, const std::string &data_dir, std::string *error)
{
	int code = 0;
	zip_t *archive = zip_open(path.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &code);
	if (!archive)
	{
		*error = "can't write " + path;
		return false;
	}
	bool ok = AddFolder(archive, config_dir, "config") && AddFolder(archive, data_dir + "/history", "history");
	for (const char *name : DATA_FILES)
	{
		std::error_code ec;
		std::string file = data_dir + "/" + name;
		if (!ok || !fs::is_regular_file(file, ec))
			continue;
		zip_source_t *source = zip_source_file(archive, file.c_str(), 0, -1);
		if (!source || zip_file_add(archive, (std::string("data/") + name).c_str(), source, ZIP_FL_OVERWRITE) < 0)
		{
			if (source)
				zip_source_free(source);
			ok = false;
		}
	}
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
	int code = 0;
	zip_t *archive = zip_open(path.c_str(), ZIP_RDONLY, &code);
	if (!archive)
	{
		*error = "not a zip file";
		return false;
	}
	*files = 0;
	bool has_config = false;
	zip_int64_t count = zip_get_num_entries(archive, 0);
	for (zip_int64_t i = 0; i < count; i++)
	{
		std::string folder, name;
		const char *entry = zip_get_name(archive, i, 0);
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
	std::error_code ec;
	fs::create_directories(data_dir + "/backups", ec);
	*saved_to = data_dir + "/backups/before-restore-" + stamp + ".zip";
	if (!Backup_Write(*saved_to, config_dir, data_dir, error))
		return false;

	// read and check EVERYTHING first: a bad or unreadable backup changes nothing
	int code = 0;
	zip_t *archive = zip_open(path.c_str(), ZIP_RDONLY, &code);
	if (!archive)
	{
		*error = "can't open " + path;
		return false;
	}
	struct restored_t
	{
		std::string key;  // "config/triggers.txt"
		std::string target;  // where it goes
		std::string data;
	};
	std::vector<restored_t> files;
	zip_int64_t count = zip_get_num_entries(archive, 0);
	for (zip_int64_t i = 0; i < count; i++)
	{
		std::string folder, name;
		const char *entry = zip_get_name(archive, i, 0);
		if (!entry || !SafeEntry(entry, &folder, &name))
			continue;
		zip_stat_t info;
		zip_stat_init(&info);
		zip_file_t *file = zip_fopen_index(archive, i, 0);
		if (!file || zip_stat_index(archive, i, 0, &info) != 0 || info.size > MOST_BYTES)
		{
			if (file)
				zip_fclose(file);
			zip_close(archive);
			*error = std::string("can't read ") + entry + (info.size > MOST_BYTES ? " (too big)" : "") + "; nothing was changed";
			return false;
		}
		std::string data((size_t)info.size, '\0');
		zip_int64_t got = info.size ? zip_fread(file, &data[0], info.size) : 0;
		zip_fclose(file);
		if (got != (zip_int64_t)info.size)
		{
			zip_close(archive);
			*error = std::string("can't read ") + entry + "; nothing was changed";
			return false;
		}
		files.push_back({ folder + "/" + name, FolderPath(folder, config_dir, data_dir) + "/" + name, data });
	}
	zip_close(archive);

	// write every file beside its place first: a disk that fills part way
	// leaves only these spare copies, never a half-replaced folder
	fs::create_directories(config_dir, ec);
	fs::create_directories(data_dir + "/history", ec);
	auto failed = std::find_if(files.begin(), files.end(), [] (const restored_t &file)
		{ return !File_WriteAtomic(file.target + ".restoring", [&] (FILE *out)
			  { fwrite(file.data.data(), 1, file.data.size(), out); }); });
	if (failed != files.end())
	{
		for (const restored_t &written : files)
			fs::remove(written.target + ".restoring", ec);
		*error = "can't write " + failed->target + "; nothing was changed";
		return false;
	}

	// then replace: what the backup doesn't have goes (it's in the before-restore copy)
	std::unordered_set<std::string> in_backup;
	bool has_data = false;
	for (const restored_t &file : files)
	{
		in_backup.insert(file.key);
		has_data |= file.key.rfind("data/", 0) == 0;
	}
	for (const char *folder : { "config", "history" })
	{
		for (const fs::directory_entry &file : fs::directory_iterator(FolderPath(folder, config_dir, data_dir), ec))
		{
			std::string name = file.path().filename().string();
			bool spare = name.size() > 10 && name.compare(name.size() - 10, 10, ".restoring") == 0;
			if (file.is_regular_file(ec) && !spare && !in_backup.count(std::string(folder) + "/" + name))
				fs::remove(file.path(), ec);
		}
	}
	// a backup made before data files were carried has none: then they stay as they are
	for (const char *name : DATA_FILES)
	{
		if (has_data && !in_backup.count(std::string("data/") + name))
			fs::remove(data_dir + "/" + name, ec);
	}
	for (const restored_t &file : files)
	{
		fs::rename(file.target + ".restoring", file.target, ec);
		if (ec)
		{
			*error = "can't replace " + file.target + " (what was there before is in " + *saved_to + ")";
			return false;
		}
	}
	return true;
}
