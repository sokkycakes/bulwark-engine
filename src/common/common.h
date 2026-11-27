/* Bulwark engine - shared types and helpers. ISC licence, see LICENSE. */
#ifndef BW_COMMON_H
#define BW_COMMON_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>

typedef float vec3_t[3];

#define BULWARK_VERSION "0.1"
#define BW_ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define BW_MIN(a, b) ((a) < (b) ? (a) : (b))
#define BW_MAX(a, b) ((a) > (b) ? (a) : (b))
#define BW_CLAMP(v, lo, hi) BW_MIN(BW_MAX((v), (lo)), (hi))

/* Memory the QuakeC VMs reserve up front: entity slots and memalloc heap
 * (megabytes), and spare entity words for the fields of progs added later
 * (addprogs). The 3DS has 64-124 MB for everything, so it reserves a
 * fraction of what desktops do; the server's pr_maxedicts and pr_heapsize
 * cvars default to these.
 * Low-memory sizes, against what Stiletto uses on lqdm1 (developer 1 prints
 * a VM's use when it is freed): server 340 entities and 570 KB of heap,
 * client game 309 entities and 3.1 MB of heap, the menu 19 entities and
 * 1 KB of heap; hud.dat adds 15 entity words to the client game and the
 * rules progs none to the server. The menu's heap is BW_MENU_HEAP_KB. */
#if defined(__3DS__) || defined(__NDS__) || defined(BW_XBOX) || defined(BW_FORCE_LOWMEM)
#define BW_LOWMEM 1
#define BW_QC_SPARE_FIELDS 64
#define BW_MENU_HEAP_KB 512
#define BW_SV_MAXEDICTS "768"
#define BW_SV_HEAP_MB "2"
#define BW_CSQC_MAXEDICTS 768
#define BW_CSQC_HEAP_MB 4
#define BW_MENU_MAXEDICTS 256
#define BW_CL_MAXENTS 4096 /* network entity numbers the client game can track */
#else
#define BW_QC_SPARE_FIELDS 256
#define BW_MENU_HEAP_KB (16 * 1024)
#define BW_SV_MAXEDICTS "4096"
#define BW_SV_HEAP_MB "32"
#define BW_CSQC_MAXEDICTS 8192
#define BW_CSQC_HEAP_MB 32
#define BW_MENU_MAXEDICTS 4096
#define BW_CL_MAXENTS 65536
#endif

/* An Xbox with 64 MB (retail) rather than 128 (upgraded or development):
 * where memory is short enough to matter, sizes follow the console. Under
 * -xmem a 128 MB console plays a 64 MB one. */
#ifdef BW_XBOX
size_t XBX_TotalMemory(void);
#define BW_SMALL_MEMORY() (XBX_TotalMemory() < (size_t)96 << 20)
#else
#define BW_SMALL_MEMORY() false
#endif
/* Whole pages, zeroed, for big blocks whose unused tail can be handed back
 * to the system (Mem_PageDecommit) and taken again (Mem_PageCommit, zeroed
 * again). Only the first commit bytes are backed at first; the rest must be
 * committed before use. Where the platform can't, they are Mem_Alloc and
 * the others do nothing. */
void *Mem_PageAlloc(size_t size, size_t commit);
#ifdef BW_XBOX
#define MEM_PAGE_LAZY 1 /* uncommitted pages fault, so they are worth leaving out */
#endif
void Mem_PageFree(void *p);
bool Mem_PageCommit(void *p, size_t size);
void Mem_PageDecommit(void *p, size_t size);
#define MEM_PAGE 4096

#if defined(__GNUC__) || defined(__clang__)
#define BW_PRINTF(f, a) __attribute__((format(__printf__, f, a)))
#define BW_NORETURN __attribute__((noreturn))
#else
#define BW_PRINTF(f, a)
#define BW_NORETURN
#endif

/* console output; everything goes through here so a client console can hook it */
typedef void (*con_hook_fn)(const char *text);
void Con_SetHook(con_hook_fn fn);

/* Loading progress. The server and client report each step of bringing up a
 * map; the client shows it (a menu's loading screen) and clears it with stage
 * NULL once in game. frac is 0-1 within the whole load, measured from counted
 * items, not guessed from time. Without a hook the reports go nowhere. */
