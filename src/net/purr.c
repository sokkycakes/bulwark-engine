/* Bulwark engine - PurrNet's relay (PurrLay) as a transport for Bulwark
 * Live matches. ISC licence, see LICENSE.
 *
 * Written from the wire formats in PurrLay (github.com/PurrNet/PurrLay) and
 * the LiteNetLib copy it runs, both MIT licensed; no code is taken from
 * them. See docs/spec/purr.md for the formats as this file uses them.
 *
 * Steps: the balancer's /servers lists the relays; the host asks for a room
 * (/allocate_ws, on the nearest region unless live_purr_region names one),
 * guests ask where it is (/join). Both then open a LiteNetLib connection to
 * the relay's UDP V2 port with the key "PurrNet" and sign in to the room
 * with a JSON message on the reliable ordered channel. After that, guests
 * and host swap unreliable packets through the relay. */

#include <ctype.h>
#include <stdarg.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../common/cmd.h"
#include "../common/common.h"
#include "../common/cvar.h"
#include "../common/json.h"
#include "http.h"
#include "net_compat.h"
#include "purr.h"

/* --- LiteNetLib wire format ---------------------------------------------- */

enum {
	LP_UNRELIABLE = 0, LP_CHANNELED = 1, LP_RELIABLE_MERGED = 2, LP_ACK = 3, LP_PING = 4, LP_PONG = 5,
	LP_CONNECT_REQUEST = 6, LP_CONNECT_ACCEPT = 7, LP_DISCONNECT = 8, LP_UNCONNECTED = 9, LP_MTU_CHECK = 10,
	LP_MTU_OK = 11, LP_BROADCAST = 12, LP_MERGED = 13, LP_SHUTDOWN_OK = 14, LP_PEER_NOT_FOUND = 15,
	LP_INVALID_PROTOCOL = 16, LP_NAT = 17, LP_EMPTY = 18, LP_REPAIR = 19,
};
#define LNL_PROTOCOL 13
#define LNL_MAX_SEQ 32768
#define LNL_WINDOW 64 /* the stock window: we never offer the large one */
#define LNL_ACK_SIZE (4 + (LNL_WINDOW - 1) / 8 + 2)
#define LNL_RELIABLE_ORDERED 2 /* channel 0, ReliableOrdered */
#define LNL_UNRELIABLE 4       /* DeliveryMethod.Unreliable */
#define LNL_MTU_FIRST 1024
#define LNL_MAX_PACKET 1432

/* PurrLay room framing */
enum { HOST_KEEPALIVE = 0, HOST_SEND_ONE = 1 };
enum {
	SRV_CLIENT_CONNECTED = 0, SRV_CLIENT_DISCONNECTED = 1, SRV_CLIENT_DATA = 2, SRV_AUTHENTICATED = 3,
	SRV_AUTH_FAILED = 4,
};

/* our frames inside the room: [kind][u32 sender's Live id] ... */
enum { F_DATA = 1, F_FRAG = 2, F_HELLO = 3 };
/* A frame plus the relay's own framing must fit the first MTU LiteNetLib
 * uses (1024) on every hop, since an unreliable packet over the MTU is
 * dropped by the relay: the host's send adds 6 bytes, the relay's forward
 * to the host 5, LiteNetLib's header 1. Bigger packets are split. */
#ifndef PURR_FRAME_MAX
#define PURR_FRAME_MAX 1000
#endif
#define FRAME_MAX PURR_FRAME_MAX
#define FRAG_HDR 9
#define FRAG_CHUNK (FRAME_MAX - FRAG_HDR)
#define MAX_PAYLOAD 1472
#define MAX_GUESTS 16
#define MAX_SERVERS 24
#define MAX_REASM 4
#define QUIET_FALLBACK 3.0 /* seconds without a frame before packets go the usual way again */

enum { PS_OFF, PS_SERVERS, PS_PINGS, PS_ROOM, PS_CONNECT, PS_AUTH, PS_READY, PS_FAILED };

typedef struct {
	char region[48], host[128], api[160];
	int udp;
	http_t *ping;
} server_t;

typedef struct {
	bool used;
	uint8_t data[FRAME_MAX + 16];
	size_t len;
	double sent;
} pending_t;

typedef struct {
	bool used;
	uint8_t data[LNL_MAX_PACKET];
	size_t len;
	uint8_t prop;
} held_t;

typedef struct {
	uint32_t from;
	uint16_t id;
	uint8_t count;
	uint32_t have;
	uint16_t lens[8];
	uint8_t buf[8 * FRAG_CHUNK];
	double t;
	bool used;
} reasm_t;

static cvar_t *live_relay, *live_purr_balancer, *live_purr_region, *live_purr_key, *live_purr_debug;

static struct {
	int state;
	bool host;
	uint64_t match_id;
	uint32_t my_id, host_id;
	char room[64], relay_room[160], secret[96], relay_host[128], region[48];
	int relay_port;
	http_t *req;
	double t0, next_try, deadline;
	server_t servers[MAX_SERVERS];
	int nservers;

	int sock;
	struct sockaddr_in relay;
	int64_t connect_time;
	uint8_t cn;
	int attempts;
	double last_tx, last_rx, last_ping, last_hello, last_keepalive;
	uint16_t ping_seq, pong_seq;
	double ping_sent[8];
	int rtt_ms;

