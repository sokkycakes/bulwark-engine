/* Bulwark engine - SpacetimeDB WebSocket + HTTP client for Bulwark Live and
 * the Stiletto Online Hub (v1.json.spacetimedb).
 *
 * Uses a self-contained non-blocking RFC 6455 WebSocket client. For wss:// the
 * same client runs over a TLS stream from dynamically loaded libcurl
 * (CURLOPT_CONNECT_ONLY + curl_easy_send/recv, any libcurl since 7.18), so it
 * doesn't need a libcurl built with WebSocket support (Ubuntu 24.04's isn't).
 * Private procedures (state, card, list_playlists, station_connect) run over
 * HTTP_Request with the saved bearer token. Original code, ISC licence. */
#include "stdb.h"
#include "http.h"
#include "live.h"
#include "../common/cmd.h"
#include "../common/common.h"
#include "../common/cvar.h"
#include "../common/digest.h"
#include "../common/fs.h"
#include "../common/json.h"
#include "../common/sys_dl.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define WS_GUID "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
#define WS_RECV_CAP (256 * 1024)
#define WS_SEND_CAP (64 * 1024)
#define MAX_PENDING_HTTP 8

/* libcurl constants for a raw TLS stream (CONNECT_ONLY) */
#define BW_CURLOPT_URL 10002
#define BW_CURLOPT_CONNECT_ONLY 141
#define BW_CURLOPT_NOSIGNAL 99
#define BW_CURLOPT_CONNECTTIMEOUT 78
#define BW_CURLOPT_ERRORBUFFER 10010
#define BW_CURLE_OK 0
#define BW_CURLE_AGAIN 81

static struct {
	bool tried, ok;
	void *(*easy_init)(void);
	int (*easy_setopt)(void *, int, ...);
	int (*easy_perform)(void *);
	void (*easy_cleanup)(void *);
	int (*easy_recv)(void *, void *, size_t, size_t *);
	int (*easy_send)(void *, const void *, size_t, size_t *);
} curlws;

static bool load_curl_ws(void)
{
	if (curlws.tried)
		return curlws.ok;
	curlws.tried = true;
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl-gnutls.so.4", "libcurl.4.dylib",
	                                    "libcurl-x64.dll", "libcurl.dll", NULL};
	void *lib = NULL;
	for (int i = 0; names[i] && !lib; i++)
		lib = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
	if (!lib)
		return false;
	*(void **)&curlws.easy_init = dlsym(lib, "curl_easy_init");
	*(void **)&curlws.easy_setopt = dlsym(lib, "curl_easy_setopt");
	*(void **)&curlws.easy_perform = dlsym(lib, "curl_easy_perform");
	*(void **)&curlws.easy_cleanup = dlsym(lib, "curl_easy_cleanup");
	*(void **)&curlws.easy_recv = dlsym(lib, "curl_easy_recv");
	*(void **)&curlws.easy_send = dlsym(lib, "curl_easy_send");
	curlws.ok = curlws.easy_init && curlws.easy_setopt && curlws.easy_perform && curlws.easy_cleanup &&
	            curlws.easy_recv && curlws.easy_send;
	return curlws.ok;
}

/* --- base64 ----------------------------------------------------------------- */

static void b64_encode(const uint8_t *in, size_t len, char *out, size_t outsize)
{
	static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t o = 0;
	for (size_t i = 0; i < len && o + 5 <= outsize; i += 3) {
		uint32_t v = (uint32_t)in[i] << 16;
		if (i + 1 < len)
			v |= (uint32_t)in[i + 1] << 8;
		if (i + 2 < len)
			v |= (uint32_t)in[i + 2];
		out[o++] = T[(v >> 18) & 63];
		out[o++] = T[(v >> 12) & 63];
		out[o++] = i + 1 < len ? T[(v >> 6) & 63] : '=';
		out[o++] = i + 2 < len ? T[v & 63] : '=';
	}
	if (o < outsize)
		out[o] = 0;
}

/* --- state ------------------------------------------------------------------ */

enum {
	WS_OFF = 0,
	WS_CONNECTING,
	WS_HANDSHAKE,
	WS_OPEN
};

enum {
	HTTP_KIND_NONE = 0,
	HTTP_KIND_STATE,
	HTTP_KIND_CARD,
	HTTP_KIND_PLAYLISTS,
	HTTP_KIND_STATION
};

typedef struct {
	int kind;
	http_t *req;
	stdb_station_cb_t cb;
	void *ctx;
} pending_http_t;

static struct {
	int ws_state;
	bool use_tls;
	int sock;
	void *curl; /* the TLS stream for wss:// */

	char ws_key[32];
	uint8_t rx[WS_RECV_CAP];
	size_t rx_len;
	uint8_t tx[WS_SEND_CAP];
	size_t tx_len;
	strbuf_t frag;
	bool in_frag;

	char identity[80];
	char token[1024];
	char last_err[192];
	uint32_t req_id;
	uint32_t state_seq;

	bool subscribed;
	bool registered;
	bool playlists_asked;
	uint64_t sub_room_id;
	uint64_t sub_club_id;

	double next_reconnect;
	double last_hello_at;
	double last_state_at;
	bool want_state_now;
	int last_rtt_sent;

	pending_http_t http[MAX_PENDING_HTTP];

	stdb_region_t regions[STDB_MAX_REGIONS];
	int nregions;
	stdb_room_t rooms[STDB_MAX_ROOMS];
	int nrooms;
	stdb_avatar_t avatars[STDB_MAX_AVATARS];
	int navatars;
	stdb_station_t stations[STDB_MAX_STATIONS];
	int nstations;
	stdb_spar_event_t spar_events[STDB_MAX_SPAR_EVENTS];
	int nspar_events;
	stdb_message_t messages[STDB_MAX_MESSAGES];
	int nmessages;
	stdb_club_t clubs[STDB_MAX_CLUBS];
	int nclubs;
	stdb_club_member_t club_members[STDB_MAX_CLUB_MEMBERS];
	int nclub_members;
} S = {.sock = -1, .last_rtt_sent = -1};

static cvar_t *live_stdb_url, *live_stdb_db;

static double now_s(void) { return Sys_Seconds(); }

/* --- identity file ---------------------------------------------------------- */

/* One identity per server: a token one SpacetimeDB issued is refused by
 * another (Maincloud vs a local test server), and the upgrade then fails. */
static char loaded_for[256];

static bool identity_path(char *path, size_t size)
{
	char name[300] = "stdb_identity.txt";
	const char *u = live_stdb_url ? live_stdb_url->string : "";
	const char *h = strstr(u, "://");
	h = h ? h + 3 : u;
	if (*h && !strstr(h, "maincloud.spacetimedb.com")) {
		size_t n = (size_t)snprintf(name, sizeof(name), "stdb_identity_");
		for (; *h && *h != '/' && n + 5 < sizeof(name); h++)
			name[n++] = isalnum((unsigned char)*h) ? *h : '_';
		memcpy(name + n, ".txt", 5);
	}
	return FS_WritePath(name, path, size);
}

static void load_identity(void)
{
	char path[1024];
	const char *u = live_stdb_url ? live_stdb_url->string : "";
	if (!strcmp(loaded_for, u))
		return;
	Str_Copy(loaded_for, u, sizeof(loaded_for));
	S.identity[0] = S.token[0] = 0;
	if (!identity_path(path, sizeof(path)))
		return;
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	if (fgets(S.identity, sizeof(S.identity), f)) {
		size_t n = strlen(S.identity);
		while (n && (S.identity[n - 1] == '\n' || S.identity[n - 1] == '\r'))
			S.identity[--n] = 0;
	}
	if (fgets(S.token, sizeof(S.token), f)) {
		size_t n = strlen(S.token);
		while (n && (S.token[n - 1] == '\n' || S.token[n - 1] == '\r'))
			S.token[--n] = 0;
	}
	fclose(f);
}

static void save_identity(void)
{
	char path[1024];
	if (!S.identity[0] || !S.token[0] || !identity_path(path, sizeof(path)))
		return;
	FS_CreatePath(path);
	FILE *f = fopen(path, "w");
	if (!f)
		return;
	fprintf(f, "%s\n%s\n", S.identity, S.token);
	fclose(f);
}

/* --- URL helpers ------------------------------------------------------------ */

