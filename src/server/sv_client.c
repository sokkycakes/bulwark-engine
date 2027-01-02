/* Bulwark engine - server side of the network: client slots, connection
 * handshake, signon, usercmds, CSQC entity snapshots and the QC builtins
 * that talk to clients. ISC licence, see LICENSE.
 *
 * Entity updates follow the CSQC SendEntity model: each entity accumulates
 * changed bits per client and its SendEntity writes them. Loss recovery
 * borrows from Source: every packet's contents are remembered until the
 * client's ack bits say it arrived or was lost, and lost bits are re-queued.
 * An entity's updates always carry every bit until its creation is acked,
 * so the client never builds an entity from a partial update. */
#include "sv_local.h"
#include "../common/manifest.h"
#include "../common/cmd.h"
#include "../common/cvar.h"
#include "../common/fs.h"
#include "../common/digest.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define F sv.vm->fofs
#define G sv.vm->gofs

serverstatic_t svs;

static cvar_t *sv_playerslots, *sv_maxclients_alias;
static cvar_t *sv_maxclients, *sv_timeout, *sv_unlag, *sv_maxunlag, *sv_minupdaterate, *sv_maxupdaterate;
static cvar_t *sv_port, *hostname, *sv_maxrate, *sv_chatfilter, *sv_maxseats;

/* the buffers QC's Write* builtins target */
static strbuf_t msg_entity_buf; /* MSG_ENTITY, inside SendEntity */
static strbuf_t msg_multicast;  /* MSG_MULTICAST, until multicast() */
static strbuf_t msg_broadcast;  /* MSG_BROADCAST, unreliable to everyone this frame */
static strbuf_t msg_init;       /* MSG_INIT, sent to every client at signon */

/* input_* globals, looked up once per map */
static struct {
	int sequence, timelength, angles, movevalues, buttons, impulse, servertime, clienttime, weapon;
	int cursor_screen, cursor_start, cursor_end, cursor_ent, lightlevel;
	int servercommandframe;
} IG;

/* --- helpers ----------------------------------------------------------- */

client_t *SV_ClientForEdict(int e)
{
	if (e < 1 || e > svs.maxclients)
		return NULL;
	return &svs.clients[e - 1];
}

static int client_slot(const client_t *c) { return (int)(c - svs.clients); }

/* --- split screen seats --------------------------------------------------- */

static bool is_seat(const client_t *c) { return c->parent != 0; }
/* the client that owns the connection c's messages travel on */
static client_t *conn_of(client_t *c) { return c->parent ? &svs.clients[c->parent - 1] : c; }
/* a connection that gets one copy of what goes to everyone: not a bot, not
 * a seat (its connection gets it already) */
static bool gets_broadcasts(const client_t *c) { return !c->bot && !c->parent; }

/* the seat of connection 'conn' numbered n, or NULL */
static client_t *seat_client(client_t *conn, int n)
{
	if (n == 0)
		return conn;
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *o = &svs.clients[i];
		if (o->state != CS_FREE && o->parent == client_slot(conn) + 1 && o->seat == n)
			return o;
	}
	return NULL;
}

/* conn and its seats in seat order; returns how many */
static int connection_seats(client_t *conn, client_t *out[SV_MAX_SEATS])
{
	int n = 0;
	for (int k = 0; k < SV_MAX_SEATS; k++) {
		client_t *s = seat_client(conn, k);
		if (s)
			out[n++] = s;
	}
	return n;
}

/* a reliable message for seat c, through its connection, behind svc_seat */
static void seat_reliable(client_t *c, const void *data, size_t len)
{
	client_t *conn = conn_of(c);
	uint8_t *tmp;
	if (conn->state == CS_FREE)
		return;
	SV_MVDReliable(c, data, len); /* a recording sees each seat as a player */
	tmp = Mem_Alloc(len + 2);
	tmp[0] = svc_seat;
	tmp[1] = (uint8_t)c->seat;
	memcpy(tmp + 2, data, len);
	Netchan_WriteReliable(&conn->chan, tmp, len + 2);
	Mem_Free(tmp);
}

static void sb_write(strbuf_t *sb, const msg_t *m) { SB_Append(sb, (const char *)m->data, m->cursize); }

/* while set, reliable messages go here (each as uint32 length + bytes)
 * instead of to the client: SV_CaptureSignon */
static strbuf_t *capture;

/* flushes QC-written reliable bytes ahead of any engine reliable message */
static void flush_qcrel(client_t *c)
{
	uint8_t hdr[8];
	msg_t m;
	if (!c->qcrel.len || c->bot)
		goto done;
	MSG_Init(&m, hdr, sizeof(hdr));
	MSG_WriteByte(&m, svc_qcmessage);
	MSG_WriteVarUInt(&m, (uint32_t)c->qcrel.len);
	{
		uint8_t *tmp = Mem_Alloc(m.cursize + c->qcrel.len);
		memcpy(tmp, m.data, m.cursize);
		memcpy(tmp + m.cursize, c->qcrel.data, c->qcrel.len);
		if (is_seat(c))
			seat_reliable(c, tmp, m.cursize + c->qcrel.len);
		else {
			SV_MVDReliable(c, tmp, m.cursize + c->qcrel.len);
			Netchan_WriteReliable(&c->chan, tmp, m.cursize + c->qcrel.len);
		}
		Mem_Free(tmp);
	}
done:
	c->qcrel.len = 0;
}

static void client_reliable(client_t *c, const msg_t *m)
{
	if (capture) {
		uint32_t n = (uint32_t)m->cursize;
		SB_Append(capture, (const char *)&n, sizeof(n));
		SB_Append(capture, (const char *)m->data, m->cursize);
		return;
	}
	if (c->state == CS_FREE || c->bot)
		return;
	flush_qcrel(c);
	if (is_seat(c)) {
		seat_reliable(c, m->data, m->cursize);
		return;
	}
	SV_MVDReliable(c, m->data, m->cursize);
	Netchan_WriteReliable(&c->chan, m->data, m->cursize);
}

void SV_ClientReliableMsg(client_t *c, const msg_t *m) { client_reliable(c, m); }

static void broadcast_reliable(const msg_t *m, bool spawned_only)
{
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state == CS_FREE || (spawned_only && c->state != CS_SPAWNED) || is_seat(c))
			continue;
		client_reliable(c, m);
	}
}

