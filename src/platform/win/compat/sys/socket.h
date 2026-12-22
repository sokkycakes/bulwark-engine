/* Bulwark engine - BSD sockets on Windows: Winsock 2 under the POSIX names.
 * ISC licence, see LICENSE.
 *
 * Winsock reports errors through WSAGetLastError, not errno, and closes
 * sockets with closesocket, so the calls the engine checks errno after are
 * wrapped to copy the Winsock error into errno, and close() tells sockets
 * from files (posix_win.c). Sockets fit in an int: their handle values are
 * small, and INVALID_SOCKET becomes -1. */
#ifndef BW_WIN_SYS_SOCKET_H
#define BW_WIN_SYS_SOCKET_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <errno.h>
#include <io.h>

/* <windef.h> names these for 16-bit pointers; the engine uses them as words */
#undef near
#undef far

#ifdef __cplusplus
extern "C" {
#endif

int bww_close(int fd);
int bww_sockerr(int r);
int bww_getsockopt(int s, int level, int name, void *val, socklen_t *len);

#define close bww_close
#define socket(d, t, p) ((int)socket(d, t, p))
#define accept(s, a, l) bww_sockerr((int)accept(s, a, l))
#define connect(s, a, l) bww_sockerr(connect(s, a, l))
#define bind(s, a, l) bww_sockerr(bind(s, a, l))
#define listen(s, n) bww_sockerr(listen(s, n))
#define send(s, b, n, f) bww_sockerr(send(s, (const char *)(b), (int)(n), f))
#define recv(s, b, n, f) bww_sockerr(recv(s, (char *)(b), (int)(n), f))
#define sendto(s, b, n, f, a, l) bww_sockerr(sendto(s, (const char *)(b), (int)(n), f, a, l))
#define recvfrom(s, b, n, f, a, l) bww_sockerr(recvfrom(s, (char *)(b), (int)(n), f, a, l))
#define setsockopt(s, lv, nm, v, l) setsockopt(s, lv, nm, (const char *)(v), l)
#define getsockopt(s, lv, nm, v, l) bww_getsockopt(s, lv, nm, v, l)
#define poll(f, n, t) bww_sockerr(WSAPoll(f, n, t))

#ifndef SHUT_RDWR
#define SHUT_RD SD_RECEIVE
#define SHUT_WR SD_SEND
#define SHUT_RDWR SD_BOTH
#endif

#ifdef __cplusplus
}
#endif

#endif