static void trim_trailing_slash(char *s)
{
	size_t n = strlen(s);
	while (n && s[n - 1] == '/')
		s[--n] = 0;
}

static bool parse_url(const char *raw, bool *tls, char *host, size_t hsize, int *port, char *basepath, size_t psize)
{
	const char *p = raw;
	*tls = false;
	if (!strncasecmp(p, "https://", 8)) {
		*tls = true;
		p += 8;
	} else if (!strncasecmp(p, "wss://", 6)) {
		*tls = true;
		p += 6;
	} else if (!strncasecmp(p, "http://", 7)) {
		p += 7;
	} else if (!strncasecmp(p, "ws://", 5)) {
		p += 5;
	}
	const char *slash = strchr(p, '/');
	const char *end = slash ? slash : p + strlen(p);
	const char *colon = NULL;
	for (const char *c = p; c < end; c++)
		if (*c == ':')
			colon = c;
	size_t hlen = colon ? (size_t)(colon - p) : (size_t)(end - p);
	if (!hlen || hlen >= hsize)
		return false;
	memcpy(host, p, hlen);
	host[hlen] = 0;
	*port = colon ? atoi(colon + 1) : (*tls ? 443 : 80);
	if (*port <= 0 || *port > 65535)
		return false;
	Str_Copy(basepath, slash ? slash : "", psize);
	trim_trailing_slash(basepath);
	return true;
}

static bool http_base_url(char *out, size_t outsize)
{
	bool tls;
	char host[160], base[160];
	int port;
	if (!live_stdb_url || !live_stdb_url->string[0])
		return false;
	if (!parse_url(live_stdb_url->string, &tls, host, sizeof(host), &port, base, sizeof(base)))
		return false;
	if ((tls && port == 443) || (!tls && port == 80))
		snprintf(out, outsize, "%s://%.150s%.150s", tls ? "https" : "http", host, base);
	else
		snprintf(out, outsize, "%s://%.150s:%d%.150s", tls ? "https" : "http", host, port, base);
	return true;
}

/* --- WebSocket framing ------------------------------------------------------ */

static void ws_close_transport(void)
{
	if (S.sock >= 0) {
		close(S.sock);
		S.sock = -1;
	}
	if (S.curl) {
		curlws.easy_cleanup(S.curl);
		S.curl = NULL;
	}
	S.ws_state = WS_OFF;
	S.subscribed = false;
	S.registered = false;
	S.last_hello_at = 0;
	Live_StdbRoute(0);
	S.rx_len = 0;
	S.tx_len = 0;
	S.in_frag = false;
	SB_Free(&S.frag);
}

static bool ws_queue_raw(const void *data, size_t len)
{
	if (S.tx_len + len > sizeof(S.tx))
		return false;
	memcpy(S.tx + S.tx_len, data, len);
	S.tx_len += len;
	return true;
}

/* The byte stream under the WebSocket: a plain socket or libcurl's TLS. Both
 * return -1 with errno EAGAIN when they would block, and 0 when closed. */
static ssize_t t_send(const void *data, size_t len)
{
	if (!S.curl)
		return send(S.sock, data, len, MSG_NOSIGNAL);
	size_t n = 0;
	int rc = curlws.easy_send(S.curl, data, len, &n);
	if (rc == BW_CURLE_AGAIN) {
		errno = EAGAIN;
		return -1;
	}
	if (rc != BW_CURLE_OK) {
		errno = EIO;
		return -1;
	}
	return (ssize_t)n;
}

static ssize_t t_recv(void *buf, size_t len)
{
	if (!S.curl)
		return recv(S.sock, buf, len, 0);
	size_t n = 0;
	int rc = curlws.easy_recv(S.curl, buf, len, &n);
	if (rc == BW_CURLE_AGAIN) {
		errno = EAGAIN;
		return -1;
	}
	if (rc != BW_CURLE_OK) {
		errno = EIO;
		return -1;
	}
	return (ssize_t)n;
}

static void ws_flush_tx(void)
{
	if ((S.sock < 0 && !S.curl) || !S.tx_len)
		return;
	ssize_t n = t_send(S.tx, S.tx_len);
	if (n > 0) {
		if ((size_t)n < S.tx_len)
			memmove(S.tx, S.tx + n, S.tx_len - (size_t)n);
		S.tx_len -= (size_t)n;
	} else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
		ws_close_transport();
	}
}

static bool ws_send_frame(uint8_t opcode, const void *payload, size_t len)
{
	if (S.ws_state != WS_OPEN)
		return false;
	uint8_t hdr[14];
	size_t hlen = 0;
	hdr[hlen++] = (uint8_t)(0x80 | (opcode & 0x0f));
	if (len < 126) {
		hdr[hlen++] = (uint8_t)(0x80 | len);
	} else if (len < 65536) {
		hdr[hlen++] = 0x80 | 126;
		hdr[hlen++] = (uint8_t)(len >> 8);
		hdr[hlen++] = (uint8_t)(len & 0xff);
	} else {
		hdr[hlen++] = 0x80 | 127;
		for (int i = 7; i >= 0; i--)
			hdr[hlen++] = (uint8_t)((uint64_t)len >> (i * 8));
	}
	uint32_t m = (uint32_t)(Sys_Seconds() * 1e6) ^ (uint32_t)(S.req_id * 2654435761u) ^ 0x5a3c9617u;
	uint8_t mask[4] = {(uint8_t)m, (uint8_t)(m >> 8), (uint8_t)(m >> 16), (uint8_t)(m >> 24)};
	memcpy(hdr + hlen, mask, 4);
	hlen += 4;
	if (S.tx_len + hlen + len > sizeof(S.tx))
		return false;
	ws_queue_raw(hdr, hlen);
	const uint8_t *src = (const uint8_t *)payload;
	for (size_t i = 0; i < len; i++)
		S.tx[S.tx_len + i] = src[i] ^ mask[i & 3];
	S.tx_len += len;
	ws_flush_tx();
	return true;
}

static bool ws_send_text(const char *text)
{
	return ws_send_frame(0x1, text, strlen(text));
}

/* --- JSON field helpers (supports both SATS-JSON and plain JSON) ------------ */

static void json_ident(const json_t *obj, const char *key, char *out, size_t outsize)
{
	json_t *v = JSON_Get(obj, key);
	out[0] = 0;
	if (!v)
		return;
	if (v->type == JSON_STRING && v->str) {
		Str_Copy(out, v->str, outsize);
	} else if (v->type == JSON_OBJECT) {
		const char *s = JSON_GetString(v, "__identity__", NULL);
		if (!s)
			s = JSON_GetString(v, "some", NULL);
		if (s)
			Str_Copy(out, s, outsize);
	}
}

static uint64_t json_u64(const json_t *obj, const char *key)
{
	json_t *v = JSON_Get(obj, key);
	if (!v)
		return 0;
	if (v->type == JSON_NUMBER && v->str)
		return strtoull(v->str, NULL, 10);
	if (v->type == JSON_NUMBER)
		return (uint64_t)v->num;
	if (v->type == JSON_STRING && v->str)
		return strtoull(v->str, NULL, 10);
	return 0;
}

/* SpacetimeDB v1 sends named objects for snapshots and positional rows
 * for transaction updates. Keep these columns in services/live/stdb/src/lib.rs order. */