	/* reliable ordered channel, out */
	pending_t out[LNL_WINDOW];
	int out_seq, out_start;
	/* reliable ordered channel, in */
	held_t in[LNL_WINDOW];
	int in_seq, in_start;
	uint8_t ackbits[LNL_WINDOW / 8];
	bool must_ack;

	/* the host's guests: their Live id and their connection in the room */
	struct {
		uint32_t id;
		int32_t conn;
		double heard;
	} guests[MAX_GUESTS];
	bool host_heard; /* a guest heard from the host */
	double host_heard_at;

	reasm_t reasm[MAX_REASM];
	uint16_t next_frag;
	unsigned sent_pkts, recv_pkts;
} P = {.sock = -1};

static double now(void) { return Sys_Seconds(); }

static void dbg(const char *fmt, ...)
{
	if (!live_purr_debug || !live_purr_debug->ivalue)
		return;
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	Con_Printf("purr: %s\n", buf);
}

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void put64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static unsigned get16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }
static uint32_t get32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t get64(const uint8_t *p)
{
	uint64_t v = 0;
	for (int i = 7; i >= 0; i--)
		v = v << 8 | p[i];
	return v;
}

/* LiteNetLib's NetUtils.RelativeSequenceNumber */
static int rel_seq(int number, int expected)
{
	return (number - expected + LNL_MAX_SEQ + LNL_MAX_SEQ / 2) % LNL_MAX_SEQ - LNL_MAX_SEQ / 2;
}

/* DateTime.UtcNow.Ticks: 100 ns units since 0001-01-01 */
static int64_t utc_ticks(void)
{
	double t = now();
	return 621355968000000000LL + (int64_t)time(NULL) * 10000000LL + (int64_t)((t - (int64_t)t) * 1e7);
}

/* --- state changes ------------------------------------------------------- */

static void close_socket(void)
{
	if (P.sock >= 0)
		close(P.sock);
	P.sock = -1;
}

static void reset_link(void)
{
	close_socket();
	memset(P.out, 0, sizeof(P.out));
	memset(P.in, 0, sizeof(P.in));
	memset(P.ackbits, 0, sizeof(P.ackbits));
	memset(P.guests, 0, sizeof(P.guests));
	memset(P.reasm, 0, sizeof(P.reasm));
	P.out_seq = P.out_start = P.in_seq = P.in_start = 0;
	P.must_ack = false;
	P.host_heard = false;
	P.attempts = 0;
	P.ping_seq = P.pong_seq = 0;
	P.cn = 0;
}

static void free_requests(void)
{
	if (P.req)
		HTTP_Free(P.req);
	P.req = NULL;
	for (int i = 0; i < P.nservers; i++) {
		if (P.servers[i].ping)
			HTTP_Free(P.servers[i].ping);
		P.servers[i].ping = NULL;
	}
}

static void fail(const char *why)
{
	if (P.state != PS_FAILED && P.state != PS_OFF)
		Con_Printf("^3purr: %s; match traffic stays on the usual relay\n", why);
	free_requests();
	reset_link();
	P.state = PS_FAILED;
}

void Purr_Stop(void)
{
	if (P.state == PS_READY && P.sock >= 0) {
		/* a polite goodbye: [Disconnect][connect time] */
		uint8_t b[9];
		b[0] = (uint8_t)(LP_DISCONNECT | P.cn << 5);
		put64(b + 1, (uint64_t)P.connect_time);
		send(P.sock, (const char *)b, sizeof(b), 0);
	}
	free_requests();
	reset_link();
	P.state = PS_OFF;
	P.match_id = 0;
}

bool Purr_Wanted(void) { return live_relay && !strcmp(live_relay->string, "purr"); }

/* --- HTTP to the balancer ------------------------------------------------ */

static const char *balancer(void)
{
	static char url[256];
	const char *b = live_purr_balancer->string[0] ? live_purr_balancer->string : "https://purrtransport.purrservers.com";
	snprintf(url, sizeof(url), "%s", b);
	size_t n = strlen(url);
	while (n && url[n - 1] == '/')
		url[--n] = 0;
	return url;
}

static bool header_safe(const char *s)
{
	for (; *s; s++)
		if ((unsigned char)*s < 32 || *s == 127)
			return false;
	return true;
}

static http_t *get(const char *path, const char *name, const char *region)
{
	char url[320], headers[512];
	int n = snprintf(headers, sizeof(headers), "Cache-Control: no-cache\r\n");
	if (name)
		n += snprintf(headers + n, sizeof(headers) - n, "name: %s\r\n", name);
	if (region)
		n += snprintf(headers + n, sizeof(headers) - n, "region: %s\r\n", region);
	if (live_purr_key->string[0] && header_safe(live_purr_key->string))
		n += snprintf(headers + n, sizeof(headers) - n, "project_key: %s\r\n", live_purr_key->string);
	snprintf(url, sizeof(url), "%s%s", balancer(), path);
	return HTTP_Request("GET", url, NULL, NULL, 0, headers);
}

