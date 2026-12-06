// logarchive.cpp -- moves the old part of a log into a compressed archive.
//
// EverQuest appends to one log file forever. Archiving keeps the newest
// `keep_bytes` in the log and writes everything before it, gzipped, to
// ~/.local/share/eq-linux-parse/archive/<log name>_<first day>_to_<last day>.txt.gz.
// The new, shorter log is written beside the old one and renamed over it,
// so a failure leaves the original untouched.
//
// Never while EverQuest runs: it keeps the log open and writes at its own
// position, so a shorter file would get a gap of zeros. Archive_EqRunning
// looks for an eqgame.exe process.
//
// Runs on a thread (a big log takes a while to compress); the window polls
// Archive_Progress.

#include "app.h"
#include "imgui.h"

#include <atomic>
#include <cstring>
#include <dirent.h>
#include <filesystem>
#include <mutex>
#include <thread>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

namespace fs = std::filesystem;

namespace
{
std::thread archive_thread;
std::atomic<bool> archive_running;
std::atomic<float> archive_progress;
std::mutex message_lock;
std::string archive_message;

void SetMessage (const std::string &text)
{
	std::lock_guard<std::mutex> hold(message_lock);
	archive_message = text;
}

// "2026-11-28" from a line's stamp, "" when it has none
std::string DayOf (const char *line, int len)
{
	time_t when = Log_ParseStamp(line, len);
	if (!when)
		return "";
	tm date;
	char text[16];
	gmtime_r(&when, &date);
	strftime(text, sizeof(text), "%Y-%m-%d", &date);
	return text;
}

void ArchiveThread (std::string path, long long keep_bytes)
{
	FILE *log = fopen(path.c_str(), "rb");
	if (!log)
	{
		SetMessage("Can't open the log.");
		archive_running = false;
		return;
	}
	fseeko(log, 0, SEEK_END);
	long long size = ftello(log);
	if (size <= keep_bytes)
	{
		fclose(log);
		SetMessage("The log is already smaller than that; nothing to archive.");
		archive_running = false;
		return;
	}

	// cut at the first line start after size - keep_bytes
	fseeko(log, size - keep_bytes, SEEK_SET);
	int ch;
	long long cut = size - keep_bytes;
	while ((ch = fgetc(log)) != EOF && ch != '\n')
		cut++;
	cut++;
	if (cut >= size)
	{
		fclose(log);
		SetMessage("No line break in the part to keep; nothing to archive.");
		archive_running = false;
		return;
	}

	// days for the archive's name: first line, and the last line before the cut
	std::string line;
	fseeko(log, 0, SEEK_SET);
	Log_ReadLine(log, &line);
	std::string first_day = DayOf(line.c_str(), (int)line.size());
	fseeko(log, std::max(0LL, cut - 4096), SEEK_SET);
	std::string last_day;
	while (ftello(log) < cut && Log_ReadLine(log, &line))
	{
		std::string day = DayOf(line.c_str(), (int)line.size());
		if (!day.empty())
			last_day = day;
	}

	std::string dir = Cfg_DataDir() + "/archive";
	std::error_code ec;
	fs::create_directories(dir, ec);
	std::string base = fs::path(path).stem().string();
	std::string archive = dir + "/" + base + "_" + (first_day.empty() ? "start" : first_day) + "_to_" + (last_day.empty() ? "cut" : last_day) + ".txt.gz";
	for (int n = 2; fs::exists(archive, ec); n++)
		archive = dir + "/" + base + "_" + (first_day.empty() ? "start" : first_day) + "_to_" + (last_day.empty() ? "cut" : last_day) + "_" + std::to_string(n) + ".txt.gz";

	// 1. the old part, compressed
	gzFile out = gzopen((archive + ".tmp").c_str(), "wb6");
	bool ok = out != nullptr;
	char buffer[1 << 16];
	fseeko(log, 0, SEEK_SET);
	long long done = 0;
	while (ok && done < cut)
	{
		size_t want = (size_t)std::min<long long>(sizeof(buffer), cut - done);
		size_t got = fread(buffer, 1, want, log);
		if (got == 0 || gzwrite(out, buffer, (unsigned)got) != (int)got)
			ok = false;
		done += (long long)got;
		archive_progress = 0.9f * done / size;
	}
	if (out && gzclose(out) != Z_OK)
		ok = false;
	if (!ok || rename((archive + ".tmp").c_str(), archive.c_str()) != 0)
	{
		remove((archive + ".tmp").c_str());
		fclose(log);
		SetMessage("Writing the archive failed; the log is unchanged.");
		archive_running = false;
		return;
	}

	// 2. the kept part becomes the log (beside it, then renamed over it).
	// Lines added meanwhile are copied too; EverQuest starting meanwhile
	// stops it (it would keep writing to the old file).
	std::string temp = path + ".archiving";
	FILE *kept = fopen(temp.c_str(), "wb");
	ok = kept != nullptr;
	fseeko(log, cut, SEEK_SET);
	size_t got;
	while (ok && (got = fread(buffer, 1, sizeof(buffer), log)) > 0)
	{
		if (fwrite(buffer, 1, got, kept) != got)
			ok = false;
	}
	long long copied_to = ftello(log);
	std::error_code size_error;
	bool grew = (long long)fs::file_size(path, size_error) != copied_to || size_error;
	bool eq_started = Archive_EqRunning();
	fclose(log);
	if (ok && (grew || eq_started))
	{
		if (kept)
			fclose(kept);
		remove(temp.c_str());
		remove(archive.c_str());  // the log still holds it all
		SetMessage(std::string(eq_started ? "EverQuest started" : "The log grew") + " while archiving, so nothing was changed. "
																					"Close EverQuest and try again.");
		archive_running = false;
		return;
	}
	if (kept)
	{
		ok = ok && fflush(kept) == 0 && fsync(fileno(kept)) == 0;
		ok = fclose(kept) == 0 && ok;
	}
	struct stat original;
	if (ok && stat(path.c_str(), &original) == 0)
		chmod(temp.c_str(), original.st_mode & 07777);
	if (!ok || rename(temp.c_str(), path.c_str()) != 0)
	{
		remove(temp.c_str());
		remove(archive.c_str());  // the log still holds it all
		SetMessage("Shortening the log failed; nothing was changed.");
		archive_running = false;
		return;
	}
	archive_progress = 1.0f;
	char summary[600];
	snprintf(summary, sizeof(summary), "Archived %.1f MB to %s. The log keeps its last %.1f MB.",
		cut / 1048576.0, archive.c_str(), (size - cut) / 1048576.0);
	SetMessage(summary);
	archive_running = false;
}
}