static json_t *named_row(const char *table, const json_t *row)
{
	static const struct {
		const char *table;
		const char *columns[32];
	} schemas[] = {
		{"my_route", {"relay_id", NULL}},
		{"my_packets", {"pair", "recipient", "source", "serial", "payload", NULL}},
		{"region", {
			"id", "name", "relay_addr", "master_region", NULL
		}},
		{"hub_room", {
			"id", "game", "region_id", "shard_index", "name", "map_name", "capacity", "player_count",
			NULL
		}},
		{"hub_avatar", {
			"identity", "relay_id", "room_id", "name", "club_id", "club_tag", "hero_id", "color_top",
			"color_bottom", "pos_x", "pos_y", "pos_z", "yaw", "pitch", "vel_x", "vel_y", "vel_z",
			"speed", "flags", "spar_hp", "spar_weapon", "station_id", "seat_idx", "emote",
			"bubble_text", "bubble_until", "updated_at", NULL
		}},
		{"hub_spar_event", {
			"id", "room_id", "from_relay_id", "to_relay_id", "kind", "weapon", "damage", "dir_x",
			"dir_y", "dir_z", "at", NULL
		}},
		{"hub_station", {
			"key", "room_id", "station_id", "seat0", "seat1", "seat0_relay", "seat1_relay",
			"seat0_name", "seat1_name", "host_relay_id", "match_id", "state", NULL
		}},
		{"hub_message", {
			"id", "channel", "sender_relay_id", "sender_name", "club_tag", "kind", "text", "sent_at",
			NULL
		}},
		{"club", {
			"id", "game", "tag", "name", "region_id", "locale", "join_policy", "motd", "owner",
			"member_count", "created_at", NULL
		}},
		{"club_member", {
			"identity", "relay_id", "club_id", "name", "role", "room_id", "joined_at", NULL
		}},
	};
	for (size_t i = 0; i < sizeof(schemas) / sizeof(schemas[0]); i++) {
		if (strcmp(table, schemas[i].table))
			continue;
		const char *const *col = schemas[i].columns;
		json_t *obj = JSON_New(JSON_OBJECT);
		JSON_FOREACH(value, row) {
			if (!*col)
				break;
			JSON_Set(obj, *col++, JSON_Clone(value));
		}
		if (!*col)
			return obj;
		JSON_Free(obj);
		break;
	}
	return NULL;
}

static json_t *parse_row(const char *table, const json_t *entry, bool *owned)
{
	*owned = false;
	if (!entry)
		return NULL;
	if (entry->type == JSON_OBJECT)
		return (json_t *)entry;
	if (entry->type == JSON_ARRAY) {
		*owned = true;
		return named_row(table, entry);
	}
	if (entry->type == JSON_STRING && entry->str) {
		char err[64];
		json_t *p = JSON_Parse(entry->str, err, sizeof(err));
		if (p && p->type == JSON_ARRAY) {
			json_t *obj = named_row(table, p);
			JSON_Free(p);
			p = obj;
		}
		if (p && p->type == JSON_OBJECT) {
			*owned = true;
			return p;
		}
		JSON_Free(p);
	}
	return NULL;
}

/* --- table cache updates ---------------------------------------------------- */

static void apply_region_row(const json_t *r, bool del)
{
	const char *id = JSON_GetString(r, "id", "");
	if (!id[0])
		return;
	int idx = -1;
	for (int i = 0; i < S.nregions; i++)
		if (!strcmp(S.regions[i].id, id)) {
			idx = i;
			break;
		}
	if (del) {
		if (idx >= 0) {
			S.regions[idx] = S.regions[--S.nregions];
			S.state_seq++;
		}
		return;
	}
	int prev_rtt = idx >= 0 ? S.regions[idx].rtt_ms : -1;
	if (idx < 0) {
		if (S.nregions >= STDB_MAX_REGIONS)
			return;
		idx = S.nregions++;
	}
	stdb_region_t *g = &S.regions[idx];
	memset(g, 0, sizeof(*g));
	Str_Copy(g->id, id, sizeof(g->id));
	Str_Copy(g->name, JSON_GetString(r, "name", id), sizeof(g->name));
	Str_Copy(g->relay_addr, JSON_GetString(r, "relay_addr", ""), sizeof(g->relay_addr));
	g->master_region = (int)JSON_GetNumber(r, "master_region", 0);
	g->rtt_ms = prev_rtt;
	S.state_seq++;
}

static void apply_room_row(const json_t *r, bool del)
{
	uint64_t id = json_u64(r, "id");
	if (!id)
		return;
	int idx = -1;
	for (int i = 0; i < S.nrooms; i++)
		if (S.rooms[i].id == id) {
			idx = i;
			break;
		}
	if (del) {
		if (idx >= 0) {
			S.rooms[idx] = S.rooms[--S.nrooms];
			S.state_seq++;
		}
		return;
	}
	if (idx < 0) {
		if (S.nrooms >= STDB_MAX_ROOMS)
			return;
		idx = S.nrooms++;
	}
	stdb_room_t *rm = &S.rooms[idx];
	memset(rm, 0, sizeof(*rm));
	rm->id = id;
	Str_Copy(rm->game, JSON_GetString(r, "game", ""), sizeof(rm->game));
	Str_Copy(rm->region_id, JSON_GetString(r, "region_id", ""), sizeof(rm->region_id));
	rm->shard_index = (int)JSON_GetNumber(r, "shard_index", 1);
	Str_Copy(rm->name, JSON_GetString(r, "name", ""), sizeof(rm->name));
	Str_Copy(rm->map_name, JSON_GetString(r, "map_name", "hub_lounge"), sizeof(rm->map_name));
	rm->capacity = (int)JSON_GetNumber(r, "capacity", 48);
	rm->player_count = (int)JSON_GetNumber(r, "player_count", 0);
	S.state_seq++;
}

static void apply_avatar_row(const json_t *r, bool del)
{
	char ident[80];
	json_ident(r, "identity", ident, sizeof(ident));
	uint32_t rid = (uint32_t)JSON_GetNumber(r, "relay_id", 0);
	if (!ident[0] && !rid)
		return;
	int idx = -1;
	for (int i = 0; i < S.navatars; i++) {
		if ((ident[0] && !strcmp(S.avatars[i].identity, ident)) || (rid && S.avatars[i].relay_id == rid)) {
			idx = i;
			break;
		}
	}
	if (del) {
		if (idx >= 0) {
			S.avatars[idx] = S.avatars[--S.navatars];
			S.state_seq++;
		}
		return;
	}
	if (idx < 0) {
		if (S.navatars >= STDB_MAX_AVATARS)
			return;
		idx = S.navatars++;
	}
	stdb_avatar_t *a = &S.avatars[idx];
	memset(a, 0, sizeof(*a));
	Str_Copy(a->identity, ident, sizeof(a->identity));
	a->relay_id = rid;
	a->room_id = json_u64(r, "room_id");
	Str_Copy(a->name, JSON_GetString(r, "name", "player"), sizeof(a->name));
	a->club_id = json_u64(r, "club_id");
	Str_Copy(a->club_tag, JSON_GetString(r, "club_tag", ""), sizeof(a->club_tag));
	Str_Copy(a->hero_id, JSON_GetString(r, "hero_id", ""), sizeof(a->hero_id));
	a->color_top = (int)JSON_GetNumber(r, "color_top", 0);
	a->color_bottom = (int)JSON_GetNumber(r, "color_bottom", 0);
	a->pos[0] = (float)JSON_GetNumber(r, "pos_x", 0);
	a->pos[1] = (float)JSON_GetNumber(r, "pos_y", 0);
	a->pos[2] = (float)JSON_GetNumber(r, "pos_z", 32);
	a->yaw = (float)JSON_GetNumber(r, "yaw", 0);
	a->pitch = (float)JSON_GetNumber(r, "pitch", 0);
	a->vel[0] = (float)JSON_GetNumber(r, "vel_x", 0);
	a->vel[1] = (float)JSON_GetNumber(r, "vel_y", 0);
	a->vel[2] = (float)JSON_GetNumber(r, "vel_z", 0);
	a->speed = (float)JSON_GetNumber(r, "speed", 0);
	a->flags = (unsigned)JSON_GetNumber(r, "flags", 0);
	a->spar_hp = (int)JSON_GetNumber(r, "spar_hp", 100);
	Str_Copy(a->spar_weapon, JSON_GetString(r, "spar_weapon", ""), sizeof(a->spar_weapon));
	Str_Copy(a->station_id, JSON_GetString(r, "station_id", ""), sizeof(a->station_id));
	a->seat_idx = (int)JSON_GetNumber(r, "seat_idx", 0);
	a->emote = (int)JSON_GetNumber(r, "emote", 0);
	Str_Copy(a->bubble_text, JSON_GetString(r, "bubble_text", ""), sizeof(a->bubble_text));
	a->updated_local = now_s();
	S.state_seq++;
}