/* the body of a finished request as JSON, NULL while running or on error */
static json_t *finished_json(http_t *h, bool *done, int *code)
{
	*done = false;
	if (HTTP_State(h) == HTTP_RUNNING)
		return NULL;
	*done = true;
	*code = HTTP_Code(h);
	size_t len;
	const char *body = HTTP_Body(h, &len);
	if (HTTP_State(h) != HTTP_DONE || !body || *code != 200)
		return NULL;
	char *text = malloc(len + 1);
	memcpy(text, body, len);
	text[len] = 0;
	json_t *j = JSON_Parse(text, NULL, 0);
	free(text);
	return j;
}

static const server_t *server_for(const char *region)
{
	for (int i = 0; i < P.nservers; i++)
		if (!strcmp(P.servers[i].region, region))
			return &P.servers[i];
	return NULL;
}

static void ask_room(void)
{
	if (P.host) {
		P.req = get("/allocate_ws", P.room, P.region);
		dbg("asking for room %s in %s", P.room, P.region);
	} else {
		P.req = get("/join", P.room, NULL);
		dbg("looking for room %s", P.room);
	}
	P.state = PS_ROOM;
}

static bool open_link(void);

static void servers_frame(void)
{
	bool done;
	int code = 0;
	json_t *j = finished_json(P.req, &done, &code);
	if (!done)
		return;
	HTTP_Free(P.req);
	P.req = NULL;
	json_t *list = j ? JSON_Get(j, "servers") : NULL;
	P.nservers = 0;
	for (int i = 0; list && i < MAX_SERVERS; i++) {
		json_t *s = JSON_At(list, i);
		if (!s)
			break;
		if (JSON_GetBool(s, "draining", false))
			continue;
		server_t *sv = &P.servers[P.nservers];
		memset(sv, 0, sizeof(*sv));
		snprintf(sv->region, sizeof(sv->region), "%s", JSON_GetString(s, "region", ""));
		snprintf(sv->host, sizeof(sv->host), "%s", JSON_GetString(s, "host", ""));
		snprintf(sv->api, sizeof(sv->api), "%s", JSON_GetString(s, "apiEndpoint", ""));
		sv->udp = (int)JSON_GetNumber(s, "udpPortV2", 0);
		if (sv->region[0] && sv->host[0])
			P.nservers++;
	}
	if (j)
		JSON_Free(j);
	if (!P.nservers) {
		fail(va("no relays listed by %s (HTTP %d)", balancer(), code));
		return;
	}
	if (!P.host) {
		ask_room();
		return;
	}
	if (live_purr_region->string[0]) {
		snprintf(P.region, sizeof(P.region), "%s", live_purr_region->string);
		if (!server_for(P.region)) {
			fail(va("no relay in region \"%s\"", P.region));
			return;
		}
		ask_room();
		return;
	}
	/* the nearest region: the first relay to answer /ping */
	for (int i = 0; i < P.nservers; i++) {
		char url[200];
		snprintf(url, sizeof(url), "%s/ping", P.servers[i].api);
		P.servers[i].ping = P.servers[i].api[0] ? HTTP_Request("GET", url, NULL, NULL, 0, NULL) : NULL;
	}
	P.deadline = now() + 4;
	P.state = PS_PINGS;
}

static void pings_frame(void)
{
	int pick = -1;
	bool running = false;
	for (int i = 0; i < P.nservers && pick < 0; i++) {
		http_t *h = P.servers[i].ping;
		if (!h)
			continue;
		if (HTTP_State(h) == HTTP_RUNNING)
			running = true;
		else if (HTTP_State(h) == HTTP_DONE && HTTP_Code(h) == 200)
			pick = i;
	}
	if (pick < 0 && running && now() < P.deadline)
		return;
	if (pick < 0) {
		/* no guess: a relay on the far side of the world is worse than none */
		fail("no relay region answered a ping (set live_purr_region to pick one)");
		return;
	}
	snprintf(P.region, sizeof(P.region), "%s", P.servers[pick].region);
	for (int i = 0; i < P.nservers; i++) {
		if (P.servers[i].ping)
			HTTP_Free(P.servers[i].ping);
		P.servers[i].ping = NULL;
	}
	Con_Printf("purr: nearest relay region is %s\n", P.region);
	ask_room();
}

static void room_frame(void)
{
	if (!P.req) {
		if (now() >= P.next_try)
			ask_room();
		return;
	}
	bool done;
	int code = 0;
	json_t *j = finished_json(P.req, &done, &code);
	if (!done)
		return;
	size_t blen = 0;
	const char *body = HTTP_Body(P.req, &blen);
	char why[128];
	snprintf(why, sizeof(why), "%.*s", (int)(blen < 100 ? blen : 100), body ? body : HTTP_Error(P.req));
	HTTP_Free(P.req);
	P.req = NULL;
	if (!j) {
		/* a guest may ask before the host's room exists: try again */
		if (!P.host && now() < P.deadline) {
			P.next_try = now() + 1;
			return;
		}
		fail(va("%s failed (HTTP %d: %s)", P.host ? "opening the room" : "finding the room", code, why));
		return;
	}
	snprintf(P.secret, sizeof(P.secret), "%s", JSON_GetString(j, "secret", ""));
	/* with a project key the relay's name for the room carries the project
	 * ("p:<project>:<name>"), and that is the name to sign in with */
	snprintf(P.relay_room, sizeof(P.relay_room), "%s", JSON_GetString(j, "roomName", P.room));
	if (!P.relay_room[0])
		snprintf(P.relay_room, sizeof(P.relay_room), "%s", P.room);
	const char *host = JSON_GetString(j, "host", "");
	int port = (int)JSON_GetNumber(j, "udpPortV2", 0);
	if (!host[0]) {
		const server_t *sv = server_for(P.region);
		host = sv ? sv->host : "";
	}
	snprintf(P.relay_host, sizeof(P.relay_host), "%s", host);
	P.relay_port = port;
	JSON_Free(j);
	if (!P.secret[0] || !P.relay_host[0] || port <= 0 || port > 65535) {
		fail("the balancer's answer has no relay address or secret");
		return;
	}
	if (!open_link())
		return;
}

