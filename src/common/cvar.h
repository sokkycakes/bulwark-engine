/* Bulwark engine - console variables. ISC licence, see LICENSE. */
#ifndef BW_CVAR_H
#define BW_CVAR_H

#include "common.h"

enum {
	CVAR_ARCHIVE = 1 << 0,    /* saved to config */
	CVAR_SERVERINFO = 1 << 1, /* mirrored into serverinfo */
	CVAR_USERINFO = 1 << 2,
	CVAR_READONLY = 1 << 3,
	CVAR_USERCREATED = 1 << 4, /* made by "set" or by QC, not by engine code */
	CVAR_CHEAT = 1 << 5,       /* only changeable while sv_cheats is on */
	CVAR_WATCHED = 1 << 6,     /* "cvarwatch": changes are printed */
	CVAR_NOSAVE = 1 << 7,      /* never written to a config, even when set with seta */
};

typedef struct cvar_s {
	char *name;
	char *string;
	char *defstring;
	char *engdefault; /* the default the engine or game registered; defstring can be relocked */
	char *description;
	int restriction; /* the execution level needed to change it ("restrict") */
	int setlevel;    /* the execution level of what last set it: vstr runs its text no higher */
	float value;
	int ivalue;
	int flags;
	int modified;
	int changed_at; /* cvar_generation when it last changed, to tell which of several was set last */
	struct cvar_s *next;
	struct cvar_s *hashnext; /* bucket chain for Cvar_Find */
} cvar_t;

bool Cvar_MayFlag(cvar_t *v, int flags);

/* bumped by every change to any cvar */
extern int cvar_generation;
/* bumped by changes that a saved config would record (archived cvars, binds) */
extern int cfg_modified;

cvar_t *Cvar_Get(const char *name, const char *defvalue, int flags, const char *description);
cvar_t *Cvar_Find(const char *name);
/* makes name another name for target (no-op if name already exists) */
void Cvar_AddAlias(const char *name, cvar_t *target);
void Cvar_Set(const char *name, const char *value);
void Cvar_SetValue(const char *name, float value);
void Cvar_SetDirect(cvar_t *var, const char *value);
float Cvar_Value(const char *name);
/* the name other players see: "name", with a number for a second copy of the
 * game running from the same folder */
const char *Cvar_PlayerName(void);
const char *Cvar_String(const char *name);
cvar_t *Cvar_First(void);
/* bumped on every cvar value change, so callers can cache cvar reads */
int Cvar_Generation(void);
/* handles "name" and "name value" typed at the console; returns false if no such cvar */
bool Cvar_Command(int argc, const char **argv);
/* back to the default value */
void Cvar_Reset(cvar_t *var);
/* the archived cvars as "seta" lines, for a config file */
void Cvar_WriteArchived(strbuf_t *sb);
/* the flags as words, for listings */
const char *Cvar_FlagNames(int flags);
int Cvar_Restriction(const char *name); /* -1 if no such cvar */
void Cvar_Init(void);

#endif