static void apply_station_row(const json_t *r, bool del)
{
	const char *key = JSON_GetString(r, "key", "");
	if (!key[0])
		return;
	int idx = -1;
	for (int i = 0; i < S.nstations; i++)
		if (!strcmp(S.stations[i].key, key)) {
			idx = i;
			break;
		}
	if (del) {
		if (idx >= 0) {
			S.stations[idx] = S.stations[--S.nstations];
			S.state_seq++;
		}
		return;
	}
	if (idx < 0) {
		if (S.nstations >= STDB_MAX_STATIONS)
			return;
		idx = S.nstations++;
	}
	stdb_station_t *st = &S.stations[idx];
	memset(st, 0, sizeof(*st));
	Str_Copy(st->key, key, sizeof(st->key));
	st->room_id = json_u64(r, "room_id");
	Str_Copy(st->station_id, JSON_GetString(r, "station_id", ""), sizeof(st->station_id));
	st->seat0_relay = (uint32_t)JSON_GetNumber(r, "seat0_relay", 0);
	st->seat1_relay = (uint32_t)JSON_GetNumber(r, "seat1_relay", 0);
	Str_Copy(st->seat0_name, JSON_GetString(r, "seat0_name", ""), sizeof(st->seat0_name));
	Str_Copy(st->seat1_name, JSON_GetString(r, "seat1_name", ""), sizeof(st->seat1_name));
	st->host_relay_id = (uint32_t)JSON_GetNumber(r, "host_relay_id", 0);
	st->match_id = json_u64(r, "match_id");
	st->state = (int)JSON_GetNumber(r, "state", 0);
	/* A cabinet match forming means our state() now has a match! */
	if (st->match_id && (st->seat0_relay == Live_MyId() || st->seat1_relay == Live_MyId()))
		S.want_state_now = true;
	S.state_seq++;
}

static void apply_spar_event_row(const json_t *r, bool del)
{
	uint64_t id = json_u64(r, "id");
	if (!id)
		return;
	int idx = -1;
	for (int i = 0; i < S.nspar_events; i++)
		if (S.spar_events[i].id == id) {
			idx = i;
			break;
		}
	if (del) {
		if (idx >= 0) {
			memmove(&S.spar_events[idx], &S.spar_events[idx + 1],
			        sizeof(S.spar_events[0]) * (size_t)(S.nspar_events - idx - 1));
			S.nspar_events--;
			S.state_seq++;
		}
		return;
	}
	if (idx < 0) {
		if (S.nspar_events == STDB_MAX_SPAR_EVENTS) {
			memmove(&S.spar_events[0], &S.spar_events[1], sizeof(S.spar_events[0]) * (STDB_MAX_SPAR_EVENTS - 1));
			S.nspar_events--;
		}
		idx = S.nspar_events++;
	}
	stdb_spar_event_t *ev = &S.spar_events[idx];
	memset(ev, 0, sizeof(*ev));
	ev->id = id;
	ev->room_id = json_u64(r, "room_id");
	ev->from_relay_id = (uint32_t)JSON_GetNumber(r, "from_relay_id", 0);
	ev->to_relay_id = (uint32_t)JSON_GetNumber(r, "to_relay_id", 0);
	ev->kind = (int)JSON_GetNumber(r, "kind", 0);
	Str_Copy(ev->weapon, JSON_GetString(r, "weapon", ""), sizeof(ev->weapon));
	ev->damage = (int)JSON_GetNumber(r, "damage", 0);
	ev->dir[0] = (float)JSON_GetNumber(r, "dir_x", 0);
	ev->dir[1] = (float)JSON_GetNumber(r, "dir_y", 0);
	ev->dir[2] = (float)JSON_GetNumber(r, "dir_z", 0);
	ev->received_local = now_s();
	S.state_seq++;
}

static void apply_message_row(const json_t *r, bool del)
{
	uint64_t id = json_u64(r, "id");
	if (!id)
		return;
	int idx = -1;
	for (int i = 0; i < S.nmessages; i++)
		if (S.messages[i].id == id) {
			idx = i;
			break;
		}
	if (del) {
		if (idx >= 0) {
			memmove(&S.messages[idx], &S.messages[idx + 1],
			        sizeof(S.messages[0]) * (size_t)(S.nmessages - idx - 1));
			S.nmessages--;
			S.state_seq++;
		}
		return;
	}
	if (idx < 0) {
		if (S.nmessages == STDB_MAX_MESSAGES) {
			memmove(&S.messages[0], &S.messages[1], sizeof(S.messages[0]) * (STDB_MAX_MESSAGES - 1));
			S.nmessages--;
		}
		idx = S.nmessages++;
	}
	stdb_message_t *m = &S.messages[idx];
	memset(m, 0, sizeof(*m));
	m->id = id;
	Str_Copy(m->channel, JSON_GetString(r, "channel", ""), sizeof(m->channel));
	m->sender_relay_id = (uint32_t)JSON_GetNumber(r, "sender_relay_id", 0);
	Str_Copy(m->sender_name, JSON_GetString(r, "sender_name", ""), sizeof(m->sender_name));
	Str_Copy(m->club_tag, JSON_GetString(r, "club_tag", ""), sizeof(m->club_tag));
	m->kind = (int)JSON_GetNumber(r, "kind", 0);
	Str_Copy(m->text, JSON_GetString(r, "text", ""), sizeof(m->text));
	S.state_seq++;
}

static void apply_club_row(const json_t *r, bool del)
{
	uint64_t id = json_u64(r, "id");
	if (!id)
		return;
	int idx = -1;
	for (int i = 0; i < S.nclubs; i++)
		if (S.clubs[i].id == id) {
			idx = i;
			break;
		}
	if (del) {
		if (idx >= 0) {
			S.clubs[idx] = S.clubs[--S.nclubs];
			S.state_seq++;
		}
		return;
	}
	if (idx < 0) {
		if (S.nclubs >= STDB_MAX_CLUBS)
			return;
		idx = S.nclubs++;
	}
	stdb_club_t *c = &S.clubs[idx];
	memset(c, 0, sizeof(*c));
	c->id = id;
	Str_Copy(c->game, JSON_GetString(r, "game", ""), sizeof(c->game));
	Str_Copy(c->tag, JSON_GetString(r, "tag", ""), sizeof(c->tag));
	Str_Copy(c->name, JSON_GetString(r, "name", ""), sizeof(c->name));
	Str_Copy(c->region_id, JSON_GetString(r, "region_id", ""), sizeof(c->region_id));
	Str_Copy(c->locale, JSON_GetString(r, "locale", ""), sizeof(c->locale));
	c->join_policy = (int)JSON_GetNumber(r, "join_policy", 0);
	Str_Copy(c->motd, JSON_GetString(r, "motd", ""), sizeof(c->motd));
	c->member_count = (uint32_t)JSON_GetNumber(r, "member_count", 0);
	S.state_seq++;
}

static void apply_club_member_row(const json_t *r, bool del)
{
	char ident[80];
	json_ident(r, "identity", ident, sizeof(ident));
	uint32_t rid = (uint32_t)JSON_GetNumber(r, "relay_id", 0);
	if (!ident[0] && !rid)
		return;
	int idx = -1;
	for (int i = 0; i < S.nclub_members; i++) {
		if ((ident[0] && !strcmp(S.club_members[i].identity, ident)) ||
		    (rid && S.club_members[i].relay_id == rid)) {
			idx = i;
			break;
		}
	}
	if (del) {
		if (idx >= 0) {
			S.club_members[idx] = S.club_members[--S.nclub_members];
			S.state_seq++;
		}
		return;
	}
	if (idx < 0) {
		if (S.nclub_members >= STDB_MAX_CLUB_MEMBERS)
			return;
		idx = S.nclub_members++;
	}
	stdb_club_member_t *m = &S.club_members[idx];
	memset(m, 0, sizeof(*m));
	Str_Copy(m->identity, ident, sizeof(m->identity));
	m->relay_id = rid;
	m->club_id = json_u64(r, "club_id");
	Str_Copy(m->name, JSON_GetString(r, "name", ""), sizeof(m->name));
	m->role = (int)JSON_GetNumber(r, "role", 0);
	m->room_id = json_u64(r, "room_id");
	S.state_seq++;
}