/* a message with a small scratch buffer */
#define LOCALMSG(name, size)                                                                                           \
	uint8_t name##_buf[size];                                                                                          \
	msg_t name;                                                                                                        \
	MSG_Init(&name, name##_buf, sizeof(name##_buf))

static void client_print(client_t *c, int level, const char *text)
{
	LOCALMSG(m, 4096);
	MSG_WriteByte(&m, svc_print);
	MSG_WriteByte(&m, level);
	MSG_WriteString(&m, text);
	if (sv_chat_only && c != sv_chat_only)
		return;
	if (c->link) /* a DS: the link's EVENT carries it */
		SV_LinkPrint(c, level, text);
	if (c->bot)
		return;
	client_reliable(c, &m);
}

/* The server's own copy of a print that also goes to every player. On a
 * listen server the host's loopback client prints what it is sent into this
 * same console, so while that client is in the game and will get it the
 * server copy goes only to stdout and the console log, not the console
 * itself: the host sees each line once in the console, as on FTE, and the
 * terminal and log keep every line even when the client game doesn't print
 * it. A dedicated server always prints it. */
static void server_echo(const char *text)
{
	if (!sv_dedicated)
		for (int i = 0; i < svs.maxclients; i++) {
			const client_t *c = &svs.clients[i];
			if (c->state == CS_SPAWNED && !c->bot && !is_seat(c) && c->chan.remote.type == NA_LOOPBACK &&
			    (!sv_chat_only || c == sv_chat_only)) {
				Con_PrintOutside(text);
				return;
			}
		}
	Con_Print(text);
}

void SV_ClientPrint(client_t *c, int level, const char *text) { client_print(c, level, text); }

void SV_ClientReliable(client_t *c, const void *data, size_t len)
{
	msg_t m;
	MSG_Init(&m, (uint8_t *)data, len);
	m.cursize = len;
	client_reliable(c, &m);
}

void SV_StuffText(client_t *c, const char *text)
{
	LOCALMSG(m, 4200);
	if (!c || c->state == CS_FREE || c->bot)
		return;
	MSG_WriteByte(&m, svc_stufftext);
	MSG_WriteString(&m, text);
	client_reliable(c, &m);
}

void SV_BroadcastPrint(int level, const char *text)
{
	for (int i = 0; i < svs.maxclients; i++)
		if (svs.clients[i].state == CS_SPAWNED && !is_seat(&svs.clients[i]))
			client_print(&svs.clients[i], level, text);
	server_echo(text);
}

void SV_SetPaused(bool paused)
{
	LOCALMSG(m, 4);
	sv.paused = paused;
	MSG_WriteByte(&m, svc_setpause);
	MSG_WriteByte(&m, sv.paused);
	broadcast_reliable(&m, true);
}

void SV_BroadcastPrecache(int kind, int index, const char *name)
{
	LOCALMSG(m, 512);
	MSG_WriteByte(&m, svc_precache);
	MSG_WriteByte(&m, kind);
	MSG_WriteVarUInt(&m, (uint32_t)index);
	MSG_WriteString(&m, name);
	broadcast_reliable(&m, false);
}

void SV_BroadcastLightstyle(int index, const char *style)
{
	LOCALMSG(m, 512);
	MSG_WriteByte(&m, svc_lightstyle);
	MSG_WriteByte(&m, index);
	MSG_WriteString(&m, style);
	broadcast_reliable(&m, false);
}

void SV_BroadcastReliable(const msg_t *m) { broadcast_reliable(m, false); }

void SV_BroadcastServerinfo(const char *key, const char *value)
{
	LOCALMSG(m, 2048);
	MSG_WriteByte(&m, svc_serverinfo);
	MSG_WriteString(&m, key);
	MSG_WriteString(&m, value);
	broadcast_reliable(&m, false);
}

/* an empty key sends the whole info string, without its private keys */
static void broadcast_playerinfo(client_t *c, const char *key, const char *value)
{
	char pub[2048];
	LOCALMSG(m, 4096);
	if (key[0] == '_')
		return;
	if (!key[0])
		value = SV_InfoPublic(value, pub, sizeof(pub));
	MSG_WriteByte(&m, svc_playerinfo);
	MSG_WriteByte(&m, client_slot(c));
	MSG_WriteString(&m, key);
	MSG_WriteString(&m, value);
	broadcast_reliable(&m, false);
}

client_t *sv_chat_only;

static void set_playerkey(client_t *c, const char *key, const char *value, bool broadcast)
{
	char old[1024];
	SV_InfoGet(c->userinfo, key, old, sizeof(old));
	if (!strcmp(old, value))
		return;
	SV_InfoSet(c->userinfo, sizeof(c->userinfo), key, value);
	if (!strcmp(key, "name")) {
		Str_Copy(c->name, value, sizeof(c->name));
		/* the game reads names from .netname: keep it in step with every
		 * rename, the game's own (forceinfokey, as bots get their profile
		 * names) as well as the player's, as FTE does */
		if (sv.vm && c->edict > 0 && F.netname >= 0)
			QC_EdictFields(sv.vm, c->edict)[F.netname].i = QC_NewString(sv.vm, c->name);
		SV_AdminRenamed(c, old);
	}
	if (broadcast)
		broadcast_playerinfo(c, key, value);
}

void SV_SetPlayerKey(client_t *c, const char *key, const char *value, bool broadcast) { set_playerkey(c, key, value, broadcast); }

/* A rename the player asked for (setinfo or the name command) is announced to
 * everyone once they are in the game, as on FTE. Renames by the game itself
 * (forceinfokey) are not, and are never refused. As on FTE, a player who
 * already has a name may not change it while muted (a stealthmuted one isn't
 * told), and a seventh rename within five seconds of the first is refused
 * and mutes them for five minutes for name spam. */
static void player_rename(client_t *c, const char *name)
{
	char old[64];
	if (c->name[0] && strcmp(name, c->name)) {
		int p = SV_Penalties(c);
		double now = Sys_Seconds();
		if (p & (PEN_MUTE | PEN_STEALTH)) {
			if (!(p & PEN_STEALTH))
				client_print(c, 2, "Muted players may not change their names\n");
			return;
		}
		if (!sv.paused) {
			if (!c->rename_since || now - c->rename_since > 5) {
				c->rename_since = now;
				c->rename_count = 0;
			} else if (c->rename_count++ > 4) {
				SV_AdminAddPenalty(c, PEN_KIND_MUTE, 5, "Muted for name spam");
				return;
			}
		}
	}
	Str_Copy(old, c->name, sizeof(old));
	set_playerkey(c, "name", name, true);
	if (old[0] && strcmp(old, c->name) && c->state == CS_SPAWNED && !c->spectator)
		SV_BroadcastPrint(2, va("%s changed their name to %s\n", old, c->name));
}

/* --- entity send state ------------------------------------------------- */

static void reset_entity_state(client_t *c)
{
	int n = sv.vm ? sv.vm->max_edicts : 0;
	if (c->estate_count != n) {
		Mem_Free(c->pending);
		Mem_Free(c->estate);
		c->pending = n ? Mem_Alloc(sizeof(uint32_t) * (size_t)n) : NULL;
		c->estate = n ? Mem_Alloc((size_t)n) : NULL;
		c->estate_count = n;
	} else if (n) {
		memset(c->pending, 0, sizeof(uint32_t) * (size_t)n);
		memset(c->estate, 0, (size_t)n);
	}
	for (int i = 0; i < SNAP_HISTORY; i++)
		c->snaps[i].num = 0;
	c->ent_rotor = 0;
}

static void free_client_state(client_t *c)
{
	Mem_Free(c->pending);
	Mem_Free(c->estate);
	c->pending = NULL;
	c->estate = NULL;
	c->estate_count = 0;
	for (int i = 0; i < SNAP_HISTORY; i++) {
		Mem_Free(c->snaps[i].recs);
		c->snaps[i].recs = NULL;
		c->snaps[i].num = c->snaps[i].cap = 0;
	}
	SB_Free(&c->qcrel);
	SB_Free(&c->datagram);
	SB_Free(&c->voicegram);
	memset(c->vignore, 0, sizeof(c->vignore));
	Blob_Clear(c->blobs);
	SV_ResetStats(c);
	SV_FreeTransfers(c);
}

static void write_blob(msg_t *m, int slot, const infoblob_t *b)
{
	MSG_WriteByte(m, svc_playerblob);
	MSG_WriteByte(m, slot);
	MSG_WriteString(m, b->key);
	MSG_WriteVarUInt(m, (uint32_t)b->len);
	MSG_WriteData(m, b->data, (size_t)b->len);
}

/* a client's binary info key; keys starting with _ stay on the server */
static void parse_userblob(client_t *c, msg_t *m)
{
	char key[64];
	uint32_t len;
	const infoblob_t *b;
	msg_t out;
	Str_Copy(key, MSG_ReadString(m), sizeof(key));
	len = MSG_ReadVarUInt(m);
	if (len > MAX_INFOBLOB_SIZE || m->readpos + len > m->cursize) {
		m->badread = true;
		return;
	}
	Blob_Set(c->blobs, key, m->data + m->readpos, (int)len);
	m->readpos += len;
	if (!key[0] || key[0] == '_' || !(b = Blob_Get(c->blobs, key)))
		return;
	MSG_Init(&out, Mem_Alloc(len + 128), len + 128);
	write_blob(&out, client_slot(c), b);
	for (int i = 0; i < svs.maxclients; i++)
		if (svs.clients[i].state >= CS_CONNECTED && !svs.clients[i].bot)
			client_reliable(&svs.clients[i], &out);
	Mem_Free(out.data);
}

static void snap_add(snaprec_t *s, uint32_t ent, uint32_t flags, bool remove, bool create)
{
	if (s->num == s->cap) {
		s->cap = s->cap ? s->cap * 2 : 64;
		s->recs = Mem_Realloc(s->recs, sizeof(sentrec_t) * (size_t)s->cap);
	}
	s->recs[s->num].ent = ent;
	s->recs[s->num].flags = flags;
	s->recs[s->num].remove = remove;
	s->recs[s->num].create = create;
	s->num++;
}

/* what the client's acks say about our earlier packets; 'ch' is the netchan
 * they came on, which for a seat is its connection's */
static void process_seat_acks(client_t *c, const netchan_t *ch)
{
	for (int i = 0; i < ch->numacked; i++) {
		snaprec_t *s = &c->snaps[ch->acked[i] % SNAP_HISTORY];
		if (s->seq != ch->acked[i])
			continue;
		for (int r = 0; r < s->num; r++) {
			sentrec_t *rec = &s->recs[r];
			if (rec->ent >= (uint32_t)c->estate_count)
				continue;
			if (rec->create && (c->estate[rec->ent] & ES_KNOWN))
				c->estate[rec->ent] |= ES_CONFIRMED;
		}
		s->num = 0;
	}
	for (int i = 0; i < ch->numlost; i++) {
		snaprec_t *s = &c->snaps[ch->lost[i] % SNAP_HISTORY];
		if (s->seq != ch->lost[i])
			continue;
		for (int r = 0; r < s->num; r++) {
			sentrec_t *rec = &s->recs[r];
			uint8_t *st;
			if (rec->ent >= (uint32_t)c->estate_count)
				continue;
			st = &c->estate[rec->ent];
			if (rec->remove) {
				if (!(*st & ES_KNOWN))
					*st |= ES_NEEDREMOVE;
			} else if (*st & ES_KNOWN)
				c->pending[rec->ent] |= rec->flags;
		}
		s->num = 0;
	}
}

static void process_acks(client_t *c)
{
	client_t *seats[SV_MAX_SEATS];
	int n = connection_seats(c, seats);
	for (int k = 0; k < n; k++)
		process_seat_acks(seats[k], &c->chan);
	c->chan.numacked = c->chan.numlost = 0;
}

/* moves every entity's SendFlags into each client's pending bits */
static void collect_sendflags(void)
{
	qcvm_t *vm = sv.vm;
	if (F.sendflags < 0)
		return;
	for (int e = 0; e < vm->num_edicts; e++) {
		uint32_t fl;
		if (vm->edicts[e].free)
			continue;
		fl = (uint32_t)QC_EFloat(vm, e, F.sendflags);
		if (!fl)
			continue;
		for (int i = 0; i < svs.maxclients; i++) {
			client_t *c = &svs.clients[i];
			if (c->state == CS_SPAWNED && !c->bot && e < c->estate_count)
				c->pending[e] |= fl;
		}
		SV_MVDPendingFlags(e, fl);
		QC_SetEFloat(vm, e, F.sendflags, 0);
	}
}

/* Calls ent.SendEntity(client, flags). Returns false if the entity chose not
 * to be sent; otherwise msg_entity_buf holds its bytes. */
static bool call_sendentity(int e, int client_edict, uint32_t flags)
{
	qcvm_t *vm = sv.vm;
	func_t f = QC_EInt(vm, e, F.sendentity);
	int oldself = QC_GInt(vm, G.self);
	bool ok;
	msg_entity_buf.len = 0;
	if (!f)
		return false;
	QC_SetGInt(vm, G.self, e);
	vm->globals[OFS_PARM(0)].i = client_edict;
	vm->globals[OFS_PARM(1)].f = (float)flags;
	vm->argc = 2;
	ok = QC_Execute(vm, f) && vm->globals[OFS_RETURN].f != 0;
	QC_SetGInt(vm, G.self, oldself);
	return ok;
}

/* Split screen: the seats of the connection being written, so that each
 * entity goes in only one seat's section of a packet. Nuclide's player sends
 * its owner fields nobody else gets, and the client game decides once, as an
 * entity is created, whether it is the local player; so a seat's own player
 * and what it owns always go in that seat's section, and anything else stays
 * in the section of the first seat that took it. */
static client_t *snap_seats[SV_MAX_SEATS];
static int snap_numseats;

static bool claimed_by_other_seat(const client_t *c, int e)
{
	qcvm_t *vm = sv.vm;
	int owner = F.owner >= 0 ? QC_EInt(vm, e, F.owner) : 0;
	if (e == c->edict || (owner && owner == c->edict))
		return false;
	for (int k = 0; k < snap_numseats; k++) {
		const client_t *o = snap_seats[k];
		if (o == c)
			continue;
		if (e == o->edict || (owner && owner == o->edict))
			return true;
		if (e < o->estate_count && (o->estate[e] & ES_KNOWN))
			return true;
	}
	return false;
}

/* Writes entity e's update, if it has one. Returns false when it doesn't
 * fit in 'budget' bytes. Calling it again in the same packet writes
 * nothing, since the first call cleared what was pending. */
static bool write_entity(client_t *c, msg_t *m, size_t budget, snaprec_t *rec, int e)
{
	qcvm_t *vm = sv.vm;
	uint8_t *st = &c->estate[e];
	bool alive = !vm->edicts[e].free && F.sendentity >= 0 && QC_EInt(vm, e, F.sendentity);
	size_t before = m->cursize;
	if (alive && snap_numseats > 1 && claimed_by_other_seat(c, e))
		alive = false; /* another seat of this connection has it */
	uint32_t flags = c->pending[e];
	bool create;

	if (!alive) {
		if ((*st & ES_KNOWN) || (*st & ES_NEEDREMOVE)) {
			if (m->cursize + 6 > budget)
				return false;
			MSG_WriteVarUInt(m, ((uint32_t)(e + 1) << 1) | 1);
			snap_add(rec, (uint32_t)e, 0, true, false);
			*st = 0;
			c->pending[e] = 0;
		}
		return true;
	}

	create = !(*st & ES_KNOWN);
	if (create || !(*st & ES_CONFIRMED))
		flags = flags || create ? SENDFLAGS_ALL : 0;
	if (!flags)
		return true;
	if (!call_sendentity(e, c->edict, flags)) {
		/* hidden from this client: remove it if it was known */
		if (*st & ES_KNOWN) {
			MSG_WriteVarUInt(m, ((uint32_t)(e + 1) << 1) | 1);
			snap_add(rec, (uint32_t)e, 0, true, false);
		}
		*st = 0;
		c->pending[e] = 0;
		return true;
	}
	if (m->cursize + msg_entity_buf.len + 10 > budget) {
		m->cursize = before;
		return false;
	}
	MSG_WriteVarUInt(m, (uint32_t)(e + 1) << 1);
	MSG_WriteVarUInt(m, (uint32_t)msg_entity_buf.len);
	MSG_WriteData(m, msg_entity_buf.data, msg_entity_buf.len);
	snap_add(rec, (uint32_t)e, flags, false, create);
	*st = (uint8_t)((*st | ES_KNOWN) & ~ES_NEEDREMOVE);
	c->pending[e] = 0;
	return true;
}

/* Writes as many entity updates as fit in 'budget' bytes. The client's own
 * entity and the ones it owns (its weapons, its projectiles) go first, then
 * the rest in turn, starting where the last full packet stopped. Without
 * that, a player joining a map with thousands of entities waited for every
 * one of them before their own weapons arrived. */
static void write_entities(client_t *c, msg_t *m, size_t budget, snaprec_t *rec)
{
	qcvm_t *vm = sv.vm;
	int n = vm->num_edicts;
	uint32_t start = c->ent_rotor % (uint32_t)BW_MAX(n, 1);
	bool full = false;

	if (c->edict > 0 && c->edict < n)
		full = !write_entity(c, m, budget, rec, c->edict);
	for (int e = 1; e < n && !full; e++)
		if (!vm->edicts[e].free && QC_EInt(vm, e, F.owner) == c->edict)
			full = !write_entity(c, m, budget, rec, e);

	for (int k = 0; k < n && !full; k++) {
		int e = (int)((start + (uint32_t)k) % (uint32_t)n);
		if (!write_entity(c, m, budget, rec, e)) {
			full = true;
			c->ent_rotor = (uint32_t)e; /* start here next time */
		}
	}
	if (!full)
		c->ent_rotor = 0;
	MSG_WriteVarUInt(m, 0);
}

/* one seat's entity section of a packet, up to 'limit' bytes into it */
static void write_section(client_t *c, msg_t *m, size_t limit, uint32_t seq)
{
	snaprec_t *rec = &c->snaps[seq % SNAP_HISTORY];
	rec->seq = seq;
	rec->num = 0;
	if (c->state != CS_SPAWNED)
		return;
	MSG_WriteByte(m, svc_snapshot);
	MSG_WriteLong(m, sv.frames);
	MSG_WriteDouble(m, sv.time);
	MSG_WriteLong(m, (int32_t)c->lastcmd);
	write_entities(c, m, limit, rec);
}

/* a seat's unreliable extras, if they fit in what is left before 'limit' */
static void write_datagram(client_t *c, msg_t *m, size_t limit)
{
	if (!c->datagram.len)
		return;
	if (m->cursize + c->datagram.len + 32 <= limit) {
		MSG_WriteData(m, c->datagram.data, c->datagram.len);
		c->datagram.len = 0;
	} else if (c->datagram.len > NET_MAX_PACKET - 48 - 32) {
		Con_DPrintf("dropped %d bytes of unreliable messages for %s\n", (int)c->datagram.len, c->name);
		c->datagram.len = 0;
	}
}

static void send_snapshot(client_t *c)
{
	uint8_t buf[NET_MAX_PACKET];
	msg_t m;
	uint32_t seq = c->chan.outseq + 1; /* the sequence Netchan_Transmit will use */
	size_t budget = NET_MAX_PACKET - 48;
	int n;
	/* leave room for the reliable fragments this packet will carry; ones
	 * in flight and not yet due for a resend take none */
	budget -= Netchan_ReliableBytesDue(&c->chan);

	MSG_Init(&m, buf, sizeof(buf));
	m.allowoverflow = true;
	/* unreliable extras (sounds, HUD text) go first and the entities get
	 * what is left, since a missed entity change is sent again anyway. When
	 * a reliable fragment leaves too little room they wait for the next
	 * packet; only a backlog that no packet could carry is dropped. */
	{
		size_t before = m.cursize;
		write_datagram(c, &m, budget);
		SV_MVDSnapshot(c, m.data + before, m.cursize - before);
	}
	if (c->voicegram.len && m.cursize + c->voicegram.len < budget * 3 / 4)
		MSG_WriteData(&m, c->voicegram.data, c->voicegram.len);
	c->voicegram.len = 0;

	/* the connection's own section, then each seat's behind svc_seat, the
	 * room shared out evenly (what one leaves goes to the next) */
	n = connection_seats(c, snap_seats);
	snap_numseats = n;
	for (int k = 0; k < n; k++) {
		client_t *s = snap_seats[k];
		size_t share = m.cursize < budget ? (budget - m.cursize) / (size_t)(n - k) : 0;
		if (k) {
			MSG_WriteByte(&m, svc_seat);
			MSG_WriteByte(&m, s->seat);
			{
				size_t before = m.cursize;
				write_datagram(s, &m, m.cursize + share / 4);
				SV_MVDSnapshot(s, m.data + before, m.cursize - before);
			}
		}
		write_section(s, &m, m.cursize + share, seq);
	}
	snap_numseats = 0;
	if (m.overflowed) {
		Con_DPrintf("snapshot for %s overflowed\n", c->name);
		m.cursize = 0;
		for (int k = 0; k < n; k++)
			snap_seats[k]->snaps[seq % SNAP_HISTORY].num = 0;
	}
	Netchan_Transmit(&c->chan, m.data, m.cursize);
}

/* A recording's own copy of what 'real' sees: everything in one message,
 * and nothing is ever lost, so whatever was sent counts as confirmed. */
void SV_ShadowSnapshot(const client_t *real, client_t *shadow, msg_t *m)
{
	snaprec_t *rec = &shadow->snaps[0];
	if (!sv.vm)
		return;
	if (shadow->estate_count != sv.vm->max_edicts)
		reset_entity_state(shadow);
	shadow->edict = real->edict;
	rec->num = 0;
	MSG_WriteByte(m, svc_snapshot);
	MSG_WriteLong(m, sv.frames);
	MSG_WriteDouble(m, sv.time);
	MSG_WriteLong(m, (int32_t)real->lastcmd);
	write_entities(shadow, m, m->maxsize - 16, rec);
	for (int e = 0; e < shadow->estate_count; e++)
		if (shadow->estate[e] & ES_KNOWN)
			shadow->estate[e] |= ES_CONFIRMED;
}

void SV_ShadowReset(client_t *shadow) { reset_entity_state(shadow); }
void SV_ShadowFree(client_t *shadow) { free_client_state(shadow); }

static void send_serverdata(client_t *c);

/* svc_seatinfo to connection 'conn': seat n is player slot s, or gone (NULL) */
static void send_seatinfo(client_t *conn, int n, client_t *s)
{
	LOCALMSG(p, 16);
	MSG_WriteByte(&p, svc_seatinfo);
	MSG_WriteByte(&p, n);
	MSG_WriteByte(&p, s ? client_slot(s) : 255);
	MSG_WriteVarUInt(&p, s ? (uint32_t)s->edict : 0);
	client_reliable(conn, &p);
}

/* the signon a client would get now, from serverdata to signon 1 */
void SV_CaptureSignon(client_t *c, strbuf_t *out)
{
	clientstate_t st = c->state;
	int sc = c->spawncount;
	capture = out;
	send_serverdata(c);
	capture = NULL;
	c->state = st;
	c->spawncount = sc;
}

/* --- signon ------------------------------------------------------------ */

static void send_serverdata(client_t *c)
{
	msg_t m;
	uint8_t *big;
	size_t cssize = 0;
	char *cs = FS_LoadFile("csprogs.dat", &cssize);
	uint16_t crc = cs ? Digest_CRC16(cs, cssize) : 0;
	Mem_Free(cs);

	big = Mem_Alloc(65536);
	MSG_Init(&m, big, 65536);
	MSG_WriteByte(&m, svc_serverdata);
	MSG_WriteVarUInt(&m, PROTOCOL_VERSION);
	MSG_WriteLong(&m, svs.spawncount);
	MSG_WriteFloat(&m, 1.0f / sv.frametime);
	MSG_WriteByte(&m, svs.maxclients);
	MSG_WriteByte(&m, client_slot(c));
	MSG_WriteVarUInt(&m, (uint32_t)c->edict);
	MSG_WriteString(&m, sv.mapname);
	MSG_WriteString(&m, sv.worldpath);
	MSG_WriteString(&m, cs ? "csprogs.dat" : "");
	MSG_WriteShort(&m, crc);
	MSG_WriteLong(&m, (int32_t)cssize);
	MSG_WriteString(&m, sv.serverinfo);
	client_reliable(c, &m);
	Mem_Free(big);
	/* the client keeps its seats over a map change, so say again who they are */
	for (int k = 1; k < SV_MAX_SEATS; k++) {
		client_t *s = seat_client(c, k);
		if (s)
			send_seatinfo(c, k, s);
	}

	{
		LOCALMSG(p, 600);
		for (int i = 1; i < sv.nummodels; i++) {
			MSG_Clear(&p);
			MSG_WriteByte(&p, svc_precache);
			MSG_WriteByte(&p, PRECACHE_MODEL);
			MSG_WriteVarUInt(&p, (uint32_t)i);
			MSG_WriteString(&p, sv.models[i]);
			client_reliable(c, &p);
		}
		for (int i = 1; i < sv.numsounds; i++) {
			MSG_Clear(&p);
			MSG_WriteByte(&p, svc_precache);
			MSG_WriteByte(&p, PRECACHE_SOUND);
			MSG_WriteVarUInt(&p, (uint32_t)i);
			MSG_WriteString(&p, sv.sounds[i]);
			client_reliable(c, &p);
		}
		for (int i = 0; i < sv.numparticles; i++) {
			MSG_Clear(&p);
			MSG_WriteByte(&p, svc_precache);
			MSG_WriteByte(&p, PRECACHE_PARTICLE);
			MSG_WriteVarUInt(&p, (uint32_t)i + 1);
			MSG_WriteString(&p, sv.particles[i]);
			client_reliable(c, &p);
		}
		for (int i = 0; i < SV_MAX_LIGHTSTYLES; i++) {
			if (!sv.lightstyles[i])
				continue;
			MSG_Clear(&p);
			MSG_WriteByte(&p, svc_lightstyle);
			MSG_WriteByte(&p, i);
			MSG_WriteString(&p, sv.lightstyles[i]);
			client_reliable(c, &p);
		}
	}
	/* everyone's player info, as whole info strings (empty key) */
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *o = &svs.clients[i];
		char pub[2048];
		LOCALMSG(p, 2200);
		if (o->state == CS_FREE)
			continue;
		MSG_WriteByte(&p, svc_playerinfo);
		MSG_WriteByte(&p, i);
		MSG_WriteString(&p, "");
		MSG_WriteString(&p, SV_InfoPublic(o->userinfo, pub, sizeof(pub)));
		client_reliable(c, &p);
		for (int k = 0; k < MAX_INFOBLOBS; k++) {
			const infoblob_t *b = &o->blobs[k];
			msg_t bm;
			if (!b->key[0] || b->key[0] == '_')
				continue;
			MSG_Init(&bm, Mem_Alloc((size_t)b->len + 128), (size_t)b->len + 128);
			write_blob(&bm, i, b);
			client_reliable(c, &bm);
			Mem_Free(bm.data);
		}
	}
	SV_VoxelSignon(c);
	if (svs.signonlen) {
		MSG_Init(&m, Mem_Alloc(svs.signonlen + 16), svs.signonlen + 16);
		MSG_WriteByte(&m, svc_qcmessage);
		MSG_WriteVarUInt(&m, (uint32_t)svs.signonlen);
		MSG_WriteData(&m, svs.signon, svs.signonlen);
		client_reliable(c, &m);
		Mem_Free(m.data);
	}
	{
		LOCALMSG(p, 8);
		MSG_WriteByte(&p, svc_signon);
		MSG_WriteByte(&p, 1);
		client_reliable(c, &p);
	}
	c->spawncount = svs.spawncount;
	c->state = CS_CONNECTED;
	if (!capture)
		SV_ResetStats(c); /* the client forgets them with the new map */
}

