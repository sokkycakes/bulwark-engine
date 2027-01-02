/* Bulwark engine - the match flow around Bulwark Live sets: the in-game set
 * view (hero select, set strip, results, the rematch vote), the search
 * ribbon while training, leaving a set and what comes after it (search
 * again or the online hub). The rules of a set are the game's (Stiletto's
 * arena director publishes them in serverinfo arena_* keys); this file only
 * shows them and sends the player's choices. docs/spec/setflow.md
 * ISC licence, see LICENSE. */
#include "client.h"
#include "console.h"
#include "hub.h"
#include "lobby.h"
#include "../common/cmd.h"
#include "../common/cvar.h"
#include "../common/fs.h"
#include "../net/live.h"
#include "../render/render.h"
#include "../server/sv_local.h"
#include "../ui/ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SETFLOW_URL "fte://data/web/setflow/index.html"
#define ONLINE_URL "fte://data/web/online/index.html"

static cvar_t *set_after, *setflow_enabled, *setflow_training_map, *setflow_layout;

/* the serverinfo keys the view reads, kept while in a set game because
 * serverinfo is cleared on disconnect */
static const char *const arena_keys[] = {
	"arena_state", "arena_set", "arena_set_serial", "arena_set_closed", "arena_set_log", "arena_set_left",
	"arena_deadline", "arena_lock", "arena_vote", "arena_ents", "arena_hero1", "arena_hero2", "arena_heroes",
	"arena_name1", "arena_name2", "arena_score1", "arena_score2", "arena_round", "arena_result", "arena_winner",
	"arena_groove1", "arena_groove2", "arena_lobbylead", "arena_lobbycode"};
#define NKEYS (sizeof(arena_keys) / sizeof(arena_keys[0]))

static struct {
	int view;
	bool view_input;
	bool set_game;      /* the game we're in plays sets */
	bool was_set_game;  /* ... and the one we just left did */
	bool from_lobby;    /* that game was started by a lobby: the set ends back there */
	int serial;         /* arena_set_serial when we joined, -1 unknown */
	bool leaving;       /* the set closed: leaving the server */
	double leave_at;
	char closed[64];    /* why the set closed */
	char playlist[32];  /* the Live playlist of the set, for searching again */
	char notice[160];
	int notice_seq;
	int prevstate;
	char my_hero[33];   /* what this player picked (hidden from serverinfo until the reveal) */
	uint64_t match_seen;   /* the newest Live match id */
	double match_seen_at;  /* when it arrived */
	char last[NKEYS][256]; /* the arena keys of the last frame in a set game */
	int last_me;
	bool searching_after; /* set_after search: queue once Live has us back */
	bool training;        /* the map we run is a training map while searching */
	bool prevstate_training;
	/* the end-of-set menu (docs/spec/setflow.md, "After a set") */
	int choice;           /* CHOICE_*: what this player picked, 0 none */
	bool matchmade;       /* the set came from Live matchmaking (not a lobby, a Hub cabinet or a server) */
	bool hosting;         /* this machine hosts the set's listen server */
	bool other_humans;    /* another human played in the set (else the opponents were bots) */
	bool lobby_lead;      /* the set closed to a lobby and this player asked first: it leads */
	bool lobby_made;      /* ... and has opened it already, while still in the set's game */
	bool code_sent;       /* ... and told the set's server its room code */
	netadr_t lead_adr;    /* the host: the leading player's address, when another player leads */
	int set_me;           /* this player's slot in the set (my_slot() is -1 once it closes) */
	char lobby_code[16];  /* the leader's room code, as the set's server passed it on */
	netadr_t server;      /* the set's server, where a guest finds the leader's lobby */
	char set_map[64];     /* the set's map and rules, for that lobby */
	char set_ruleset[32];
} sf = {.serial = -1, .prevstate = ca_disconnected, .last_me = -1};

static bool in_game(void) { return cl.state == ca_active; }

/* the end-of-set menu's choices, in the page's order; the first three go
 * on with the same opponent (the game's set votes 1, 2 and 4), the last two
 * leave the set (vote 3) */
enum { CHOICE_NONE, CHOICE_REMATCH, CHOICE_HERO, CHOICE_LOBBY, CHOICE_MATCHMAKING, CHOICE_MENU, CHOICE_COUNT };
static const char *const choice_cmd[CHOICE_COUNT] = {NULL, "set_rematch", "set_rematch_hero", "set_lobby", "set_leave", "set_leave"};

static void key1(const char *k, char *out, size_t n)
{
	const char *v = CL_ServerKey(k, out, n);
	if (!v)
		out[0] = 0;
	else if (v != out)
		Str_Copy(out, v, n);
}

/* The game sends its hero roster as numbered short keys (arena_heroes_0,
 * arena_heroes_1, ... up to the first empty one, each a run of whole
 * space-separated ids), since stock FTE keeps values of 64 bytes or more
 * from clients without info blobs. They are read back joined with single
 * spaces; an older server's single arena_heroes key still works. */
static void key(const char *k, char *out, size_t n)
{
	if (strcmp(k, "arena_heroes")) {
		key1(k, out, n);
		return;
	}
	out[0] = 0;
	for (int i = 0; i < 64; i++) {
		char part[256];
		key1(va("arena_heroes_%d", i), part, sizeof(part));
		if (!part[0])
			break;
		if (out[0])
			Str_Cat(out, " ", n);
		Str_Cat(out, part, n);
	}
	if (!out[0])
		key1(k, out, n);
}

