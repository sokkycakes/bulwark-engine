/* avtitle PROGRAM [ARGS...]: tells the Sion's display keeper (xbox-av, at
 * $XBOX_AV_SOCKET) that a title is starting, as xbcompat does, then runs
 * PROGRAM. xbox-av lets go of DRM master but keeps the device open and the
 * mode it holds (the session's KMS_MODE, the 15 kHz 2880x480i), so the
 * console never takes the display back and SDL starts in that mode. The
 * socket stays open across the exec: when the program exits, xbox-av sees
 * the title go and holds black until the next one. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	const char *path = getenv("XBOX_AV_SOCKET");
	struct sockaddr_un sa = {.sun_family = AF_UNIX};
	int fd;
	char k = 0;
	if (argc < 2) {
		fprintf(stderr, "usage: avtitle PROGRAM [ARGS...]\n");
		return 64;
	}
	if (!path || !*path)
		path = "/var/run/xbox-av.sock";
	snprintf(sa.sun_path, sizeof sa.sun_path, "%s", path);
	fd = socket(AF_UNIX, SOCK_STREAM, 0); /* no SOCK_CLOEXEC: kept across exec */
	if (fd < 0 || connect(fd, (struct sockaddr *)&sa, sizeof sa) != 0) {
		fprintf(stderr, "avtitle: no display keeper at %s (%s); running in the current mode\n", path, strerror(errno));
	} else {
		struct timeval tv = {5, 0};
		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
		if (write(fd, "T", 1) != 1 || read(fd, &k, 1) != 1 || k != 'k')
			fprintf(stderr, "avtitle: the display keeper didn't answer (%s, %#x)\n", strerror(errno), k);
		else
			fprintf(stderr, "avtitle: the display keeper let go of the display, its mode kept\n");
		tv.tv_sec = 0;
		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	}
	execvp(argv[1], argv + 1);
	perror(argv[1]);
	return 127;
}
