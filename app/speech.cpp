// speech.cpp -- Piper / espeak-ng speech and pw-play sounds, see speech.h.
//
// Piper: a reader thread copies its stdout into the SDL audio stream as it
// arrives. espeak-ng: a worker thread runs one process per queued line and
// pushes the WAV it prints (header skipped). Processes are started with
// posix_spawn and argument lists, never through a shell, so alert text
// can hold any characters.

#include "speech.h"
#include "app.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <fcntl.h>
#include <condition_variable>
#include <csignal>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

extern char **environ;

namespace fs = std::filesystem;

namespace
{
SDL_AudioStream *audio_stream;
int audio_rate;  // sample rate the stream expects
int running_engine = TTS_OFF;
std::string problem;

// piper
pid_t piper_pid;
int piper_in = -1;
int piper_out = -1;
std::thread piper_reader;

std::vector<pid_t> sound_players;  // pw-play children, reaped by Speech_Tick
uint64_t piper_last_write;  // SDL ticks of the last line sent to piper
std::atomic<uint64_t> piper_last_audio;  // SDL ticks of the last audio piper gave back

// eqlp: lines not yet handed to the engine, and the priority of the one it's saying
struct waiting_line_t
{
	std::string line;
	int priority = 0;
};
std::deque<waiting_line_t> waiting;
int saying_priority;

// espeak worker
std::thread espeak_worker;
std::mutex espeak_lock;
std::condition_variable espeak_wake;
std::deque<std::string> espeak_queue;
std::atomic<bool> espeak_quit;
std::atomic<pid_t> espeak_pid;

// runs argv with stdin/stdout on pipes when asked; extra_env is "KEY=value" or ""
pid_t Spawn (const std::vector<std::string> &args, int *stdin_fd, int *stdout_fd, const std::string &extra_env)
{
	int in_pipe[2] = { -1, -1 }, out_pipe[2] = { -1, -1 };
	if (stdin_fd && pipe2(in_pipe, O_CLOEXEC) != 0)
		return -1;
	if (stdout_fd && pipe2(out_pipe, O_CLOEXEC) != 0)
	{
		if (in_pipe[0] >= 0)  // don't leak the first pipe
		{
			close(in_pipe[0]);
			close(in_pipe[1]);
		}
		return -1;
	}

	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	if (stdin_fd)
		posix_spawn_file_actions_adddup2(&actions, in_pipe[0], 0);
	if (stdout_fd)
		posix_spawn_file_actions_adddup2(&actions, out_pipe[1], 1);
	posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);

	std::vector<char *> argv;
	std::transform(args.begin(), args.end(), std::back_inserter(argv),
		[] (const std::string &arg)
		{ return const_cast<char *>(arg.c_str()); });
	argv.push_back(nullptr);

	std::vector<char *> envp;
	for (char **e = environ; *e; e++)
		envp.push_back(*e);
	if (!extra_env.empty())
		envp.push_back(const_cast<char *>(extra_env.c_str()));
	envp.push_back(nullptr);

	pid_t pid = -1;
	if (posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), envp.data()) != 0)
		pid = -1;
	posix_spawn_file_actions_destroy(&actions);

	// failed (missing, not executable): close every pipe end, hand back none
	if (pid <= 0)
	{
		for (int fd : { in_pipe[0], in_pipe[1], out_pipe[0], out_pipe[1] })
		{
			if (fd >= 0)
				close(fd);
		}
		if (stdin_fd)
			*stdin_fd = -1;
		if (stdout_fd)
			*stdout_fd = -1;
		return -1;
	}

	if (stdin_fd)
	{
		close(in_pipe[0]);
		*stdin_fd = in_pipe[1];
	}
	if (stdout_fd)
	{
		close(out_pipe[1]);
		*stdout_fd = out_pipe[0];
	}
	return pid;
}

bool OpenAudio (int rate)
{
	if (audio_stream && audio_rate == rate)
		return true;
	if (audio_stream)
		SDL_DestroyAudioStream(audio_stream);

	SDL_AudioSpec spec = { SDL_AUDIO_S16LE, 1, rate };
	audio_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
	if (!audio_stream)
	{
		problem = std::string("audio: ") + SDL_GetError();
		return false;
	}
	audio_rate = rate;
	SDL_SetAudioStreamGain(audio_stream, cfg.tts_volume);
	SDL_ResumeAudioStreamDevice(audio_stream);
	return true;
}

// "audio": { "sample_rate": 22050 } from the voice's .onnx.json
int VoiceRate (const std::string &model)
{
	FILE *file = fopen((model + ".json").c_str(), "r");
	if (!file)
		return 22050;
	char buf[4096];
	size_t n = fread(buf, 1, sizeof(buf) - 1, file);
	fclose(file);
	buf[n] = 0;
	const char *at = strstr(buf, "\"sample_rate\"");
	const char *colon = at ? strchr(at, ':') : nullptr;
	return colon ? atoi(colon + 1) : 22050;
}