static void apply_table_row(const char *table, const json_t *entry, bool del)
{
	bool owned = false;
	json_t *r = parse_row(table, entry, &owned);
	if (!r)
		return;
	if (!strcmp(table, "my_route") && !del) {
		uint32_t id = (uint32_t)json_u64(r, "relay_id");
		S.registered = id != 0;
		S.want_state_now = true;
		Live_StdbRoute(id);
	} else if (!strcmp(table, "my_packets") && !del) {
		Live_StdbPacket((uint32_t)json_u64(r, "source"), JSON_GetString(r, "payload", ""));
	} else if (!strcmp(table, "region"))
		apply_region_row(r, del);
	else if (!strcmp(table, "hub_room"))
		apply_room_row(r, del);
	else if (!strcmp(table, "hub_avatar"))
		apply_avatar_row(r, del);
	else if (!strcmp(table, "hub_station"))
		apply_station_row(r, del);
	else if (!strcmp(table, "hub_spar_event"))
		apply_spar_event_row(r, del);
	else if (!strcmp(table, "hub_message"))
		apply_message_row(r, del);
	else if (!strcmp(table, "club"))
		apply_club_row(r, del);
	else if (!strcmp(table, "club_member"))
		apply_club_member_row(r, del);
	if (owned)
		JSON_Free(r);
}

static void apply_db_update(const json_t *dbu, bool snapshot)
{
	json_t *tables = JSON_Get(dbu, "tables");
	if (!tables || tables->type != JSON_ARRAY)
		return;
	JSON_FOREACH(t, tables) {
		const char *tname = JSON_GetString(t, "table_name", "");
		/* Re-subscribing after a room change must not replay old packets. */
		if (snapshot && !strcmp(tname, "my_packets"))
			continue;
		json_t *updates = JSON_Get(t, "updates");
		if (!tname[0] || !updates || updates->type != JSON_ARRAY)
			continue;
		JSON_FOREACH(u, updates) {
			json_t *dels = JSON_Get(u, "deletes");
			if (dels && dels->type == JSON_ARRAY)
				JSON_FOREACH(e, dels) apply_table_row(tname, e, true);
			json_t *ins = JSON_Get(u, "inserts");
			if (ins && ins->type == JSON_ARRAY)
				JSON_FOREACH(e, ins) apply_table_row(tname, e, false);
		}
	}
}

/* --- subscriptions & reducer calls ------------------------------------------ */

static void send_subscriptions(void)
{
	if (S.ws_state != WS_OPEN)
		return;
	strbuf_t sb = {0};
	SB_Printf(&sb, "{\"Subscribe\":{\"query_strings\":[\"SELECT * FROM region\",\"SELECT * FROM hub_room\",\"SELECT * FROM club\",\"SELECT * FROM club_member\"");
	if (Live_StdbRelay())
		SB_AppendStr(&sb, ",\"SELECT * FROM my_route\",\"SELECT * FROM my_packets\"");
	if (S.sub_room_id) {
		SB_Printf(&sb,
		          ",\"SELECT * FROM hub_avatar WHERE room_id = %llu\""
		          ",\"SELECT * FROM hub_station WHERE room_id = %llu\""
		          ",\"SELECT * FROM hub_spar_event WHERE room_id = %llu\""
		          ",\"SELECT * FROM hub_message WHERE channel = 'room:%llu'\"",
		          (unsigned long long)S.sub_room_id, (unsigned long long)S.sub_room_id,
		          (unsigned long long)S.sub_room_id, (unsigned long long)S.sub_room_id);
	}
	if (S.sub_club_id) {
		SB_Printf(&sb, ",\"SELECT * FROM hub_message WHERE channel = 'club:%llu'\"",
		          (unsigned long long)S.sub_club_id);
	}
	SB_Printf(&sb, "],\"request_id\":%u}}", ++S.req_id);
	ws_send_text(sb.data);
	SB_Free(&sb);
	S.subscribed = true;
}

static bool call_reducer(const char *reducer, const char *args_json, int flags);

bool STDB_CallReducer(const char *reducer, const char *args_json) { return call_reducer(reducer, args_json, 0); }

/* Flag 1 (NoSuccessNotify): no TransactionUpdate back for a call that worked,
 * so a relayed game packet doesn't cost the sender a second download. */
bool STDB_CallReducerQuiet(const char *reducer, const char *args_json) { return call_reducer(reducer, args_json, 1); }

static bool call_reducer(const char *reducer, const char *args_json, int flags)
{
	if (S.ws_state != WS_OPEN || !reducer || !reducer[0])
		return false;
	json_t *root = JSON_New(JSON_OBJECT);
	json_t *call = JSON_New(JSON_OBJECT);
	JSON_SetString(call, "reducer", reducer);
	JSON_SetString(call, "args", args_json ? args_json : "[]");
	JSON_SetNumber(call, "request_id", (double)(++S.req_id));
	JSON_SetNumber(call, "flags", flags);
	JSON_Set(root, "CallReducer", call);
	strbuf_t sb = {0};
	JSON_Write(&sb, root, -1);
	bool ok = ws_send_text(sb.data);
	SB_Free(&sb);
	JSON_Free(root);
	return ok;
}

static void send_hello_reducer(void)
{
	if (S.ws_state != WS_OPEN || (!Live_StdbRelay() && !Live_RelayReady()))
		return;
	cvar_t *name = Cvar_Find("name");
	char lans[4][32];
	int nlan = Live_StdbRelay() ? 0 : Live_LanAddrs(lans);
	char guests[3][64];
	int ng = Live_Guests(guests);

	json_t *args = JSON_New(JSON_ARRAY);
	JSON_Append(args, JSON_NewString(Live_GameName()));
	JSON_Append(args, JSON_NewString(name && name->string[0] ? name->string : "player"));
	JSON_Append(args, JSON_NewNumber(Live_StdbRelay() ? 0 : (double)Live_MyId()));
	JSON_Append(args, JSON_NewString(Live_StdbRelay() ? "" : Live_PublicAddr()));
	json_t *jlan = JSON_New(JSON_ARRAY);
	for (int i = 0; i < nlan; i++)
		JSON_Append(jlan, JSON_NewString(lans[i]));
	JSON_Append(args, jlan);
	json_t *jg = JSON_New(JSON_ARRAY);
	for (int i = 0; i < ng; i++)
		JSON_Append(jg, JSON_NewString(guests[i]));
	JSON_Append(args, jg);

	strbuf_t sb = {0};
	JSON_Write(&sb, args, -1);
	if (STDB_CallReducer("hello", sb.data)) {
		S.last_hello_at = now_s();
		if (!Live_StdbRelay())
			S.registered = true;
		S.want_state_now = true;
	}
	SB_Free(&sb);
	JSON_Free(args);

	int rtt = Live_RttMs();
	if (rtt > 0 && rtt != S.last_rtt_sent) {
		char rargs[32];
		snprintf(rargs, sizeof(rargs), "[%d]", rtt);
		if (STDB_CallReducer("set_rtt", rargs))
			S.last_rtt_sent = rtt;
	}
}

/* --- HTTP procedure calls --------------------------------------------------- */

static void start_procedure(int kind, const char *proc, const char *body, stdb_station_cb_t cb, void *ctx)
{
	char base[512], url[768], hdrs[1200];
	if (!http_base_url(base, sizeof(base)) || !live_stdb_db || !live_stdb_db->string[0] || !S.token[0]) {
		if (cb)
			cb(NULL, "SpacetimeDB is not connected", ctx);
		return;
	}
	/* Avoid piling up duplicate state polls. */
	if (kind == HTTP_KIND_STATE) {
		for (int i = 0; i < MAX_PENDING_HTTP; i++)
			if (S.http[i].kind == HTTP_KIND_STATE)
				return;
	}
	int slot = -1;
	for (int i = 0; i < MAX_PENDING_HTTP; i++)
		if (S.http[i].kind == HTTP_KIND_NONE) {
			slot = i;
			break;
		}
	if (slot < 0) {
		if (cb)
			cb(NULL, "too many pending requests", ctx);
		return;
	}
	snprintf(url, sizeof(url), "%s/v1/database/%s/call/%s", base, live_stdb_db->string, proc);
	snprintf(hdrs, sizeof(hdrs), "Authorization: Bearer %s\r\n", S.token);
	const char *payload = body ? body : "[]";
	http_t *h = HTTP_Request("POST", url, "application/json", payload, strlen(payload), hdrs);
	if (!h) {
		if (cb)
			cb(NULL, "HTTP request failed", ctx);
		return;
	}
	S.http[slot].kind = kind;
	S.http[slot].req = h;
	S.http[slot].cb = cb;
	S.http[slot].ctx = ctx;
}