static void copy_parms_to_globals(client_t *c)
{
	for (int i = 0; i < MAX_SPAWN_PARMS; i++) {
		char name[16];
		snprintf(name, sizeof(name), "parm%d", i + 1);
		QC_SetGFloat(sv.vm, QC_GlobalOfs(sv.vm, name), c->spawn_parms[i]);
	}
}

static void copy_globals_to_parms(client_t *c)
{
	for (int i = 0; i < MAX_SPAWN_PARMS; i++) {
		char name[16];
		snprintf(name, sizeof(name), "parm%d", i + 1);
		c->spawn_parms[i] = QC_GFloat(sv.vm, QC_GlobalOfs(sv.vm, name));
	}
	c->have_parms = true;
}

static void prepare_client_edict(client_t *c)
{
	qcvm_t *vm = sv.vm;
	QC_ClearEdict(vm, c->edict);
	QC_SetEFloat(vm, c->edict, F.dimension_solid, 255);
	QC_SetEFloat(vm, c->edict, F.dimension_hit, 255);
	if (F.netname >= 0)
		QC_EdictFields(vm, c->edict)[F.netname].i = QC_NewString(vm, c->name);
	QC_SetEFloat(vm, c->edict, F.flags, FL_CLIENT);
}

#define BOT_RESPAWN_DELAY 0.5

/* The game's player callbacks live in the main progs. A client can join or
 * leave while an addon progs is running (a rules progs adding or dropping a
 * bot), so look them up there rather than in whichever progs is current. */
static func_t main_func(qcvm_t *vm, const char *name) { return QC_FindFunctionIn(vm, 0, name); }

static void run_main(qcvm_t *vm, const char *name)
{
	func_t f = main_func(vm, name);
	if (f)
		QC_Execute(vm, f);
}

static void spawn_client(client_t *c)
{
	qcvm_t *vm = sv.vm;
	reset_entity_state(c);
	if (!c->bot)
		SV_MVDClientSpawning(c);
	c->lastcmd = 0;
	c->cmd_resync = true;
	memset(&c->lastucmd, 0, sizeof(c->lastucmd));
	c->cmd_budget = 0.25f;
	if (SV_SaveTakeRestored(c)) {
		/* a loaded game put the player's entity back as it was */
		c->state = CS_SPAWNED;
		SV_SaveClientSpawned(c);
		return;
	}
	prepare_client_edict(c);
	QC_SetGFloat(vm, G.time, (float)sv.time);
	QC_SetGInt(vm, G.self, c->edict);
	if (!c->have_parms) {
		run_main(vm, "SetNewParms");
		copy_globals_to_parms(c);
	}
	copy_parms_to_globals(c);
	QC_SetGInt(vm, G.self, c->edict);
	if (c->spectator && main_func(vm, "SpectatorConnect")) {
		/* a spectator gets SpectatorConnect in place of ClientConnect and
		 * PutClientInServer */
		run_main(vm, "SpectatorConnect");
	} else {
		run_main(vm, "ClientConnect");
		QC_SetGInt(vm, G.self, c->edict);
		run_main(vm, "PutClientInServer");
	}
	c->state = CS_SPAWNED;
	SV_SaveClientSpawned(c);
	if (!c->bot) {
		LOCALMSG(p, 8);
		MSG_WriteByte(&p, svc_signon);
		MSG_WriteByte(&p, 2);
		client_reliable(c, &p);
	}
	if (!c->bot)
		SV_GreetPins(c);
	Con_Printf("%s entered the game\n", c->name);
}

void SV_DropClient(client_t *c, const char *reason)
{
	qcvm_t *vm = sv.vm;
	if (c->state == CS_FREE)
		return;
	SV_LiveNoteDrop(c, reason);
	if (c->state == CS_SPAWNED && vm) {
		const char *fn = c->spectator && main_func(vm, "SpectatorConnect") ? "SpectatorDisconnect" : "ClientDisconnect";
		QC_SetGInt(vm, G.self, c->edict);
		run_main(vm, fn);
	}
	if (!is_seat(c)) {
		/* a connection's seats go with it */
		for (int i = 0; i < svs.maxclients; i++)
			if (svs.clients[i].state != CS_FREE && svs.clients[i].parent == client_slot(c) + 1)
				SV_DropClient(&svs.clients[i], reason);
	} else if (conn_of(c)->state != CS_FREE) {
		send_seatinfo(conn_of(c), c->seat, NULL);
	}
	if (!c->bot && !is_seat(c)) {
		/* tell the client a few times, it is unreliable */
		LOCALMSG(m, 256);
		MSG_WriteByte(&m, svc_disconnect);
		MSG_WriteString(&m, reason ? reason : "");
		for (int i = 0; i < 3; i++)
			Netchan_Transmit(&c->chan, m.data, m.cursize);
		Netchan_Free(&c->chan);
	}
	Con_Printf("%s disconnected%s%s\n", c->name[0] ? c->name : "client", reason ? ": " : "", reason ? reason : "");
	SV_AdminDisconnected(c);
	if (c->link)
		SV_LinkClientDropped(c, reason);
	if (vm && c->edict < vm->max_edicts) {
		QC_ClearEdict(vm, c->edict);
	}
	SV_MVDClientDropped(c);
	free_client_state(c);
	c->state = CS_FREE;
	c->bot = false;
	c->have_parms = false;
	c->parent = c->seat = 0;
	broadcast_playerinfo(c, "", "");
}

void SV_ClientsMapChanged(void)
{
	svs.spawncount++;
	msg_init.len = 0;
	svs.signon = NULL;
	svs.signonlen = 0;
	memset(&IG, -1, sizeof(IG));
	if (sv.vm) {
		IG.sequence = QC_GlobalOfs(sv.vm, "input_sequence");
		IG.timelength = QC_GlobalOfs(sv.vm, "input_timelength");
		IG.angles = QC_GlobalOfs(sv.vm, "input_angles");
		IG.movevalues = QC_GlobalOfs(sv.vm, "input_movevalues");
		IG.buttons = QC_GlobalOfs(sv.vm, "input_buttons");
		IG.impulse = QC_GlobalOfs(sv.vm, "input_impulse");
		IG.servertime = QC_GlobalOfs(sv.vm, "input_servertime");
		IG.clienttime = QC_GlobalOfs(sv.vm, "input_clienttime");
		IG.weapon = QC_GlobalOfs(sv.vm, "input_weapon");
		IG.cursor_screen = QC_GlobalOfs(sv.vm, "input_cursor_screen");
		IG.cursor_start = QC_GlobalOfs(sv.vm, "input_cursor_trace_start");
		IG.cursor_end = QC_GlobalOfs(sv.vm, "input_cursor_trace_endpos");
		IG.cursor_ent = QC_GlobalOfs(sv.vm, "input_cursor_entitynumber");
		IG.lightlevel = QC_GlobalOfs(sv.vm, "input_lightlevel");
		sv.vm->reserved_edicts = svs.maxclients;
		if (sv.vm->num_edicts <= svs.maxclients)
			sv.vm->num_edicts = svs.maxclients + 1;
	}
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state == CS_FREE)
			continue;
		if (c->bot) {
			/* not at once: the game sets up some of a new map in its first
			   frames (Nuclide gave a bot spawned here no size and no eye
			   height), and real clients come back later than this too */
			c->state = CS_CONNECTED;
			c->spawn_at = sv.time + BOT_RESPAWN_DELAY;
			continue;
		}
		reset_entity_state(c);
		if (is_seat(c)) {
			c->state = CS_CONNECTED; /* spawns when its connection says begin */
			continue;
		}
		send_serverdata(c);
	}
}

/* --- connectionless packets --------------------------------------------- */

static void cl_getchallenge(const netadr_t *from)
{
	int oldest = 0;
	for (int i = 0; i < 64; i++) {
		if (NET_CompareAdr(&svs.challenges[i].adr, from)) {
			NET_OutOfBandPrint(NS_SERVER, from, "challenge %d", svs.challenges[i].challenge);
			return;
		}
		if (svs.challenges[i].time < svs.challenges[oldest].time)
			oldest = i;
	}
	svs.challenges[oldest].adr = *from;
	svs.challenges[oldest].challenge = (rand() << 16) ^ rand();
	svs.challenges[oldest].time = host_time;
	NET_OutOfBandPrint(NS_SERVER, from, "challenge %d", svs.challenges[oldest].challenge);
}