static int key_int(const char *k, int dflt)
{
	char b[32];
	key(k, b, sizeof(b));
	return b[0] ? atoi(b) : dflt;
}

/* the n-th space-separated number of a key */
static int word_int(const char *s, int n, int dflt)
{
	for (int i = 0; *s; i++) {
		while (*s == ' ')
			s++;
		if (!*s)
			break;
		if (i == n)
			return atoi(s);
		while (*s && *s != ' ')
			s++;
	}
	return dflt;
}

/* this player's slot in the set, from arena_ents, or -1 */
static int my_slot(void)
{
	char ents[64];
	key("arena_ents", ents, sizeof(ents));
	for (int i = 0; i < 2; i++) {
		int e = word_int(ents, i, 0);
		if (e && e == cl.playerent)
			return i;
	}
	return -1;
}

static bool set_game_now(void)
{
	char s[64];
	if (!in_game())
		return false;
	key("arena_set", s, sizeof(s));
	return s[0] && atoi(s) > 0;
}

static void notice(const char *msg)
{
	Str_Copy(sf.notice, msg, sizeof(sf.notice));
	sf.notice_seq++;
	Con_Printf("setflow: %s\n", msg);
}

static const char *live_state(void)
{
	cvar_t *v = Cvar_Find("live_state");
	return v && v->string[0] == '{' ? v->string : "{}";
}

static bool live_queued(void) { return strstr(live_state(), "\"queue\":{") != NULL; }

/* --- hero pictures ----------------------------------------------------------------
 * Shots of each hero's model (r_modelshot.c), the way FTE menus show a
 * player model through a render target: the select's stage shows the hero
 * under the cursor, posed in its idle and drawn again every frame
 * ($rt:heropreview), and the roster tiles show portraits drawn once
 * ($rt:portrait_<hero>). The model and its idle come from the hero's
 * entityDef (decls/def/heroes/<hero>.def, following "inherit"). */

#define PREVIEW_W 512
#define PREVIEW_H 608
#define PORTRAIT_W 264
#define PORTRAIT_H 224
/* the HUD's Groove Action cut-in: a tall full-body shot ($rt:cutin_<hero>) */
#define CUTIN_W 448
#define CUTIN_H 864
#define MAX_HEROPICS 24

typedef struct {
	char id[33];
	char model[128], anim[64];
	bool looked; /* the def was read */
	bool drawn;  /* its portrait */
	bool want;   /* asked for a portrait */
	bool cutin_drawn, cutin_want; /* the same for its cut-in shot */
} heropic_t;

static heropic_t heropics[MAX_HEROPICS];
static char preview_id[33];
static double preview_start;
/* the arena page's Character Select (cl_webcore.c) shows its picked hero the
 * same way, while that page is open */
static char arena_preview_id[33];
static double arena_preview_start;

/* the block of entityDef name in the file at path, or NULL (Mem_Free it) */
static char *def_block(const char *path, const char *name)
{
	char tok[256], *data = FS_LoadFile(path, NULL), *out = NULL;
	const char *p = data;
	if (!data)
		return NULL;
	while ((p = COM_Parse(p, tok, sizeof(tok)))) {
		if (Str_ICmp(tok, "entityDef"))
			continue;
		if (!(p = COM_Parse(p, tok, sizeof(tok))))
			break;
		if (Str_ICmp(tok, name))
			continue;
		{
			const char *start = strchr(p, '{'), *end = start ? strchr(start, '}') : NULL;
			if (start && end) {
				out = Mem_Alloc((size_t)(end - start) + 1);
				memcpy(out, start + 1, (size_t)(end - start - 1));
			}
		}
		break;
	}
	Mem_Free(data);
	return out;
}

/* looks up key in entityDef name, then in what it inherits */
static bool def_key(const char *name, const char *k, char *val, size_t n, int depth)
{
	static const char *const files[] = {"decls/def/heroes/%s.def", "decls/def/%s.def", "decls/def/player.def",
	                                    "decls/def/heroes.def"};
	char path[128], tok[256], key_[64], inherit[64] = "";
	char *block = NULL;
	bool found = false;
	if (depth > 4)
		return false;
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]) && !block; i++) {
		snprintf(path, sizeof(path), files[i], name);
		block = def_block(path, name);
	}
	if (!block)
		return false;
	for (const char *p = block; (p = COM_Parse(p, key_, sizeof(key_)));) {
		if (!(p = COM_Parse(p, tok, sizeof(tok))))
			break;
		if (!Str_ICmp(key_, k)) {
			Str_Copy(val, tok, n);
			found = true;
		} else if (!Str_ICmp(key_, "inherit")) {
			Str_Copy(inherit, tok, sizeof(inherit));
		}
	}
	Mem_Free(block);
	return found || (inherit[0] && def_key(inherit, k, val, n, depth + 1));
}

static bool id_ok(const char *id)
{
	size_t n = strlen(id);
	if (!n || n > 32)
		return false;
	for (const char *p = id; *p; p++)
		if (!isalnum((unsigned char)*p) && *p != '_')
			return false;
	return true;
}