void PiperReader (int fd)
{
	// 16-bit samples: a read can end mid-sample, so an odd byte waits for
	// the next read instead of shifting every sample after it
	char buf[16384 + 1];
	int carried = 0;
	ssize_t got;
	while ((got = read(fd, buf + carried, sizeof(buf) - 1 - carried)) > 0)
	{
		int have = carried + (int)got;
		int whole = have & ~1;
		if (audio_stream && whole)
			SDL_PutAudioStreamData(audio_stream, buf, whole);
		piper_last_audio = SDL_GetTicks();
		carried = have - whole;
		if (carried)
			buf[0] = buf[whole];
	}
}

void StartPiper ()
{
	std::string dir = cfg.piper_dir;
	std::string exe = dir + "/piper";
	if (!fs::exists(exe))
	{
		problem = "piper not found in " + dir;
		return;
	}
	if (!fs::exists(cfg.piper_voice))
	{
		problem = "voice not found: " + cfg.piper_voice;
		return;
	}
	if (!OpenAudio(VoiceRate(cfg.piper_voice)))
		return;

	char length_scale[16];
	snprintf(length_scale, sizeof(length_scale), "%.2f", 1.0f / cfg.piper_speed);
	piper_pid = Spawn({ exe, "--model", cfg.piper_voice, "--espeak_data", dir + "/espeak-ng-data", "--length_scale",
						  length_scale, "--output-raw", "-q" },
		&piper_in, &piper_out, "LD_LIBRARY_PATH=" + dir);
	if (piper_pid <= 0)
	{
		problem = "could not start piper";
		return;
	}
	piper_reader = std::thread(PiperReader, piper_out);
}

void StopPiper ()
{
	if (piper_in >= 0)
		close(piper_in);  // piper exits at end of input
	piper_in = -1;
	if (piper_pid > 0)
	{
		kill(piper_pid, SIGTERM);
		waitpid(piper_pid, nullptr, 0);
	}
	piper_pid = 0;
	if (piper_reader.joinable())
		piper_reader.join();
	if (piper_out >= 0)
		close(piper_out);
	piper_out = -1;
}

void EspeakWorker ()
{
	while (!espeak_quit)
	{
		std::string text;
		{
			std::unique_lock<std::mutex> hold(espeak_lock);
			espeak_wake.wait(hold, []
				{ return espeak_quit || !espeak_queue.empty(); });
			if (espeak_quit)
				return;
			text = espeak_queue.front();
			espeak_queue.pop_front();
		}

		int out = -1;
		pid_t pid = Spawn({ "espeak-ng", "--stdout", "-s", std::to_string(cfg.espeak_speed), "--", text }, nullptr, &out, "");
		if (pid <= 0)
			continue;
		espeak_pid = pid;

		// a WAV: skip the 44-byte header, the rest is 16-bit mono at 22050
		std::vector<char> wav;
		char buf[16384];
		ssize_t got;
		while ((got = read(out, buf, sizeof(buf))) > 0)
			wav.insert(wav.end(), buf, buf + got);
		close(out);
		waitpid(pid, nullptr, 0);
		espeak_pid = 0;
		if (wav.size() > 44 && audio_stream)
			SDL_PutAudioStreamData(audio_stream, wav.data() + 44, (int)(wav.size() - 44));
	}
}

void StartEspeak ()
{
	if (!OpenAudio(22050))
		return;
	// is it installed?
	pid_t pid = Spawn({ "espeak-ng", "--version" }, nullptr, nullptr, "");
	int status = 1;
	if (pid > 0)
		waitpid(pid, &status, 0);
	if (pid <= 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
	{
		problem = "espeak-ng is not installed (sudo pacman -S espeak-ng)";
		return;
	}
	espeak_quit = false;
	espeak_worker = std::thread(EspeakWorker);
}

void StopEspeak ()
{
	{
		std::lock_guard<std::mutex> hold(espeak_lock);
		espeak_quit = true;
		espeak_queue.clear();
	}
	espeak_wake.notify_all();
	if (espeak_pid > 0)
		kill(espeak_pid, SIGTERM);
	if (espeak_worker.joinable())
		espeak_worker.join();
}
}

void Speech_Start ()
{
	Speech_Stop();
	problem.clear();
	if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO))
	{
		problem = std::string("audio: ") + SDL_GetError();
		return;
	}

	running_engine = cfg.tts_engine;
	if (running_engine == TTS_PIPER)
		StartPiper();
	else if (running_engine == TTS_ESPEAK)
		StartEspeak();
	else if (!OpenAudio(22050))
		return;
}

void Speech_Stop ()
{
	StopPiper();
	StopEspeak();
	if (audio_stream)
		SDL_DestroyAudioStream(audio_stream);
	audio_stream = nullptr;
	audio_rate = 0;
	running_engine = TTS_OFF;
}

