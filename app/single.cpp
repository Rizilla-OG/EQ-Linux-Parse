// single.cpp -- only one EQ-Linux-Parse at a time.
//
// The first copy listens on a Linux abstract socket named for the user
// ("\0eq-linux-parse-<uid>": no file to clean up, gone when the program
// ends, even if it crashed). A second copy finds it taken, asks the first
// to show its window, and exits. Screenshots and --fetch-voice don't count.

#include "app.h"

#include <cerrno>
#include <cstring>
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
	int	length = snprintf(address->sun_path + 1, sizeof(address->sun_path) - 1, "eq-linux-parse-%u", (unsigned)getuid());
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
	if (bind(listener, (sockaddr *)&address, length) == 0 && listen(listener, 4) == 0)
		return true;
	bool	taken = errno == EADDRINUSE;
	close(listener);
	listener = -1;
	if (!taken)
		return true;

	// another copy is running: ask it to show itself
	int	client = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (client >= 0)
	{
		if (connect(client, (sockaddr *)&address, length) == 0)
		{
			ssize_t	wrote = write(client, "show\n", 5);
			(void)wrote;
		}
		close(client);
	}
	return false;
}

// another copy asked us to show the window (checked each frame)
bool Single_ShowAsked ()
{
	if (listener < 0)
		return false;
	bool	asked = false;
	int		client;
	while ((client = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC)) >= 0)
	{
		char	message[16] = "";
		ssize_t	got = read(client, message, sizeof(message) - 1);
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