static heropic_t *heropic(const char *id)
{
	heropic_t *h = NULL;
	if (!id_ok(id))
		return NULL;
	for (int i = 0; i < MAX_HEROPICS && !h; i++)
		if (!heropics[i].id[0] || !strcmp(heropics[i].id, id))
			h = &heropics[i];
	if (!h)
		return NULL;
	if (!h->looked) {
		Str_Copy(h->id, id, sizeof(h->id));
		h->looked = true;
		def_key(id, "model", h->model, sizeof(h->model), 0);
		def_key(id, "act_idle", h->anim, sizeof(h->anim), 0);
		/* "a,b": the first */
		if (strchr(h->anim, ','))
			*strchr(h->anim, ',') = 0;
	}
	return h;
}

static void shot(const char *name, const heropic_t *h, float time, float yaw, int w, int hgt, bool portrait)
{
	r_modelshot_t s = {0};
	s.model = h ? h->model : NULL;
	s.anim = h ? h->anim : NULL;
	s.time = time;
	s.yaw = yaw;
	s.width = w;
	s.height = hgt;
	s.portrait = portrait;
	R_ModelShot(name, &s);
}

/* between R_BeginFrame and the client game's frame: draws the pictures */
void SF_Render(void)
{
	char state[32];
	int drawn = 0;
	if (!R_Active())
		return;
	for (int i = 0; i < MAX_HEROPICS && drawn < 2; i++) {
		heropic_t *h = &heropics[i];
		if (!h->want || h->drawn)
			continue;
		h->drawn = true;
		shot(va("portrait_%s", h->id), h, 0, 15, PORTRAIT_W, PORTRAIT_H, true);
		drawn++;
	}
	for (int i = 0; i < MAX_HEROPICS && drawn < 2; i++) {
		heropic_t *h = &heropics[i];
		if (!h->cutin_want || h->cutin_drawn)
			continue;
		h->cutin_drawn = true;
		shot(va("cutin_%s", h->id), h, 0, 20, CUTIN_W, CUTIN_H, false);
		drawn++;
	}
	key("arena_state", state, sizeof(state));
	if (preview_id[0] && sf.view && !strcmp(state, "SELECT")) {
		heropic_t *h = heropic(preview_id);
		shot("heropreview", h, (float)(Sys_Seconds() - preview_start), 20, PREVIEW_W, PREVIEW_H, false);
	}
	else if (arena_preview_id[0] && WC_ArenaOpen()) {
		heropic_t *h = heropic(arena_preview_id);
		shot("heropreview", h, (float)(Sys_Seconds() - arena_preview_start), 20, PREVIEW_W, PREVIEW_H, false);
	}
}

/* arena_preview:<hero> from the arena page: the hero its stage shows ("" for
 * none); says whether it has a model to show */
void SF_ArenaPreview(const char *hero, strbuf_t *out)
{
	heropic_t *h = *hero ? heropic(hero) : NULL;
	if (*hero && !h) {
		SB_AppendStr(out, "{\"ok\":false}");
		return;
	}
	if (strcmp(arena_preview_id, hero)) {
		Str_Copy(arena_preview_id, hero, sizeof(arena_preview_id));
		arena_preview_start = Sys_Seconds();
	}
	SB_Printf(out, "{\"ok\":true,\"model\":%s}", h && h->model[0] && R_Active() ? "true" : "false");
}

/* --- the view --------------------------------------------------------------------- */

static void close_view(void)
{
	if (sf.view)
		UI_Close(sf.view);
	sf.view = 0;
	sf.view_input = false;
}

static bool view_wants_input(void)
{
	char state[32], locks[32], votes[32];
	int me;
	if (sf.leaving)
		return false;
	if (!sf.set_game)
		return false;
	me = my_slot();
	if (me < 0)
		return false;
	key("arena_state", state, sizeof(state));
	key("arena_lock", locks, sizeof(locks));
	key("arena_vote", votes, sizeof(votes));
	if (!strcmp(state, "SELECT"))
		return word_int(locks, me, 0) == 0;
	if (!strcmp(state, "SET END"))
		return word_int(votes, me, 0) == 0;
	return false;
}

static void view_frame(void)
{
	bool want = setflow_enabled->ivalue && in_game() && (sf.set_game || sf.leaving || live_queued() || sf.training);
	if (sf.view && !UI_IsOpen(sf.view)) {
		sf.view = 0;
		sf.view_input = false;
	}
	if (!want) {
		close_view();
		return;
	}
	if (!sf.view) {
		/* the stage's picture exists before the layout looks it up */
		shot("heropreview", NULL, 0, 0, PREVIEW_W, PREVIEW_H, false);
		preview_id[0] = 0;
		sf.view = UI_Open(setflow_layout->string, 0);
		if (!sf.view)
			sf.view = UI_Open("layout/web/setflow.xml", 0);
		sf.view_input = false;
		if (!sf.view)
			return;
	}
	bool input = view_wants_input();
	if (input != sf.view_input) {
		UI_SetFlags(sf.view, input ? UI_INPUT : 0);
		sf.view_input = input;
	}
}

/* --- leaving a set ---------------------------------------------------------------- */

