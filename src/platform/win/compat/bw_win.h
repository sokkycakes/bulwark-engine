/* Bulwark engine - the POSIX names the engine's C code uses, on Windows
 * (MinGW-w64). ISC licence, see LICENSE.
 *
 * win.cmake includes this ahead of every C file. It deliberately keeps
 * <windows.h> out: only the socket shims (compat/sys/socket.h) bring in
 * Winsock, so the rest of the engine never sees the Win32 macros. The
 * functions named bww_* are in posix_win.c. */
#ifndef BW_WIN_H
#define BW_WIN_H
/* not for the third-party code with its own Windows paths (win.cmake) */
#ifdef BW_WIN_POSIX

#include <stddef.h>
#include <time.h>
#include <io.h>
#include <direct.h>
#include <sys/types.h>
#include <sys/stat.h>

#ifdef __cplusplus
extern "C" {
#endif

/* mkdir(path, mode): Windows has no modes */
#undef mkdir
#define mkdir(path, mode) _mkdir(path)

/* sysconf(_SC_NPROCESSORS_ONLN) is all the engine asks of sysconf */
#define _SC_NPROCESSORS_ONLN 84
long bww_sysconf(int name);
#define sysconf bww_sysconf

/* readlink("/proc/self/exe") finds the executable's folder */
long bww_readlink(const char *path, char *buf, size_t size);
#define readlink bww_readlink

static inline struct tm *bww_localtime_r(const time_t *t, struct tm *out)
{
	return localtime_s(out, t) ? NULL : out;
}
static inline struct tm *bww_gmtime_r(const time_t *t, struct tm *out)
{
	return gmtime_s(out, t) ? NULL : out;
}
#define localtime_r bww_localtime_r
#define gmtime_r bww_gmtime_r

/* keeps a file open so that no other process can open it: 1 held, 0 another
 * process has it, -1 it can't be made here */
int bww_hold_file(const char *path);

/* fcntl only ever makes a socket non-blocking */
#ifndef F_GETFL
#define F_GETFL 3
#define F_SETFL 4
#endif
#ifndef O_NONBLOCK
#define O_NONBLOCK 0x4000
#endif
int bww_fcntl(int fd, int cmd, ...);
#define fcntl bww_fcntl

char *bww_strndup(const char *s, size_t n);
#define strndup bww_strndup

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#ifdef __cplusplus
}
#endif

#endif /* BW_WIN_POSIX */
#endif