/* Unwraps a SpacetimeDB procedure Result<String, String> JSON response into
 * the inner JSON string (handles both raw JSON object and quoted JSON string). */
static char *unwrap_proc_json(const char *body, size_t len, char *errbuf, size_t errsize)
{
	if (!body || !len)
		return NULL;
	while (len && isspace((unsigned char)*body))
		body++, len--;
	if (!len)
		return NULL;
	char perr[64];
	json_t *j = JSON_Parse(body, perr, sizeof(perr));
	if (!j)
		return NULL;
	char *res = NULL;
	if (j->type == JSON_STRING && j->str) {
		res = strdup(j->str);
	} else if (j->type == JSON_OBJECT) {
		const char *ok = JSON_GetString(j, "Ok", NULL);
		const char *er = JSON_GetString(j, "Err", NULL);
		if (ok) {
			res = strdup(ok);
		} else if (er) {
			if (errbuf)
				Str_Copy(errbuf, er, errsize);
		} else {
			res = strndup(body, len);
		}
	} else if (j->type == JSON_ARRAY) {
		/* v1 encodes Result<String, String> as [0, value] or [1, error]. */
		json_t *tag = JSON_At(j, 0);
		json_t *value = JSON_At(j, 1);
		if (j->count == 2 && tag->type == JSON_NUMBER && value->type == JSON_STRING &&
		    (tag->num == 0 || tag->num == 1)) {
			if (tag->num == 0)
				res = strdup(value->str);
			else if (errbuf)
				Str_Copy(errbuf, value->str, errsize);
		} else {
			res = strndup(body, len);
		}
	}
	JSON_Free(j);
	return res;
}

static void poll_http(void)
{
	for (int i = 0; i < MAX_PENDING_HTTP; i++) {
		pending_http_t *p = &S.http[i];
		if (p->kind == HTTP_KIND_NONE || !p->req)
			continue;
		int st = HTTP_State(p->req);
		if (st == HTTP_RUNNING)
			continue;
		int kind = p->kind;
		stdb_station_cb_t cb = p->cb;
		void *ctx = p->ctx;
		size_t blen = 0;
		const char *body = HTTP_Body(p->req, &blen);
		int code = HTTP_Code(p->req);
		char err[160] = "";
		if (st == HTTP_FAILED)
			Str_Copy(err, HTTP_Error(p->req), sizeof(err));
		else if (code < 200 || code >= 300)
			snprintf(err, sizeof(err), "HTTP %d", code);

		char *unwrapped = !err[0] ? unwrap_proc_json(body, blen, err, sizeof(err)) : NULL;
		HTTP_Free(p->req);
		memset(p, 0, sizeof(*p));

		if (kind == HTTP_KIND_STATE) {
			if (unwrapped)
				Live_ApplyStdbState(unwrapped);
		} else if (kind == HTTP_KIND_CARD) {
			if (unwrapped)
				Live_ApplyStdbCard(unwrapped);
		} else if (kind == HTTP_KIND_PLAYLISTS) {
			if (unwrapped)
				Live_ApplyStdbPlaylists(unwrapped);
		} else if (kind == HTTP_KIND_STATION && cb) {
			cb(unwrapped, err[0] ? err : NULL, ctx);
		}
		free(unwrapped);
	}
}

/* --- incoming WebSocket JSON message dispatch ------------------------------- */

static void handle_ws_message(const char *msg)
{
	char err[96];
	json_t *root = JSON_Parse(msg, err, sizeof(err));
	if (!root)
		return;

	json_t *idtok = JSON_Get(root, "IdentityToken");
	if (idtok && idtok->type == JSON_OBJECT) {
		json_ident(idtok, "identity", S.identity, sizeof(S.identity));
		const char *tok = JSON_GetString(idtok, "token", "");
		if (tok[0])
			Str_Copy(S.token, tok, sizeof(S.token));
		save_identity();
		Con_DPrintf("stdb: authenticated as %.12s...\n", S.identity);
		if (!S.subscribed)
			send_subscriptions();
		if (Live_RelayReady())
			send_hello_reducer();
		if (!S.playlists_asked) {
			S.playlists_asked = true;
			STDB_FetchPlaylists();
		}
		S.state_seq++;
	}

	json_t *init_sub = JSON_Get(root, "InitialSubscription");
	if (init_sub && init_sub->type == JSON_OBJECT) {
		json_t *dbu = JSON_Get(init_sub, "database_update");
		if (dbu)
			apply_db_update(dbu, true);
	}

	json_t *sub_app = JSON_Get(root, "SubscribeApplied");
	if (sub_app && sub_app->type == JSON_OBJECT) {
		json_t *rows = JSON_Get(sub_app, "rows");
		if (rows)
			apply_db_update(rows, true);
	}

	json_t *tx = JSON_Get(root, "TransactionUpdate");
	if (tx && tx->type == JSON_OBJECT) {
		json_t *status = JSON_Get(tx, "status");
		if (status && status->type == JSON_OBJECT) {
			json_t *committed = JSON_Get(status, "Committed");
			if (committed)
				apply_db_update(committed, false);
			const char *failed = JSON_GetString(status, "Failed", NULL);
			if (failed && failed[0]) {
				Str_Copy(S.last_err, failed, sizeof(S.last_err));
				Live_SetStdbError(failed);
				Con_Printf("^3stdb: %s\n", failed);
			}
		}
	}

	json_t *tx_light = JSON_Get(root, "TransactionUpdateLight");
	if (tx_light && tx_light->type == JSON_OBJECT) {
		json_t *upd = JSON_Get(tx_light, "update");
		if (upd)
			apply_db_update(upd, false);
	}

	JSON_Free(root);
}

/* --- WebSocket receive & RFC 6455 parser ------------------------------------ */

static void ws_parse_frames(void)
{
	while (S.rx_len >= 2) {
		uint8_t b0 = S.rx[0], b1 = S.rx[1];
		bool fin = (b0 & 0x80) != 0;
		uint8_t op = b0 & 0x0f;
		bool masked = (b1 & 0x80) != 0;
		uint64_t plen = b1 & 0x7f;
		size_t pos = 2;
		if (plen == 126) {
			if (S.rx_len < pos + 2)
				return;
			plen = ((uint64_t)S.rx[pos] << 8) | S.rx[pos + 1];
			pos += 2;
		} else if (plen == 127) {
			if (S.rx_len < pos + 8)
				return;
			plen = 0;
			for (int i = 0; i < 8; i++)
				plen = (plen << 8) | S.rx[pos + i];
			pos += 8;
		}
		uint8_t mask[4] = {0};
		if (masked) {
			if (S.rx_len < pos + 4)
				return;
			memcpy(mask, S.rx + pos, 4);
			pos += 4;
		}
		if (plen > WS_RECV_CAP - 16) {
			ws_close_transport();
			return;
		}
		if (S.rx_len < pos + (size_t)plen)
			return;

		uint8_t *payload = S.rx + pos;
		if (masked) {
			for (size_t i = 0; i < (size_t)plen; i++)
				payload[i] ^= mask[i & 3];
		}

		if (op == 0x8) {
			ws_close_transport();
			return;
		} else if (op == 0x9) {
			ws_send_frame(0xA, payload, (size_t)plen);
		} else if (op == 0x1 || op == 0x2 || op == 0x0) {
			if (op != 0x0) {
				SB_Free(&S.frag);
				S.in_frag = true;
			}
			if (S.in_frag) {
				SB_Append(&S.frag, (const char *)payload, (size_t)plen);
				if (fin) {
					S.in_frag = false;
					if (S.frag.data)
						handle_ws_message(S.frag.data);
					SB_Free(&S.frag);
				}
			}
		}

		size_t consumed = pos + (size_t)plen;
		if (consumed < S.rx_len)
			memmove(S.rx, S.rx + consumed, S.rx_len - consumed);
		S.rx_len -= consumed;
	}
}