static const char *closed_text(const char *why)
{
	if (!strcmp(why, "rematch declined"))
		return "Rematch declined";
	if (!strcmp(why, "time"))
		return "No rematch: time ran out";
	if (!strcmp(why, "left"))
		return "Your opponent left the set";
	if (!strcmp(why, "void"))
		return "The set was void";
	return "The set is over";
}

/* where a set's players go when nothing else was chosen: a set a lobby
 * started goes back to that lobby (the host opens it again, guests join it
 * again); one from the Online Hub goes back to the Hub, and one from
 * matchmaking to the online page */
static void go_origin(bool may_search)
{
	if (sf.from_lobby) {
		sf.from_lobby = false;
		if (Lobby_Return()) {
			Cbuf_AddText("menu_webcore_lobby\n");
			return;
		}
	}
	if (Hub_WantReturn()) {
		if (may_search && !Str_ICmp(set_after->string, "search") && sf.playlist[0] &&
		    strcmp(sf.playlist, "cabinet_duel") != 0)
			sf.searching_after = true;
		Hub_ReturnFromMatch();
		return;
	}
	if (may_search && !Str_ICmp(set_after->string, "search") && sf.playlist[0]) {
		sf.searching_after = true;
		WC_OpenPage(ONLINE_URL "?search=1");
	} else {
		WC_OpenPage(ONLINE_URL);
	}
}

/* opens the lobby a set goes on in, with the set's map and rules: an
 * online one (a room code: the Live party's, or one of its own that LAN
 * discovery finds) when there's another human, else offline with a bot */
static void make_lobby(void)
{
	Cbuf_AddText(va("lobby_create %s\n", sf.other_humans ? "online" : "offline"));
	Cbuf_AddText(va("lobby_set ruleset %s\n", sf.set_ruleset[0] ? sf.set_ruleset : "duel"));
	if (sf.set_map[0] && Lobby_MapListed(sf.set_map))
		Cbuf_AddText(va("lobby_set map %s\n", sf.set_map));
	if (!sf.other_humans)
		Cbuf_AddText("lobby_set bots 1\n");
	sf.lobby_made = true;
}

/* Private Lobby: the lobby that started the set, or a new one with the
 * set's map and rules led by whoever asked for it first (sokky 2027-01-02,
 * after Street Fighter 6's custom room). The leader opens it as the set
 * closes and sends its room code through the set's server; the others
 * join by that code, or else at the leader's address. Against bots it's an
 * offline lobby with a bot. */
static void go_lobby(void)
{
	if (sf.from_lobby) {
		sf.from_lobby = false;
		if (Lobby_Return()) {
			Cbuf_AddText("menu_webcore_lobby\n");
			return;
		}
	}
	if (sf.lobby_lead || !sf.other_humans) {
		if (!Lobby_Active())
			make_lobby();
		Cbuf_AddText("menu_webcore_lobby\n");
		return;
	}
	/* the leader opens it at about the same moment: joining keeps asking
	 * for 10 s */
	if (sf.lobby_code[0]) {
		Cbuf_AddText(va("lobby_join %s\nmenu_webcore_lobby\n", sf.lobby_code));
		return;
	}
	netadr_t a = {0};
	if (sf.lead_adr.type == NA_IP4 || sf.lead_adr.type == NA_IP6)
		a = sf.lead_adr; /* we hosted the set; the leader was our client */
	else if (!sf.hosting && (sf.server.type == NA_IP4 || sf.server.type == NA_IP6))
		a = sf.server; /* the leader hosted the set (no code came: a guess) */
	if (a.type) {
		/* the leader's lobby_port; ours may differ, so the default */
		a.port = 27501;
		a.tcp = false;
		Cbuf_AddText(va("lobby_join %s\nmenu_webcore_lobby\n", NET_AdrToString(&a)));
		return;
	}
	notice("Couldn't find your opponent's private lobby");
	go_origin(false);
}

/* the set closed to a lobby: its leader opens it now, while still in the
 * set's game, so the room code can go out before everyone disconnects */
static void lobby_close_frame(void)
{
	if (strcmp(sf.closed, "lobby") || sf.from_lobby)
		return;
	char lead[16];
	key("arena_lobbylead", lead, sizeof(lead));
	int slot = lead[0] ? atoi(lead) : -1;
	if (!sf.lobby_lead && slot >= 0 && slot == sf.set_me) {
		sf.lobby_lead = true;
		if (!sf.lobby_made)
			make_lobby();
	}
	if (sf.lobby_lead) {
		const char *code = Lobby_RoomCode();
		if (!sf.code_sent && code[0] && sf.other_humans) {
			Cbuf_AddText(va("cmd set_lobbycode %s\n", code));
			sf.code_sent = true;
		}
		return;
	}
	char code[16];
	key("arena_lobbycode", code, sizeof(code));
	if (code[0])
		Str_Copy(sf.lobby_code, code, sizeof(sf.lobby_code));
	/* we host the set and another player leads: their address */
	if (sf.hosting && slot >= 0 && !sf.lead_adr.type) {
		char ents[64];
		key("arena_ents", ents, sizeof(ents));
		int ent = word_int(ents, slot, 0);
		for (int i = 0; ent > 0 && i < svs.maxclients; i++)
			if (svs.clients[i].state != CS_FREE && !svs.clients[i].bot && svs.clients[i].edict == ent)
				sf.lead_adr = svs.clients[i].chan.remote;
	}
}

