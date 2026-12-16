/* End-to-end Phase 1 test harness for src/net/stdb.c + src/net/live.c
 * against a real bwlive-server --relay-only and tests/live/stdb_mock.py.
 * Runs as a single client role ("host" or "guest") driven by stdb_hub.sh.
 * Original code, ISC licence. */
#include "../../src/common/cmd.h"
#include "../../src/common/common.h"
#include "../../src/common/cvar.h"
#include "../../src/common/fs.h"
#include "../../src/common/json.h"
#include "../../src/net/live.h"
#include "../../src/net/net.h"
#include "../../src/net/stdb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void pump(double sec)
{
	double end = Sys_Seconds() + sec;
	while (Sys_Seconds() < end) {
		Cbuf_Execute();
		Live_Frame();
		usleep(10000);
	}
}

static bool wait_for(bool (*pred)(void), double timeout_s)
{
	double end = Sys_Seconds() + timeout_s;
	while (Sys_Seconds() < end) {
		Cbuf_Execute();
		Live_Frame();
		if (pred())
			return true;
		usleep(10000);
	}
	return false;
}

static bool pred_connected(void) { return Live_Connected() && STDB_Regions(NULL) >= 1; }
static bool pred_have_room(void) { return STDB_Rooms(NULL) >= 1; }
static bool pred_two_avatars(void) { return STDB_Avatars(NULL) >= 2; }
static bool pred_club_visible(void) { return STDB_Clubs(NULL) >= 1; }
static bool pred_have_match(void) { return Live_MatchId() != 0; }
static bool pred_have_spar_event(void) { return STDB_SparEvents(NULL) >= 1; }

static bool g_station_cb_done;
static bool g_station_cb_ok;
static uint32_t g_station_host_id;

static void on_station_conn(const char *json, const char *err, void *ctx)
{
	(void)ctx;
	g_station_cb_done = true;
	if (err || !json) {
		fprintf(stderr, "station_connect error: %s\n", err ? err : "null");
		return;
	}
	char perr[64];
	json_t *j = JSON_Parse(json, perr, sizeof(perr));
	if (j) {
		g_station_host_id = (uint32_t)JSON_GetNumber(j, "host_relay_id", 0);
		g_station_cb_ok = g_station_host_id != 0;
		JSON_Free(j);
	}
}

static bool pred_station_cb(void) { return g_station_cb_done; }

static uint64_t g_prev_match;
static bool pred_new_match(void) { return Live_MatchId() != 0 && Live_MatchId() != g_prev_match; }

static bool pred_card_win(void)
{
	const char *ls = Cvar_String("live_state");
	if (!ls || ls[0] != '{')
		return false;
	char err[64];
	json_t *j = JSON_Parse(ls, err, sizeof(err));
	if (!j)
		return false;
	bool ok = false;
	json_t *cards = JSON_Get(j, "cards");
	char idstr[32];
	snprintf(idstr, sizeof(idstr), "%u", Live_MyId());
	json_t *mine = cards ? JSON_Get(cards, idstr) : NULL;
	if (mine)
		ok = (int)JSON_GetNumber(mine, "sets", 0) == 1 && (int)JSON_GetNumber(mine, "wins", 0) == 1;
	JSON_Free(j);
	return ok;
}

