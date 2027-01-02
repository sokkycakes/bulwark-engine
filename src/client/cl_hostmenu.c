/* Bulwark engine - the pause page's host flyout: what the player whose game
 * is the listen server can change in the running game, and doing it. The
 * same jobs as Nuclide's Host Menu window (src/client/vgui_hostmenu.qc):
 * change the map or the rules, kick a player, add or remove a bot, restart
 * the map. The page (layout/web/pause-menu.xml) asks:
 *
 *   gethostmenu           {host, map, mapTitle, ruleset, maps, rulesets, players}
 *   host_action:<a>       map <id> | rules <ID> | kick <slot> | addbot |
 *                         removebot | restart; "ok" or "denied"
 *
 * Only a listen server's own client may act, and only on what the lobby's
 * catalog (scripts/lobby.txt) lists and the scoreboard shows, so a page can't
 * put anything else on the console. ISC licence, see LICENSE. */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "client.h"
#include "lobby.h"
#include "../common/cmd.h"
#include "../common/cvar.h"
#include "../common/json.h"

bool HostMenu_Query(const char *req, strbuf_t *out);

/* the rules running now, as the lobby names them (upper case) */
static void current_ruleset(char *out, size_t size)
{
	char buf[64];
	const char *v = CL_ServerKey("g_gametype", buf, sizeof(buf));
	cvar_t *gt;
	size_t n = 0;
	if ((!v || !*v) && cl.listen && (gt = Cvar_Find("g_gametype")))
		v = gt->string;
	for (; v && v[n] && n + 1 < size; n++)
		out[n] = (char)toupper((unsigned char)v[n]);
	out[n] = 0;
}

/* a name the console takes inside quotes */
static bool plain_name(const char *s)
{
	if (!*s)
		return false;
	for (; *s; s++)
		if (*s == '"' || *s == ';' || *s == '\n' || *s == '\r' || *s == '$')
			return false;
	return true;
}

static json_t *players_json(void)
{
	json_t *arr = JSON_New(JSON_ARRAY);
	char name[128], bot[8];
	for (int i = 0; i < cl.maxclients && i < CL_MAX_PLAYERS; i++) {
		json_t *p;
		CL_PlayerKey(i, "name", name, sizeof(name));
		if (!name[0])
			continue;
		CL_PlayerKey(i, "*bot", bot, sizeof(bot));
		p = JSON_New(JSON_OBJECT);
		JSON_SetNumber(p, "slot", i);
		JSON_SetString(p, "name", name);
		JSON_SetBool(p, "bot", !strcmp(bot, "1"));
		JSON_SetBool(p, "me", i == cl.playerslot);
		JSON_Append(arr, p);
	}
	return arr;
}

static void host_action(const char *a, strbuf_t *out)
{
	char verb[16], arg[64], rules[64];
	const char *sp = strchr(a, ' ');
	snprintf(verb, sizeof(verb), "%.*s", sp ? (int)(sp - a) : (int)strlen(a), a);
	snprintf(arg, sizeof(arg), "%s", sp ? sp + 1 : "");
	if (!cl.listen || cl.state != ca_active) {
		SB_AppendStr(out, "denied");
		return;
	}
	if (!strcmp(verb, "map") && Lobby_MapListed(arg)) {
		Cbuf_AddText(va("map %s\n", arg));
	} else if (!strcmp(verb, "rules") && Lobby_RulesetRuns(arg)) {
		/* Nuclide loads progs/<g_gametype>.dat, named in lower case, when
		 * a map loads: load this one again */
		size_t n = 0;
		for (; arg[n] && n + 1 < sizeof(rules); n++)
			rules[n] = (char)tolower((unsigned char)arg[n]);
		rules[n] = 0;
		Cbuf_AddText(va("set g_gametype %s\nmap %s\n", rules, cl.mapname));
	} else if (!strcmp(verb, "kick")) {
		int slot = atoi(arg);
		char name[128], bot[8];
		if (slot < 0 || slot >= cl.maxclients || slot >= CL_MAX_PLAYERS || slot == cl.playerslot) {
			SB_AppendStr(out, "denied");
			return;
		}
		CL_PlayerKey(slot, "name", name, sizeof(name));
		CL_PlayerKey(slot, "*bot", bot, sizeof(bot));
		if (!name[0]) {
			SB_AppendStr(out, "denied");
			return;
		}
		/* bots leave through Nuclide's own command, so its count follows */
		if (!strcmp(bot, "1") && plain_name(name))
			Cbuf_AddText(va("sv kickBot \"%s\"\n", name));
		else
			Cbuf_AddText(va("kick %d\n", slot + 1));
	} else if (!strcmp(verb, "addbot")) {
		Cbuf_AddText("sv addBot\n");
	} else if (!strcmp(verb, "removebot")) {
		Cbuf_AddText("sv kickBot\n");
	} else if (!strcmp(verb, "restart")) {
		Cbuf_AddText(va("map %s\n", cl.mapname));
	} else {
		SB_AppendStr(out, "denied");
		return;
	}
	SB_AppendStr(out, "ok");
}

bool HostMenu_Query(const char *req, strbuf_t *out)
{
	if (!strcmp(req, "gethostmenu")) {
		json_t *j = JSON_New(JSON_OBJECT);
		char rules[64];
		current_ruleset(rules, sizeof(rules));
		JSON_SetBool(j, "host", cl.listen);
		JSON_SetString(j, "map", cl.mapname);
		JSON_SetString(j, "mapTitle", Lobby_MapTitle(cl.mapname));
		JSON_SetString(j, "ruleset", rules);
		JSON_Set(j, "maps", Lobby_MapsJSON());
		JSON_Set(j, "rulesets", Lobby_RulesetsJSON());
		JSON_Set(j, "players", players_json());
		JSON_Write(out, j, -1);
		JSON_Free(j);
		return true;
	}
	if (!strncmp(req, "host_action:", 12)) {
		host_action(req + 12, out);
		return true;
	}
	return false;
}