static void cl_connect(const netadr_t *from, int argc, const char **argv)
{
	bool spectator = false;
	int proto, qport, challenge;
	client_t *c = NULL;
	if (argc < 5) {
		NET_OutOfBandPrint(NS_SERVER, from, "reject bad connect request");
		return;
	}
	proto = atoi(argv[1]);
	qport = atoi(argv[2]);
	challenge = atoi(argv[3]);
	if (proto != PROTOCOL_VERSION) {
		NET_OutOfBandPrint(NS_SERVER, from, "reject server uses protocol %d", PROTOCOL_VERSION);
		return;
	}
	if (from->type != NA_LOOPBACK) {
		bool ok = false;
		for (int i = 0; i < 64; i++)
			if (NET_CompareAdr(&svs.challenges[i].adr, from) && svs.challenges[i].challenge == challenge)
				ok = true;
		if (!ok) {
			NET_OutOfBandPrint(NS_SERVER, from, "reject bad challenge");
			return;
		}
	}
	if (!sv.active) {
		NET_OutOfBandPrint(NS_SERVER, from, "reject no map running");
		return;
	}
	{
		char why[96], pass[128];
		if (SV_CheckBanned(from, why, sizeof(why))) {
			NET_OutOfBandPrint(NS_SERVER, from, "reject %s", why);
			return;
		}
		/* QuakeWorld spectators: userinfo "spectator" is 1, or the
		 * spectator password. They're held to maxspectators and
		 * spectator_password instead of the players' password. */
		SV_InfoGet(argv[4], "spectator", pass, sizeof(pass));
		spectator = pass[0] && strcmp(pass, "0");
		if (spectator) {
			const char *sp = Cvar_String("spectator_password");
			int spectators = 0;
			for (int i = 0; i < svs.maxclients; i++) {
				const client_t *o = &svs.clients[i];
				/* a reconnect takes over its own slot, so it doesn't count */
				if (o->state != CS_FREE && !o->bot && NET_CompareBaseAdr(&o->chan.remote, from) && o->chan.qport == qport)
					continue;
				spectators += o->state != CS_FREE && o->spectator;
			}
			if (sp[0] && strcmp(sp, "none") && from->type != NA_LOOPBACK && strcmp(pass, sp)) {
				NET_OutOfBandPrint(NS_SERVER, from, "reject server needs a spectator password (setinfo spectator <password>)");
				return;
			}
			if (spectators >= Cvar_Value("maxspectators")) {
				NET_OutOfBandPrint(NS_SERVER, from, "reject server is full of spectators");
				return;
			}
		} else if (SV_JoinPassword()[0] && from->type != NA_LOOPBACK &&
		           strcmp(SV_InfoGet(argv[4], "password", pass, sizeof(pass)), SV_JoinPassword())) {
			/* a server password is matched against the "password" userinfo key */
			NET_OutOfBandPrint(NS_SERVER, from, "reject server needs a password (setinfo password ...)");
			return;
		}
		if (!SV_AdminCheckConnect(argv[4], why, sizeof(why))) {
			NET_OutOfBandPrint(NS_SERVER, from, "reject %s", why);
			return;
		}
	}
	/* a reconnect from the same address takes over its old slot */
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *o = &svs.clients[i];
		if (o->state != CS_FREE && !o->bot && NET_CompareBaseAdr(&o->chan.remote, from) && o->chan.qport == qport) {
			SV_DropClient(o, "reconnecting");
			c = o;
			break;
		}
	}
	for (int i = 0; !c && i < svs.maxclients; i++)
		if (svs.clients[i].state == CS_FREE)
			c = &svs.clients[i];
	/* a full server that a bot fills (a game's bot quota, such as Nuclide's
	 * bot_minClients, or a lobby's "fill") makes room: a bot leaves and the
	 * player takes its slot; the quota sees one player more and keeps the
	 * total. sv_botsyield 0 turns this off. */
	if (!c && Cvar_Value("sv_botsyield")) {
		for (int i = svs.maxclients - 1; !c && i >= 0; i--) {
			client_t *o = &svs.clients[i];
			if (o->state != CS_FREE && o->bot && !o->link) {
				SV_DropClient(o, "made room for a player");
				c = o;
			}
		}
	}
	if (!c) {
		NET_OutOfBandPrint(NS_SERVER, from, "reject server is full");
		return;
	}
	memset(c, 0, sizeof(*c));
	c->edict = client_slot(c) + 1;
	Netchan_Setup(&c->chan, NS_SERVER, from, qport, false);
	Str_Copy(c->userinfo, argv[4], sizeof(c->userinfo));
	c->spectator = spectator;
	/* the passwords stay off the userinfo other players are sent */
	SV_InfoSet(c->userinfo, sizeof(c->userinfo), "password", "");
	SV_InfoSet(c->userinfo, sizeof(c->userinfo), "spectator", "");
	if (spectator)
		SV_InfoSet(c->userinfo, sizeof(c->userinfo), "*spectator", "1");
	SV_InfoGet(c->userinfo, "name", c->name, sizeof(c->name));
	if (!c->name[0]) {
		Str_Copy(c->name, "player", sizeof(c->name));
		SV_InfoSet(c->userinfo, sizeof(c->userinfo), "name", c->name);
	}
	{
		char tmp[32];
		c->updaterate = (float)atof(SV_InfoGet(c->userinfo, "cl_updaterate", tmp, sizeof(tmp)));
		c->chan.rate = atoi(SV_InfoGet(c->userinfo, "rate", tmp, sizeof(tmp)));
		c->interp = (float)atof(SV_InfoGet(c->userinfo, "cl_interp", tmp, sizeof(tmp)));
	}
	if (sv_maxrate->ivalue > 0 && (c->chan.rate <= 0 || c->chan.rate > sv_maxrate->ivalue))
		c->chan.rate = sv_maxrate->ivalue;
	c->connect_time = host_time;
	c->state = CS_CONNECTED;
	NET_OutOfBandPrint(NS_SERVER, from, "accept %d", svs.spawncount);
	Con_Printf("%s connected from %s\n", c->name, NET_AdrToString(from));
	SV_AdminConnected(c);
	broadcast_playerinfo(c, "", c->userinfo);
	reset_entity_state(c);
	send_serverdata(c);
}

static void connectionless(const netadr_t *from, uint8_t *data, size_t len)
{
	cmd_tokens_t *t = Mem_Alloc(sizeof(*t));
	char *text = Mem_Alloc(len - 3);
	memcpy(text, data + 4, len - 4);
	Cmd_TokenizeInto(t, text);
	if (t->argc) {
		const char *c = t->argv[0];
		if (!strcmp(c, "getchallenge"))
			cl_getchallenge(from);
		else if (!strcmp(c, "connect"))
			cl_connect(from, t->argc, t->argv);
		else if (SV_MasterConnectionless(from, t->argc, t->argv))
			;
		else if (SV_CompatConnectionless(from, t->argc, t->argv))
			;
		else if (!strcmp(c, "rcon"))
			SV_HandleRcon(from, text);
	}
	Mem_Free(text);
	Mem_Free(t);
}

/* --- client messages ---------------------------------------------------- */

static void set_input_globals(const usercmd_t *u)
{
	qcvm_t *vm = sv.vm;
	QC_SetGFloat(vm, IG.sequence, (float)u->sequence);
	QC_SetGFloat(vm, IG.timelength, u->msec);
	QC_SetGVec(vm, IG.angles, u->angles);
	QC_SetGVec(vm, IG.movevalues, u->movevalues);
	QC_SetGFloat(vm, IG.buttons, (float)u->buttons);
	QC_SetGFloat(vm, IG.impulse, u->impulse);
	QC_SetGFloat(vm, IG.servertime, u->servertime_ms / 1000.0f);
	QC_SetGFloat(vm, IG.clienttime, (float)u->clienttime);
	if (IG.weapon >= 0) {
		vm->globals[IG.weapon].u = u->weapon;
		vm->globals[IG.weapon + 1].u = 0;
	}
	if (IG.cursor_screen >= 0) {
		float v[3] = {u->cursor_screen[0], u->cursor_screen[1], 0};
		QC_SetGVec(vm, IG.cursor_screen, v);
	}
	QC_SetGVec(vm, IG.cursor_start, u->cursor_start);
	QC_SetGVec(vm, IG.cursor_end, u->cursor_end);
	QC_SetGFloat(vm, IG.cursor_ent, (float)u->cursor_entity);
}

/* --- lag compensation (after Source's CLagCompensationManager) ---------- */

#define LAG_HISTORY 256
/* one player in one recorded frame: only the origin is rewound */
typedef struct {
	bool valid;
	float origin[3];
} lagent_t;
typedef struct {
	double time;
	lagent_t *ent; /* svs.maxclients entries in lag_ents */
} lagframe_t;
static lagframe_t lag_frames[LAG_HISTORY];
static lagent_t *lag_ents; /* LAG_HISTORY x lag_width, sized by the slots in use */
static int lag_width;
static int lag_head; /* next slot to write */

void SV_LagCompensationRecord(void)
{
	lagframe_t *f;
	int n = BW_MIN(svs.maxclients, 256);
	if (!sv_unlag->ivalue || svs.maxclients < 2)
		return;
	if (!lag_ents || lag_width != n) {
		/* the slot count changes only while nobody is connected, so the
		 * history recorded for the old count has nothing worth keeping */
		Mem_Free(lag_ents);
		lag_ents = Mem_Alloc(sizeof(lagent_t) * (size_t)n * LAG_HISTORY);
		lag_width = n;
		lag_head = 0;
		for (int k = 0; k < LAG_HISTORY; k++)
			lag_frames[k].time = 0, lag_frames[k].ent = &lag_ents[(size_t)k * (size_t)n];
	}
	f = &lag_frames[lag_head++ % LAG_HISTORY];
	f->time = sv.time;
	for (int i = 0; i < n; i++) {
		client_t *c = &svs.clients[i];
		f->ent[i].valid = c->state == CS_SPAWNED && QC_EFloat(sv.vm, c->edict, F.solid) != SOLID_NOT;
		if (!f->ent[i].valid)
			continue;
		memcpy(f->ent[i].origin, &QC_EdictFields(sv.vm, c->edict)[F.origin], sizeof(float) * 3);
	}
}

typedef struct {
	bool moved;
	float saved[3], rewound[3];
} lagrestore_t;

/* Moves every other player back to where 'c' saw them when it issued the
 * command: the command's server time minus the client's interpolation. */
static void lag_rewind(client_t *c, const usercmd_t *u, lagrestore_t *restore)
{
	double target;
	int n = BW_MIN(svs.maxclients, 256);
	memset(restore, 0, sizeof(lagrestore_t) * (size_t)n);
	if (!sv_unlag->ivalue || svs.maxclients < 2 || !lag_ents || lag_width != n || !u->servertime_ms)
		return;
	target = u->servertime_ms / 1000.0 - BW_MAX(c->interp, 0.0f);
	if (sv.time - target > sv_maxunlag->value)
		target = sv.time - sv_maxunlag->value;
	if (target >= sv.time)
		return;
	for (int i = 0; i < n; i++) {
		client_t *o = &svs.clients[i];
		lagframe_t *a = NULL, *b = NULL;
		float *org;
		if (o == c || o->state != CS_SPAWNED)
			continue;
		/* newest frame at or before the target, and the one after it */
		for (int k = 1; k <= LAG_HISTORY && k <= lag_head; k++) {
			lagframe_t *fr = &lag_frames[(lag_head - k) % LAG_HISTORY];
			if (!fr->ent[i].valid)
				break;
			if (fr->time <= target) {
				a = fr;
				break;
			}
			b = fr;
		}
		if (!a)
			continue;
		org = &QC_EdictFields(sv.vm, o->edict)[F.origin].f;
		VectorCopy(org, restore[i].saved);
		for (int k = 0; k < 3; k++) {
			float frac = (b && b->time > a->time) ? (float)((target - a->time) / (b->time - a->time)) : 0;
			restore[i].rewound[k] = a->ent[i].origin[k] + (b ? (b->ent[i].origin[k] - a->ent[i].origin[k]) * frac : 0);
		}
		VectorCopy(restore[i].rewound, org);
		SV_LinkEdict(o->edict, false);
		restore[i].moved = true;
	}
}

static void lag_restore(lagrestore_t *restore)
{
	int n = BW_MIN(svs.maxclients, 256);
	for (int i = 0; i < n; i++) {
		if (!restore[i].moved)
			continue;
		VectorCopy(restore[i].saved, &QC_EdictFields(sv.vm, svs.clients[i].edict)[F.origin].f);
		SV_LinkEdict(svs.clients[i].edict, false);
	}
}

/* The command being run, so a MOVE_LAGGED trace inside it rewinds to what
 * that command's client saw. */
static client_t *lag_client;
static const usercmd_t *lag_cmd;
static lagrestore_t lag_saved[256];
static int lag_depth;

/* MOVE_LAGGED (fteextensions): only that one trace sees the other players
 * where passent's client saw them. Everything else, the mover's own
 * collision included, sees where they are now: with the whole command
 * rewound, a player walked up to where another had been, and once the other
 * was put back the two stood inside each other for good. */
void SV_LagTraceBegin(int passent)
{
	client_t *c = NULL;
	if (lag_depth++ || passent <= 0)
		return;
	for (int i = 0; i < svs.maxclients && i < 256; i++)
		if (svs.clients[i].state == CS_SPAWNED && svs.clients[i].edict == passent)
			c = &svs.clients[i];
	memset(lag_saved, 0, sizeof(lag_saved));
	/* a bot sees the world as it is; it has no latency to undo */
	if (c && !c->bot)
		lag_rewind(c, c == lag_client && lag_cmd ? lag_cmd : &c->lastucmd, lag_saved);
}

void SV_LagTraceEnd(void)
{
	if (lag_depth > 0 && !--lag_depth)
		lag_restore(lag_saved);
}

void SV_RunStandardPlayerPhysics(int e);

/* A bot's AI writes its move into input_* inside SV_RunClientCommand. The
 * next command it gets must start from that move, as FTE's does: Nuclide's
 * SV_RunClientCommand sets v_angle = input_angles and runs SharedInputFrame
 * before the AI, and the Stiletto bot turns from v_angle a step per frame.
 * Handing it zeros reset its view to 0 0 0 every frame, so it never turned
 * more than one step. FTE hands back angles truncated to 1/65536 of a turn
 * and movevalues truncated to whole units (docs/spec/bots.md, "Bot
 * commands"), so this does the same. */
static void keep_bot_input(usercmd_t *cmd)
{
	qcvm_t *vm = sv.vm;
	for (int i = 0; i < 3; i++) {
		if (IG.angles >= 0)
			cmd->angles[i] = (float)(int16_t)(int32_t)(vm->globals[IG.angles + i].f * (65536.0f / 360.0f)) * (360.0f / 65536.0f);
		if (IG.movevalues >= 0)
			cmd->movevalues[i] = (float)(int32_t)vm->globals[IG.movevalues + i].f;
	}
	if (IG.buttons >= 0)
		cmd->buttons = (uint32_t)vm->globals[IG.buttons].f;
}

