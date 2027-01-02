/* Bulwark Live transport benchmark: round-trip time, loss and throughput of
 * game packets between two players, through SpacetimeDB (no server given)
 * or through a bwlive-server (direct after punching, or relayed with
 * LIVE_PUNCH=0). It uses the same calls the game does (Live_SendGame /
 * Live_GetGame on "live:<id>" addresses).
 *
 *   stdbbench <host|guest> <userdir> <pairing> <stdb_url> <db> [server|-] [pps] [bytes] [seconds]
 *
 * Pairing:
 *   a file path  the host makes a party and writes its room code there; the
 *                guest reads it and joins (both on one machine)
 *   queue        both queue Stiletto's duel playlist and the matcher pairs
 *                them, so two machines need nothing in common but the
 *                database (the role argument is then ignored)
 *
 * Both sides send <pps> probes of <bytes> for <seconds> to the other's game
 * server port and echo the other's probes back, so each side prints its own
 * round-trip times. The host learns the guest's id from its first probe.
 * Original code, ISC licence. */
#include "../../src/common/cmd.h"
#include "../../src/common/common.h"
#include "../../src/common/cvar.h"
#include "../../src/common/fs.h"
#include "../../src/net/live.h"
#include "../../src/net/net.h"
#include "../../src/net/stdb.h"
#include "../../src/net/purr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void frame(void)
{
	Cbuf_Execute();
	Live_Frame();
}

static bool wait_until(bool (*pred)(void), double timeout_s)
{
	double end = Sys_Seconds() + timeout_s;
	while (Sys_Seconds() < end) {
		frame();
		if (pred())
			return true;
		usleep(1000);
	}
	return false;
}

static bool pred_connected(void) { return Live_Connected() && Live_MyId(); }
static bool pred_party(void) { return Live_PartyCode()[0] != 0; }
static bool pred_joined(void) { return Live_PartyLeader() && Live_PartyLeader() != Live_MyId(); }
static bool pred_matched(void) { return Live_MatchId() != 0 && Cvar_Value("live_match_host") != 0; }

static int cmp_double(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}

typedef struct {
	uint32_t seq;
	uint32_t pad;
	double sent;
} probe_t;

