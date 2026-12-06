// discord_voice.cpp -- who is talking in your Discord voice channel.
//
// Talks to the Discord desktop app over its local RPC socket
// ($XDG_RUNTIME_DIR/discord-ipc-N, also the Flatpak and Snap places). Each
// frame there is an 8-byte header (opcode, length, little-endian) and JSON.
// It signs in as Discord's own StreamKit overlay app, the way the Discover
// overlay does: the first time, Discord asks "Authorize?" once; the code it
// gives is traded for a token at streamkit.discord.com (curl), and the token
// is kept in ~/.local/state/eq-linux-parse/discord_token (owner-only, and out
// of settings backups). Then it asks for the selected voice channel, follows
// channel switches, and listens for SPEAKING_START/STOP and members coming,
// going and muting. Avatars come from Discord's CDN with curl, cached in
// ~/.cache/eq-linux-parse/avatars.
//
// Everything runs on the main loop: the socket never blocks, and curl runs
// in the background and is reaped each frame. No Discord running: it tries
// again every 10 s and costs nothing in between.

#include "app.h"
#include "json.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <iterator>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace fs = std::filesystem;

namespace
{
// eqlp: Discord's StreamKit overlay app; anyone can sign in with it, no developer app needed
const char *const STREAMKIT_CLIENT_ID = "207646673902501888";
const uint64_t RETRY_MS = 10000;

enum
{
	OP_HANDSHAKE = 0,
	OP_FRAME = 1,
	OP_CLOSE = 2,
	OP_PING = 3,
	OP_PONG = 4,
};

int socket_fd = -1;
uint64_t next_try_ms;
std::string read_buffer;
std::string status = "Off";
std::string channel_id;  // the voice channel we follow ("" = none)
std::string channel_name;
std::vector<voice_member_t> members;

// a curl in the background: the token trade or an avatar download
struct fetch_t
{
	pid_t pid = -1;
	int out_fd = -1;  // stdout, for the token trade
	std::string output;
	std::string avatar_user;  // "" = token trade
	std::string avatar_path;
};
std::vector<fetch_t> fetches;

std::string StateDir ()
{
	const char *xdg = getenv("XDG_STATE_HOME");
	const char *home = getenv("HOME");
	return xdg && *xdg ? std::string(xdg) + "/eq-linux-parse" : std::string(home ? home : ".") + "/.local/state/eq-linux-parse";
}

std::string AvatarDir ()
{
	const char *xdg = getenv("XDG_CACHE_HOME");
	const char *home = getenv("HOME");
	return (xdg && *xdg ? std::string(xdg) : std::string(home ? home : ".") + "/.cache") + "/eq-linux-parse/avatars";
}

std::string TokenPath ()
{
	return StateDir() + "/discord_token";
}

std::string LoadToken ()
{
	FILE *file = fopen(TokenPath().c_str(), "r");
	if (!file)
		return "";
	char line[512] = "";
	if (!fgets(line, sizeof(line), file))
		line[0] = 0;
	fclose(file);
	std::string token = line;
	while (!token.empty() && (token.back() == '\n' || token.back() == '\r'))
		token.pop_back();
	return token;
}

void SaveToken (const std::string &token)
{
	std::error_code ec;
	fs::create_directories(StateDir(), ec);
	int fd = open(TokenPath().c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0)
		return;
	ssize_t wrote = write(fd, token.data(), token.size());
	(void)wrote;
	close(fd);
}

std::string Quote (const std::string &text)
{
	std::string out = "\"";
	for (char ch : text)
	{
		if (ch == '"' || ch == '\\')
			out += '\\';
		if ((unsigned char)ch >= 0x20)
			out += ch;
	}
	return out + "\"";
}

// ids, hashes and tokens only: letters, digits, '_' '-' '.'
bool SafeWord (const std::string &text)
{
	return !text.empty() && std::all_of(text.begin(), text.end(),
								[] (char ch)
								{ return isalnum((unsigned char)ch) || ch == '_' || ch == '-' || ch == '.'; });
}

void Disconnect (const char *why)
{
	if (socket_fd >= 0)
		close(socket_fd);
	socket_fd = -1;
	read_buffer.clear();
	channel_id.clear();
	channel_name.clear();
	members.clear();
	status = why;
	next_try_ms = SDL_GetTicks() + RETRY_MS;
}

void SendFrame (int opcode, const std::string &json)
{
	if (socket_fd < 0)
		return;
	std::string frame(8, '\0');
	const uint32_t header[2] = { (uint32_t)opcode, (uint32_t)json.size() };  // little-endian on x86/ARM
	memcpy(&frame[0], header, 8);
	frame += json;
	// small frames into a local socket: a full buffer here means Discord is stuck
	if (send(socket_fd, frame.data(), frame.size(), MSG_NOSIGNAL) != (ssize_t)frame.size())
		Disconnect("Lost Discord");
}

void Command (const char *cmd, const std::string &args, const char *evt = nullptr)
{
	static unsigned nonce;
	std::string json = std::string("{\"cmd\":\"") + cmd + "\",\"args\":" + args;
	if (evt)
		json += std::string(",\"evt\":\"") + evt + "\"";
	json += ",\"nonce\":\"" + std::to_string(++nonce) + "\"}";
	SendFrame(OP_FRAME, json);
}

bool TryConnect ()
{
	std::vector<std::string> dirs;
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	std::string base = runtime && *runtime ? runtime : "/tmp";
	for (const char *sub : { "", "/app/com.discordapp.Discord", "/app/com.discordapp.DiscordCanary", "/snap.discord" })
		dirs.push_back(base + sub);
	for (const std::string &dir : dirs)
	{
		for (int index = 0; index < 10; index++)
		{
			std::string path = dir + "/discord-ipc-" + std::to_string(index);
			sockaddr_un address = {};
			if (path.size() >= sizeof(address.sun_path))
				continue;
			address.sun_family = AF_UNIX;
			memcpy(address.sun_path, path.c_str(), path.size() + 1);
			int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
			if (fd < 0)
				return false;
			if (connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0)
			{
				fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
				socket_fd = fd;
				SendFrame(OP_HANDSHAKE, std::string("{\"v\":1,\"client_id\":\"") + STREAMKIT_CLIENT_ID + "\"}");
				status = "Signing in to Discord";
				return true;
			}
			close(fd);
		}
	}
	return false;
}

// curl with an argument list (never a shell); stdout kept when out_fd is wanted
fetch_t StartCurl (const std::vector<std::string> &args, const std::string &body, bool keep_output)
{
	fetch_t fetch;
	int in[2] = { -1, -1 }, out[2] = { -1, -1 };
	if (pipe2(in, O_CLOEXEC) != 0)
		return fetch;
	if (keep_output && pipe2(out, O_CLOEXEC) != 0)
	{
		close(in[0]);
		close(in[1]);
		return fetch;
	}
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, in[0], 0);
	if (keep_output)
		posix_spawn_file_actions_adddup2(&actions, out[1], 1);
	else
		posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
	std::vector<const char *> argv = { "curl", "-q", "-s", "-f", "-m", "15" };
	std::transform(args.begin(), args.end(), std::back_inserter(argv), [] (const std::string &arg)
		{ return arg.c_str(); });
	argv.push_back(nullptr);
	if (posix_spawnp(&fetch.pid, "curl", &actions, nullptr, const_cast<char *const *>(argv.data()), environ) != 0)
		fetch.pid = -1;
	posix_spawn_file_actions_destroy(&actions);
	close(in[0]);
	if (fetch.pid > 0 && !body.empty())
	{
		ssize_t wrote = write(in[1], body.data(), body.size());
		(void)wrote;
	}
	close(in[1]);
	if (keep_output)
	{
		close(out[1]);
		if (fetch.pid > 0)
		{
			fcntl(out[0], F_SETFL, fcntl(out[0], F_GETFL) | O_NONBLOCK);
			fetch.out_fd = out[0];
		}
		else
			close(out[0]);
	}
	return fetch;
}