/* --- the LiteNetLib link ------------------------------------------------- */

static void send_raw(const uint8_t *b, size_t n)
{
	if (P.sock < 0)
		return;
	send(P.sock, (const char *)b, n, 0);
	P.last_tx = now();
	P.sent_pkts++;
}

static void send_connect_request(void)
{
	uint8_t b[64];
	b[0] = LP_CONNECT_REQUEST; /* connection number 0 */
	put32(b + 1, LNL_PROTOCOL);
	put64(b + 5, (uint64_t)P.connect_time);
	put32(b + 13, 0);
	b[17] = 16;
	/* .NET's SocketAddress for the relay: family, port (big endian), address */
	memset(b + 18, 0, 16);
	put16(b + 18, 2);
	memcpy(b + 20, &P.relay.sin_port, 2);
	memcpy(b + 22, &P.relay.sin_addr, 4);
	/* the connection key as NetDataWriter writes a string: length + 1, UTF-8 */
	static const char key[] = "PurrNet";
	put16(b + 34, (unsigned)sizeof(key));
	memcpy(b + 36, key, sizeof(key) - 1);
	send_raw(b, 36 + sizeof(key) - 1);
}

static bool open_link(void)
{
	struct addrinfo hints = {0}, *res = NULL;
	char port[16];
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	snprintf(port, sizeof(port), "%d", P.relay_port);
	if (getaddrinfo(P.relay_host, port, &hints, &res) != 0 || !res) {
		fail(va("can't resolve %s", P.relay_host));
		return false;
	}
	memcpy(&P.relay, res->ai_addr, sizeof(P.relay));
	freeaddrinfo(res);
	reset_link();
	P.sock = socket(AF_INET, SOCK_DGRAM, 0);
	if (P.sock < 0 || connect(P.sock, (struct sockaddr *)&P.relay, sizeof(P.relay)) < 0 ||
	    fcntl(P.sock, F_SETFL, O_NONBLOCK) < 0) {
		fail(va("no UDP socket to the relay: %s", strerror(errno)));
		return false;
	}
	/* the reserved bits (61, 62) offer LiteNetLib extensions; ticks never reach them */
	P.connect_time = utc_ticks() & ~(3LL << 61);
	P.state = PS_CONNECT;
	P.last_rx = now();
	send_connect_request();
	dbg("connecting to %s:%d (%s)", P.relay_host, P.relay_port, inet_ntoa(P.relay.sin_addr));
	return true;
}

/* queue a message on the reliable ordered channel */
static void send_reliable(const uint8_t *data, size_t len)
{
	if (rel_seq(P.out_seq, P.out_start) >= LNL_WINDOW || len > FRAME_MAX) {
		dbg("reliable window full, message dropped");
		return;
	}
	pending_t *p = &P.out[P.out_seq % LNL_WINDOW];
	p->used = true;
	p->data[0] = (uint8_t)(LP_CHANNELED | P.cn << 5);
	put16(p->data + 1, (unsigned)P.out_seq);
	p->data[3] = LNL_RELIABLE_ORDERED;
	memcpy(p->data + 4, data, len);
	p->len = 4 + len;
	p->sent = 0;
	P.out_seq = (P.out_seq + 1) % LNL_MAX_SEQ;
}

static void send_unreliable(const uint8_t *data, size_t len)
{
	uint8_t b[LNL_MAX_PACKET];
	if (len + 1 > sizeof(b))
		return;
	b[0] = (uint8_t)(LP_UNRELIABLE | P.cn << 5);
	memcpy(b + 1, data, len);
	send_raw(b, len + 1);
}

static void send_acks(void)
{
	uint8_t b[LNL_ACK_SIZE];
	b[0] = (uint8_t)(LP_ACK | P.cn << 5);
	put16(b + 1, (unsigned)P.in_start);
	b[3] = LNL_RELIABLE_ORDERED;
	memcpy(b + 4, P.ackbits, sizeof(P.ackbits));
	b[LNL_ACK_SIZE - 1] = 0; /* originals we had to recover: none counted */
	send_raw(b, sizeof(b));
	P.must_ack = false;
}

static void on_message(const uint8_t *m, size_t n);

