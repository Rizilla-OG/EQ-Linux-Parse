// single.cpp -- only one EQ-Linux-Parse at a time.
//
// The first copy listens on a Linux abstract socket named for the user
// ("\0eq-linux-parse-<uid>": no file to clean up, gone when the program
// ends, even if it crashed). A second copy finds it taken, asks the first
// to show its window, and exits. Only our own user counts both ways (the
// peer's uid is checked), and reading a request never blocks the app.
// Screenshots and --fetch-voice don't count.

#include "app.h"

#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace
{
int	listener = -1;

socklen_t Address (sockaddr_un *address)
{
	memset(address, 0, sizeof(*address));
	address->sun_family = AF_UNIX;
	// EQLP_INSTANCE gives a test copy its own name, apart from the one in use
	const char	*instance = getenv("EQLP_INSTANCE");
	int	length = snprintf(address->sun_path + 1, sizeof(address->sun_path) - 1, "eq-linux-parse-%u%s%s", (unsigned)getuid(),
		instance ? "-" : "", instance ? instance : "");
	return (socklen_t)(offsetof(sockaddr_un, sun_path) + 1 + length);
}
}

bool Single_Claim ()
{
	sockaddr_un	address;
	socklen_t	length = Address(&address);
	listener = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (listener < 0)
		return true;		// can't tell: run anyway
	if (bind(listener, reinterpret_cast<sockaddr *>(&address), length) == 0 && listen(listener, 4) == 0)
		return true;
	bool	taken = errno == EADDRINUSE;
	close(listener);
	listener = -1;
	if (!taken)
		return true;

	// the name is taken: if it's our own copy, ask it to show itself and
	// leave; anyone else holding the name (it's not a file, so no
	// permissions guard it) doesn't stop us running
	int		client = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	bool	ours = false;
	if (client >= 0)
	{
		if (connect(client, reinterpret_cast<sockaddr *>(&address), length) == 0)
		{
			ucred		peer = {};
			socklen_t	peer_length = sizeof(peer);
			ours = getsockopt(client, SOL_SOCKET, SO_PEERCRED, &peer, &peer_length) == 0 && peer.uid == getuid();
			if (ours)
			{
				ssize_t	wrote = write(client, "show\n", 5);
				(void)wrote;
			}
		}
		close(client);
	}
	return !ours;
}

// another copy asked us to show the window (checked each frame)
bool Single_ShowAsked ()
{
	if (listener < 0)
		return false;
	bool	asked = false;
	int		client;
	// never blocks: a caller that connects and sends nothing is just dropped
	while ((client = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK)) >= 0)
	{
		ucred		peer = {};
		socklen_t	peer_length = sizeof(peer);
		bool		ours = getsockopt(client, SOL_SOCKET, SO_PEERCRED, &peer, &peer_length) == 0 && peer.uid == getuid();
		pollfd		ready = { client, POLLIN, 0 };
		char		message[16] = "";
		ssize_t		got = ours && poll(&ready, 1, 50) > 0 ? read(client, message, sizeof(message) - 1) : 0;
		asked |= got >= 4 && !strncmp(message, "show", 4);
		close(client);
	}
	return asked;
}

void Single_Release ()
{
	if (listener >= 0)
		close(listener);
	listener = -1;
}
