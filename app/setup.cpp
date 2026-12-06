// setup.cpp -- the first-run setup: your log, a voice, the overlays.
//
// Shows on the first start (and from File > Setup...). The voice step can
// download Piper and a natural voice in one click: the Piper program from
// its GitHub release and the "Amy" voice from Hugging Face, about 90 MB,
// into ~/.local/share/eq-linux-parse. Nothing downloads until the button is
// pressed. Downloads run curl and tar with argument lists (no shell) on a
// background thread; the voice's settings file is then fixed for the 2023
// Piper program (src/piper_voice.cpp).

#include "app.h"
#include "files.h"
#include "imgui.h"
#include "piper_voice.h"
#include "speech.h"

#include <algorithm>
#include <atomic>
#include <csignal>
#include <fcntl.h>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <numeric>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>

namespace fs = std::filesystem;
extern char	**environ;

bool	setup_window_open;

namespace
{
struct download_t
{
	const char	*url;
	const char	*file;			// where it goes, under the data folder
	long long	bytes;			// its size, for the progress bar
};

const download_t	downloads[] =
{
	{ "https://github.com/rhasspy/piper/releases/download/2023.11.14-2/piper_linux_x86_64.tar.gz",
		"piper_linux_x86_64.tar.gz", 26460462 },
	{ "https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/amy/medium/en_US-amy-medium.onnx",
		"voices/en_US-amy-medium.onnx", 63221984 },
	{ "https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/amy/medium/en_US-amy-medium.onnx.json",
		"voices/en_US-amy-medium.onnx.json", 6289 },
};

std::thread			voice_thread;
std::atomic<pid_t>	running_child { -1 };		// the curl or tar going now, so quitting can stop it
std::atomic<bool>	voice_cancel;
std::atomic<bool>	voice_running;
std::atomic<bool>	voice_done;
std::mutex			status_lock;
std::string			voice_status;

void SetStatus (const std::string &text)
{
	std::lock_guard<std::mutex>	hold(status_lock);
	voice_status = text;
}

std::string Status ()
{
	std::lock_guard<std::mutex>	hold(status_lock);
	return voice_status;
}

// runs a program (no shell) and waits; true when it exits 0
bool Run (const std::vector<std::string> &args)
{
	if (voice_cancel)
		return false;		// quitting: start nothing new
	std::vector<char *>	argv;
	std::transform(args.begin(), args.end(), std::back_inserter(argv),
		[](const std::string &arg) { return const_cast<char *>(arg.c_str()); });
	argv.push_back(nullptr);
	posix_spawn_file_actions_t	actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
	pid_t	pid = -1;
	int		failed = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
	posix_spawn_file_actions_destroy(&actions);
	if (failed)
		return false;
	running_child = pid;
	int	status = 0;
	waitpid(pid, &status, 0);
	running_child = -1;
	return !voice_cancel && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// download, unpack, fix: on its own thread
void FetchVoice ()
{
	std::string		data = Cfg_DataDir();
	std::error_code	ec;
	fs::create_directories(data + "/voices", ec);
	for (const download_t &download : downloads)
	{
		if (voice_cancel)
			break;
		std::string	target = data + "/" + download.file;
		if (fs::exists(target, ec) && (long long)fs::file_size(target, ec) == download.bytes)
			continue;		// already here (a download that stopped half way gets fetched again)
		SetStatus(std::string("Downloading ") + fs::path(download.file).filename().string() + "...");
		std::string	partial = target + ".part";
		// gives up when connecting takes 20 s or the download stalls (under 1 KB/s for 30 s)
		if (!Run({ "curl", "-q", "-L", "-f", "-s", "--retry", "2", "--connect-timeout", "20",
			"--speed-limit", "1024", "--speed-time", "30", "-o", partial, "--", download.url }))
		{
			fs::remove(partial, ec);
			SetStatus("The download failed. Check your connection and try again (it needs curl).");
			voice_running = false;
			return;
		}
		fs::rename(partial, target, ec);
	}

	SetStatus("Unpacking Piper...");
	std::string	archive = data + "/piper_linux_x86_64.tar.gz";
	if (!Run({ "tar", "-xzf", archive, "-C", data }))
	{
		SetStatus("Unpacking Piper failed (it needs tar).");
		voice_running = false;
		return;
	}
	fs::remove(archive, ec);

	int			removed = 0;
	std::string	error;
	if (!PiperVoice_Fix(data + "/voices/en_US-amy-medium.onnx.json", &removed, &error))
	{
		SetStatus("Fixing the voice failed: " + error);
		voice_running = false;
		return;
	}
	SetStatus("Piper and the Amy voice are ready.");
	voice_done = true;
	voice_running = false;
}

// bytes downloaded so far, of all three files
long long Downloaded ()
{
	std::string		data = Cfg_DataDir();
	std::error_code	ec;
	long long		total = 0;
	for (const download_t &download : downloads)
	{
		std::string	target = data + "/" + download.file;
		for (const std::string &path : { target, target + ".part" })
		{
			if (fs::exists(path, ec))
				total += (long long)fs::file_size(path, ec);
		}
	}
	return total;
}

bool PiperInstalled ()
{
	std::error_code	ec;
	return fs::exists(cfg.piper_dir + "/piper", ec) && fs::exists(cfg.piper_voice, ec);
}

bool EspeakInstalled ()
{
	static const char *const	places[] = { "/usr/bin/espeak-ng", "/usr/local/bin/espeak-ng" };
	return std::any_of(std::begin(places), std::end(places), [](const char *path)
	{
		std::error_code	ec;
		return fs::exists(path, ec);
	});
}

void Step (int number, const char *title)
{
	ImGui::Spacing();
	ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%d.", number);
	ImGui::SameLine();
	ImGui::TextUnformatted(title);
	ImGui::Separator();
}

void Wrapped (const char *text)
{
	ImGui::PushTextWrapPos(0);
	ImGui::TextUnformatted(text);
	ImGui::PopTextWrapPos();
}
}

// --fetch-voice: the same download, without the window; prints how it went
bool Setup_FetchVoiceNow ()
{
	voice_running = true;
	FetchVoice();
	printf("%s\n", Status().c_str());
	return voice_done.exchange(false);
}

// first start: no settings file yet
void Setup_FirstRun ()
{
	if (!cfg.setup_done)
		setup_window_open = true;
}

// quitting mid-download stops curl rather than waiting for 90 MB
void Setup_Shutdown ()
{
	voice_cancel = true;
	pid_t	child = running_child;
	if (child > 0)
		kill(child, SIGTERM);
	if (voice_thread.joinable())
		voice_thread.join();
}

void UI_SetupWindow (bool *open)
{
	ImGui::SetNextWindowSize(ImVec2(640, 560), ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
	if (!ImGui::Begin("Welcome to EQ-Linux-Parse###setup", open))
	{
		ImGui::End();
		return;
	}
	Wrapped("A few things to get you going. You can come back to this any time from File > Setup.");

	// 1. the log
	Step(1, "Your EverQuest log");
	if (current_log.empty())
	{
		Wrapped("No EverQuest log found yet. In the game, type /log on. EverQuest then writes eqlog_<you>_<server>.txt "
			"in its Logs folder, and this finds it on its own. If your EverQuest is somewhere unusual, open the log yourself.");
	}
	else
	{
		ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.5f, 1.0f), "Following:");
		ImGui::SameLine();
		ImGui::TextWrapped("%s", current_log.c_str());
		Wrapped("If that's not the character you play now, follow the newest log or open another.");
	}
	if (ImGui::Button("Open log..."))
		App_ShowOpenDialog(SDL_GetKeyboardFocus(), PICK_LOG);
	ImGui::SameLine();
	if (ImGui::Button("Follow newest live log"))
	{
		std::string	live = Session_FindLiveLog();
		if (!live.empty() && App_OpenLog(live, false))
			cfg.log_path.clear();
	}