static void run_usercmd_now(client_t *c, const usercmd_t *u)
{
	qcvm_t *vm = sv.vm;
	usercmd_t cmd = *u;
	func_t f;
	/* speedhack guard: a client cannot submit more movement than real time allows */
	if (cmd.msec > 0.1f)
		cmd.msec = 0.1f;
	if (cmd.msec < 0)
		cmd.msec = 0;
	if (cmd.msec > c->cmd_budget)
		cmd.msec = BW_MAX(c->cmd_budget, 0.0f);
	c->cmd_budget -= cmd.msec;
	if (c->forced_impulse) {
		cmd.impulse = (uint8_t)c->forced_impulse;
		c->forced_impulse = 0;
	}
	SV_AdminFilterMove(c, &cmd);

	set_input_globals(&cmd);
	/* a move's impulse also lands in the player's .impulse, as Quake's
	 * engines do; the game clears it once handled (Nuclide reads it there) */
	if (cmd.impulse && F.impulse >= 0)
		QC_EdictFields(vm, c->edict)[F.impulse].f = cmd.impulse;
	QC_SetGFloat(vm, G.time, (float)sv.time);
	QC_SetGFloat(vm, G.frametime, cmd.msec);
	QC_SetGInt(vm, G.self, c->edict);
	QC_SetGInt(vm, G.other, 0);
	lag_client = c, lag_cmd = &cmd;
	f = QC_FindFunction(vm, "SV_RunClientCommand");
	if (f)
		QC_Execute(vm, f);
	else
		SV_RunStandardPlayerPhysics(c->edict);
	lag_client = NULL, lag_cmd = NULL;
	QC_SetGFloat(vm, G.frametime, sv.frametime);
	if (c->bot)
		keep_bot_input(&cmd);
	c->lastucmd = cmd;
	c->lastcmd = cmd.sequence;
	SV_MVDUsercmd(c, &cmd);
}

/* timed for host_speeds' slowest frame: a player's command runs the game's
 * movement, weapons and, for a bot, its AI */
static void run_usercmd(client_t *c, const usercmd_t *u)
{
	double t0 = Sys_Seconds();
	run_usercmd_now(c, u);
	double t = Sys_Seconds() - t0;
	if (t > sv_slowest_cmd) {
		sv_slowest_cmd = t;
		Str_Copy(sv_slowest_cmd_who, c->name, sizeof(sv_slowest_cmd_who));
	}
}

void SV_RunUsercmd(client_t *c, const usercmd_t *u) { run_usercmd(c, u); }

static void read_usercmd(msg_t *m, const usercmd_t *from, usercmd_t *to)
{
	int bits;
	*to = *from;
	to->sequence = (uint32_t)MSG_ReadLong(m);
	to->msec = MSG_ReadByte(m) / 1000.0f;
	bits = MSG_ReadByte(m);
	if (bits & UCMD_ANGLES)
		for (int i = 0; i < 3; i++)
			to->angles[i] = MSG_ReadAngle(m);
	if (bits & UCMD_MOVE)
		for (int i = 0; i < 3; i++)
			to->movevalues[i] = (float)MSG_ReadShort(m);
	if (bits & UCMD_BUTTONS)
		to->buttons = MSG_ReadVarUInt(m);
	if (bits & UCMD_IMPULSE)
		to->impulse = (uint8_t)MSG_ReadByte(m);
	else
		to->impulse = 0;
	if (bits & UCMD_WEAPON)
		to->weapon = MSG_ReadVarUInt(m);
	if (bits & UCMD_CURSOR) {
		to->cursor_screen[0] = MSG_ReadFloat(m);
		to->cursor_screen[1] = MSG_ReadFloat(m);
		for (int i = 0; i < 3; i++)
			to->cursor_start[i] = MSG_ReadFloat(m);
		for (int i = 0; i < 3; i++)
			to->cursor_end[i] = MSG_ReadFloat(m);
		to->cursor_entity = MSG_ReadEntity(m);
	}
}

static void parse_move(client_t *c, msg_t *m)
{
	usercmd_t cmds[1 + MAX_BACKUP_CMDS], base;
	int count = MSG_ReadByte(m);
	uint32_t servertime_ms = (uint32_t)MSG_ReadLong(m);
	double clienttime = MSG_ReadDouble(m);
	if (count < 1 || count > 1 + MAX_BACKUP_CMDS) {
		m->badread = true;
		return;
	}
	memset(&base, 0, sizeof(base));
	for (int i = 0; i < count; i++) {
		read_usercmd(m, i ? &cmds[i - 1] : &base, &cmds[i]);
		cmds[i].servertime_ms = servertime_ms;
		cmds[i].clienttime = clienttime;
	}
	if (m->badread || c->state != CS_SPAWNED)
		return;
	/* The client keeps numbering its commands across a level change, so the
	 * first clc_move after a spawn still carries backups made on the previous
	 * level (or before this connection's spawn). Running them would replay old
	 * movement, buttons, impulses and cursor entities on the new map: only the
	 * newest command, built after the client sent "begin", is run. */
	if (c->cmd_resync) {
		c->cmd_resync = false;
		if (cmds[count - 1].sequence > 0)
			c->lastcmd = cmds[count - 1].sequence - 1;
		if (count > 1)
			Con_DPrintf("%s: %d older commands from before the spawn not run\n", c->name, count - 1);
	}
	/* oldest first; anything already executed is a resend of a lost packet */
	for (int i = 0; i < count; i++)
		if (cmds[i].sequence > c->lastcmd)
			run_usercmd(c, &cmds[i]);
}

/* seat_join <n> "<userinfo>" [guest] and seat_leave <n>, from a connection:
 * another local player starts or stops playing on it */
static void seat_command(client_t *conn, int argc, const char **argv)
{
	int n = argc > 1 ? atoi(argv[1]) : 0;
	client_t *s;
	char tmp[64];
	if (!strcmp(argv[0], "seat_leave")) {
		s = n > 0 ? seat_client(conn, n) : NULL;
		if (s)
			SV_DropClient(s, "left the game");
		return;
	}
	if (argc < 3 || n < 1 || n >= SV_MAX_SEATS)
		return;
	if (n >= sv_maxseats->ivalue) {
		client_print(conn, 2, va("This server allows %d player%s per screen.\n", BW_MAX(1, sv_maxseats->ivalue),
		                         sv_maxseats->ivalue > 1 ? "s" : ""));
		send_seatinfo(conn, n, NULL);
		return;
	}
	if ((s = seat_client(conn, n))) {
		send_seatinfo(conn, n, s); /* a repeat: the answer was lost or is late */
		return;
	}
	s = NULL;
	for (int i = 0; !s && i < svs.maxclients; i++)
		if (svs.clients[i].state == CS_FREE)
			s = &svs.clients[i];
	if (!s) {
		client_print(conn, 2, "The server is full.\n");
		send_seatinfo(conn, n, NULL);
		return;
	}
	memset(s, 0, sizeof(*s));
	s->edict = client_slot(s) + 1;
	s->parent = client_slot(conn) + 1;
	s->seat = n;
	s->chan.remote = conn->chan.remote; /* for status and bans; never sent on */
	Str_Copy(s->userinfo, argv[2], sizeof(s->userinfo));
	SV_InfoGet(s->userinfo, "name", s->name, sizeof(s->name));
	if (!s->name[0]) {
		snprintf(s->name, sizeof(s->name), "%s (%d)", conn->name, n);
		SV_InfoSet(s->userinfo, sizeof(s->userinfo), "name", s->name);
	}
	/* what the server says about the player, not the client */
	SV_InfoSet(s->userinfo, sizeof(s->userinfo), "*seat", va("%d", n));
	SV_InfoSet(s->userinfo, sizeof(s->userinfo), "*parent", va("%d", client_slot(conn)));
	if (argc > 3 && !strcmp(argv[3], "guest")) {
		SV_InfoSet(s->userinfo, sizeof(s->userinfo), "*guest", "1");
		SV_InfoSet(s->userinfo, sizeof(s->userinfo), "*sponsor", va("%d", client_slot(conn)));
	} else {
		SV_InfoSet(s->userinfo, sizeof(s->userinfo), "*guest", "");
		SV_InfoSet(s->userinfo, sizeof(s->userinfo), "*sponsor", "");
	}
	SV_InfoSet(s->userinfo, sizeof(s->userinfo), "*link", "");
	s->updaterate = conn->updaterate;
	s->interp = (float)atof(SV_InfoGet(s->userinfo, "cl_interp", tmp, sizeof(tmp)));
	s->connect_time = host_time;
	s->state = CS_CONNECTED;
	Con_Printf("%s joined on %s's screen\n", s->name, conn->name);
	SV_AdminConnected(s);
	broadcast_playerinfo(s, "", s->userinfo);
	reset_entity_state(s);
	send_seatinfo(conn, n, s);
	if (conn->state == CS_SPAWNED)
		spawn_client(s);
}

static void execute_clientcommand(client_t *c, const char *s);

static void parse_stringcmd(client_t *c, const char *s)
{
	cmd_tokens_t *t = Mem_Alloc(sizeof(*t));
	Cmd_TokenizeInto(t, s);
	if (!t->argc)
		goto done;
	if (!strcmp(t->argv[0], "begin")) {
		if (c->state == CS_CONNECTED && t->argc >= 2 && atoi(t->argv[1]) == svs.spawncount) {
			if (c->fullupdate) {
				/* back in the game where the player was */
				LOCALMSG(p, 8);
				c->fullupdate = false;
				c->state = CS_SPAWNED;
				reset_entity_state(c);
				SV_MVDClientSpawning(c);
				MSG_WriteByte(&p, svc_signon);
				MSG_WriteByte(&p, 2);
				client_reliable(c, &p);
			} else {
				spawn_client(c);
			}
			for (int k = 1; k < SV_MAX_SEATS; k++) {
				client_t *st = seat_client(c, k);
				if (st && st->state == CS_CONNECTED)
					spawn_client(st);
			}
		}
		goto done;
	}
	if (!strcmp(t->argv[0], "seat_join") || !strcmp(t->argv[0], "seat_leave")) {
		if (!is_seat(c))
			seat_command(c, t->argc, t->argv);
		goto done;
	}
	/* "fullupdate": everything from serverdata on again, without a
	 * respawn, so a demo recording can start mid-game */
	if (!strcmp(t->argv[0], "fullupdate")) {
		if (c->state == CS_SPAWNED) {
			c->fullupdate = true;
			reset_entity_state(c);
			send_serverdata(c);
		}
		goto done;
	}
	if (!strcmp(t->argv[0], "disconnect") || !strcmp(t->argv[0], "drop")) {
		SV_DropClient(c, NULL);
		goto done;
	}
	if (!strcmp(t->argv[0], "setinfo") && t->argc >= 3) {
		/* the join passwords are only read at connect and never stored or
		 * passed on; '*' keys belong to the server */
		if (!strcmp(t->argv[1], "password") || !strcmp(t->argv[1], "spectator") || t->argv[1][0] == '*')
			goto done;
		if (!strcmp(t->argv[1], "name"))
			player_rename(c, t->argv[2]);
		else
			set_playerkey(c, t->argv[1], t->argv[2], true);
		if (!strcmp(t->argv[1], "cl_updaterate"))
			c->updaterate = (float)atof(t->argv[2]);
		else if (!strcmp(t->argv[1], "rate")) {
			c->chan.rate = atoi(t->argv[2]);
			if (sv_maxrate->ivalue > 0 && (c->chan.rate <= 0 || c->chan.rate > sv_maxrate->ivalue))
				c->chan.rate = sv_maxrate->ivalue;
		} else if (!strcmp(t->argv[1], "cl_interp"))
			c->interp = (float)atof(t->argv[2]);
		if (sv.vm && c->state == CS_SPAWNED && QC_FindFunction(sv.vm, "UserInfo_Changed")) {
			/* not part of the documented API; harmless when absent */
		}
		goto done;
	}
	/* downloads happen while loading, before the client spawns */
	if (SV_DownloadCommand(c, t->argc, t->argv) || SV_VoipCommand(c, t->argc, t->argv))
		goto done;
	if (c->state != CS_SPAWNED)
		goto done;
	/* everything else is the game's to handle, chat after moderation */
	{
		func_t f = QC_FindFunction(sv.vm, "SV_ParseClientCommand");
		int chat = CHAT_PASS;
		if (!strcmp(t->argv[0], "say") || !strcmp(t->argv[0], "say_team"))
			chat = SV_AdminFilterChat(c);
		if (chat == CHAT_DROP)
			goto done;
		if (chat == CHAT_ONLY_SENDER)
			sv_chat_only = c;
		char filtered[2048];
		bool saying = !strcmp(t->argv[0], "say") || !strcmp(t->argv[0], "say_team");
		if (saying && sv_chatfilter->ivalue && strlen(s) < sizeof(filtered)) {
			Str_Copy(filtered, s, sizeof(filtered));
			if (Com_FilterText(filtered, sizeof(filtered)))
				s = filtered;
		}
		if (f) {
			QC_SetGInt(sv.vm, G.self, c->edict);
			QC_SetGFloat(sv.vm, G.time, (float)sv.time);
			sv.vm->globals[OFS_PARM(0)].i = QC_NewString(sv.vm, s);
			sv.vm->argc = 1;
			QC_Execute(sv.vm, f);
		} else
			execute_clientcommand(c, s);
		sv_chat_only = NULL;
	}
done:
	Mem_Free(t);
}