// the code from "Authorize" becomes a token at StreamKit's token page
void TradeCode (const std::string &code)
{
	fetch_t fetch = StartCurl({ "-X", "POST", "-H", "Content-Type: application/json", "--data-binary", "@-", "--",
								  "https://streamkit.discord.com/overlay/token" },
		"{\"code\":" + Quote(code) + "}", true);
	if (fetch.pid > 0)
		fetches.push_back(fetch);
	else
		Disconnect("curl is missing");
}

void FetchAvatar (voice_member_t *member)
{
	if (!SafeWord(member->id) || !SafeWord(member->avatar))
		return;
	std::string path = AvatarDir() + "/" + member->id + "_" + member->avatar + ".png";
	std::error_code ec;
	if (fs::exists(path, ec))
	{
		member->avatar_path = path;
		return;
	}
	if (std::any_of(fetches.begin(), fetches.end(), [&path] (const fetch_t &fetch)
			{ return fetch.avatar_path == path; }))
		return;  // already on its way
	fs::create_directories(AvatarDir(), ec);
	std::string part = path + ".part";
	fetch_t fetch = StartCurl({ "-o", part, "--", "https://cdn.discordapp.com/avatars/" + member->id + "/" + member->avatar + ".png?size=64" }, "", false);
	fetch.avatar_user = member->id;
	fetch.avatar_path = path;
	if (fetch.pid > 0)
		fetches.push_back(fetch);
}

