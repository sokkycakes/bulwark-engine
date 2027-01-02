/* Bulwark engine - the POSIX functions the engine uses, on Windows
 * (MinGW-w64). ISC licence, see LICENSE.
 *
 * See compat/bw_win.h for why this exists. Everything here is small and
 * written for what the engine calls, not as a general POSIX layer. */
#include <sys/socket.h> /* compat: Winsock, close, bww_sockerr */
#include <windows.h>

#include <dlfcn.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>

#undef close
#undef getsockopt

/* --- start-up -------------------------------------------------------------- */

static void __attribute__((constructor)) bww_start(void)
{
	WSADATA wsa;
	WSAStartup(MAKEWORD(2, 2), &wsa);
	/* the engine's own console output goes to stdout as it's written */
	setvbuf(stdout, NULL, _IONBF, 0);
}

long bww_sysconf(int name)
{
	SYSTEM_INFO si;
	if (name != _SC_NPROCESSORS_ONLN)
		return -1;
	GetSystemInfo(&si);
	return (long)si.dwNumberOfProcessors;
}

long bww_readlink(const char *path, char *buf, size_t size)
{
	DWORD n;
	if (strcmp(path, "/proc/self/exe") || size == 0) {
		errno = EINVAL;
		return -1;
	}
	n = GetModuleFileNameA(NULL, buf, (DWORD)size);
	if (n == 0 || n >= size) {
		errno = ENAMETOOLONG;
		return -1;
	}
	/* the engine splits paths at '/' */
	for (DWORD i = 0; i < n; i++)
		if (buf[i] == '\\')
			buf[i] = '/';
	return (long)n; /* readlink doesn't terminate the name */
}

char *bww_strndup(const char *s, size_t n)
{
	size_t len = strnlen(s, n);
	char *d = malloc(len + 1);
	if (d) {
		memcpy(d, s, len);
		d[len] = 0;
	}
	return d;
}

/* --- sockets --------------------------------------------------------------- */

static int map_wsa(int e)
{
	switch (e) {
	case WSAEWOULDBLOCK: return EWOULDBLOCK;
	case WSAEINPROGRESS: return EINPROGRESS;
	case WSAEALREADY: return EALREADY;
	case WSAEINTR: return EINTR;
	case WSAENOTCONN: return ENOTCONN;
	case WSAECONNRESET: return ECONNRESET;
	case WSAECONNREFUSED: return ECONNREFUSED;
	case WSAECONNABORTED: return ECONNABORTED;
	case WSAETIMEDOUT: return ETIMEDOUT;
	case WSAEADDRINUSE: return EADDRINUSE;
	case WSAEADDRNOTAVAIL: return EADDRNOTAVAIL;
	case WSAENETUNREACH: return ENETUNREACH;
	case WSAEHOSTUNREACH: return EHOSTUNREACH;
	case WSAEMSGSIZE: return EMSGSIZE;
	case WSAEISCONN: return EISCONN;
	case WSAENOTSOCK: return ENOTSOCK;
	case WSAEAFNOSUPPORT: return EAFNOSUPPORT;
	case WSAEACCES: return EACCES;
	case WSAEINVAL: return EINVAL;
	case 0: return 0;
	default: return EIO;
	}
}

int bww_sockerr(int r)
{
	if (r < 0) {
		int e = WSAGetLastError();
		/* a non-blocking connect that has started says WSAEWOULDBLOCK
		 * where POSIX says EINPROGRESS; the callers that check for
		 * EINPROGRESS after connect also accept it from send */
		errno = e == WSAEWOULDBLOCK ? EWOULDBLOCK : map_wsa(e);
	}
	return r;
}

int bww_getsockopt(int s, int level, int name, void *val, socklen_t *len)
{
	int r = getsockopt((SOCKET)s, level, name, (char *)val, len);
	if (r == 0 && level == SOL_SOCKET && name == SO_ERROR && val && *len >= (int)sizeof(int)) {
		int e = *(int *)val;
		*(int *)val = e == WSAEWOULDBLOCK || e == WSAEINPROGRESS ? EINPROGRESS : map_wsa(e);
	}
	return bww_sockerr(r);
}

int bww_close(int fd)
{
	if (closesocket((SOCKET)fd) == 0)
		return 0;
	if (WSAGetLastError() == WSAENOTSOCK)
		return _close(fd);
	return -1;
}

int bww_hold_file(const char *path)
{
	/* left open: Windows closes and deletes it when the process ends */
	HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS,
	                       FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, NULL);
	if (h != INVALID_HANDLE_VALUE)
		return 1;
	return GetLastError() == ERROR_SHARING_VIOLATION ? 0 : -1;
}

int bww_fcntl(int fd, int cmd, ...)
{
	va_list ap;
	long v = 0;
	va_start(ap, cmd);
	if (cmd == F_SETFL)
		v = va_arg(ap, long);
	va_end(ap);
	if (cmd == F_GETFL)
		return 0;
	if (cmd == F_SETFL) {
		u_long nb = (v & O_NONBLOCK) ? 1 : 0;
		return bww_sockerr(ioctlsocket((SOCKET)fd, FIONBIO, &nb) ? -1 : 0);
	}
	errno = EINVAL;
	return -1;
}

/* --- dynamic loading ------------------------------------------------------- */

static char dl_error[512];

void *dlopen(const char *path, int mode)
{
	HMODULE h;
	(void)mode;
	if (!path)
		return GetModuleHandleA(NULL);
	h = LoadLibraryA(path);
	if (!h)
		snprintf(dl_error, sizeof(dl_error), "%s: couldn't load (error %lu)", path, (unsigned long)GetLastError());
	return h;
}

void *dlsym(void *handle, const char *name)
{
	void *p = (void *)GetProcAddress((HMODULE)handle, name);
	if (!p)
		snprintf(dl_error, sizeof(dl_error), "%s: not found", name);
	return p;
}

int dlclose(void *handle)
{
	return FreeLibrary((HMODULE)handle) ? 0 : -1;
}

const char *dlerror(void)
{
	static char last[512];
	if (!dl_error[0])
		return NULL;
	memcpy(last, dl_error, sizeof(last));
	dl_error[0] = 0;
	return last;
}

/* --- disk space ------------------------------------------------------------ */

int statvfs(const char *path, struct statvfs *out)
{
	ULARGE_INTEGER avail, total, freeb;
	if (!GetDiskFreeSpaceExA(path, &avail, &total, &freeb)) {
		errno = ENOENT;
		return -1;
	}
	memset(out, 0, sizeof(*out));
	out->f_bsize = out->f_frsize = 1;
	out->f_blocks = total.QuadPart;
	out->f_bfree = freeb.QuadPart;
	out->f_bavail = avail.QuadPart;
	return 0;
}