/* The engine's own handling of a client command (clientcommand builtin). */
static void execute_clientcommand(client_t *c, const char *s)
{
	cmd_tokens_t *t = Mem_Alloc(sizeof(*t));
	Cmd_TokenizeInto(t, s);
	if (!t->argc)
		goto done;
	if ((!strcmp(t->argv[0], "say") || !strcmp(t->argv[0], "say_team")) && t->argc > 1) {
		char text[1024];
		snprintf(text, sizeof(text), "%s: %s\n", c->name, Cmd_Args());
		for (int i = 0; i < svs.maxclients; i++)
			if (svs.clients[i].state == CS_SPAWNED && !is_seat(&svs.clients[i]))
				client_print(&svs.clients[i], 3, text);
		server_echo(text);
	} else if (!strcmp(t->argv[0], "kill")) {
		if (QC_FindFunction(sv.vm, "ClientKill")) {
			QC_SetGInt(sv.vm, G.self, c->edict);
			QC_ExecuteByName(sv.vm, "ClientKill");
		}
	} else if (!strcmp(t->argv[0], "name") && t->argc > 1) {
		player_rename(c, t->argv[1]);
	} else if (!strcmp(t->argv[0], "pause")) {
		if (!SV_RequestPause(c->edict, !sv.paused))
			client_print(c, 2, "Pausing isn't allowed now.\n");
	} else if (SV_ClientCheatCommand(c, t->argc, t->argv)) {
		/* god, noclip and the other cheats */
	} else if (SV_ClientCompatCommand(c, t->argc, t->argv)) {
		/* sayone, bestweapon, 6dof, spiderpig */
	} else if (!strcmp(t->argv[0], "setinfo") || !strcmp(t->argv[0], "begin") || !strcmp(t->argv[0], "disconnect")) {
		/* handled by parse_stringcmd */
	} else if (SV_AdminClientCommand(c, t->argc, t->argv, s)) {
		/* topten, and console commands from ranked players */
	} else {
		Con_DPrintf("unknown client command from %s: %s\n", c->name, s);
	}
done:
	Mem_Free(t);
}

static void parse_event(client_t *c, msg_t *m)
{
	char fname[256];
	const char *name = MSG_ReadString(m);
	const char *types;
	char typebuf[16];
	func_t f;
	qcvm_t *vm = sv.vm;
	int argc = 0;
	Str_Copy(fname, name, sizeof(fname));
	types = MSG_ReadString(m);
	Str_Copy(typebuf, types, sizeof(typebuf));
	for (int i = 0; typebuf[i] && argc < 8; i++, argc++) {
		qcval_t *p = &vm->globals[OFS_PARM(argc)];
		switch (typebuf[i]) {
		case 'f':
			p->f = MSG_ReadFloat(m);
			break;
		case 'i':
			p->i = MSG_ReadLong(m);
			break;
		case 'e':
			p->i = MSG_ReadEntity(m);
			if (p->i >= vm->num_edicts)
				p->i = 0;
			break;
		case 'v':
			for (int k = 0; k < 3; k++)
				p[k].f = MSG_ReadFloat(m);
			break;
		case 's':
			p->i = QC_NewString(vm, MSG_ReadString(m));
			break;
		default:
			m->badread = true;
			return;
		}
	}
	if (m->badread || c->state != CS_SPAWNED)
		return;
	{
		char full[300];
		if (typebuf[0])
			snprintf(full, sizeof(full), "CSEv_%s_%s", fname, typebuf);
		else
			snprintf(full, sizeof(full), "CSEv_%s", fname);
		f = QC_FindFunction(vm, full);
		if (!f) {
			Con_DPrintf("client event %s has no handler\n", full);
			return;
		}
	}
	QC_SetGInt(vm, G.self, c->edict);
	QC_SetGFloat(vm, G.time, (float)sv.time);
	vm->argc = argc;
	QC_Execute(vm, f);
}

static void parse_client_message(client_t *conn, msg_t *m)
{
	client_t *c = conn; /* the seat the messages are from, clc_seat changes it */
	while (!m->badread && MSG_Remaining(m)) {
		int cmd = MSG_ReadByte(m);
		if (c->state == CS_FREE || conn->state == CS_FREE)
			return;
		switch (cmd) {
		case clc_seat: {
			int n = MSG_ReadByte(m);
			client_t *s = is_seat(conn) ? NULL : seat_client(conn, n);
			if (!s) {
				/* a seat that just left: the rest of the message was its */
				Con_DPrintf("%s: message for seat %d, which isn't playing\n", conn->name, n);
				return;
			}
			c = s;
			break;
		}
		case clc_nop:
			break;
		case clc_disconnect:
			SV_DropClient(c, NULL);
			return;
		case clc_move:
			parse_move(c, m);
			break;
		case clc_stringcmd:
			parse_stringcmd(c, MSG_ReadString(m));
			break;
		case clc_event:
			parse_event(c, m);
			break;
		case clc_userblob:
			parse_userblob(c, m);
			break;
		case clc_upload:
			SV_ParseUpload(c, m);
			break;
		case clc_voice:
			SV_ParseVoice(c, m);
			break;
		default:
			Con_DPrintf("bad message %d from %s\n", cmd, c->name);
			m->badread = true;
			break;
		}
	}
}

void SV_ReadPackets(void)
{
	static uint8_t buf[NET_MAX_RECV];
	netadr_t from;
	size_t len;
	while ((len = NET_GetPacket(NS_SERVER, buf, sizeof(buf), &from)) > 0) {
		msg_t m;
		int qport;
		client_t *c = NULL;
		if (len >= 4 && !memcmp(buf, "\xff\xff\xff\xff", 4)) {
			connectionless(&from, buf, len);
			continue;
		}
		qport = Netchan_PeekQPort(buf, len);
		for (int i = 0; i < svs.maxclients; i++) {
			client_t *o = &svs.clients[i];
			if (o->state == CS_FREE || o->bot || is_seat(o) || !NET_CompareBaseAdr(&o->chan.remote, &from) || o->chan.qport != qport)
				continue;
			if (o->chan.remote.port != from.port) /* NAT rebinding */
				o->chan.remote.port = from.port;
			c = o;
			break;
		}
		if (!c)
			continue;
		MSG_Init(&m, buf, sizeof(buf));
		m.cursize = len;
		if (!Netchan_Process(&c->chan, &m))
			continue;
		process_acks(c);
		{
			msg_t rel;
			while (c->state != CS_FREE && Netchan_NextReliable(&c->chan, &rel))
				parse_client_message(c, &rel);
		}
		if (c->state != CS_FREE)
			parse_client_message(c, &m);
	}
}

/* --- per frame ---------------------------------------------------------- */

/* one command for a bot, repeating its last one */
static void bot_command(client_t *c, float msec)
{
	usercmd_t cmd;
	if (c->state != CS_SPAWNED || !c->bot || c->linkcmds)
		return;
	cmd = c->lastucmd;
	cmd.sequence = c->lastcmd + 1;
	cmd.msec = msec;
	cmd.servertime_ms = (uint32_t)(sv.time * 1000); /* no lag to rewind */
	cmd.impulse = 0;
	c->cmd_budget = BW_MAX(c->cmd_budget, cmd.msec);
	run_usercmd(c, &cmd);
}

void SV_ClientsPreThink(void)
{
	qcvm_t *vm = sv.vm;
	func_t f = QC_FindFunction(vm, "PlayerPreThink");
	bool qw_spectators = QC_FindFunction(vm, "SpectatorConnect") != 0;
	func_t spec = qw_spectators ? QC_FindFunction(vm, "SpectatorThink") : 0;
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		func_t think = c->spectator && qw_spectators ? spec : f;
		if (c->state != CS_SPAWNED || !think)
			continue;
		QC_SetGInt(vm, G.self, c->edict);
		QC_SetGFloat(vm, G.time, (float)sv.time);
		QC_Execute(vm, think);
	}
	/* bots send no input, so each frame runs one command for them, repeating
	 * the last one; the game fills input_* from its AI inside
	 * SV_RunClientCommand, as Nuclide's bots do */
	for (int i = 0; i < svs.maxclients; i++)
		bot_command(&svs.clients[i], sv.frametime);
}

/* Time the world skipped (sv_maxticks) still refills movement budgets, and
 * bots get it as commands of their own, so they keep pace with players. */
void SV_ClientsDroppedTime(double t)
{
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state != CS_SPAWNED)
			continue;
		c->cmd_budget = BW_MIN(c->cmd_budget + (float)t, 0.25f);
		for (double left = t; left > 0.0005; left -= 0.1)
			bot_command(c, (float)BW_MIN(left, 0.1));
	}
}

void SV_ClientsPostThink(void)
{
	qcvm_t *vm = sv.vm;
	func_t f = QC_FindFunction(vm, "PlayerPostThink");
	bool qw_spectators = QC_FindFunction(vm, "SpectatorConnect") != 0;
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state != CS_SPAWNED)
			continue;
		/* real time passes for everyone, so movement budget refills */
		c->cmd_budget = BW_MIN(c->cmd_budget + sv.frametime, 0.25f);
		SV_CompatPostThink(c);
		/* spectators think once, in SpectatorThink */
		if (!f || (c->spectator && qw_spectators))
			continue;
		QC_SetGInt(vm, G.self, c->edict);
		QC_SetGFloat(vm, G.time, (float)sv.time);
		QC_Execute(vm, f);
	}
}

void SV_ClientsAfterPhysics(void)
{
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->bot && c->state == CS_CONNECTED && c->spawn_at > 0 && sv.time >= c->spawn_at) {
			c->spawn_at = 0;
			spawn_client(c);
		}
	}
	collect_sendflags();
	if (msg_broadcast.len) {
		LOCALMSG(h, 8);
		MSG_WriteByte(&h, svc_qcmessage);
		MSG_WriteVarUInt(&h, (uint32_t)msg_broadcast.len);
		for (int i = 0; i < svs.maxclients; i++) {
			client_t *c = &svs.clients[i];
			if (c->state == CS_SPAWNED && c->link)
				SV_LinkGameMessages(c, (const uint8_t *)msg_broadcast.data, (int)msg_broadcast.len);
			if (c->state != CS_SPAWNED || !gets_broadcasts(c))
				continue;
			sb_write(&c->datagram, &h);
			SB_Append(&c->datagram, msg_broadcast.data, msg_broadcast.len);
		}
		msg_broadcast.len = 0;
	}
	SV_LagCompensationRecord();
}

void SV_SendClientMessages(void)
{
	double now = host_time;
	SV_SyncServerinfoCvars(true);
	SV_MVDFrame();
	SV_MasterFrame();
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		float rate;
		if (c->state == CS_FREE || c->bot || is_seat(c))
			continue;
		if (now - c->chan.last_received > sv_timeout->value && c->chan.remote.type != NA_LOOPBACK) {
			SV_DropClient(c, "timed out");
			continue;
		}
		flush_qcrel(c);
		SV_DownloadFrame(c);
		/* connecting clients only need their reliable stream pushed along */
		if (c->state != CS_SPAWNED) {
			if (Netchan_HasPendingReliable(&c->chan) || now - c->chan.last_received < 1.0)
				Netchan_Transmit(&c->chan, NULL, 0);
			continue;
		}
		rate = c->updaterate > 0 ? c->updaterate : 1.0f / sv.frametime;
		rate = BW_MAX(sv_minupdaterate->value, BW_MIN(rate, sv_maxupdaterate->value));
#ifdef BW_XBOX
		/* snapshots between ticks resend little but cost a SendEntity pass */
		rate = BW_MIN(rate, 1.0f / sv.frametime);
#endif
		if (now < c->next_snapshot || !Netchan_CanSend(&c->chan))
			continue;
		c->next_snapshot = BW_MAX(c->next_snapshot + 1.0 / rate, now - 0.5 / rate);
		if (now - c->last_ping_update > 2.0) {
			char ping[16];
			c->last_ping_update = now;
			snprintf(ping, sizeof(ping), "%d", (int)(c->chan.rtt * 1000));
			set_playerkey(c, "ping", ping, true);
		}
		SV_UpdateStats(c);
		for (int k = 1; k < SV_MAX_SEATS; k++) {
			client_t *s = seat_client(c, k);
			if (!s)
				continue;
			s->chan.rtt = c->chan.rtt;
			flush_qcrel(s);
			if (now - s->last_ping_update > 2.0) {
				char ping[16];
				s->last_ping_update = now;
				snprintf(ping, sizeof(ping), "%d", (int)(c->chan.rtt * 1000));
				set_playerkey(s, "ping", ping, true);
			}
			SV_UpdateStats(s);
		}
		send_snapshot(c);
	}
}

/* --- builtins ----------------------------------------------------------- */

static strbuf_t *write_target(qcvm_t *vm, int to)
{
	switch (to) {
	case 5: /* MSG_ENTITY */
		return &msg_entity_buf;
	case 4: /* MSG_MULTICAST */
		return &msg_multicast;
	case 0: /* MSG_BROADCAST */
		return &msg_broadcast;
	case 1: { /* MSG_ONE */
		client_t *c = SV_ClientForEdict(QC_GInt(vm, G.msg_entity));
		return c && c->state != CS_FREE ? &c->qcrel : NULL;
	}
	case 2: /* MSG_ALL: written to everyone below */
		return NULL;
	case 3: /* MSG_INIT */
		return &msg_init;
	default:
		return NULL;
	}
}

static void write_bytes(qcvm_t *vm, const void *data, size_t len)
{
	int to = (int)QC_PFLOAT(vm, 0);
	strbuf_t *sb;
	if (to == 2) {
		for (int i = 0; i < svs.maxclients; i++) /* a link player's goes to sv_link.c as it is written */
			if (svs.clients[i].state != CS_FREE && svs.clients[i].link)
				SV_LinkQCWrite(&svs.clients[i], data, (int)len);
			else if (svs.clients[i].state != CS_FREE && gets_broadcasts(&svs.clients[i]))
				SB_Append(&svs.clients[i].qcrel, data, len);
		return;
	}
	if (to == 1) {
		client_t *c = SV_ClientForEdict(QC_GInt(vm, G.msg_entity));
		if (c && c->state != CS_FREE && c->link) {
			SV_LinkQCWrite(c, data, (int)len);
			return;
		}
	}
	sb = write_target(vm, to);
	if (!sb)
		return;
	SB_Append(sb, data, len);
	if (to == 3) {
		svs.signon = sb->data;
		svs.signonlen = sb->len;
	}
}

#define WRITER(fname, body)                                                                                            \
	static void fname(qcvm_t *vm)                                                                                      \
	{                                                                                                                  \
		LOCALMSG(m, 64);                                                                                               \
		body;                                                                                                          \
		write_bytes(vm, m.data, m.cursize);                                                                            \
	}

