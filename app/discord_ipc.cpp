// discord_ipc.cpp -- the Discord desktop app's local RPC socket.
//
// $XDG_RUNTIME_DIR/discord-ipc-N (0..9), also where the Flatpak and Snap
// builds put it. Each frame is an 8-byte header (opcode, length, little-
// endian) and JSON. The first frame is a handshake naming the app; after it,
// commands and their answers go back and forth. Nothing here ever blocks.

#include "discord_ipc.h"

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace
{
enum
{
	OP_HANDSHAKE = 0,
	OP_FRAME = 1,
	OP_CLOSE = 2,
	OP_PING = 3,
	OP_PONG = 4,
};

bool SendFrame (const discord_ipc_t *ipc, int opcode, const std::string &json)
{
	if (ipc->fd < 0)
		return false;
	std::string frame(8, '\0');
	const uint32_t header[2] = { (uint32_t)opcode, (uint32_t)json.size() };  // little-endian on x86/ARM
	memcpy(&frame[0], header, 8);
	frame += json;
	// small frames into a local socket: a full buffer here means Discord is stuck
	return send(ipc->fd, frame.data(), frame.size(), MSG_NOSIGNAL) == (ssize_t)frame.size();
}
}

bool Ipc_Connect (discord_ipc_t *ipc, const char *client_id)
{
	Ipc_Close(ipc);
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	std::string base = runtime && *runtime ? runtime : "/tmp";
	for (const char *sub : { "", "/app/com.discordapp.Discord", "/app/com.discordapp.DiscordCanary", "/snap.discord" })
	{
		for (int index = 0; index < 10; index++)
		{
			std::string path = base + sub + "/discord-ipc-" + std::to_string(index);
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
				ipc->fd = fd;
				if (SendFrame(ipc, OP_HANDSHAKE, std::string("{\"v\":1,\"client_id\":") + Ipc_Quote(client_id) + "}"))
					return true;
				Ipc_Close(ipc);
				return false;
			}
			close(fd);
		}
	}
	return false;
}

void Ipc_Close (discord_ipc_t *ipc)
{
	if (ipc->fd >= 0)
		close(ipc->fd);
	ipc->fd = -1;
	ipc->buffer.clear();
}

bool Ipc_Command (const discord_ipc_t *ipc, const char *cmd, const std::string &args, const char *evt)
{
	static unsigned nonce;
	std::string json = std::string("{\"cmd\":\"") + cmd + "\",\"args\":" + args;
	if (evt)
		json += std::string(",\"evt\":\"") + evt + "\"";
	json += ",\"nonce\":\"" + std::to_string(++nonce) + "\"}";
	return SendFrame(ipc, OP_FRAME, json);
}

bool Ipc_Read (discord_ipc_t *ipc, std::vector<std::string> *messages)
{
	if (ipc->fd < 0)
		return false;
	char chunk[16384];
	for (;;)
	{
		ssize_t got = recv(ipc->fd, chunk, sizeof(chunk), 0);
		if (got > 0)
		{
			ipc->buffer.append(chunk, (size_t)got);
			continue;
		}
		if (got == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
			return false;
		if (errno != EINTR)
			break;
	}
	while (ipc->buffer.size() >= 8)
	{
		uint32_t header[2];
		memcpy(header, ipc->buffer.data(), 8);
		if (header[1] > (16u << 20))
			return false;
		if (ipc->buffer.size() < 8 + (size_t)header[1])
			break;
		std::string payload = ipc->buffer.substr(8, header[1]);
		ipc->buffer.erase(0, 8 + (size_t)header[1]);
		if (header[0] == OP_PING)
		{
			if (!SendFrame(ipc, OP_PONG, payload))
				return false;
		}
		else if (header[0] == OP_CLOSE)
			return false;
		else if (header[0] == OP_FRAME)
			messages->push_back(payload);
	}
	return true;
}

std::string Ipc_Quote (const std::string &text)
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