static void go_matchmaking(void)
{
	Lobby_ForgetReturn();
	sf.from_lobby = false;
	if (!Live_Configured()) {
		/* the page dims the choice; a console vote still lands somewhere */
		notice("Online services are not connected in this build");
		Cbuf_AddText("menu_webcore_title\n");
		return;
	}
	const char *pl = sf.playlist[0] && strcmp(sf.playlist, "cabinet_duel") ? sf.playlist : "duel";
	Str_Copy(sf.playlist, pl, sizeof(sf.playlist));
	if (Hub_WantReturn()) {
		sf.searching_after = true;
		Hub_ReturnFromMatch();
		if (!Live_Connected())
			Cbuf_AddText(va("set live_onconnect \"live_queue %s\"\nlive_connect\n", pl));
		return;
	}
	WC_OpenPage(ONLINE_URL "?search=1");
	if (Live_Connected())
		sf.searching_after = true;
	else
		Cbuf_AddText(va("set live_onconnect \"live_queue %s\"\nlive_connect\n", pl));
}

static void go_menu(void)
{
	Lobby_ForgetReturn();
	sf.from_lobby = false;
	if (Hub_WantReturn() || Hub_Active())
		Hub_Leave();
	Cbuf_AddText("lobby_close\nmenu_webcore_title\n");
}

static void after_set(bool may_search)
{
	int choice = sf.choice;
	sf.choice = CHOICE_NONE;
	sf.was_set_game = false;
	/* local games after this one aren't sets */
	if (Cvar_Find("arena_setFirstTo"))
		Cvar_Set("arena_setFirstTo", "0");
	/* everyone went on and someone picked the lobby: all go there */
	if (!strcmp(sf.closed, "lobby"))
		choice = CHOICE_LOBBY;
	switch (choice) {
	case CHOICE_LOBBY:
		go_lobby();
		break;
	case CHOICE_MATCHMAKING:
		go_matchmaking();
		break;
	case CHOICE_MENU:
		go_menu();
		break;
	default:
		/* a rematch the other player turned down, or no choice in time */
		go_origin(may_search);
		break;
	}
	sf.closed[0] = 0;
}

/* the set's map as the lobby names it: no folder or extension */
static void bare_map(const char *in, char *out, size_t n)
{
	const char *b = strrchr(in, '/');
	Str_Copy(out, b ? b + 1 : in, n);
	char *dot = strrchr(out, '.');
	if (dot)
		*dot = 0;
}

static void note_set_start(void)
{
	/* a match Live just found us; lobby, cabinet and server sets aren't */
	uint64_t mid = Live_MatchId();
	sf.matchmade = Live_Configured() && mid && mid == sf.match_seen && Sys_Seconds() - sf.match_seen_at < 300 &&
	               !sf.from_lobby && strcmp(sf.playlist, "cabinet_duel") != 0;
	sf.choice = CHOICE_NONE;
	sf.closed[0] = 0;
	sf.server = cl.server;
	sf.hosting = sv.active && !sv_dedicated;
	sf.lobby_lead = sf.lobby_made = sf.code_sent = false;
	sf.lobby_code[0] = 0;
	sf.set_me = -1;
	memset(&sf.lead_adr, 0, sizeof(sf.lead_adr));
	sf.other_humans = !sv.active; /* someone else hosts: a human */
	if (sv.active) {
		int humans = 0;
		for (int i = 0; i < svs.maxclients; i++)
			if (svs.clients[i].state != CS_FREE && !svs.clients[i].bot)
				humans++;
		sf.other_humans = humans > 1;
	}
	bare_map(cl.mapname, sf.set_map, sizeof(sf.set_map));
	char gt[32];
	key1("g_gametype", gt, sizeof(gt));
	Str_Copy(sf.set_ruleset, gt[0] && Lobby_RulesetRuns(gt) ? gt : "duel", sizeof(sf.set_ruleset));
}

