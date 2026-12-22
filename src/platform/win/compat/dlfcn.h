/* Bulwark engine - dlopen and friends on Windows, over LoadLibrary
 * (posix_win.c). ISC licence, see LICENSE. */
#ifndef BW_WIN_DLFCN_H
#define BW_WIN_DLFCN_H
#ifdef __cplusplus
extern "C" {
#endif
#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_LOCAL 0
#define RTLD_GLOBAL 0
void *dlopen(const char *path, int mode);
void *dlsym(void *handle, const char *name);
int dlclose(void *handle);
const char *dlerror(void);
#ifdef __cplusplus
}
#endif
#endif
