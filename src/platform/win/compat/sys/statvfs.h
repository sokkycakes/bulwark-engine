/* Bulwark engine - statvfs on Windows: the free space of a folder's drive
 * (posix_win.c). ISC licence, see LICENSE. */
#ifndef BW_WIN_SYS_STATVFS_H
#define BW_WIN_SYS_STATVFS_H
#ifdef __cplusplus
extern "C" {
#endif
struct statvfs {
	unsigned long f_bsize, f_frsize;
	unsigned long long f_blocks, f_bfree, f_bavail;
};
int statvfs(const char *path, struct statvfs *out);
#ifdef __cplusplus
}
#endif
#endif