typedef void (*loading_hook_fn)(const char *stage, const char *map, float frac);
void Host_SetLoadingHook(loading_hook_fn fn);
void Host_Loading(const char *stage, const char *map, float frac);
/* a second receiver of all output, for the console log file */
void Con_SetLogHook(con_hook_fn fn);
/* stdout gets plain text: no ^-colour codes or ^[link^] markup (a dedicated
 * server's terminal) */
void Con_SetPlainStdout(bool plain);
void Con_Printf(const char *fmt, ...) BW_PRINTF(1, 2);
void Con_DPrintf(const char *fmt, ...) BW_PRINTF(1, 2);
void Con_Print(const char *text);
/* to stdout and the console log only: not the in-game console's scrollback
 * nor an rcon redirect */
void Con_PrintOutside(const char *text);
extern int developer;

BW_NORETURN void Sys_Error(const char *fmt, ...) BW_PRINTF(1, 2);
double Sys_Milliseconds(void);
double Sys_Seconds(void);
/* the host clock: advanced by the main loop each frame, so scripted runs that
 * step frames faster than real time still see consistent timing */
extern double host_time;
void Sys_Sleep(double seconds);

void *Mem_Alloc(size_t size);        /* zeroed, aborts on failure */
void *Mem_Realloc(void *p, size_t size);
void Mem_Free(void *p);
char *Mem_Strdup(const char *s);
#ifdef BW_MEMTRACE
void Mem_TraceReport(void); /* live allocations by caller */
#endif

/* bounded string helpers */
size_t Str_Copy(char *dst, const char *src, size_t dstsize);
size_t Str_Cat(char *dst, const char *src, size_t dstsize);
int Str_ICmp(const char *a, const char *b);
/* printf into one of a few rotating static buffers, for short-lived strings */
const char *va(const char *fmt, ...) BW_PRINTF(1, 2);
int Str_NICmp(const char *a, const char *b, size_t n);
bool Str_WildMatch(const char *pattern, const char *s, bool nocase);
/* Escaped strings: \"text" with \n \t \r \" and \\ inside, the form
 * sprintf's %S uses for text that a plain quoted string can't hold.
 * Str_NeedsEscape says whether s needs it; Str_ParseEscaped reads one at *p
 * (which points at the backslash) into out, returns its length and moves *p
 * past the closing quote. */
bool Str_NeedsEscape(const char *s);
size_t Str_ParseEscaped(const char **p, char *out, size_t outsize);

/* growable byte buffer */
typedef struct {
	char *data;
	size_t len;
	size_t cap;
} strbuf_t;
void SB_Append(strbuf_t *sb, const char *s, size_t n);
void SB_AppendStr(strbuf_t *sb, const char *s);
void SB_Printf(strbuf_t *sb, const char *fmt, ...) BW_PRINTF(2, 3);
void SB_Free(strbuf_t *sb);
/* while set, console output is also collected into sb (rcon replies) */
void Con_Redirect(strbuf_t *sb);

/* tokeniser shared by the console and the entity parser: handles quotes and
 * // comments, and returns the next token or NULL at end of input. */
const char *COM_Parse(const char *data, char *token, size_t tokensize);

static inline void VectorCopy(const float *a, float *b) { b[0] = a[0]; b[1] = a[1]; b[2] = a[2]; }
static inline void VectorClear(float *a) { a[0] = a[1] = a[2] = 0; }
static inline float DotProduct(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline float VectorLength(const float *a) { return sqrtf(DotProduct(a, a)); }
static inline void VectorSubtract(const float *a, const float *b, float *c)
{
	c[0] = a[0] - b[0];
	c[1] = a[1] - b[1];
	c[2] = a[2] - b[2];
}
static inline void VectorScale(const float *a, float s, float *b)
{
	b[0] = a[0] * s;
	b[1] = a[1] * s;
	b[2] = a[2] * s;
}
/* c = a + b * s */
static inline void VectorMA(const float *a, float s, const float *b, float *c)
{
	c[0] = a[0] + b[0] * s;
	c[1] = a[1] + b[1] * s;
	c[2] = a[2] + b[2] * s;
}
static inline void CrossProduct(const float *a, const float *b, float *c)
{
	c[0] = a[1] * b[2] - a[2] * b[1];
	c[1] = a[2] * b[0] - a[0] * b[2];
	c[2] = a[0] * b[1] - a[1] * b[0];
}
void AngleVectors(const float *angles, float *forward, float *right, float *up);
float VectorNormalize(float *v);

#endif