voice_member_t *FindMember (const std::string &id)
{
	auto found = std::find_if(members.begin(), members.end(), [&id] (const voice_member_t &member)
		{ return member.id == id; });
	return found == members.end() ? nullptr : &*found;
}

// a voice state (from GET_SELECTED_VOICE_CHANNEL or VOICE_STATE_*) into the list
void TakeVoiceState (const json_t &data)
{
	const json_t &user = data.Get("user");
	const std::string &id = user.Get("id").Str();
	if (id.empty())
		return;
	voice_member_t *member = FindMember(id);
	if (!member)
	{
		members.push_back(voice_member_t());
		member = &members.back();
		member->id = id;
	}
	// eqlp: the server nickname, else the display name, else the user name
	const std::string &nick = data.Get("nick").Str();
	const std::string &global_name = user.Get("global_name").Str();
	member->name = !nick.empty() ? nick : !global_name.empty() ? global_name
															   : user.Get("username").Str();
	const json_t &state = data.Get("voice_state");
	member->muted = state.Get("mute").Bool() || state.Get("self_mute").Bool() || state.Get("suppress").Bool();
	member->deafened = state.Get("deaf").Bool() || state.Get("self_deaf").Bool();
	const std::string &avatar = user.Get("avatar").Str();
	if (avatar != member->avatar)
	{
		member->avatar = avatar;
		member->avatar_path.clear();
		FetchAvatar(member);
	}
}

void FollowChannel (const std::string &id)
{
	static const char *const events[] = { "VOICE_STATE_CREATE", "VOICE_STATE_UPDATE", "VOICE_STATE_DELETE",
		"SPEAKING_START", "SPEAKING_STOP" };
	if (!channel_id.empty() && SafeWord(channel_id))
	{
		for (const char *evt : events)
			Command("UNSUBSCRIBE", "{\"channel_id\":\"" + channel_id + "\"}", evt);
	}
	channel_id.clear();
	channel_name.clear();
	members.clear();
	status = "Not in a voice channel";
	if (id.empty() || !SafeWord(id))
		return;
	channel_id = id;
	for (const char *evt : events)
		Command("SUBSCRIBE", "{\"channel_id\":\"" + channel_id + "\"}", evt);
	Command("GET_SELECTED_VOICE_CHANNEL", "{}");
}