static void state_frame(void)
{
	bool now = set_game_now();
	if (now) {
		int serial = key_int("arena_set_serial", 0);
		if (!sf.set_game) {
			/* joined a set game */
			sf.serial = serial;
			sf.leaving = false;
			sf.my_hero[0] = 0;
			sf.from_lobby = Lobby_InLobbyGame();
			cvar_t *pl = Cvar_Find("live_match_playlist");
			Str_Copy(sf.playlist, pl && pl->string[0] ? pl->string : "duel", sizeof(sf.playlist));
			note_set_start();
		}
		sf.set_game = sf.was_set_game = true;
		sf.training = false;
		if (sv.active && !sf.other_humans) {
			int humans = 0;
			for (int i = 0; i < svs.maxclients; i++)
				if (svs.clients[i].state != CS_FREE && !svs.clients[i].bot)
					humans++;
			sf.other_humans = humans > 1;
		}
		for (size_t i = 0; i < NKEYS; i++)
			key(arena_keys[i], sf.last[i], sizeof(sf.last[i]));
		sf.last_me = my_slot();
		if (sf.last_me >= 0)
			sf.set_me = sf.last_me;
		{
			/* one line a state, for logs and the scripted tests */
			static char prev[64];
			char st[32], set[64], lock[16], vote[16];
			key("arena_state", st, sizeof(st));
			key("arena_set", set, sizeof(set));
			key("arena_lock", lock, sizeof(lock));
			key("arena_vote", vote, sizeof(vote));
			char line[64];
			snprintf(line, sizeof(line), "%s|%s|%s|%s", st, set, lock, vote);
			if (strcmp(line, prev)) {
				Str_Copy(prev, line, sizeof(prev));
				Con_Printf("setflow: state \"%s\" set \"%s\" lock \"%s\" vote \"%s\" me %d\n", st, set, lock, vote, sf.last_me);
			}
		}
		if (!sf.leaving && serial > sf.serial) {
			char why[64];
			key("arena_set_closed", why, sizeof(why));
			Str_Copy(sf.closed, why, sizeof(sf.closed));
			sf.leaving = true;
			sf.leave_at = Sys_Seconds() + 2.5;
			notice(closed_text(why));
		}
		if (sf.leaving)
			lobby_close_frame();
		/* a follower waits a moment longer for the leader's room code */
		if (sf.leaving && !strcmp(sf.closed, "lobby") && !sf.lobby_lead && !sf.lobby_code[0] && sf.other_humans &&
		    Sys_Seconds() >= sf.leave_at && Sys_Seconds() < sf.leave_at + 2.5 && sf.leave_at < 1e29) {
			/* keep waiting */
		} else if (sf.leaving && Sys_Seconds() >= sf.leave_at) {
			sf.leave_at = 1e30;
			Cbuf_AddText("disconnect\n");
		}
	} else {
		sf.set_game = false;
	}

	/* the set game ended */
	if (sf.prevstate != ca_disconnected && cl.state == ca_disconnected && sf.was_set_game) {
		/* leaving a set yourself goes back to the hub without searching */
		bool self = !sf.leaving && !cl.disconnect_reason[0];
		if (!sf.leaving)
			notice(self ? "You left the set" : "The set ended: the host left or the connection dropped");
		sf.leaving = false;
		after_set(!self);
	}
	sf.prevstate = cl.state;

	/* left the training map: back to the hub */
	if (sf.prevstate_training && cl.state == ca_disconnected && !sf.was_set_game) {
		sf.training = false;
		Cvar_Set("g_nomotd", "0");
		if (Hub_WantReturn())
			Hub_ReturnFromMatch();
		else
			WC_OpenPage(ONLINE_URL);
	}
	sf.prevstate_training = sf.training && cl.state != ca_disconnected;

	/* searching again once the set's server is gone or back in the Hub */
	if (sf.searching_after && ((cl.state == ca_disconnected && !sv.active) || (Hub_Active() && !sf.set_game))) {
		sf.searching_after = false;
		if (Live_Connected() && !live_queued())
			Cbuf_AddText(va("live_queue %s\n", sf.playlist));
	}

	/* a new Live match */
	uint64_t id = Live_MatchId();
	if (id && id != sf.match_seen) {
		sf.match_seen = id;
		sf.match_seen_at = Sys_Seconds();
		sf.training = false;
	}
}

void SF_Frame(void)
{
	state_frame();
	view_frame();
}

/* --- the bridge ------------------------------------------------------------------- */

static void json_str(strbuf_t *sb, const char *s)
{
	SB_Append(sb, "\"", 1);
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\')
			SB_Printf(sb, "\\%c", c);
		else if (c < 0x20)
			SB_Printf(sb, "\\u%04x", c);
		else
			SB_Append(sb, s, 1);
	}
	SB_Append(sb, "\"", 1);
}

static void q_getflow(strbuf_t *out)
{
	char my_hero[64] = "";
	bool live_arena = sf.set_game;
	SB_AppendStr(out, "{\"ingame\":");
	SB_AppendStr(out, in_game() ? "true" : "false");
	SB_Printf(out, ",\"setgame\":%s,\"leaving\":%s,\"training\":%s,\"host\":%s", sf.set_game ? "true" : "false",
	          sf.leaving ? "true" : "false", sf.training ? "true" : "false",
	          Live_MatchHost() && Live_MatchHost() == Live_MyId() ? "true" : "false");
	SB_Printf(out, ",\"me\":%d,\"myid\":%u", live_arena ? my_slot() : sf.last_me, Live_MyId());
	if (in_game() && cl.playerslot >= 0) {
		CL_PlayerKey(cl.playerslot, "*hero", my_hero, sizeof(my_hero));
	}
	SB_AppendStr(out, ",\"myhero\":");
	json_str(out, my_hero[0] ? my_hero : sf.my_hero);
	/* this player's Groove Type (EX or Drive), "" before the first pick */
	char my_groove[16] = "";
	if (in_game() && cl.playerslot >= 0)
		CL_PlayerKey(cl.playerslot, "*groove", my_groove, sizeof(my_groove));
	SB_AppendStr(out, ",\"mygroove\":");
	json_str(out, my_groove);
	SB_AppendStr(out, ",\"arena\":{");
	for (size_t i = 0; i < NKEYS; i++) {
		char v[256];
		if (live_arena)
			key(arena_keys[i], v, sizeof(v));
		else
			Str_Copy(v, sf.last[i], sizeof(v));
		SB_Printf(out, "%s\"%s\":", i ? "," : "", arena_keys[i] + 6);
		json_str(out, v);
	}
	SB_AppendStr(out, "},\"notice\":");
	json_str(out, sf.notice);
	SB_Printf(out, ",\"choice\":%d,\"hosting\":%s,\"humans\":%s,\"fromlobby\":%s,\"online\":%s", sf.choice,
	          sf.hosting ? "true" : "false", sf.other_humans ? "true" : "false", sf.from_lobby ? "true" : "false",
	          Live_Configured() && sf.matchmade ? "true" : "false");
	SB_Printf(out, ",\"notice_seq\":%d,\"after\":", sf.notice_seq);
	json_str(out, set_after->string);
	SB_Printf(out, ",\"match_age\":%.1f", sf.match_seen ? Sys_Seconds() - sf.match_seen_at : 1e6);
	SB_AppendStr(out, ",\"live\":");
	SB_AppendStr(out, live_state());
	SB_AppendStr(out, "}");
}