static void ws_pump(void)
{
	if (S.sock < 0 && !S.curl)
		return;
	if (S.ws_state == WS_CONNECTING) {
		if (!S.curl) {
			struct pollfd pfd = {.fd = S.sock, .events = POLLOUT};
			int prc = poll(&pfd, 1, 0);
			if (prc == 0)
				return;
			int soerr = 0;
			socklen_t slen = sizeof(soerr);
			if (prc < 0 || getsockopt(S.sock, SOL_SOCKET, SO_ERROR, &soerr, &slen) != 0 || soerr != 0) {
				if (soerr == EINPROGRESS || soerr == EAGAIN)
					return;
				snprintf(S.last_err, sizeof(S.last_err), "connect failed: %s", strerror(soerr ? soerr : errno));
				ws_close_transport();
				return;
			}
		}
		bool tls;
		char host[256], base[256];
		int port;
		if (!parse_url(live_stdb_url->string, &tls, host, sizeof(host), &port, base, sizeof(base))) {
			ws_close_transport();
			return;
		}
		uint8_t nonce[16];
		uint64_t seed = (uint64_t)(Sys_Seconds() * 1e6) ^ 0x9e3779b97f4a7c15ULL;
		for (int i = 0; i < 16; i++) {
			seed ^= seed >> 12;
			seed ^= seed << 25;
			seed ^= seed >> 27;
			nonce[i] = (uint8_t)(seed * 0x2545F4914F6CDD1DULL >> 56);
		}
		b64_encode(nonce, sizeof(nonce), S.ws_key, sizeof(S.ws_key));

		strbuf_t req = {0};
		SB_Printf(&req,
		          "GET %s/v1/database/%s/subscribe?light=true HTTP/1.1\r\n"
		          "Host: %s:%d\r\n"
		          "Upgrade: websocket\r\n"
		          "Connection: Upgrade\r\n"
		          "Sec-WebSocket-Key: %s\r\n"
		          "Sec-WebSocket-Version: 13\r\n"
		          "Sec-WebSocket-Protocol: v1.json.spacetimedb\r\n",
		          base, live_stdb_db->string, host, port, S.ws_key);
		if (S.token[0])
			SB_Printf(&req, "Authorization: Bearer %s\r\n", S.token);
		SB_Append(&req, "\r\n", 2);
		ws_queue_raw(req.data, req.len);
		SB_Free(&req);
		S.ws_state = WS_HANDSHAKE;
	}

	ws_flush_tx();
	for (int guard = 0; guard < 16 && (S.sock >= 0 || S.curl); guard++) {
		if (S.rx_len >= sizeof(S.rx) - 1)
			break;
		ssize_t n = t_recv(S.rx + S.rx_len, sizeof(S.rx) - 1 - S.rx_len);
		if (n > 0) {
			S.rx_len += (size_t)n;
			S.rx[S.rx_len] = 0;
		} else if (n == 0) {
			ws_close_transport();
			return;
		} else {
			if (errno != EAGAIN && errno != EWOULDBLOCK)
				ws_close_transport();
			break;
		}
	}

	if (S.ws_state == WS_HANDSHAKE) {
		char *hend = strstr((char *)S.rx, "\r\n\r\n");
		if (!hend)
			return;
		if (!strstr((char *)S.rx, " 101 ")) {
			snprintf(S.last_err, sizeof(S.last_err), "SpacetimeDB WebSocket upgrade refused: %.60s", (char *)S.rx);
			Con_Printf("^3stdb: %s\n", S.last_err);
			/* a saved token this server doesn't accept: start over as a new identity */
			if (S.token[0] && (strstr((char *)S.rx, " 401 ") || strstr((char *)S.rx, " 403 "))) {
				S.token[0] = S.identity[0] = 0;
				Con_Printf("stdb: the saved identity was refused; getting a new one\n");
			}
			ws_close_transport();
			return;
		}
		/* Verify Sec-WebSocket-Accept if present */
		char concat[96], expect[64];
		uint8_t sha[20];
		snprintf(concat, sizeof(concat), "%s%s", S.ws_key, WS_GUID);
		Digest_SHA1(concat, strlen(concat), sha);
		b64_encode(sha, 20, expect, sizeof(expect));
		if (!strstr((char *)S.rx, expect)) {
			snprintf(S.last_err, sizeof(S.last_err), "WebSocket handshake accept mismatch");
			ws_close_transport();
			return;
		}
		size_t consumed = (size_t)(hend + 4 - (char *)S.rx);
		if (consumed < S.rx_len)
			memmove(S.rx, S.rx + consumed, S.rx_len - consumed);
		S.rx_len -= consumed;
		S.ws_state = WS_OPEN;
		Con_Printf("stdb: connected to %s (%s)\n", live_stdb_url->string, live_stdb_db->string);
		send_subscriptions();
		if (Live_RelayReady())
			send_hello_reducer();
	}

	if (S.ws_state == WS_OPEN)
		ws_parse_frames();
}

/* --- public lifecycle ------------------------------------------------------- */

void STDB_Connect(void)
{
	if (!STDB_Configured())
		return;
	if (S.ws_state != WS_OFF)
		return;
	bool tls;
	char host[256], base[256];
	int port;
	if (!parse_url(live_stdb_url->string, &tls, host, sizeof(host), &port, base, sizeof(base))) {
		Str_Copy(S.last_err, "bad live_stdb_url", sizeof(S.last_err));
		return;
	}
	S.use_tls = tls;
	S.last_err[0] = 0;
	load_identity();

	if (tls) {
		if (!load_curl_ws()) {
			Str_Copy(S.last_err, "wss:// needs libcurl", sizeof(S.last_err));
			Con_Printf("^3stdb: %s\n", S.last_err);
			S.next_reconnect = now_s() + 10.0;
			return;
		}
		/* A raw TLS stream to host:port; the WebSocket upgrade then goes over
		 * it exactly as for ws://. libcurl honours https_proxy here. */
		char url[600], cerr[256] = "";
		snprintf(url, sizeof(url), "https://%s:%d/", host, port);
		S.curl = curlws.easy_init();
		if (!S.curl)
			return;
		curlws.easy_setopt(S.curl, BW_CURLOPT_URL, url);
		curlws.easy_setopt(S.curl, BW_CURLOPT_CONNECT_ONLY, 1L);
		curlws.easy_setopt(S.curl, BW_CURLOPT_NOSIGNAL, 1L);
		curlws.easy_setopt(S.curl, BW_CURLOPT_CONNECTTIMEOUT, 10L);
		curlws.easy_setopt(S.curl, BW_CURLOPT_ERRORBUFFER, cerr);
		int rc = curlws.easy_perform(S.curl);
		curlws.easy_setopt(S.curl, BW_CURLOPT_ERRORBUFFER, (char *)NULL);
		if (rc != BW_CURLE_OK) {
			snprintf(S.last_err, sizeof(S.last_err), "wss connect failed (%d) %.120s", rc, cerr);
			Con_Printf("^3stdb: %s\n", S.last_err);
			ws_close_transport();
			S.next_reconnect = now_s() + 2.0;
			return;
		}
		S.ws_state = WS_CONNECTING;
		return;
	}

	struct addrinfo hints = {0}, *res = NULL;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	char pstr[16];
	snprintf(pstr, sizeof(pstr), "%d", port);
	if (getaddrinfo(host, pstr, &hints, &res) != 0 || !res) {
		snprintf(S.last_err, sizeof(S.last_err), "can't resolve %.120s", host);
		return;
	}
	int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
	if (fd < 0) {
		freeaddrinfo(res);
		return;
	}
	int fl = fcntl(fd, F_GETFL, 0);
	if (fl >= 0)
		fcntl(fd, F_SETFL, fl | O_NONBLOCK);
	int rc = connect(fd, res->ai_addr, res->ai_addrlen);
	freeaddrinfo(res);
	if (rc < 0 && errno != EINPROGRESS) {
		snprintf(S.last_err, sizeof(S.last_err), "connect %.120s:%d failed", host, port);
		close(fd);
		S.next_reconnect = now_s() + 1.0;
		return;
	}
	S.sock = fd;
	S.ws_state = WS_CONNECTING;
}

void STDB_Disconnect(void)
{
	if (S.ws_state == WS_OPEN && S.registered)
		STDB_CallReducer("bye", "[]");
	ws_close_transport();
	for (int i = 0; i < MAX_PENDING_HTTP; i++) {
		if (S.http[i].req)
			HTTP_Free(S.http[i].req);
		memset(&S.http[i], 0, sizeof(S.http[i]));
	}
	S.navatars = 0;
	S.nstations = 0;
	S.nspar_events = 0;
	S.nmessages = 0;
	S.sub_room_id = 0;
	S.sub_club_id = 0;
	S.state_seq++;
}