	// 2. a voice
	Step(2, "A voice for your alerts");
	if (PiperInstalled() && !voice_running)
	{
		ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.5f, 1.0f), "Piper is installed.");
		if (cfg.tts_engine != TTS_PIPER && ImGui::Button("Use Piper"))
		{
			cfg.tts_engine = TTS_PIPER;
			Speech_Start();
		}
	}
	else if (voice_running)
	{
		long long	total = std::accumulate(std::begin(downloads), std::end(downloads), 0LL,
			[](long long sum, const download_t &download) { return sum + download.bytes; });
		float	share = (float)Downloaded() / (float)total;
		char	label[64];
		snprintf(label, sizeof(label), "%.0f of %.0f MB", Downloaded() / 1048576.0, total / 1048576.0);
		ImGui::ProgressBar(std::min(share, 1.0f), ImVec2(-1, 0), label);
		ImGui::TextUnformatted(Status().c_str());
	}
	else
	{
		Wrapped("Triggers can read alerts out loud. Piper sounds natural and runs on your own computer. One click "
			"downloads it and the \"Amy\" voice (about 90 MB, from Piper's GitHub page and Hugging Face) into "
			"~/.local/share/eq-linux-parse.");
		if (ImGui::Button("Download Piper and a voice"))
		{
			if (voice_thread.joinable())
				voice_thread.join();
			voice_running = true;
			voice_done = false;
			SetStatus("Starting...");
			voice_thread = std::thread(FetchVoice);
		}
		std::string	status = Status();
		if (!status.empty())
			ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.4f, 1.0f), "%s", status.c_str());
		if (EspeakInstalled())
		{
			ImGui::SameLine();
			if (ImGui::Button("Use espeak-ng instead"))
			{
				cfg.tts_engine = TTS_ESPEAK;
				Speech_Start();
			}
		}
		else
			Wrapped("Or install espeak-ng with your package manager for a small, robotic voice.");
	}
	// a finished download switches to Piper and says hello
	if (voice_done.exchange(false))
	{
		// use what was just downloaded, whatever the settings pointed at before
		cfg.piper_dir = Cfg_DataDir() + "/piper";
		cfg.piper_voice = Cfg_DataDir() + "/voices/en_US-amy-medium.onnx";
		cfg.tts_engine = TTS_PIPER;
		Speech_Start();
		Speech_Say("Hello " + std::string(Log_Player()) + ", your voice is ready.", true);
	}
	if (cfg.tts_engine != TTS_OFF && !voice_running)
	{
		if (ImGui::Button("Say hello"))
			Speech_Say("Hello " + std::string(Log_Player()) + ", triggers are ready.", true);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(160);
		ImGui::SliderFloat("Volume", &cfg.tts_volume, 0.0f, 1.0f, "%.2f");
		std::string	problem = Speech_Problem();
		if (!problem.empty())
			ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.4f, 1.0f), "%s", problem.c_str());
	}

	// 3. the overlays
	Step(3, "The overlays");
	Wrapped("Play EverQuest windowed or borderless so the overlays can sit on top of it. While they're unlocked "
		"they show a gold frame: drag them where you want them and drag a corner to resize. Then lock them, and "
		"your clicks go straight through to the game.");
	ImGui::Checkbox("DPS meter", &cfg.overlay_on);
	ImGui::SameLine();
	ImGui::Checkbox("Alerts window", &cfg.alerts_on);
	ImGui::SameLine();
	ImGui::Checkbox("Floating combat text", &cfg.fct_on);
	if (ImGui::Button(cfg.overlay_locked ? "Unlock to move them" : "Lock them in place"))
		cfg.overlay_locked = !cfg.overlay_locked;

	// 4. done
	Step(4, "That's it");
	Wrapped("Triggers > Edit triggers imports your guild's EQLogParser or GINA packs. File > Settings has every "
		"option. The wiki on GitHub explains everything.");
	if (ImGui::Button("Done"))
	{
		cfg.setup_done = true;
		*open = false;
		Cfg_Save();
	}
	ImGui::End();
}