namespace
{
// is the engine still saying (or about to say) the last line it was given?
bool Saying ()
{
	uint64_t now = SDL_GetTicks();
	if (audio_stream && SDL_GetAudioStreamQueued(audio_stream) > 0)
		return true;
	if (running_engine == TTS_PIPER && piper_in >= 0)
	{
		uint64_t heard = piper_last_audio;
		// audio comes in pieces: a short quiet gap isn't the end; no audio at all for 5 s is a line piper skipped
		return now - heard < 250 || (heard < piper_last_write && now - piper_last_write < 5000);
	}
	if (running_engine == TTS_ESPEAK)
	{
		std::lock_guard<std::mutex> hold(espeak_lock);
		return !espeak_queue.empty() || espeak_pid > 0;
	}
	return false;
}

// hands the engine one line
void SayNow (const std::string &text)
{
	std::string line = text;
	if (running_engine == TTS_PIPER && piper_in >= 0)
	{
		line += '\n';
		if (write(piper_in, line.data(), line.size()) < 0)
		{
			// piper is gone (SIGPIPE is ignored, so this is EPIPE): stop using it
			close(piper_in);
			piper_in = -1;
			problem = "piper stopped";
		}
		piper_last_write = SDL_GetTicks();
	}
	else if (running_engine == TTS_ESPEAK)
	{
		std::lock_guard<std::mutex> hold(espeak_lock);
		espeak_queue.push_back(line);
		espeak_wake.notify_one();
	}
}

// the next waiting line goes to the engine once it's done with the last
void Pump ()
{
	if (waiting.empty() || Saying())
		return;
	saying_priority = waiting.front().priority;
	SayNow(waiting.front().line);
	waiting.pop_front();
}
}

void Speech_Say (const std::string &text, int priority)
{
	if (text.empty())
		return;
	if (audio_stream)
		SDL_SetAudioStreamGain(audio_stream, cfg.tts_volume);

	// one line per utterance (piper reads stdin line by line), and only
	// speakable characters: packs hold stray ^ ~ _ that voices read aloud
	std::string line;
	for (char c : text)
	{
		if (isalnum((unsigned char)c) || strchr(" .,!?;:'\"-()", c))
			line += c;
		else if (c == '\n' || c == '\r' || c == '_' || c == '/')
			line += ' ';
	}
	if (line.find_first_not_of(" .,!?;:'\"-()") == std::string::npos)
		return;

	// eqlp: less urgent lines still waiting are dropped, and a less urgent line being said is cut off
	// (EQLogParser's AudioManager); as urgent or more waits its turn
	waiting.erase(std::remove_if(waiting.begin(), waiting.end(), [priority] (const waiting_line_t &other)
					  { return other.priority > priority; }),
		waiting.end());
	if (Saying() && saying_priority > priority)
	{
		std::deque<waiting_line_t> kept;
		kept.swap(waiting);
		Speech_Silence();
		waiting.swap(kept);
	}
	waiting.push_back({ line, priority });
	Pump();
}

void Speech_Silence ()
{
	// lines piper already took in would keep coming out of its pipe:
	// when it may still be speaking, start it over
	bool piper_busy = running_engine == TTS_PIPER && piper_pid > 0 && ((audio_stream && SDL_GetAudioStreamQueued(audio_stream) > 0) || SDL_GetTicks() - piper_last_write < 3000);
	if (piper_busy)
	{
		StopPiper();
		StartPiper();
	}
	if (audio_stream)
		SDL_ClearAudioStream(audio_stream);

	waiting.clear();
	saying_priority = 0;
	std::lock_guard<std::mutex> hold(espeak_lock);
	espeak_queue.clear();
	if (espeak_pid > 0)
		kill(espeak_pid, SIGTERM);  // the line it is saying now
}

void Speech_PlaySound (const std::string &path)
{
	if (path.empty())
		return;
	char volume[16];
	snprintf(volume, sizeof(volume), "%.2f", cfg.tts_volume);
	// "--": a path from an imported pack can't pass itself off as an option
	pid_t pid = Spawn({ "pw-play", "--volume", volume, "--", path }, nullptr, nullptr, "");
	if (pid > 0)
		sound_players.push_back(pid);
}

std::string Speech_Problem ()
{
	return problem;
}

void Speech_Tick ()
{
	// reap only our own children: the espeak worker waits for its own, and
	// SDL may run helpers (file dialogs) it waits for itself
	sound_players.erase(std::remove_if(sound_players.begin(), sound_players.end(),
							[] (pid_t pid)
							{ return waitpid(pid, nullptr, WNOHANG) != 0; }),
		sound_players.end());

	if (piper_pid > 0 && waitpid(piper_pid, nullptr, WNOHANG) == piper_pid)
	{
		piper_pid = 0;
		if (piper_in >= 0)
			close(piper_in);
		piper_in = -1;
		problem = "piper stopped";
	}
	Pump();
}