WRITER(bi_WriteByte, MSG_WriteByte(&m, (int)QC_PFLOAT(vm, 1)))
WRITER(bi_WriteChar, MSG_WriteChar(&m, (int)QC_PFLOAT(vm, 1)))
WRITER(bi_WriteShort, MSG_WriteShort(&m, (int)QC_PFLOAT(vm, 1)))
WRITER(bi_WriteLong, MSG_WriteLong(&m, (int32_t)QC_PFLOAT(vm, 1)))
WRITER(bi_WriteCoord, MSG_WriteCoord(&m, QC_PFLOAT(vm, 1)))
WRITER(bi_WriteAngle, MSG_WriteAngle(&m, QC_PFLOAT(vm, 1)))
WRITER(bi_WriteFloat, MSG_WriteFloat(&m, QC_PFLOAT(vm, 1)))
WRITER(bi_WriteInt, MSG_WriteLong(&m, QC_PINT(vm, 1)))
WRITER(bi_WriteEntity, MSG_WriteEntity(&m, QC_PENT(vm, 1)))
WRITER(bi_WriteInt64, MSG_WriteInt64(&m, (int64_t)QC_Parm(vm, 1)[0].u | (int64_t)QC_Parm(vm, 1)[1].u << 32))
WRITER(bi_WriteDouble, {
	double d;
	uint64_t u = (uint64_t)QC_Parm(vm, 1)[0].u | (uint64_t)QC_Parm(vm, 1)[1].u << 32;
	memcpy(&d, &u, 8);
	MSG_WriteDouble(&m, d);
})

static void bi_WriteString(qcvm_t *vm)
{
	const char *s = QC_PSTR(vm, 1);
	write_bytes(vm, s, strlen(s) + 1);
}

static void bi_WriteUnterminatedString(qcvm_t *vm)
{
	const char *s = QC_PSTR(vm, 1);
	write_bytes(vm, s, strlen(s));
}

/* whether a client's view may see a point */
static bool player_sees(const client_t *c, const float *org)
{
	float view[3];
	const qcval_t *f;
	f = QC_EdictFields(sv.vm, c->edict);
	for (int k = 0; k < 3; k++)
		view[k] = f[F.origin + k].f + (F.view_ofs >= 0 ? f[F.view_ofs + k].f : 0);
	return BSP_CheckPVS(sv.world, view, org);
}

/* whether the point may be visible to the client, or to any player on its
 * screen when it has split screen seats */
static bool client_sees(client_t *c, const float *org)
{
	client_t *seats[SV_MAX_SEATS];
	int n;
	if (!sv.world || !sv.world->vis)
		return true;
	n = connection_seats(c, seats);
	for (int k = 0; k < n; k++)
		if (seats[k]->state == CS_SPAWNED && player_sees(seats[k], org))
			return true;
	return false;
}

static void bi_multicast(qcvm_t *vm)
{
	int to = (int)QC_PFLOAT(vm, 1);
	bool reliable = to == 3 || to == 4 || to == 5 || to == 7 || to == 10;
	bool one = to == 6 || to == 7 || to == 9 || to == 10;
	int target = one ? QC_GInt(vm, G.msg_entity) : 0;
	LOCALMSG(h, 8);
	if (!msg_multicast.len)
		return;
	MSG_WriteByte(&h, svc_qcmessage);
	MSG_WriteVarUInt(&h, (uint32_t)msg_multicast.len);
	/* who caused it, for the DS link's bullet effects: self, or what owns self */
	int cause = QC_GInt(vm, G.self);
	if (cause > svs.maxclients && cause < vm->num_edicts && QC_EInt(vm, cause, F.owner) > 0)
		cause = QC_EInt(vm, cause, F.owner);
	/* PVS multicasts go to clients that may see the point; PHS ones (sounds
	 * carry around corners) go to everyone */
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state != CS_SPAWNED || (c->bot && !c->link))
			continue;
		if (one ? c->edict != target : is_seat(c))
			continue;
		if (sv_chat_only && c != sv_chat_only)
			continue;
		if ((to == 2 || to == 5) && !client_sees(c, QC_PVEC(vm, 0)))
			continue;
		if (c->link) { /* a DS: it reads none of this but bullet impacts */
			SV_LinkMulticast(c, (const uint8_t *)msg_multicast.data, msg_multicast.len, cause);
			continue;
		}
		if (reliable)
			SB_Append(&c->qcrel, msg_multicast.data, msg_multicast.len);
		else {
			sb_write(&c->datagram, &h);
			SB_Append(&c->datagram, msg_multicast.data, msg_multicast.len);
		}
	}
	msg_multicast.len = 0;
}

static void concat_from(qcvm_t *vm, int first, char *out, size_t size)
{
	out[0] = 0;
	for (int i = first; i < vm->argc; i++)
		Str_Cat(out, QC_PSTR(vm, i), size);
}

static void bi_sprint(qcvm_t *vm)
{
	char text[4096];
	client_t *c = SV_ClientForEdict(QC_PENT(vm, 0));
	int level = 2;
	/* QW signature: (client, level, strings...) */
	concat_from(vm, 2, text, sizeof(text));
	level = (int)QC_PFLOAT(vm, 1);
	if (!c || c->state == CS_FREE) {
		Con_Print(text);
		return;
	}
	client_print(c, level, text);
}

static void bi_bprint(qcvm_t *vm)
{
	char text[4096];
	int level = (int)QC_PFLOAT(vm, 0);
	concat_from(vm, 1, text, sizeof(text));
	server_echo(text);
	for (int i = 0; i < svs.maxclients; i++)
		if (svs.clients[i].state == CS_SPAWNED)
			client_print(&svs.clients[i], level, text);
}

static void bi_centerprint(qcvm_t *vm)
{
	char text[4096];
	client_t *c = SV_ClientForEdict(QC_PENT(vm, 0));
	LOCALMSG(m, 4200);
	concat_from(vm, 1, text, sizeof(text));
	if (c && c->state != CS_FREE && c->link)
		SV_LinkCenterPrint(c, text);
	if (!c || c->state == CS_FREE || c->bot)
		return;
	MSG_WriteByte(&m, svc_centerprint);
	MSG_WriteString(&m, text);
	client_reliable(c, &m);
}

static void bi_stuffcmd(qcvm_t *vm)
{
	char text[4096];
	client_t *c = SV_ClientForEdict(QC_PENT(vm, 0));
	LOCALMSG(m, 4200);
	concat_from(vm, 1, text, sizeof(text));
	if (c && c->state != CS_FREE && c->link)
		SV_LinkStuffCmd(c, text); /* its sounds and music (sv_link.c) */
	if (!c || c->state == CS_FREE || c->bot)
		return;
	MSG_WriteByte(&m, svc_stufftext);
	MSG_WriteString(&m, text);
	client_reliable(c, &m);
}

static void bi_stuffcmdflags(qcvm_t *vm)
{
	/* (client, flags, text): flags select unreliable delivery, ignored */
	char text[4096];
	client_t *c = SV_ClientForEdict(QC_PENT(vm, 0));
	LOCALMSG(m, 4200);
	concat_from(vm, 2, text, sizeof(text));
	if (c && c->state != CS_FREE && c->link)
		SV_LinkStuffCmd(c, text); /* its sounds and music (sv_link.c) */
	if (!c || c->state == CS_FREE || c->bot)
		return;
	MSG_WriteByte(&m, svc_stufftext);
	MSG_WriteString(&m, text);
	client_reliable(c, &m);
}

static void bi_clientcommand(qcvm_t *vm)
{
	client_t *c = SV_ClientForEdict(QC_PENT(vm, 0));
	if (c && c->state == CS_SPAWNED)
		execute_clientcommand(c, QC_PSTR(vm, 1));
}

static const char *client_key(client_t *c, const char *key, char *buf, size_t size)
{
	if (!strcmp(key, "ip"))
		return c->bot ? "bot" : NET_AdrToString(&c->chan.remote);
	if (!strcmp(key, "ping")) {
		snprintf(buf, size, "%d", c->bot ? 0 : (int)(c->chan.rtt * 1000));
		return buf;
	}
	if (!strcmp(key, "*bot"))
		return c->bot ? "1" : "";
	return SV_InfoGet(c->userinfo, key, buf, size);
}

static void bi_infokey(qcvm_t *vm)
{
	char buf[1024];
	int e = QC_PENT(vm, 0);
	const char *key = QC_PSTR(vm, 1);
	const char *v;
	if (e == 0) {
		SV_InfoGet(sv.serverinfo, key, buf, sizeof(buf));
		if (!buf[0])
			SV_InfoGet(sv.localinfo, key, buf, sizeof(buf));
		v = buf;
	} else {
		client_t *c = SV_ClientForEdict(e);
		v = c && c->state != CS_FREE ? client_key(c, key, buf, sizeof(buf)) : "";
	}
	if (v[0])
		QC_ReturnString(vm, v);
	else
		QC_ReturnInt(vm, 0);
}

static void bi_infokeyf(qcvm_t *vm)
{
	bi_infokey(vm);
	QC_ReturnFloat(vm, (float)atof(QC_GetString(vm, vm->globals[OFS_RETURN].i)));
}

static void bi_forceinfokey(qcvm_t *vm)
{
	int e = QC_PENT(vm, 0);
	const char *key = QC_PSTR(vm, 1), *value = QC_PSTR(vm, 2);
	if (e == 0) {
		SV_InfoSet(sv.serverinfo, sizeof(sv.serverinfo), key, value);
		SV_BroadcastServerinfo(key, value);
		return;
	}
	{
		client_t *c = SV_ClientForEdict(e);
		if (c && c->state != CS_FREE)
			set_playerkey(c, key, value, true);
	}
}

static void bi_setspawnparms(qcvm_t *vm)
{
	client_t *c = SV_ClientForEdict(QC_PENT(vm, 0));
	if (c && c->have_parms)
		copy_parms_to_globals(c);
}

static void bi_clienttype(qcvm_t *vm)
{
	int e = QC_PENT(vm, 0);
	client_t *c = SV_ClientForEdict(e);
	if (!c)
		QC_ReturnFloat(vm, 3); /* CLIENTTYPE_NOTACLIENT */
	else if (c->state == CS_FREE)
		QC_ReturnFloat(vm, 0); /* CLIENTTYPE_DISCONNECTED */
	else
		QC_ReturnFloat(vm, c->bot && !c->link ? 2 : 1); /* link players are people */
}

/* a link player (sv_link.c): a slot the engine drives like a bot's, which
 * enters the game as a player does */
client_t *SV_SpawnLinkClient(const char *name, int link)
{
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state != CS_FREE)
			continue;
		memset(c, 0, sizeof(*c));
		c->bot = true;
		c->link = link;
		c->edict = i + 1;
		snprintf(c->name, sizeof(c->name), "%s", name);
		SV_InfoSet(c->userinfo, sizeof(c->userinfo), "name", c->name);
		SV_InfoSet(c->userinfo, sizeof(c->userinfo), "*link", "1");
		c->state = CS_CONNECTED;
		broadcast_playerinfo(c, "", c->userinfo);
		if (sv.active)
			spawn_client(c);
		return c;
	}
	return NULL;
}

static void bi_spawnclient(qcvm_t *vm)
{
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state != CS_FREE)
			continue;
		memset(c, 0, sizeof(*c));
		c->bot = true;
		c->edict = i + 1;
		snprintf(c->name, sizeof(c->name), "bot%d", i + 1);
		SV_InfoSet(c->userinfo, sizeof(c->userinfo), "name", c->name);
		SV_InfoSet(c->userinfo, sizeof(c->userinfo), "*bot", "1");
		c->state = CS_SPAWNED;
		reset_entity_state(c);
		prepare_client_edict(c);
		broadcast_playerinfo(c, "", c->userinfo);
		QC_ReturnInt(vm, c->edict);
		return;
	}
	QC_ReturnInt(vm, 0);
}

static void bi_dropclient(qcvm_t *vm)
{
	client_t *c = SV_ClientForEdict(QC_PENT(vm, 0));
	if (c)
		SV_DropClient(c, "dropped by the game");
}

static void bi_checkclient(qcvm_t *vm)
{
	/* without PVS, cycle through spawned clients */
	static int last;
	for (int k = 1; k <= svs.maxclients; k++) {
		int i = (last + k) % BW_MAX(svs.maxclients, 1);
		if (svs.clients[i].state == CS_SPAWNED && QC_EFloat(vm, svs.clients[i].edict, F.health) > 0) {
			last = i;
			QC_ReturnInt(vm, svs.clients[i].edict);
			return;
		}
	}
	QC_ReturnInt(vm, 0);
}

static void bi_setsendneeded(qcvm_t *vm)
{
	int e = QC_PENT(vm, 0);
	uint32_t fl = (uint32_t)QC_PVEC(vm, 1)[0];
	int only = QC_PENT(vm, 2);
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state != CS_SPAWNED || c->bot || e >= c->estate_count)
			continue;
		if (only && c->edict != only)
			continue;
		c->pending[e] |= fl;
	}
}

static void bi_pointparticles(qcvm_t *vm)
{
	const float *org = QC_PVEC(vm, 1), *dir = vm->argc > 2 ? QC_PVEC(vm, 2) : NULL;
	LOCALMSG(m, 64);
	MSG_WriteByte(&m, svc_pointparticles);
	MSG_WriteVarUInt(&m, (uint32_t)BW_MAX(0, (int)QC_PFLOAT(vm, 0)));
	for (int i = 0; i < 3; i++)
		MSG_WriteCoord(&m, org[i]);
	for (int i = 0; i < 3; i++)
		MSG_WriteFloat(&m, dir ? dir[i] : 0);
	MSG_WriteFloat(&m, vm->argc > 3 ? QC_PFLOAT(vm, 3) : 1);
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state == CS_SPAWNED && gets_broadcasts(c) && client_sees(c, org))
			sb_write(&c->datagram, &m);
	}
}

/* te_customflash(org, radius, lifetime, colour): a fading light */
static void bi_te_customflash(qcvm_t *vm)
{
	const float *org = QC_PVEC(vm, 0), *col = QC_PVEC(vm, 3);
	LOCALMSG(m, 64);
	MSG_WriteByte(&m, svc_flash);
	for (int i = 0; i < 3; i++)
		MSG_WriteCoord(&m, org[i]);
	MSG_WriteFloat(&m, QC_PFLOAT(vm, 1));
	MSG_WriteFloat(&m, QC_PFLOAT(vm, 2));
	for (int i = 0; i < 3; i++)
		MSG_WriteFloat(&m, col[i]);
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state == CS_SPAWNED && gets_broadcasts(c) && client_sees(c, org))
			sb_write(&c->datagram, &m);
	}
}

