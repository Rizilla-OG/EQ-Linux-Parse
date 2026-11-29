// webhook.cpp -- posts trigger text to Discord (or any webhook) with curl.
//
// Each post runs `curl` with an argument list (never a shell) and the JSON
// body on its stdin, so neither the URL nor the text can run anything. curl
// runs in the background; finished ones are reaped each frame. Discord
// takes at most 2000 characters, so longer text is cut. At most 5 posts go
// out in 10 s, so a trigger on a busy line can't flood a channel.

#include "app.h"

#include <algorithm>
#include <deque>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char	**environ;

namespace
{
std::vector<pid_t>	posting;

std::string Json (const std::string &text)
{
	std::string	out = "\"";
	for (char ch : text)
	{
		switch (ch)
		{
		case '"':	out += "\\\""; break;
		case '\\':	out += "\\\\"; break;
		case '\n':	out += "\\n"; break;
		case '\r':	break;
		case '\t':	out += "\\t"; break;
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
	std::string	body = "{\"content\":" + Json(text.substr(0, 2000)) + "}";

	int	in[2];
	if (pipe2(in, O_CLOEXEC) != 0)
		return -1;
	posix_spawn_file_actions_t	actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, in[0], 0);
	posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
	const char	*argv[] = { "curl", "-q", "-s", "-m", "15", "-X", "POST", "-H", "Content-Type: application/json",
		"--data-binary", "@-", "--", url.c_str(), nullptr };
	pid_t	pid = -1;
	if (posix_spawnp(&pid, "curl", &actions, nullptr, (char *const *)argv, environ) != 0)
		pid = -1;
	posix_spawn_file_actions_destroy(&actions);
	close(in[0]);
	if (pid > 0)
	{
		ssize_t	wrote = write(in[1], body.data(), body.size());
		(void)wrote;		// a failed write just means curl sends nothing
	}
	close(in[1]);
	return pid;
}

// a message in parts (the raid report): sent one at a time, in order, each
// after the last has gone, and never dropped by the trigger limit
struct queued_t
{
	std::string	url, text;
};
std::deque<queued_t>	in_order;
pid_t					in_order_pid = -1;
}

void Webhook_Post (const std::string &url, const std::string &text)
{
	if (url.compare(0, 8, "https://") != 0)		// webhooks are https; anything else is a typo
		return;
	// at most 5 posts in 10 s (Discord's own limit is near that); the rest are dropped
	static uint64_t	recent[5];
	uint64_t		now_ms = SDL_GetTicks();
	uint64_t		*oldest = std::min_element(recent, recent + 5);
	if (*oldest && now_ms - *oldest < 10000)
		return;
	*oldest = now_ms;
	if (posting.size() >= 8)		// curl still busy with earlier posts
		return;
	pid_t	pid = Send(url, text);
	if (pid > 0)
		posting.push_back(pid);
}

bool Webhook_PostInOrder (const std::string &url, const std::vector<std::string> &parts)
{
	if (url.compare(0, 8, "https://") != 0)
		return false;
	for (const std::string &part : parts)
		in_order.push_back({ url, part });
	return true;
}

size_t Webhook_Waiting ()
{
	return in_order.size() + (in_order_pid > 0 ? 1 : 0);
}

void Webhook_Tick ()
{
	posting.erase(std::remove_if(posting.begin(), posting.end(),
		[](pid_t pid) { return waitpid(pid, nullptr, WNOHANG) != 0; }), posting.end());
	// the in-order queue: the next part once the last one's curl is done
	if (in_order_pid > 0 && waitpid(in_order_pid, nullptr, WNOHANG) != 0)
		in_order_pid = -1;
	if (in_order_pid <= 0 && !in_order.empty())
	{
		in_order_pid = Send(in_order.front().url, in_order.front().text);
		in_order.pop_front();
	}
}