int main(int argc, char **argv)
{
	if (argc < 5) {
		fprintf(stderr, "usage: %s <host|guest> <userdir> <relay_host:port> <stdb_url> [database]\n", argv[0]);
		return 2;
	}
	const char *role = argv[1];
	const char *userdir = argv[2];
	const char *relay = argv[3];
	const char *stdb_url = argv[4];
	bool is_host = !strcmp(role, "host");

	Cvar_Init();
	Cmd_Init();
	FS_Init(".");
	FS_SetUserDir(userdir);
	FS_AddGameDir("base");
	NET_Init();
	Live_Init();

	Cvar_Get("name", is_host ? "Alpha" : "Beta", 0, "");
	Cvar_Set("live_game", "stiletto");
	Cvar_Set("live_autoconnect", "0");
	Cvar_Set("live_match_delay", "0");
	Cvar_Set("live_server", relay);
	Cvar_Set("live_stdb_url", stdb_url);
	Cvar_Set("live_stdb_db", argc > 5 ? argv[5] : "bwlive");

	Cbuf_AddText("live_connect\n");
	if (!wait_for(pred_connected, 5.0)) {
		fprintf(stderr, "[%s] FAIL: did not connect to relay+stdb (err=%s)\n", role, STDB_LastError());
		return 1;
	}
	printf("[%s] PASS: connected relay_id=%u ident=%.12s regions=%d\n", role, Live_MyId(), STDB_MyIdentity(),
	       STDB_Regions(NULL));

	/* Join regional Hub shard */
	STDB_CallReducer("hub_join_region", "[\"na-west\",\"hero_archstiletto\",1,2]");
	if (!wait_for(pred_have_room, 4.0)) {
		fprintf(stderr, "[%s] FAIL: no hub_room created\n", role);
		return 1;
	}
	const stdb_room_t *rooms = NULL;
	STDB_Rooms(&rooms);
	uint64_t room_id = rooms[0].id;
	STDB_SetRoomSub(room_id);
	if (!wait_for(pred_two_avatars, 5.0)) {
		fprintf(stderr, "[%s] FAIL: expected 2 avatars in room %llu, got %d\n", role, (unsigned long long)room_id,
		        STDB_Avatars(NULL));
		return 1;
	}
	printf("[%s] PASS: both avatars present in hub room %llu (%s)\n", role, (unsigned long long)room_id, rooms[0].name);

	/* Both enter Sparring Pit and verify sparring hit sync */
	STDB_CallReducer("hub_move", is_host ? "[120,40,32,90,0,0,0,0,0,4,\"weapon_sword\"]"
	                                     : "[160,40,32,270,0,0,0,0,0,4,\"weapon_sword\"]");
	pump(0.4);
	if (is_host) {
		const stdb_avatar_t *avs = NULL;
		int nav = STDB_Avatars(&avs);
		uint32_t peer_id = 0;
		for (int i = 0; i < nav; i++)
			if (avs[i].relay_id != Live_MyId())
				peer_id = avs[i].relay_id;
		char hargs[128];
		snprintf(hargs, sizeof(hargs), "[%u,\"weapon_sword\",35,1,0,0]", peer_id);
		STDB_CallReducer("hub_spar_hit", hargs);
	}
	if (!wait_for(pred_have_spar_event, 4.0)) {
		fprintf(stderr, "[%s] FAIL: sparring hit event never arrived\n", role);
		return 1;
	}
	const stdb_spar_event_t *evs = NULL;
	int nev = STDB_SparEvents(&evs);
	printf("[%s] PASS: sparring hit synced (events=%d dmg=%d)\n", role, nev, evs[0].damage);

	/* Proximity Club create + join */
	if (is_host) {
		STDB_CallReducer("club_create", "[\"SoCal Strikers\",\"STL\",\"na-west\",\"SoCal\",0,\"Welcome\"]");
	}
	if (!wait_for(pred_club_visible, 4.0)) {
		fprintf(stderr, "[%s] FAIL: club never appeared\n", role);
		return 1;
	}
	const stdb_club_t *clubs = NULL;
	STDB_Clubs(&clubs);
	if (!is_host) {
		char jargs[32];
		snprintf(jargs, sizeof(jargs), "[%llu]", (unsigned long long)clubs[0].id);
		STDB_CallReducer("club_join", jargs);
	}
	pump(0.4);
	const stdb_avatar_t *myav = STDB_MyAvatar();
	if (!myav || strcmp(myav->club_tag, "STL")) {
		fprintf(stderr, "[%s] FAIL: club tag STL not reflected on avatar (got '%s')\n", role,
		        myav ? myav->club_tag : "null");
		return 1;
	}
	printf("[%s] PASS: proximity club [%s] (%s, locale=%s) synced on avatar\n", role, clubs[0].tag, clubs[0].name,
	       clubs[0].locale);

	/* Duel Cabinet sit -> casual unrecorded match -> relay/direct packet exchange */
	STDB_CallReducer("hub_station_sit", is_host ? "[\"cab_01\",0]" : "[\"cab_01\",1]");
	STDB_PollStateNow();
	if (!wait_for(pred_have_match, 5.0)) {
		fprintf(stderr, "[%s] FAIL: cabinet match did not form\n", role);
		return 1;
	}
	if (Live_MatchRecorded()) {
		fprintf(stderr, "[%s] FAIL: cabinet match must be unrecorded (recorded=false)\n", role);
		return 1;
	}
	printf("[%s] PASS: cabinet match %llu formed (host=%u recorded=%d)\n", role, (unsigned long long)Live_MatchId(),
	       Live_MatchHost(), Live_MatchRecorded());

	/* Verify station_connect procedure for occupied cabinet Join Queue / Spectate shortcut */
	if (!is_host) {
		g_station_cb_done = false;
		g_station_cb_ok = false;
		STDB_StationConnect("cab_01", on_station_conn, NULL);
		if (!wait_for(pred_station_cb, 4.0) || !g_station_cb_ok || g_station_host_id != Live_MatchHost()) {
			fprintf(stderr, "[%s] FAIL: station_connect failed (ok=%d host=%u)\n", role, g_station_cb_ok,
			        g_station_host_id);
			return 1;
		}
		printf("[%s] PASS: station_connect returned cabinet host=%u\n", role, g_station_host_id);
	}

	/* Verify real relay/direct packet transfer between peers via bwlive-server --relay-only */
	uint32_t other = 0;
	{
		const stdb_avatar_t *avs = NULL;
		int nav = STDB_Avatars(&avs);
		for (int i = 0; i < nav; i++)
			if (avs[i].relay_id != Live_MyId())
				other = avs[i].relay_id;
	}
	bool got_pkt = false;
	for (int attempt = 0; attempt < 40 && !got_pkt; attempt++) {
		const char *msg = is_host ? "HELLO_FROM_HOST" : "HELLO_FROM_GUEST";
		Live_SendLobby(other, msg, strlen(msg) + 1);
		pump(0.1);
		char rbuf[64];
		uint32_t from = 0;
		size_t n = Live_GetLobby(rbuf, sizeof(rbuf), &from);
		if (n > 0 && from == other)
			got_pkt = true;
	}
	if (!got_pkt) {
		fprintf(stderr, "[%s] FAIL: did not receive peer packet over --relay-only\n", role);
		return 1;
	}
	printf("[%s] PASS: peer-to-peer/relay data exchanged with %u\n", role, other);

	/* Exercise binary game traffic on both virtual ports with no UDP server. */
	if (!relay[0]) {
		netadr_t peer;
		char address[40];
		snprintf(address, sizeof(address), "live:%u", other);
		if (!NET_StringToAdr(address, &peer, 0))
			return 1;
		netsrc_t side = is_host ? NS_SERVER : NS_CLIENT;
		peer.port = is_host ? LIVE_VPORT_CLIENT : LIVE_VPORT_SERVER;
		unsigned received = 0;
		for (int tick = 0; tick < 140; tick++) {
			unsigned char packet[1200];
			for (size_t i = 0; i < sizeof(packet); i++)
				packet[i] = (unsigned char)(tick + i);
			if (tick < 120)
				Live_SendGame(side, packet, sizeof(packet), &peer);
			pump(0.01);
			netadr_t from;
			size_t n;
			while ((n = Live_GetGame(side, packet, sizeof(packet), &from))) {
				if (n != sizeof(packet) || from.type != NA_LIVE || memcmp(from.ip, peer.ip, 4))
					return 1;
				for (size_t i = 1; i < n; i++)
					if (packet[i] != (unsigned char)(packet[0] + i))
						return 1;
				received++;
			}
		}
		printf("[%s] SpacetimeDB delivered %u/120 game packets of 1200 bytes\n", role, received);
		if (received < 110 || received > 120)
			return 1;
	}

	/* Report on unrecorded cabinet match -> must NOT bump wins */
	if (is_host) {
		live_seat_report_t sr[2] = {
		    {.id = Live_MyId(), .slot = 0, .outcome = 0, .games = 2, .behind = false, .hero = "hero_archstiletto"},
		    {.id = other, .slot = 0, .outcome = 1, .games = 0, .behind = false, .hero = "hero_motionblue"},
		};
		Live_ReportSet(0, 2, false, sr, 2);
	}

	/* Now test Quick Play matchmaking -> recorded=true -> Fighter Card updated */
	g_prev_match = Live_MatchId();
	Cbuf_AddText("live_queue duel\n");
	if (!wait_for(pred_new_match, 6.0)) {
		fprintf(stderr, "[%s] FAIL: Quick Play duel match did not form\n", role);
		return 1;
	}
	if (!Live_MatchRecorded()) {
		fprintf(stderr, "[%s] FAIL: Quick Play match must be recorded=true\n", role);
		return 1;
	}
	if (Live_MatchHost() == Live_MyId()) {
		live_seat_report_t sr[2] = {
		    {.id = Live_MyId(), .slot = 0, .outcome = 0, .games = 2, .behind = false, .hero = "hero_archstiletto"},
		    {.id = other, .slot = 0, .outcome = 1, .games = 0, .behind = false, .hero = "hero_motionblue"},
		};
		Live_ReportSet(0, 2, false, sr, 2);
		pump(0.4);
		STDB_FetchCard(0);
		if (!wait_for(pred_card_win, 4.0)) {
			fprintf(stderr, "[%s] FAIL: Fighter Card did not reflect Quick Play win (live_state=%s)\n", role,
			        Cvar_String("live_state"));
			return 1;
		}
		printf("[%s] PASS: Quick Play set_report updated Fighter Card (wins=1)\n", role);
	} else {
		pump(1.2);
	}

	Live_Shutdown();
	printf("[%s] ALL PHASE 1 CHECKS PASSED\n", role);
	return 0;
}