static bool hero_ok(const char *id)
{
	char ids[1024];
	size_t n = strlen(id);
	if (!n || n > 32)
		return false;
	for (const char *p = id; *p; p++)
		if (!isalnum((unsigned char)*p) && *p != '_')
			return false;
	key("arena_heroes", ids, sizeof(ids));
	for (const char *p = ids; *p;) {
		while (*p == ' ')
			p++;
		const char *e = p;
		while (*e && *e != ' ')
			e++;
		if ((size_t)(e - p) == n && !strncmp(p, id, n))
			return true;
		p = e;
	}
	return false;
}

static bool playlist_ok(const char *p)
{
	size_t n = strlen(p);
	if (!n || n > 31)
		return false;
	for (; *p; p++)
		if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-')
			return false;
	return true;
}

/* flow:<verb>[:<arg>] */
static void q_flow(const char *a, strbuf_t *out)
{
	const char *arg = strchr(a, ':');
	char verb[32];
	size_t n = arg ? (size_t)(arg - a) : strlen(a);
	if (n >= sizeof(verb))
		n = sizeof(verb) - 1;
	memcpy(verb, a, n);
	verb[n] = 0;
	arg = arg ? arg + 1 : "";
	bool ok = true;

	if (!strcmp(verb, "connect")) {
		/* no Bulwark Live server configured (none is deployed for testers):
		 * say so instead of "connecting..." for ever */
		if (!Live_Configured())
			ok = false;
		else
			Cbuf_AddText("live_connect\n");
	} else if (!strcmp(verb, "queue")) {
		const char *pl = *arg ? arg : "duel";
		if (!Live_Configured()) {
			notice("Online services are not connected in this build. Try Training or a Private Room.");
			ok = false;
		} else if (!playlist_ok(pl))
			ok = false;
		else if (!Live_Connected())
			Cbuf_AddText(va("set live_onconnect \"live_queue %s\"\nlive_connect\n", pl));
		else
			Cbuf_AddText(va("live_queue %s\n", pl));
		if (ok)
			Str_Copy(sf.playlist, pl, sizeof(sf.playlist));
	} else if (!strcmp(verb, "game")) {
		/* the Live game id, when the game's configs didn't set one */
		cvar_t *g = Cvar_Find("live_game");
		if (!playlist_ok(arg) || (g && g->string[0]))
			ok = false;
		else
			Cvar_Set("live_game", arg);
	} else if (!strcmp(verb, "cancel")) {
		sf.searching_after = false;
		Cbuf_AddText("live_cancel\n");
	} else if (!strcmp(verb, "training")) {
		/* a local map to practise on while searching: no sets there */
		sf.training = true;
		Cbuf_AddText(va("set arena_setFirstTo 0\nset g_nomotd 1\nset g_gametype duel\nset deathmatch 1\nset coop 0\nset sv_background 0\nmap %s\n",
		                setflow_training_map->string));
	} else if (!strcmp(verb, "pick") || !strcmp(verb, "lock")) {
		if (!sf.set_game || !hero_ok(arg)) {
			ok = false;
		} else {
			Str_Copy(sf.my_hero, arg, sizeof(sf.my_hero));
			Cbuf_AddText(va("cmd selecthero %s\n", arg));
			if (!strcmp(verb, "lock"))
				Cbuf_AddText("cmd lockhero\n");
		}
	} else if (!strcmp(verb, "groove")) {
		/* the Groove Type, picked after the hero and sent just before the
		 * lock (the server refuses it once the hero is locked) */
		if (!sf.set_game || (strcmp(arg, "ex") && strcmp(arg, "drive")))
			ok = false;
		else
			Cbuf_AddText(va("cmd groove_type %s\n", arg));
	} else if (!strcmp(verb, "choose")) {
		/* the end-of-set menu: choose:<1..5>, once */
		int c = atoi(arg);
		char st[32];
		key("arena_state", st, sizeof(st));
		if (!sf.set_game || sf.choice || c <= CHOICE_NONE || c >= CHOICE_COUNT || strcmp(st, "SET END") ||
		    (c == CHOICE_MATCHMAKING && (!Live_Configured() || !sf.matchmade))) {
			ok = false;
		} else {
			char set[64];
			key("arena_set", set, sizeof(set));
			bool forfeit = word_int(set, 5, 0) == 2;
			if (forfeit && (c == CHOICE_REMATCH || c == CHOICE_HERO)) {
				ok = false; /* nobody to rematch */
			} else {
				sf.choice = c;
				/* after a forfeit the set closes on its own timer; the
				 * choice only says where this player goes */
				if (!forfeit)
					Cbuf_AddText(va("cmd %s\n", choice_cmd[c]));
			}
		}
	} else if (!strcmp(verb, "rematch") || !strcmp(verb, "rematch_hero") || !strcmp(verb, "leave")) {
		if (!sf.set_game)
			ok = false;
		else
			Cbuf_AddText(va("cmd set_%s\n", verb));
	} else if (!strcmp(verb, "after")) {
		if (!strcmp(arg, "search") || !strcmp(arg, "menu"))
			Cvar_Set("set_after", arg);
		else
			ok = false;
	} else if (!strcmp(verb, "hub")) {
		if (Hub_WantReturn())
			Hub_ReturnFromMatch();
		else
			WC_OpenPage(ONLINE_URL);
	} else if (!strcmp(verb, "quitset")) {
		/* leave a running set from the pause menu: a forfeit */
		Cbuf_AddText("disconnect\n");
	} else if (!strcmp(verb, "card")) {
		Cbuf_AddText(va("live_card %u\n", (unsigned)strtoul(arg, NULL, 10)));
	} else if (!strcmp(verb, "preview")) {
		/* the hero the select's stage shows ("" for none); says whether
		 * it has a model to show */
		heropic_t *h = *arg ? heropic(arg) : NULL;
		if (*arg && !h) {
			ok = false;
		} else {
			if (strcmp(preview_id, arg)) {
				Str_Copy(preview_id, arg, sizeof(preview_id));
				preview_start = Sys_Seconds();
			}
			SB_Printf(out, "{\"ok\":true,\"model\":%s}", h && h->model[0] && R_Active() ? "true" : "false");
			return;
		}
	} else if (!strcmp(verb, "portraits")) {
		/* id,id,...: their portraits ($rt:portrait_<id>) exist from now on
		 * and are drawn over the next frames; lists those with a model */
		char ids[512], *p, *e;
		bool first = true;
		Str_Copy(ids, arg, sizeof(ids));
		SB_AppendStr(out, "{\"ok\":true,\"have\":[");
		for (p = ids; p && *p; p = e) {
			heropic_t *h;
			if ((e = strchr(p, ',')))
				*e++ = 0;
			if (!(h = heropic(p)) || !h->model[0] || !R_Active())
				continue;
			h->want = true;
			if (!h->drawn)
				shot(va("portrait_%s", h->id), NULL, 0, 0, PORTRAIT_W, PORTRAIT_H, true);
			SB_Printf(out, "%s\"%s\"", first ? "" : ",", h->id);
			first = false;
		}
		SB_AppendStr(out, "]}");
		return;
	} else if (!strcmp(verb, "cutinpic")) {
		/* id: the hero's tall cut-in shot ($rt:cutin_<id>) exists from now
		 * on and is drawn over the next frames; says whether it has a model */
		heropic_t *h = heropic(arg);
		bool have = h && h->model[0] && R_Active();
		if (have) {
			h->cutin_want = true;
			if (!h->cutin_drawn)
				shot(va("cutin_%s", h->id), NULL, 0, 0, CUTIN_W, CUTIN_H, false);
		}
		SB_Printf(out, "{\"ok\":true,\"model\":%s}", have ? "true" : "false");
		return;
	} else if (!strcmp(verb, "dismiss")) {
		sf.notice[0] = 0;
		sf.notice_seq++;
	} else {
		ok = false;
	}
	SB_AppendStr(out, ok ? "{\"ok\":true}" : "{\"ok\":false}");
}