/* a reliable packet's messages, in order */
static void deliver_reliable(uint8_t prop, const uint8_t *b, size_t n)
{
	if (b[0] & 0x80)
		return; /* a fragment: nothing we need is ever this big */
	if (prop == LP_RELIABLE_MERGED) {
		size_t pos = 4;
		while (pos + 2 <= n) {
			unsigned sz = get16(b + pos);
			pos += 2;
			if (!sz || pos + sz > n)
				break;
			on_message(b + pos, sz);
			pos += sz;
		}
	} else {
		on_message(b + 4, n - 4);
	}
}

static void reliable_in(uint8_t prop, const uint8_t *b, size_t n)
{
	if (n < 4 || b[3] != LNL_RELIABLE_ORDERED)
		return; /* the relay only uses the ordered channel with us */
	int seq = get16(b + 1) & 0x7fff;
	int relate = rel_seq(seq, P.in_start);
	if (rel_seq(seq, P.in_seq) > LNL_WINDOW || relate < 0 || relate >= LNL_WINDOW * 2)
		return;
	if (relate >= LNL_WINDOW) {
		int start = (P.in_start + relate - LNL_WINDOW + 1) % LNL_MAX_SEQ;
		while (P.in_start != start) {
			int idx = P.in_start % LNL_WINDOW;
			P.ackbits[idx / 8] &= (uint8_t)~(1 << (idx % 8));
			P.in_start = (P.in_start + 1) % LNL_MAX_SEQ;
		}
	}
	P.must_ack = true;
	int idx = seq % LNL_WINDOW;
	if (P.ackbits[idx / 8] & (1 << (idx % 8)))
		return; /* a duplicate; the ack goes again */
	P.ackbits[idx / 8] |= (uint8_t)(1 << (idx % 8));
	if (seq != P.in_seq) {
		held_t *h = &P.in[idx];
		if (n <= sizeof(h->data)) {
			h->used = true;
			h->prop = prop;
			h->len = n;
			memcpy(h->data, b, n);
		}
		return;
	}
	deliver_reliable(prop, b, n);
	P.in_seq = (P.in_seq + 1) % LNL_MAX_SEQ;
	while (P.in[P.in_seq % LNL_WINDOW].used) {
		held_t *h = &P.in[P.in_seq % LNL_WINDOW];
		h->used = false;
		deliver_reliable(h->prop, h->data, h->len);
		P.in_seq = (P.in_seq + 1) % LNL_MAX_SEQ;
	}
}

static void ack_in(const uint8_t *b, size_t n)
{
	if (n != LNL_ACK_SIZE || b[3] != LNL_RELIABLE_ORDERED)
		return;
	int start = get16(b + 1);
	if (start >= LNL_MAX_SEQ || rel_seq(P.out_start, start) < 0 || rel_seq(P.out_start, start) >= LNL_WINDOW)
		return;
	for (int s = P.out_start; s != P.out_seq; s = (s + 1) % LNL_MAX_SEQ) {
		if (rel_seq(s, start) >= LNL_WINDOW)
			break;
		int idx = s % LNL_WINDOW;
		if (!(b[4 + idx / 8] & (1 << (idx % 8))))
			continue;
		P.out[idx].used = false;
	}
	while (P.out_start != P.out_seq && !P.out[P.out_start % LNL_WINDOW].used)
		P.out_start = (P.out_start + 1) % LNL_MAX_SEQ;
}

static void packet_in(uint8_t *b, size_t n, int depth);

static void link_in(uint8_t *b, size_t n)
{
	packet_in(b, n, 0);
}

static void packet_in(uint8_t *b, size_t n, int depth)
{
	if (n < 1 || depth > 2)
		return;
	uint8_t prop = b[0] & 0x1f, cn = (b[0] >> 5) & 3;
	P.last_rx = now();
	switch (prop) {
	case LP_CONNECT_ACCEPT:
		if (P.state != PS_CONNECT || n != 15 || (int64_t)get64(b + 1) != P.connect_time || b[9] > 3 || b[10] > 7)
			return;
		P.cn = b[9];
		P.state = PS_AUTH;
		P.deadline = now() + 10;
		{
			/* sign in to the room: the same JSON PurrNet's own clients send */
			char json[400];
			int len = snprintf(json, sizeof(json), "{\"roomName\":\"%s\",\"clientSecret\":\"%s\",\"nat\":false,\"webRtcP2P\":false,\"build\":\"bulwark\"}",
			                   P.relay_room, P.secret);
			send_reliable((const uint8_t *)json, (size_t)len);
		}
		dbg("connected to the relay, signing in");
		return;
	case LP_PEER_NOT_FOUND:
		if (P.state >= PS_AUTH && P.state <= PS_READY) {
			fail("the relay lost our connection");
		}
		return;
	case LP_INVALID_PROTOCOL:
		fail("the relay speaks another LiteNetLib protocol");
		return;
	case LP_DISCONNECT:
		if (P.state >= PS_AUTH) {
			uint8_t ok = LP_SHUTDOWN_OK;
			send_raw(&ok, 1);
			fail("the relay closed our connection");
		}
		return;
	default:
		break;
	}
	if (P.state < PS_AUTH || cn != P.cn)
		return;
	switch (prop) {
	case LP_MERGED: {
		size_t pos = 1;
		while (pos + 2 <= n) {
			unsigned sz = get16(b + pos);
			pos += 2;
			if (!sz || pos + sz > n)
				break;
			packet_in(b + pos, sz, depth + 1);
			pos += sz;
		}
		return;
	}
	case LP_PING:
		if (n >= 3 && rel_seq(get16(b + 1), P.pong_seq) > 0) {
			uint8_t pong[11];
			pong[0] = (uint8_t)(LP_PONG | P.cn << 5);
			memcpy(pong + 1, b + 1, 2);
			put64(pong + 3, (uint64_t)utc_ticks());
			P.pong_seq = (uint16_t)get16(b + 1);
			send_raw(pong, sizeof(pong));
		}
		return;
	case LP_PONG:
		if (n >= 11) {
			unsigned seq = get16(b + 1);
			double sent = P.ping_sent[seq % 8];
			if (sent > 0 && seq == P.ping_seq) {
				P.rtt_ms = (int)((now() - sent) * 1000);
				P.ping_sent[seq % 8] = 0;
			}
		}
		return;
	case LP_MTU_CHECK:
		/* answer with the same packet as MtuOk so the relay may use a bigger MTU */
		if (n >= LNL_MTU_FIRST && n <= LNL_MAX_PACKET && get32(b + 1) == n && get32(b + n - 4) == n) {
			b[0] = (uint8_t)((b[0] & 0xe0) | LP_MTU_OK);
			send_raw(b, n);
		}
		return;
	case LP_ACK:
		ack_in(b, n);
		return;
	case LP_CHANNELED:
	case LP_RELIABLE_MERGED:
		reliable_in(prop, b, n);
		return;
	case LP_UNRELIABLE:
		on_message(b + 1, n - 1);
		return;
	default:
		return;
	}
}