void Authorize ()
{
	status = "Click Authorize in Discord";
	Command("AUTHORIZE", std::string("{\"client_id\":\"") + STREAMKIT_CLIENT_ID + "\",\"scopes\":[\"rpc\",\"messages.read\",\"rpc.notifications.read\"],\"prompt\":\"none\"}");
}

void Authenticate (const std::string &token)
{
	if (!SafeWord(token))
	{
		Authorize();
		return;
	}
	Command("AUTHENTICATE", "{\"access_token\":\"" + token + "\"}");
}

void HandleMessage (const json_t &message)
{
	const std::string &cmd = message.Get("cmd").Str();
	const std::string &evt = message.Get("evt").Str();
	const json_t &data = message.Get("data");

	if (cmd == "DISPATCH" && evt == "READY")
	{
		std::string token = LoadToken();
		if (token.empty())
			Authorize();
		else
			Authenticate(token);
	}
	else if (evt == "ERROR")
	{
		if (cmd == "AUTHENTICATE")
		{
			unlink(TokenPath().c_str());  // expired or taken back: ask again
			Authorize();
		}
		else if (cmd == "AUTHORIZE")
			Disconnect("Discord sign-in was refused");
	}
	else if (cmd == "AUTHORIZE")
	{
		const std::string &code = data.Get("code").Str();
		if (code.empty())
			Disconnect("Discord sign-in was refused");
		else
		{
			status = "Signing in to Discord";
			TradeCode(code);
		}
	}
	else if (cmd == "AUTHENTICATE")
	{
		status = "Not in a voice channel";
		Command("SUBSCRIBE", "{}", "VOICE_CHANNEL_SELECT");
		Command("GET_SELECTED_VOICE_CHANNEL", "{}");
	}
	else if (cmd == "GET_SELECTED_VOICE_CHANNEL")
	{
		const std::string &id = data.Get("id").Str();
		if (id.empty())
		{
			FollowChannel("");
			return;
		}
		if (id != channel_id)
		{
			FollowChannel(id);  // asks again once subscribed
			return;
		}
		channel_name = data.Get("name").Str();
		status = "In " + channel_name;
		for (const json_t &state : data.Get("voice_states").items)
			TakeVoiceState(state);
	}
	else if (evt == "VOICE_CHANNEL_SELECT")
		FollowChannel(data.Get("channel_id").Str());
	else if (evt == "VOICE_STATE_CREATE" || evt == "VOICE_STATE_UPDATE")
		TakeVoiceState(data);
	else if (evt == "VOICE_STATE_DELETE")
	{
		const std::string &id = data.Get("user").Get("id").Str();
		members.erase(std::remove_if(members.begin(), members.end(),
						  [&] (const voice_member_t &member)
						  { return member.id == id; }),
			members.end());
	}
	else if (evt == "SPEAKING_START" || evt == "SPEAKING_STOP")
	{
		voice_member_t *member = FindMember(data.Get("user_id").Str());
		if (member)
		{
			member->speaking = evt == "SPEAKING_START";
			member->last_spoke_ms = SDL_GetTicks();
		}
	}
}