int main(int argc, char **argv)
{
	if (argc < 6) {
		fprintf(stderr, "usage: %s <host|guest> <userdir> <codefile|queue> <stdb_url> <db> [server|-] [pps] [bytes] [seconds]\n",
		        argv[0]);
		return 2;
	}
	const char *pairing = argv[3];
	bool queue = !strcmp(pairing, "queue");
	bool is_host = !strcmp(argv[1], "host");
	const char *server = argc > 6 && strcmp(argv[6], "-") ? argv[6] : "";
	int pps = argc > 7 ? atoi(argv[7]) : 30;
	int bytes = argc > 8 ? atoi(argv[8]) : 200;
	double seconds = argc > 9 ? atof(argv[9]) : 20.0;
	if (pps < 1)
		pps = 1;
	if (bytes < (int)sizeof(probe_t))
		bytes = sizeof(probe_t);
	if (bytes > 1200)
		bytes = 1200;

	Cvar_Init();
	Cmd_Init();
	FS_Init(".");
	FS_SetUserDir(argv[2]);
	FS_AddGameDir("base");
	NET_Init();
	Live_Init();
	Cvar_Get("name", queue ? "bench" : is_host ? "bench-host" : "bench-guest", 0, "");
	Cvar_Set("live_game", queue ? "stiletto" : "bench");
	Cvar_Set("live_autoconnect", "0");
	Cvar_Set("live_match_delay", "0");
	Cvar_Set("live_hostcmd", "echo bench");
	Cvar_Set("live_server", server);
	if (getenv("LIVE_RELAY")) /* purr: PurrNet's relay carries the match */
		Cvar_Set("live_relay", getenv("LIVE_RELAY"));
	if (getenv("LIVE_PURR_BALANCER"))
		Cvar_Set("live_purr_balancer", getenv("LIVE_PURR_BALANCER"));
	if (getenv("LIVE_PUNCH"))
		Cvar_Set("live_punch", getenv("LIVE_PUNCH")); /* 0: relay everything */
	if (!server[0]) {
		Cvar_Set("live_stdb_url", argv[4]);
		Cvar_Set("live_stdb_db", argv[5]);
	}
	const char *me = queue ? "bench" : argv[1];
	Cbuf_AddText("live_connect\n");
	double t0 = Sys_Seconds();
	if (!wait_until(pred_connected, 20.0)) {
		fprintf(stderr, "[%s] FAIL: not connected (%s)\n", me, STDB_LastError());
		return 1;
	}
	printf("[%s] connected as %u in %.2f s via %s\n", me, Live_MyId(), Sys_Seconds() - t0,
	       server[0] ? server : "SpacetimeDB");
	fflush(stdout);

	uint32_t peer = 0;
	if (queue) {
		Cbuf_AddText("live_queue duel 1\n");
		printf("[bench] queued on duel; waiting up to 10 minutes for the other side\n");
		fflush(stdout);
		if (!wait_until(pred_matched, 600.0)) {
			fprintf(stderr, "[bench] FAIL: nobody else queued\n");
			return 1;
		}
		uint32_t host = Live_MatchHost(); /* the cvar is a float: ids lose their low bits */
		is_host = host == Live_MyId();
		peer = is_host ? 0 : host;
		me = is_host ? "host" : "guest";
		printf("[%s] matched (host %u)\n", me, host);
	} else if (is_host) {
		Cbuf_AddText("live_party 2 1\n");
		if (!wait_until(pred_party, 10.0)) {
			fprintf(stderr, "[host] FAIL: no party\n");
			return 1;
		}
		FILE *f = fopen(pairing, "w");
		if (!f)
			return 1;
		fprintf(f, "%s\n", Live_PartyCode());
		fclose(f);
		printf("[host] party %s\n", Live_PartyCode());
	} else {
		char code[16] = "";
		for (int tries = 0; tries < 400 && !code[0]; tries++) {
			FILE *f = fopen(pairing, "r");
			if (f) {
				if (!fgets(code, sizeof(code), f))
					code[0] = 0;
				fclose(f);
				code[strcspn(code, "\r\n")] = 0;
			}
			if (!code[0]) {
				frame();
				usleep(50000);
			}
		}
		if (!code[0]) {
			fprintf(stderr, "[guest] FAIL: no room code in %s\n", pairing);
			return 1;
		}
		Cbuf_AddText(va("live_join %s\n", code));
		if (!wait_until(pred_joined, 15.0)) {
			fprintf(stderr, "[guest] FAIL: couldn't join %s\n", code);
			return 1;
		}
		peer = Live_PartyLeader();
	}
	fflush(stdout);
	/* give a UDP form time to punch a direct path */
	double settle = Sys_Seconds() + (server[0] ? 4.0 : 1.0);
	while (Sys_Seconds() < settle) {
		frame();
		usleep(1000);
	}
	/* PurrNet's room: wait until it carries the traffic (the guest first says
	 * hello, so the host can only tell once the guest's packets arrive) */
	if (Purr_Wanted() && !is_host) {
		double until = Sys_Seconds() + 20.0;
		while (!Purr_Reaches(peer) && Sys_Seconds() < until) {
			frame();
			usleep(1000);
		}
		printf("[%s] PurrNet room %s\n", me, Purr_Reaches(peer) ? "carries the traffic" : "FAILED, using the usual relay");
	}

	int total = (int)(pps * seconds);
	double *rtt = calloc((size_t)total, sizeof(double));
	uint8_t *got = calloc((size_t)total, 1);
	uint8_t pkt[1400], in[1400];
	memset(pkt, 0xA5, sizeof(pkt));
	int sent = 0, received = 0, dup = 0;
	unsigned echoed = 0;
	netadr_t to;
	memset(&to, 0, sizeof(to));
	double start = 0, wait_end = Sys_Seconds() + 60.0, last_echo = 0;
	if (peer) {
		if (!NET_StringToAdr(va("live:%u", peer), &to, 0))
			return 1;
		start = Sys_Seconds();
		printf("[%s] sending to %u: %d pps x %d bytes for %.0f s\n", me, peer, pps, bytes, seconds);
		fflush(stdout);
	}
	for (;;) {
		double t = Sys_Seconds();
		if (!start && t > wait_end) {
			fprintf(stderr, "[%s] FAIL: the other side never sent anything\n", me);
			return 1;
		}
		if (start) {
			bool done = sent >= total && (received >= total || t > start + seconds + 5.0);
			/* keep echoing a little after our own probes are done */
			if (done && t - last_echo > 3.0)
				break;
			while (sent < total && t >= start + sent / (double)pps) {
				probe_t p = {(uint32_t)sent, 0, Sys_Seconds()};
				memcpy(pkt, &p, sizeof(p));
				Live_SendGame(NS_CLIENT, pkt, (size_t)bytes, &to);
				sent++;
			}
		}
		frame();
		netadr_t from;
		size_t n;
		while ((n = Live_GetGame(NS_SERVER, in, sizeof(in), &from))) {
			Live_SendGame(NS_SERVER, in, n, &from);
			echoed++;
			last_echo = Sys_Seconds();
			if (!start) {
				/* the probes come from the peer's client port; ours go to its game server port */
				to = from;
				to.port = 0;
				start = Sys_Seconds();
				printf("[%s] first probe from %s; sending back %d pps x %d bytes for %.0f s\n", me,
				       NET_AdrToString(&from), pps, bytes, seconds);
				fflush(stdout);
			}
		}
		while ((n = Live_GetGame(NS_CLIENT, in, sizeof(in), &from))) {
			probe_t p;
			if (n < sizeof(p))
				continue;
			memcpy(&p, in, sizeof(p));
			if (p.seq >= (uint32_t)total)
				continue;
			if (got[p.seq]) {
				dup++;
				continue;
			}
			got[p.seq] = 1;
			rtt[received++] = (Sys_Seconds() - p.sent) * 1000.0;
		}
		usleep(500);
	}
	if (!received) {
		printf("[%s] RESULT: 0/%d probes came back (echoed %u of theirs)\n", me, sent, echoed);
		return 1;
	}
	qsort(rtt, (size_t)received, sizeof(double), cmp_double);
	double sum = 0;
	for (int i = 0; i < received; i++)
		sum += rtt[i];
	printf("[%s] RESULT via %s: %d pps x %d B, sent %d, back %d (%.1f%% lost, %d dup), rtt ms min %.1f "
	       "median %.1f mean %.1f p95 %.1f p99 %.1f max %.1f; echoed %u of theirs\n",
	       me, server[0] ? (Cvar_Value("live_punch") ? "UDP (punch on)" : "UDP relay") : "SpacetimeDB", pps, bytes,
	       sent, received, 100.0 * (sent - received) / sent, dup, rtt[0], rtt[received / 2], sum / received,
	       rtt[(int)(received * 0.95)], rtt[(int)(received * 0.99)], rtt[received - 1], echoed);
	fflush(stdout);
	Cbuf_AddText("live_peers\n");
	frame();
	if (queue)
		Cbuf_AddText("live_disconnect\n");
	frame();
	return 0;
}