/* --- our frames inside the room ------------------------------------------ */

static int guest_index(uint32_t id, int32_t conn, bool add)
{
	int free_slot = -1;
	for (int i = 0; i < MAX_GUESTS; i++) {
		if (P.guests[i].id && (P.guests[i].id == id || P.guests[i].conn == conn))
			return i;
		if (!P.guests[i].id && free_slot < 0)
			free_slot = i;
	}
	if (!add || free_slot < 0)
		return -1;
	return free_slot;
}

static void send_frame(int32_t conn, const uint8_t *frame, size_t len)
{
	uint8_t b[FRAME_MAX + 16];
	if (P.host) {
		b[0] = HOST_SEND_ONE;
		put32(b + 1, (uint32_t)conn);
		b[5] = LNL_UNRELIABLE;
		memcpy(b + 6, frame, len);
		send_unreliable(b, len + 6);
	} else {
		b[0] = LNL_UNRELIABLE;
		memcpy(b + 1, frame, len);
		send_unreliable(b, len + 1);
	}
}

static void send_hello(int32_t conn)
{
	uint8_t f[5];
	f[0] = F_HELLO;
	put32(f + 1, P.my_id);
	send_frame(conn, f, sizeof(f));
	P.last_hello = now();
}

static void frame_in(int32_t conn, const uint8_t *f, size_t n)
{
	if (n < 5)
		return;
	uint32_t from = get32(f + 1);
	if (!from || from == P.my_id)
		return;
	if (P.host) {
		int i = guest_index(from, conn, true);
		if (i < 0)
			return;
		if (P.guests[i].id != from || P.guests[i].conn != conn) {
			P.guests[i].id = from;
			P.guests[i].conn = conn;
			Con_Printf("purr: %u is in the room\n", from);
			if (f[0] != F_HELLO)
				send_hello(conn);
		}
		if (f[0] == F_HELLO)
			send_hello(conn); /* answered, so a quiet guest can tell the room still works */
		P.guests[i].heard = now();
	} else {
		if (from != P.host_id)
			return;
		if (!P.host_heard)
			Con_Printf("purr: the host answered through the relay (%s)\n", P.region[0] ? P.region : P.relay_host);
		P.host_heard = true;
		P.host_heard_at = now();
	}
	P.recv_pkts++;
	switch (f[0]) {
	case F_DATA:
		Live_PurrPacket(from, f + 5, n - 5);
		break;
	case F_FRAG: {
		if (n < FRAG_HDR + 1)
			return;
		unsigned id = get16(f + 5), part = f[7], count = f[8];
		if (!count || count > 8 || part >= count)
			return;
		reasm_t *r = NULL, *oldest = &P.reasm[0];
		for (int i = 0; i < MAX_REASM; i++) {
			reasm_t *c = &P.reasm[i];
			if (c->used && c->from == from && c->id == id) {
				r = c;
				break;
			}
			if (!c->used || c->t < oldest->t)
				oldest = c;
		}
		if (!r) {
			r = oldest;
			memset(r, 0, sizeof(*r));
			r->used = true;
			r->from = from;
			r->id = (uint16_t)id;
			r->count = (uint8_t)count;
		}
		r->t = now();
		size_t len = n - FRAG_HDR;
		if (r->count != count || len > FRAG_CHUNK)
			return;
		memcpy(r->buf + part * FRAG_CHUNK, f + FRAG_HDR, len);
		r->lens[part] = (uint16_t)len;
		r->have |= 1u << part;
		if (r->have != (1u << count) - 1)
			return;
		size_t total = 0;
		for (unsigned i = 0; i < count; i++) {
			if (i + 1 < count && r->lens[i] != FRAG_CHUNK) {
				r->used = false;
				return;
			}
			total += r->lens[i];
		}
		r->used = false;
		Live_PurrPacket(from, r->buf, total);
		break;
	}
	case F_HELLO:
	default:
		break;
	}
}