void STDB_Frame(void)
{
	poll_http();
	if (!STDB_Configured())
		return;
	double t = now_s();
	if (S.ws_state == WS_OFF) {
		if (S.next_reconnect && t >= S.next_reconnect) {
			S.next_reconnect = t + 2.0;
			STDB_Connect();
		}
		return;
	}
	ws_pump();

	if (S.ws_state == WS_OFF) {
		S.next_reconnect = t + 1.0;
		return;
	}
	if (S.ws_state != WS_OPEN)
		return;
	if ((Live_StdbRelay() || Live_RelayReady()) && (!S.last_hello_at || t - S.last_hello_at >= 5.0))
		send_hello_reducer();
	if (S.registered && (S.want_state_now || t - S.last_state_at >= 1.0)) {
		S.want_state_now = false;
		S.last_state_at = t;
		start_procedure(HTTP_KIND_STATE, "state", "[]", NULL, NULL);
	}
	/* Auto-subscribe club chat once our club_id is known */
	uint64_t my_club = STDB_MyClubId();
	if (my_club != S.sub_club_id)
		STDB_SetClubSub(my_club);
}

void STDB_SetRoomSub(uint64_t room_id)
{
	if (S.sub_room_id == room_id)
		return;
	S.sub_room_id = room_id;
	S.navatars = 0;
	S.nstations = 0;
	S.nspar_events = 0;
	S.state_seq++;
	if (S.ws_state == WS_OPEN)
		send_subscriptions();
}

void STDB_SetClubSub(uint64_t club_id)
{
	if (S.sub_club_id == club_id)
		return;
	S.sub_club_id = club_id;
	if (S.ws_state == WS_OPEN)
		send_subscriptions();
}

void STDB_PollStateNow(void) { S.want_state_now = true; }

void STDB_FetchCard(uint32_t relay_id)
{
	char body[32];
	snprintf(body, sizeof(body), "[%u]", relay_id);
	start_procedure(HTTP_KIND_CARD, "card", body, NULL, NULL);
}

void STDB_FetchPlaylists(void)
{
	start_procedure(HTTP_KIND_PLAYLISTS, "list_playlists", "[]", NULL, NULL);
}

void STDB_CallProcedure(const char *proc, const char *args_json, stdb_station_cb_t cb, void *ctx)
{
	start_procedure(HTTP_KIND_STATION, proc, args_json ? args_json : "[]", cb, ctx);
}

void STDB_StationConnect(const char *station_id, stdb_station_cb_t cb, void *ctx)
{
	json_t *args = JSON_New(JSON_ARRAY);
	JSON_Append(args, JSON_NewString(station_id ? station_id : ""));
	strbuf_t sb = {0};
	JSON_Write(&sb, args, -1);
	start_procedure(HTTP_KIND_STATION, "station_connect", sb.data, cb, ctx);
	SB_Free(&sb);
	JSON_Free(args);
}

bool STDB_Configured(void) { return live_stdb_url && live_stdb_url->string[0] && live_stdb_db && live_stdb_db->string[0]; }
bool STDB_Connected(void) { return S.ws_state == WS_OPEN; }
bool STDB_Registered(void) { return S.ws_state == WS_OPEN && S.registered; }
const char *STDB_MyIdentity(void) { return S.identity; }
const char *STDB_LastError(void) { return S.last_err; }
uint32_t STDB_StateSeq(void) { return S.state_seq; }

int STDB_Regions(const stdb_region_t **out)
{
	if (out)
		*out = S.regions;
	return S.nregions;
}

void STDB_SetRegionRtt(const char *region_id, int rtt_ms)
{
	if (!region_id)
		return;
	for (int i = 0; i < S.nregions; i++) {
		if (!strcmp(S.regions[i].id, region_id)) {
			S.regions[i].rtt_ms = rtt_ms;
			S.state_seq++;
			return;
		}
	}
}

int STDB_Rooms(const stdb_room_t **out)
{
	if (out)
		*out = S.rooms;
	return S.nrooms;
}

int STDB_Avatars(const stdb_avatar_t **out)
{
	if (out)
		*out = S.avatars;
	return S.navatars;
}

const stdb_avatar_t *STDB_FindAvatarByRelay(uint32_t relay_id)
{
	if (!relay_id)
		return NULL;
	for (int i = 0; i < S.navatars; i++)
		if (S.avatars[i].relay_id == relay_id)
			return &S.avatars[i];
	return NULL;
}

const stdb_avatar_t *STDB_MyAvatar(void)
{
	uint32_t my_id = Live_MyId();
	if (my_id) {
		const stdb_avatar_t *a = STDB_FindAvatarByRelay(my_id);
		if (a)
			return a;
	}
	if (S.identity[0]) {
		for (int i = 0; i < S.navatars; i++)
			if (!strcmp(S.avatars[i].identity, S.identity))
				return &S.avatars[i];
	}
	return NULL;
}

int STDB_Stations(const stdb_station_t **out)
{
	if (out)
		*out = S.stations;
	return S.nstations;
}

int STDB_SparEvents(const stdb_spar_event_t **out)
{
	if (out)
		*out = S.spar_events;
	return S.nspar_events;
}

int STDB_Messages(const stdb_message_t **out)
{
	if (out)
		*out = S.messages;
	return S.nmessages;
}

int STDB_Clubs(const stdb_club_t **out)
{
	if (out)
		*out = S.clubs;
	return S.nclubs;
}

int STDB_ClubMembers(const stdb_club_member_t **out)
{
	if (out)
		*out = S.club_members;
	return S.nclub_members;
}

uint64_t STDB_MyClubId(void)
{
	uint32_t my_id = Live_MyId();
	for (int i = 0; i < S.nclub_members; i++) {
		if ((S.identity[0] && !strcmp(S.club_members[i].identity, S.identity)) ||
		    (my_id && S.club_members[i].relay_id == my_id))
			return S.club_members[i].club_id;
	}
	return 0;
}

/* --- console commands ------------------------------------------------------- */

static void STDB_Connect_f(int argc, const char **argv)
{
	if (argc > 1)
		Cvar_Set("live_stdb_url", argv[1]);
	if (argc > 2)
		Cvar_Set("live_stdb_db", argv[2]);
	if (!STDB_Configured()) {
		Con_Printf("usage: stdb_connect <url> <db> (or set live_stdb_url and live_stdb_db)\n");
		return;
	}
	STDB_Disconnect();
	S.next_reconnect = now_s() + 5.0;
	STDB_Connect();
}

static void STDB_Disconnect_f(int argc, const char **argv)
{
	(void)argc, (void)argv;
	S.next_reconnect = 0;
	STDB_Disconnect();
}

static void STDB_Status_f(int argc, const char **argv)
{
	(void)argc, (void)argv;
	Con_Printf("stdb: %s (%s / %s), id=%.12s, regions=%d rooms=%d avatars=%d stations=%d clubs=%d\n",
	           S.ws_state == WS_OPEN ? (S.registered ? "registered" : "connected") : "disconnected",
	           live_stdb_url->string, live_stdb_db->string, S.identity[0] ? S.identity : "-", S.nregions, S.nrooms,
	           S.navatars, S.nstations, S.nclubs);
}

void STDB_Init(void)
{
	live_stdb_url = Cvar_Get("live_stdb_url", "", CVAR_ARCHIVE,
	                         "SpacetimeDB server URL for Bulwark Live & Online Hub (e.g. http://127.0.0.1:3000)");
	live_stdb_db = Cvar_Get("live_stdb_db", "bwlive", CVAR_ARCHIVE, "SpacetimeDB database name for Bulwark Live");
	Cmd_AddD("stdb_connect", STDB_Connect_f, "Connect to a SpacetimeDB Bulwark Live instance: stdb_connect [url] [db]");
	Cmd_AddD("stdb_disconnect", STDB_Disconnect_f, "Disconnect from SpacetimeDB");
	Cmd_AddD("stdb_status", STDB_Status_f, "Show SpacetimeDB connection and cached hub table counts");
}

void STDB_Shutdown(void)
{
	STDB_Disconnect();
}