bool Archive_EqRunning ()
{
	DIR *proc = opendir("/proc");
	if (!proc)
		return false;
	bool found = false;
	while (const dirent *entry = readdir(proc))
	{
		if (!isdigit((unsigned char)entry->d_name[0]))
			continue;
		char path[300];
		snprintf(path, sizeof(path), "/proc/%s/cmdline", entry->d_name);
		FILE *file = fopen(path, "rb");
		if (!file)
			continue;
		char cmdline[4096];
		size_t got = fread(cmdline, 1, sizeof(cmdline) - 1, file);
		fclose(file);
		for (size_t i = 0; i < got; i++)
			cmdline[i] = cmdline[i] ? (char)tolower((unsigned char)cmdline[i]) : ' ';
		cmdline[got] = 0;
		if (strstr(cmdline, "eqgame.exe"))
		{
			found = true;
			break;
		}
	}
	closedir(proc);
	return found;
}

bool Archive_Start (const std::string &path, long long keep_bytes, bool check_eq)
{
	if (archive_running || (check_eq && Archive_EqRunning()))
		return false;
	if (archive_thread.joinable())
		archive_thread.join();
	archive_progress = 0;
	SetMessage("");
	archive_running = true;
	archive_thread = std::thread(ArchiveThread, path, keep_bytes);
	return true;
}

bool Archive_Running ()
{
	return archive_running;
}

float Archive_Progress ()
{
	return archive_progress;
}

std::string Archive_Message ()
{
	std::lock_guard<std::mutex> hold(message_lock);
	return archive_message;
}

void Archive_Shutdown ()
{
	if (archive_thread.joinable())
		archive_thread.join();
}

bool archive_window_open;

// File > Archive old log...: how much to keep, whether EQ is running, go
void UI_ArchiveWindow (bool *open)
{
	static int keep_mb = 128;
	static bool eq_running;
	static uint64_t checked_at;
	if (SDL_GetTicks() - checked_at > 1000)
	{
		eq_running = Archive_EqRunning();
		checked_at = SDL_GetTicks();
	}

	ImGui::SetNextWindowSize(ImVec2(620, 0), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Archive old log###archive", open, ImGuiWindowFlags_AlwaysAutoResize))
	{
		ImGui::End();
		return;
	}
	std::error_code ec;
	long long size = current_log.empty() ? 0 : (long long)fs::file_size(current_log, ec);
	ImGui::TextWrapped("EverQuest appends to one log forever. This moves everything but the newest part into a "
					   "compressed file in %s/archive and shortens the log. Fights already in history stay there.",
		Cfg_DataDir().c_str());
	ImGui::Separator();
	ImGui::Text("Log: %s", current_log.c_str());
	ImGui::Text("Size: %.1f MB", size / 1048576.0);
	ImGui::SetNextItemWidth(200);
	ImGui::SliderInt("MB to keep", &keep_mb, 16, 1024);

	if (eq_running)
		ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.4f, 1), "EverQuest is running: close it first (it keeps the log open).");
	bool can = !eq_running && !Archive_Running() && size > (long long)keep_mb * 1048576;
	ImGui::BeginDisabled(!can);
	if (ImGui::Button("Archive now"))
		Archive_Start(current_log, (long long)keep_mb * 1048576);
	ImGui::EndDisabled();
	if (!eq_running && size <= (long long)keep_mb * 1048576)
	{
		ImGui::SameLine();
		ImGui::TextDisabled("the log is smaller than that already");
	}
	if (Archive_Running())
		ImGui::ProgressBar(Archive_Progress(), ImVec2(-1, 0));

	// done: the main loop sees the shorter log and reads it again

	std::string message = Archive_Message();
	if (!message.empty())
		ImGui::TextWrapped("%s", message.c_str());
	ImGui::End();
}