static void host_message(const uint8_t *m, size_t n)
{
	switch (m[0]) {
	case SRV_AUTHENTICATED:
		if (P.state == PS_AUTH) {
			P.state = PS_READY;
			Con_Printf("purr: hosting room %s on %s (%.1f s)\n", P.room, P.region[0] ? P.region : P.relay_host,
			           now() - P.t0);
		}
		break;
	case SRV_AUTH_FAILED:
		fail("the relay refused our room secret");
		break;
	case SRV_CLIENT_CONNECTED:
		break;
	case SRV_CLIENT_DISCONNECTED:
		if (n >= 5) {
			int32_t conn = (int32_t)get32(m + 1);
			for (int i = 0; i < MAX_GUESTS; i++)
				if (P.guests[i].id && P.guests[i].conn == conn) {
					Con_Printf("purr: %u left the room\n", P.guests[i].id);
					P.guests[i].id = 0;
				}
		}
		break;
	case SRV_CLIENT_DATA:
		if (n >= 5)
			frame_in((int32_t)get32(m + 1), m + 5, n - 5);
		break;
	default:
		break;
	}
}

static void on_message(const uint8_t *m, size_t n)
{
	if (!n)
		return;
	if (P.host) {
		host_message(m, n);
		return;
	}
	if (P.state == PS_AUTH) {
		if (m[0] == SRV_AUTHENTICATED) {
			P.state = PS_READY;
			Con_Printf("purr: joined room %s (%.1f s)\n", P.room, now() - P.t0);
			send_hello(0);
		} else if (m[0] == SRV_AUTH_FAILED) {
			fail("the relay refused our room secret");
		}
		return;
	}
	/* signed in: everything is the host's frames */
	frame_in(0, m, n);
}

/* --- the frame loop ------------------------------------------------------ */

static void link_frame(void)
{
	uint8_t b[LNL_MAX_PACKET + 64];
	for (int guard = 0; P.sock >= 0 && guard < 512; guard++) {
		ssize_t n = recv(P.sock, (char *)b, sizeof(b), 0);
		if (n <= 0)
			break;
		link_in(b, (size_t)n);
	}
	if (P.sock < 0)
		return;
	double t = now();
	if (P.state == PS_CONNECT) {
		if (t - P.last_tx > 0.5) {
			if (++P.attempts > 10) {
				fail(va("no answer from the relay at %s:%d", P.relay_host, P.relay_port));
				return;
			}
			send_connect_request();
		}
		return;
	}
	if (P.state == PS_AUTH && t > P.deadline) {
		fail("the relay never confirmed our sign-in");
		return;
	}
	if (t - P.last_rx > 15) {
		fail("the relay went quiet");
		return;
	}
	/* resend what the relay hasn't acked */
	double resend = 0.1 + 2.0 * P.rtt_ms / 1000.0;
	for (int s = P.out_start; s != P.out_seq; s = (s + 1) % LNL_MAX_SEQ) {
		pending_t *p = &P.out[s % LNL_WINDOW];
		if (p->used && t - p->sent >= resend) {
			p->sent = t;
			send_raw(p->data, p->len);
		}
	}
	if (P.must_ack)
		send_acks();
	if (t - P.last_ping >= 1.0) {
		uint8_t ping[3];
		P.ping_seq++;
		ping[0] = (uint8_t)(LP_PING | P.cn << 5);
		put16(ping + 1, P.ping_seq);
		P.ping_sent[P.ping_seq % 8] = t;
		P.last_ping = t;
		send_raw(ping, sizeof(ping));
	}
	if (P.state != PS_READY)
		return;
	/* the relay lets players take over a room whose host is silent */
	if (P.host && t - P.last_keepalive >= 2.0) {
		uint8_t k = HOST_KEEPALIVE;
		send_unreliable(&k, 1);
		P.last_keepalive = t;
	}
	/* a guest says hello until the host answers, so the host learns its
	 * connection, and again whenever the host has gone quiet */
	if (!P.host && (!P.host_heard || t - P.host_heard_at > 1.0) && t - P.last_hello >= 1.0)
		send_hello(0);
}

void Purr_Frame(void)
{
	switch (P.state) {
	case PS_SERVERS:
		servers_frame();
		break;
	case PS_PINGS:
		pings_frame();
		break;
	case PS_ROOM:
		room_frame();
		break;
	case PS_CONNECT:
	case PS_AUTH:
	case PS_READY:
		link_frame();
		break;
	default:
		break;
	}
}

