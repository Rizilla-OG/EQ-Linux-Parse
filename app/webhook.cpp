// webhook.cpp -- posts trigger text to Discord (or any webhook) with curl.
//
// Each post runs `curl` with an argument list (never a shell) and the JSON
// body on its stdin, so neither the URL nor the text can run anything. curl
// runs in the background; finished ones are reaped each frame. Discord
// takes at most 2000 characters, so longer text is cut. At most 5 posts go
// out in 10 s, so a trigger on a busy line can't flood a channel. A post can
// carry files instead (the parse picture, the raid report as .txt files).

#include "app.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <iterator>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace
{
std::vector<pid_t> posting;

std::string Json (const std::string &text)
{
	std::string out = "\"";
	for (char ch : text)
	{
		switch (ch)
		{
		case '"':
			out += "\\\"";
			break;
		case '\\':
			out += "\\\\";
			break;
		case '\n':
			out += "\\n";
			break;
		case '\r':
			break;
		case '\t':
			out += "\\t";
			break;
		default:
			if ((unsigned char)ch < 0x20)
				break;
			out += ch;
		}
	}
	return out + "\"";
}

// starts one curl for one post; its pid, or -1
pid_t Send (const std::string &url, const std::string &text)
{
	std::string body = "{\"content\":" + Json(text.substr(0, 2000)) + "}";

	int in[2];
	if (pipe2(in, O_CLOEXEC) != 0)
		return -1;
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, in[0], 0);
	posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
	const char *argv[] = { "curl", "-q", "-s", "-m", "15", "-X", "POST", "-H", "Content-Type: application/json",
		"--data-binary", "@-", "--", url.c_str(), nullptr };
	pid_t pid = -1;
	if (posix_spawnp(&pid, "curl", &actions, nullptr, const_cast<char *const *>(argv), environ) != 0)
		pid = -1;
	posix_spawn_file_actions_destroy(&actions);
	close(in[0]);
	if (pid > 0)
	{
		ssize_t wrote = write(in[1], body.data(), body.size());
		(void)wrote;  // a failed write just means curl sends nothing
	}
	close(in[1]);
	return pid;
}

// a message with files attached (a picture, the raid report's .txt parts):
// multipart, each file read from disk by curl; the text goes as a plain form
// value (--form-string), so nothing in it reads as a file. Discord takes up
// to 10 files a message.
pid_t SendFiles (const std::string &url, const std::string &text, const std::vector<webhook_file_t> &files)
{
	std::string payload_arg = "payload_json={\"content\":" + Json(text.substr(0, 2000)) + "}";
	std::vector<std::string> file_args;
	for (size_t index = 0; index < files.size() && index < 10; index++)
	{
		const webhook_file_t &file = files[index];
		file_args.push_back("files[" + std::to_string(index) + "]=@" + file.path + ";type=" + file.type + ";filename=" + file.name);
	}
	std::vector<const char *> argv = { "curl", "-q", "-s", "-m", "30", "--form-string", payload_arg.c_str() };
	for (const std::string &file_arg : file_args)
	{
		argv.push_back("-F");
		argv.push_back(file_arg.c_str());
	}
	argv.insert(argv.end(), { "--", url.c_str(), nullptr });
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
	pid_t pid = -1;
	if (posix_spawnp(&pid, "curl", &actions, nullptr, const_cast<char *const *>(argv.data()), environ) != 0)
		pid = -1;
	posix_spawn_file_actions_destroy(&actions);
	return pid;
}

// a post with files: its curl, and the files to delete once it's done
struct file_post_t
{
	pid_t pid = -1;
	std::vector<webhook_file_t> files;
};
std::vector<file_post_t> posting_files;

void DeleteFiles (const std::vector<webhook_file_t> &files)
{
	for (const webhook_file_t &file : files)
		unlink(file.path.c_str());
}
}

void Webhook_Post (const std::string &url, const std::string &text)
{
	if (url.compare(0, 8, "https://") != 0)  // webhooks are https; anything else is a typo
		return;
	// at most 5 posts in 10 s (Discord's own limit is near that); the rest are dropped
	// cppcheck-suppress constVariable ; written through 'oldest' below
	static uint64_t recent[5];
	uint64_t now_ms = SDL_GetTicks();
	uint64_t *oldest = std::min_element(recent, recent + 5);
	if (*oldest && now_ms - *oldest < 10000)
		return;
	*oldest = now_ms;
	if (posting.size() >= 8)  // curl still busy with earlier posts
		return;
	pid_t pid = Send(url, text);
	if (pid > 0)
		posting.push_back(pid);
}

void Webhook_PostFiles (const std::string &url, const std::string &text, const std::vector<webhook_file_t> &files)
{
	pid_t pid = url.compare(0, 8, "https://") == 0 ? SendFiles(url, text, files) : -1;
	if (pid > 0)
		posting_files.push_back({ pid, files });
	else
		DeleteFiles(files);
}

void Webhook_PostImage (const std::string &url, const std::string &text, const std::string &png_path)
{
	Webhook_PostFiles(url, text, { { png_path, "parse.png", "image/png" } });
}

bool Webhook_Busy ()
{
	return !posting_files.empty();
}

void Webhook_Tick ()
{
	posting.erase(std::remove_if(posting.begin(), posting.end(),
					  [] (pid_t pid)
					  { return waitpid(pid, nullptr, WNOHANG) != 0; }),
		posting.end());
	for (size_t index = 0; index < posting_files.size();)
	{
		if (waitpid(posting_files[index].pid, nullptr, WNOHANG) == 0)
		{
			index++;
			continue;
		}
		DeleteFiles(posting_files[index].files);
		posting_files.erase(posting_files.begin() + index);
	}
}