void ReadSocket ()
{
	char chunk[16384];
	for (;;)
	{
		ssize_t got = recv(socket_fd, chunk, sizeof(chunk), 0);
		if (got > 0)
		{
			read_buffer.append(chunk, (size_t)got);
			continue;
		}
		if (got == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
		{
			Disconnect("Discord closed");
			return;
		}
		if (errno != EINTR)
			break;
	}
	while (socket_fd >= 0 && read_buffer.size() >= 8)
	{
		uint32_t header[2];
		memcpy(header, read_buffer.data(), 8);
		if (header[1] > (16u << 20))
		{
			Disconnect("Discord sent nonsense");
			return;
		}
		if (read_buffer.size() < 8 + (size_t)header[1])
			break;
		std::string payload = read_buffer.substr(8, header[1]);
		read_buffer.erase(0, 8 + (size_t)header[1]);
		if (header[0] == OP_PING)
			SendFrame(OP_PONG, payload);
		else if (header[0] == OP_CLOSE)
		{
			Disconnect("Discord closed");
			return;
		}
		else if (header[0] == OP_FRAME)
		{
			json_t message;
			std::string error;
			if (Json_Parse(payload.data(), payload.size(), &message, &error))
				HandleMessage(message);
		}
	}
}

void ReapFetches ()
{
	for (size_t index = 0; index < fetches.size();)
	{
		fetch_t &fetch = fetches[index];
		if (fetch.out_fd >= 0)
		{
			char chunk[4096];
			ssize_t got;
			while ((got = read(fetch.out_fd, chunk, sizeof(chunk))) > 0)
				fetch.output.append(chunk, (size_t)got);
		}
		int exit_status;
		if (waitpid(fetch.pid, &exit_status, WNOHANG) != fetch.pid)
		{
			index++;
			continue;
		}
		bool ok = WIFEXITED(exit_status) && WEXITSTATUS(exit_status) == 0;
		if (fetch.out_fd >= 0)
		{
			char chunk[4096];
			ssize_t got;
			while ((got = read(fetch.out_fd, chunk, sizeof(chunk))) > 0)
				fetch.output.append(chunk, (size_t)got);
			close(fetch.out_fd);
		}
		if (fetch.avatar_user.empty())
		{
			// the token trade
			json_t reply;
			std::string error;
			std::string token;
			if (ok && Json_Parse(fetch.output.data(), fetch.output.size(), &reply, &error))
				token = reply.Get("access_token").Str();
			if (!token.empty() && socket_fd >= 0)
			{
				SaveToken(token);
				Authenticate(token);
			}
			else if (socket_fd >= 0)
				Disconnect("Discord sign-in failed (no token)");
		}
		else
		{
			std::error_code ec;
			std::string part = fetch.avatar_path + ".part";
			if (ok)
				fs::rename(part, fetch.avatar_path, ec);
			else
				fs::remove(part, ec);
			voice_member_t *member = FindMember(fetch.avatar_user);
			if (ok && !ec && member)
				member->avatar_path = fetch.avatar_path;
		}
		fetches.erase(fetches.begin() + index);
	}
}
}

void Voice_Frame (uint64_t now_ms)
{
	ReapFetches();
	if (!cfg.voice_on)
	{
		if (socket_fd >= 0)
			Disconnect("Off");
		status = "Off";
		next_try_ms = 0;  // turned back on: try at once
		return;
	}
	if (socket_fd < 0)
	{
		if (now_ms < next_try_ms)
			return;
		next_try_ms = now_ms + RETRY_MS;
		if (!TryConnect())
		{
			status = "Discord isn't running";
			return;
		}
	}
	ReadSocket();
}

void Voice_Shutdown ()
{
	if (socket_fd >= 0)
		close(socket_fd);
	socket_fd = -1;
	for (const fetch_t &fetch : fetches)
	{
		if (fetch.out_fd >= 0)
			close(fetch.out_fd);
		kill(fetch.pid, SIGTERM);
		waitpid(fetch.pid, nullptr, 0);
	}
	fetches.clear();
}

const std::vector<voice_member_t> &Voice_Members ()
{
	return members;
}
const std::string &Voice_Status ()
{
	return status;
}

void Voice_SignOut ()
{
	unlink(TokenPath().c_str());
	if (socket_fd >= 0)
		Disconnect("Signed out");
	next_try_ms = 0;
}

void Voice_Demo ()
{
	// eqlp: screenshots and the settings preview: made-up people, no Discord needed
	members.clear();
	const char *const names[] = { "Brakka", "Lyssandra", "Thornwick" };
	for (int index = 0; index < 3; index++)
	{
		voice_member_t member;
		member.id = "demo" + std::to_string(index);
		member.name = names[index];
		member.speaking = index != 2;
		member.muted = index == 2;
		members.push_back(member);
	}
	status = "In Raid";
}