static void bi_trailparticles(qcvm_t *vm)
{
	/* trailparticles(effect, entity, start, end) */
	const float *start = QC_PVEC(vm, 2), *end = QC_PVEC(vm, 3);
	LOCALMSG(m, 64);
	MSG_WriteByte(&m, svc_trailparticles);
	MSG_WriteVarUInt(&m, (uint32_t)BW_MAX(0, (int)QC_PFLOAT(vm, 0)));
	MSG_WriteEntity(&m, QC_PENT(vm, 1));
	for (int i = 0; i < 3; i++)
		MSG_WriteCoord(&m, start[i]);
	for (int i = 0; i < 3; i++)
		MSG_WriteCoord(&m, end[i]);
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state == CS_SPAWNED && gets_broadcasts(c) && (client_sees(c, start) || client_sees(c, end)))
			sb_write(&c->datagram, &m);
	}
}

static void write_sound(int e, int chan, int idx, float vol, float atten, float pitch, int flags, const float *org)
{
	LOCALMSG(m, 64);
	SV_LinkSoundLog(e, chan, idx); /* sv_link_log: what a PC client gets, to check a device against */
	MSG_WriteByte(&m, svc_sound);
	MSG_WriteEntity(&m, e);
	MSG_WriteByte(&m, chan & 0xff);
	MSG_WriteVarUInt(&m, (uint32_t)idx);
	MSG_WriteByte(&m, (int)BW_MAX(0.0f, BW_MIN(vol * 255, 255.0f)));
	MSG_WriteByte(&m, (int)BW_MAX(0.0f, BW_MIN(atten * 64, 255.0f)));
	MSG_WriteByte(&m, (int)BW_MAX(0.0f, BW_MIN(pitch, 255.0f)));
	MSG_WriteByte(&m, flags & 0xff);
	for (int i = 0; i < 3; i++)
		MSG_WriteCoord(&m, org[i]);
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state == CS_SPAWNED && gets_broadcasts(c))
			sb_write(&c->datagram, &m);
		else if (c->state == CS_SPAWNED && c->link) /* a link player: as a SOUND record (sv_link.c) */
			SV_LinkSound(c, e, chan, idx, vol, atten, pitch, flags, org);
	}
}

static void bi_sound(qcvm_t *vm)
{
	int e = QC_PENT(vm, 0);
	const char *s = QC_PSTR(vm, 2);
	int idx = SV_SoundIndex(s, false);
	float org[3];
	float *eo = &QC_EdictFields(vm, e)[F.origin].f, *mins = &QC_EdictFields(vm, e)[F.mins].f,
	      *maxs = &QC_EdictFields(vm, e)[F.maxs].f;
	if (!idx) {
		if (*s)
			Con_DPrintf("sound: %s was not precached\n", s);
		return;
	}
	for (int i = 0; i < 3; i++)
		org[i] = eo[i] + (mins[i] + maxs[i]) * 0.5f;
	write_sound(e, (int)QC_PFLOAT(vm, 1), idx, vm->argc > 3 ? QC_PFLOAT(vm, 3) : 1, vm->argc > 4 ? QC_PFLOAT(vm, 4) : 1,
	            vm->argc > 5 ? QC_PFLOAT(vm, 5) : 100, vm->argc > 6 ? (int)QC_PFLOAT(vm, 6) : 0, org);
}

static void bi_pointsound(qcvm_t *vm)
{
	int idx = SV_SoundIndex(QC_PSTR(vm, 1), false);
	if (idx)
		write_sound(0, 0, idx, QC_PFLOAT(vm, 2), QC_PFLOAT(vm, 3), 100, 0, QC_PVEC(vm, 0));
}

/* ex_localsound(client, sample): fteextensions.qc documents it as a sound
 * for one player only, "full volume, unattenuated, unaffected by reverb".
 * Sent as an svc_sound on the world entity, auto channel, attenuation 0,
 * flagged no-spatialise + no-reverb (SOUNDFLAG_* 4 | 32), to that player's
 * connection only. Nuclide's arena director plays its countdown with it. */
static void bi_ex_localsound(qcvm_t *vm)
{
	client_t *c = SV_ClientForEdict(QC_PENT(vm, 0)), *conn;
	const char *s = QC_PSTR(vm, 1);
	int idx = SV_SoundIndex(s, false);
	static const float org[3] = {0, 0, 0};
	const int flags = 4 | 32;
	LOCALMSG(m, 64);
	if (!c || c->state != CS_SPAWNED)
		return;
	if (!idx) {
		if (*s)
			Con_DPrintf("ex_localsound: %s was not precached\n", s);
		return;
	}
	if (c->link) {
		SV_LinkSound(c, 0, 0, idx, 1, 0, 100, flags, org);
		return;
	}
	conn = conn_of(c);
	if (c->bot || conn->bot || conn->state != CS_SPAWNED)
		return;
	MSG_WriteByte(&m, svc_sound);
	MSG_WriteEntity(&m, 0);
	MSG_WriteByte(&m, 0);
	MSG_WriteVarUInt(&m, (uint32_t)idx);
	MSG_WriteByte(&m, 255);
	MSG_WriteByte(&m, 0);
	MSG_WriteByte(&m, 100);
	MSG_WriteByte(&m, flags);
	for (int i = 0; i < 3; i++)
		MSG_WriteCoord(&m, org[i]);
	sb_write(&conn->datagram, &m);
}

static void bi_setpause(qcvm_t *vm) { SV_SetPaused(QC_PFLOAT(vm, 0) != 0); }

void SV_RunStandardPlayerPhysics(int e);
static void bi_runstandardplayerphysics(qcvm_t *vm) { SV_RunStandardPlayerPhysics(QC_PENT(vm, 0)); }

const qc_builtin_t sv_client_builtins[] = {
	{"WriteByte", bi_WriteByte}, {"WriteChar", bi_WriteChar}, {"WriteShort", bi_WriteShort},
	{"WriteLong", bi_WriteLong}, {"WriteCoord", bi_WriteCoord}, {"WriteAngle", bi_WriteAngle},
	{"WriteFloat", bi_WriteFloat}, {"WriteInt", bi_WriteInt}, {"WriteUInt", bi_WriteInt},
	{"WriteEntity", bi_WriteEntity}, {"WriteInt64", bi_WriteInt64}, {"WriteUInt64", bi_WriteInt64},
	{"WriteDouble", bi_WriteDouble}, {"WriteString", bi_WriteString},
	{"WriteUnterminatedString", bi_WriteUnterminatedString}, {"multicast", bi_multicast},
	{"pointparticles", bi_pointparticles}, {"trailparticles", bi_trailparticles},
	{"te_customflash", bi_te_customflash},
	{"sprint", bi_sprint}, {"bprint", bi_bprint}, {"centerprint", bi_centerprint}, {"stuffcmd", bi_stuffcmd},
	{"stuffcmdflags", bi_stuffcmdflags}, {"clientcommand", bi_clientcommand}, {"infokey", bi_infokey},
	{"infokeyf", bi_infokeyf}, {"forceinfokey", bi_forceinfokey}, {"setspawnparms", bi_setspawnparms},
	{"clienttype", bi_clienttype}, {"spawnclient", bi_spawnclient}, {"dropclient", bi_dropclient},
	{"checkclient", bi_checkclient}, {"setsendneeded", bi_setsendneeded}, {"sound", bi_sound}, {"ex_localsound", bi_ex_localsound},
	{"pointsound", bi_pointsound}, {"pointsound_proper", bi_pointsound}, {"setpause", bi_setpause},
	{"runstandardplayerphysics", bi_runstandardplayerphysics},
	{NULL, NULL}};

/* --- setup -------------------------------------------------------------- */

static void SV_Kick_f(int argc, const char **argv)
{
	if (argc < 2) {
		Con_Printf("usage: kick <slot|name>\n");
		return;
	}
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state != CS_FREE && (atoi(argv[1]) == i + 1 || !Str_ICmp(c->name, argv[1]))) {
			SV_DropClient(c, "kicked");
			return;
		}
	}
	Con_Printf("no such client\n");
}

static void SV_Clients_f(int argc, const char **argv)
{
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state == CS_FREE)
			continue;
		Con_Printf("%2d %-16s %-8s %s rtt %dms loss %d%% in %.0fB/s out %.0fB/s\n", i + 1, c->name,
		           c->state == CS_SPAWNED ? "spawned" : "loading", c->bot ? "bot" : NET_AdrToString(&c->chan.remote),
		           (int)(c->chan.rtt * 1000), (int)(c->chan.loss * 100), c->chan.bytes_in_sec, c->chan.bytes_out_sec);
	}
}

bool SV_ConsoleSay(const char *msg)
{
	char text[1024];
	if (!sv.active)
		return false;
	snprintf(text, sizeof(text), "console: %s\n", msg);
	server_echo(text);
	for (int i = 0; i < svs.maxclients; i++)
		if (svs.clients[i].state == CS_SPAWNED)
			client_print(&svs.clients[i], 3, text);
	return true;
}

static void SV_Say_f(int argc, const char **argv)
{
	char text[1024];
	snprintf(text, sizeof(text), "console: %s\n", Cmd_Args());
	server_echo(text);
	for (int i = 0; i < svs.maxclients; i++)
		if (svs.clients[i].state == CS_SPAWNED)
			client_print(&svs.clients[i], 3, text);
}

/* CVAR_SERVERINFO cvars are mirrored into serverinfo, and changes are sent on */
void SV_SyncServerinfoCvars(bool broadcast)
{
	for (cvar_t *v = Cvar_First(); v; v = v->next) {
		char cur[1024];
		if (!(v->flags & CVAR_SERVERINFO))
			continue;
		SV_InfoGet(sv.serverinfo, v->name, cur, sizeof(cur));
		if (!strcmp(cur, v->string))
			continue;
		SV_InfoSet(sv.serverinfo, sizeof(sv.serverinfo), v->name, v->string);
		if (broadcast)
			SV_BroadcastServerinfo(v->name, v->string);
	}
}

void SV_InitClients(void)
{
	sv_maxclients = Cvar_Get("maxplayers", "8", CVAR_SERVERINFO, "Player slots (takes effect on the next map)");
	/* the other names games and configs use for the slot count; one value
	 * (see SV_SetupClientSlots). Nuclide reads sv_playerslots and maxclients
	 * to tell single player from multiplayer. */
	sv_playerslots = Cvar_Get("sv_playerslots", sv_maxclients->string, 0, "Player slots, the same as maxplayers");
	sv_maxclients_alias = Cvar_Get("maxclients", sv_maxclients->string, 0, "Player slots, the same as maxplayers");
	sv_timeout = Cvar_Get("sv_timeout", "30", 0, "Seconds without packets before a client is dropped");
	sv_unlag = Cvar_Get("sv_unlag", "1", CVAR_SERVERINFO, "Rewind other players to what a client saw, for its MOVE_LAGGED traces");
	sv_maxunlag = Cvar_Get("sv_maxunlag", "0.5", 0, "Longest rewind for lag compensation, seconds");
	sv_minupdaterate = Cvar_Get("sv_minupdaterate", "10", 0, "Lowest snapshot rate a client may ask for");
	sv_maxupdaterate = Cvar_Get("sv_maxupdaterate", "100", 0, "Highest snapshot rate a client may ask for");
	sv_maxseats = Cvar_Get("sv_maxseats", "4", CVAR_SERVERINFO, "Players one client may bring on one screen (split screen), 1 for none");
	sv_maxrate = Cvar_Get("sv_maxrate", "0", 0, "Upper bound on client rate in bytes per second, 0 for none");
	sv_chatfilter = Cvar_Get("sv_chatfilter", "0", 0, "Replace the words in filter.txt in players' chat");
	sv_port = Cvar_Get("sv_port", "27500", 0, "UDP port for incoming connections");
	hostname = Cvar_Get("hostname", "Bulwark server", CVAR_SERVERINFO, "Server name shown in browsers");
	Cvar_Get("sv_botsyield", "1", 0, "1: a player joining a full server takes a bot's slot");
	SV_InitPMove();
	Cmd_Add("kick", SV_Kick_f);
	Cmd_Add("clients", SV_Clients_f);
	Cmd_Add("say", SV_Say_f);
}

/* Called by SV_SpawnServer before the progs runs, so the slot count is fixed
 * for the whole map. Slots are only resized when nobody is connected. */
/* maxplayers, maxclients and sv_playerslots are one setting under three
 * names. Whichever was set last since the previous map wins (configs set
 * all three, then "maxplayers 2" on the command line must still count),
 * and all three are then given that value, so a game reading any of them
 * sees the real slot count. */
static void sync_slot_cvars(void)
{
	static int seen[3];
	cvar_t *names[3] = {sv_playerslots, sv_maxclients_alias, sv_maxclients};
	cvar_t *from = sv_maxclients;
	int latest = -1;
	for (int i = 0; i < 3; i++)
		if (names[i]->modified != seen[i] && *names[i]->string && names[i]->changed_at > latest) {
			from = names[i];
			latest = names[i]->changed_at;
		}
	char value[16];
	snprintf(value, sizeof(value), "%d", BW_MAX(1, BW_MIN(255, from->ivalue)));
	for (int i = 0; i < 3; i++) {
		if (strcmp(names[i]->string, value))
			Cvar_SetDirect(names[i], value);
		seen[i] = names[i]->modified;
	}
}

void SV_SetupClientSlots(void)
{
	sync_slot_cvars();
	int want = BW_MAX(1, BW_MIN(255, sv_maxclients->ivalue));
	bool anyone = false;
	for (int i = 0; i < svs.maxclients; i++)
		anyone |= svs.clients[i].state != CS_FREE;
	if (!svs.clients || (!anyone && want != svs.maxclients)) {
		Mem_Free(svs.clients);
		svs.clients = Mem_Alloc(sizeof(client_t) * (size_t)want);
		svs.maxclients = want;
	}
	/* a second copy of the game on this machine would otherwise take the
	 * port a pre-game lobby host listens on (27501 by default) */
	cvar_t *lobby_port = Cvar_Find("lobby_port");
	NET_ReservePort(lobby_port ? lobby_port->ivalue : 0);
	if (svs.maxclients > 1 && !NET_ServerPort() && NET_OpenServer(sv_port->ivalue))
		SV_MasterPortsOpened();
	/* single player games run over loopback only */
	if (svs.maxclients == 1 && NET_ServerPort())
		NET_CloseServer();
}

/* SetChangeParms for every connected player before a level change */
void SV_SaveSpawnParms(void)
{
	qcvm_t *vm = sv.vm;
	if (!vm)
		return;
	for (int i = 0; i < svs.maxclients; i++) {
		client_t *c = &svs.clients[i];
		if (c->state != CS_SPAWNED)
			continue;
		QC_SetGInt(vm, G.self, c->edict);
		run_main(vm, "SetChangeParms");
		copy_globals_to_parms(c);
	}
}