bool SF_Query(const char *req, strbuf_t *out)
{
	if (!strcmp(req, "getflow")) {
		q_getflow(out);
		return true;
	}
	if (!strncmp(req, "flow:", 5)) {
		q_flow(req + 5, out);
		return true;
	}
	return false;
}

bool SF_SetGame(void)
{
	/* serverinfo is there before the game is active, when the client game
	 * starts and asks for its team menu */
	char s[64];
	if (cl.state == ca_disconnected)
		return false;
	if (sf.training)
		return true;
	key("arena_set", s, sizeof(s));
	return s[0] && atoi(s) > 0;
}

/* in a running set (not yet decided): leaving it is a forfeit */
bool SF_InRunningSet(void)
{
	char s[64];
	if (!sf.set_game || sf.leaving)
		return false;
	key("arena_set", s, sizeof(s));
	return word_int(s, 5, 0) == 0;
}

void SF_Init(void)
{
	set_after = Cvar_Get("set_after", "search", CVAR_ARCHIVE,
	                     "After leaving a Live set: search (queue the same playlist again) or menu");
	setflow_enabled = Cvar_Get("setflow_enabled", "1", 0, "Show the set view in Live set games");
	setflow_layout = Cvar_Get("setflow_layout", "layout/web/setflow-v2.xml", CVAR_ARCHIVE,
	                          "The set view's layout: setflow-v2.xml (Deadlock-style hero select) or setflow.xml");
	setflow_training_map = Cvar_Get("setflow_training_map", "duel_alley", CVAR_ARCHIVE,
	                                "Map played while searching for a match");
}