void Purr_StartMatch(uint64_t match_id, uint32_t host_id, uint32_t my_id)
{
	if (!Purr_Wanted() || !match_id || !host_id || !my_id)
		return;
	if (P.match_id == match_id && P.state != PS_OFF)
		return;
	if (!HTTP_HaveTLS() && !strncmp(balancer(), "https:", 6)) {
		Con_Printf("^3purr: needs libcurl for https; match traffic stays on the usual relay\n");
		return;
	}
	Purr_Stop();
	P.match_id = match_id;
	P.host_id = host_id;
	P.my_id = my_id;
	P.host = host_id == my_id;
	P.t0 = now();
	P.deadline = now() + 30; /* a guest waits this long for the host's room */
	P.region[0] = 0;
	snprintf(P.room, sizeof(P.room), "bulwark-%016llx-%u", (unsigned long long)match_id, host_id);
	P.req = get("/servers", NULL, NULL);
	P.state = PS_SERVERS;
	Con_Printf("purr: %s room for match %llu\n", P.host ? "opening a" : "joining the host's",
	           (unsigned long long)match_id);
}

/* the room's connection to a player, -1 when the room can't reach them now:
 * only while the other side is heard through the room, so a room that
 * breaks sends packets the usual way again */
static int32_t route(uint32_t to)
{
	if (P.state != PS_READY || !to)
		return -1;
	double quiet = now() - QUIET_FALLBACK;
	if (P.host) {
		int i = guest_index(to, -1, false);
		if (i < 0 || P.guests[i].id != to || P.guests[i].heard < quiet)
			return -1;
		return P.guests[i].conn;
	}
	return to == P.host_id && P.host_heard && P.host_heard_at >= quiet ? 0 : -1;
}

bool Purr_Reaches(uint32_t to) { return route(to) >= 0; }

bool Purr_Send(uint32_t to, uint8_t srcport, uint8_t dstport, const void *data, size_t len)
{
	int32_t conn = route(to);
	if (conn < 0 || len + 2 > MAX_PAYLOAD)
		return false;
	uint8_t f[FRAME_MAX + 16];
	size_t whole = 2 + len;
	if (5 + whole <= FRAME_MAX) {
		f[0] = F_DATA;
		put32(f + 1, P.my_id);
		f[5] = srcport;
		f[6] = dstport;
		memcpy(f + 7, data, len);
		send_frame(conn, f, 5 + whole);
		return true;
	}
	/* split [src][dst][data] into chunks; losing one loses the packet, as with IP fragments */
	uint8_t blob[MAX_PAYLOAD];
	blob[0] = srcport;
	blob[1] = dstport;
	memcpy(blob + 2, data, len);
	unsigned count = (unsigned)((whole + FRAG_CHUNK - 1) / FRAG_CHUNK);
	if (count > 8)
		return false;
	uint16_t id = P.next_frag++;
	for (unsigned part = 0; part < count; part++) {
		size_t off = part * FRAG_CHUNK, n = whole - off < FRAG_CHUNK ? whole - off : FRAG_CHUNK;
		f[0] = F_FRAG;
		put32(f + 1, P.my_id);
		put16(f + 5, id);
		f[7] = (uint8_t)part;
		f[8] = (uint8_t)count;
		memcpy(f + FRAG_HDR, blob + off, n);
		send_frame(conn, f, FRAG_HDR + n);
	}
	return true;
}

static void Purr_Status_f(int argc, const char **argv)
{
	(void)argc;
	(void)argv;
	static const char *names[] = {"off", "listing relays", "finding the nearest region", "asking for the room",
	                              "connecting", "signing in", "ready", "failed"};
	Con_Printf("live_relay %s; PurrNet room: %s\n", live_relay->string, names[P.state]);
	if (P.state == PS_OFF)
		return;
	Con_Printf("  room %s, %s, relay %s:%d%s%s\n", P.room, P.host ? "host" : "guest", P.relay_host, P.relay_port,
	           P.region[0] ? ", region " : "", P.region);
	Con_Printf("  rtt to relay %d ms, %u packets out, %u frames in\n", P.rtt_ms, P.sent_pkts, P.recv_pkts);
	if (P.host)
		for (int i = 0; i < MAX_GUESTS; i++)
			if (P.guests[i].id)
				Con_Printf("  guest %u (connection %d)\n", P.guests[i].id, P.guests[i].conn);
}

void Purr_Init(void)
{
	live_relay = Cvar_Get("live_relay", "", CVAR_ARCHIVE,
	                      "How Live match traffic travels: \"\" the usual way (SpacetimeDB or the bwlive server), \"purr\" PurrNet's relay");
	live_purr_balancer = Cvar_Get("live_purr_balancer", "https://purrtransport.purrservers.com", CVAR_ARCHIVE,
	                              "PurrNet balancer that lists the relays and hands out rooms");
	live_purr_region = Cvar_Get("live_purr_region", "", CVAR_ARCHIVE,
	                            "PurrNet relay region for hosting (e.g. nj-us, ca-us, germany); empty picks the nearest");
	live_purr_key = Cvar_Get("purr_project_key", PURR_DEFAULT_PROJECT_KEY, CVAR_ARCHIVE,
	                         "PurrNet project public key (pk_pub_), sent to the relay balancer and used by PurrNet sign-in");
	live_purr_debug = Cvar_Get("live_purr_debug", "0", 0, "Print the PurrNet relay's connection steps");
	Cmd_AddD("live_purr_status", Purr_Status_f, "Show the PurrNet relay room");
}

void Purr_Shutdown(void) { Purr_Stop(); }
