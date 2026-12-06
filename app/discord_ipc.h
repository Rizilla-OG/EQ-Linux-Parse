// discord_ipc.h -- one connection to the Discord desktop app's local RPC
// socket (see discord_ipc.cpp). The voice window and Rich Presence each have
// their own, signed in as different apps.

#pragma once

#include <string>
#include <vector>

struct discord_ipc_t
{
	int fd = -1;  // -1 = not connected
	std::string buffer;  // bytes read but not yet a whole frame
};

// finds Discord's socket and says hello as `client_id`; false when Discord isn't running
bool Ipc_Connect (discord_ipc_t *ipc, const char *client_id);
void Ipc_Close (discord_ipc_t *ipc);

// a command frame ({"cmd":..,"args":..,"evt":..,"nonce":..}); false when the socket is gone
bool Ipc_Command (const discord_ipc_t *ipc, const char *cmd, const std::string &args, const char *evt = nullptr);

// everything waiting, never blocking: each whole message's JSON into
// `messages`, pings answered. false when Discord closed the socket (or sent
// nonsense): close it then.
bool Ipc_Read (discord_ipc_t *ipc, std::vector<std::string> *messages);

// text as a JSON string, quotes included; control characters dropped
std::string Ipc_Quote (const std::string &text);
