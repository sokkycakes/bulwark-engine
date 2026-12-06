/* Bulwark engine - Stiletto Online Hub client controller (docs/spec/hub.md).
 *
 * Manages entering/leaving the local open-top diorama map `hub_lounge`
 * (`g_gametype hub`), syncs the local avatar to SpacetimeDB at ~10 Hz,
 * interpolates remote avatars smoothly over 120 ms, publishes compact CSQC
 * cvar feeds (`hub_av_*`, `hub_st_*`, `hub_spar_*`), and handles return-to-hub
 * after matches or dedicated server sessions. Original code, ISC licence. */
#include "hub.h"
#include "client.h"
#include "console.h"
#include "lobby.h"
#include "../common/cmd.h"
#include "../common/common.h"
#include "../common/cvar.h"
#include "../common/json.h"
#include "../net/live.h"
#include "../net/stdb.h"
#include "../server/sv_local.h"
#include "../ui/ui.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HUB_INTERP_SEC 0.12
#define HUB_SEND_MOVE_HZ 0.10
#define HUB_SEND_IDLE_HZ 2.00

enum {
	HUB_OFF = 0,
	HUB_CONNECTING,
	HUB_ACTIVE,
	HUB_SUSPENDED
};

typedef struct {
	bool used;
	uint32_t relay_id;
	char identity[80];
	float cur_pos[3], from_pos[3], to_pos[3];
	float cur_yaw, from_yaw, to_yaw;
	float cur_pitch, from_pitch, to_pitch;
	float speed;
	unsigned flags;
	int spar_hp;
	int color_top, color_bottom;
	char hero_id[40];
	char club_tag[16];
	char name[64];
	char bubble_text[168];
	double t_start, t_seen;
} interp_av_t;

static struct {
	int state;
	bool return_to_hub;
	bool joined_stdb;
	bool was_in_remote;
	bool intent_sent;
	double remote_since;
	char want_region[32];
	uint64_t room_id;
	uint64_t last_spar_event_id;
	uint32_t spar_seq;

	/* Last published local avatar sample */
	bool have_local;
	float loc_pos[3];
	float loc_yaw, loc_pitch;
	float loc_vel[3];
	float loc_speed;
	unsigned loc_flags;
	char loc_weapon[40];
	float sent_pos[3];
	float sent_yaw, sent_pitch;
	unsigned sent_flags;
	double last_move_sent;
	double enter_at;

	/* Pending 3rd-player cabinet join intent ("queue" or "spectate") */
	char cab_intent[16];

	/* Local seated duel cabinet state */
	char seated_station[32];
	int seated_seat;
	double seated_changed_at;

	/* Online Hub HUD overlay (layout/web/battlehub-ntsc.xml) */
	int hud_view;
	bool hud_fonts_loaded;

	/* Remote avatar interpolation pool */
	interp_av_t av[STDB_MAX_AVATARS];

	/* Dynamic cvar caches for CSQC */
	cvar_t *cv_active;
	cvar_t *cv_online;
	cvar_t *cv_map;
	cvar_t *cv_av_count;
	cvar_t *cv_st_count;
	cvar_t *cv_spar_seq;
	cvar_t *cv_spar_last;
	cvar_t *cv_room_name;
	cvar_t *cv_region;
	cvar_t *cv_seated;
	cvar_t *cv_av[STDB_MAX_AVATARS];
	cvar_t *cv_st[STDB_MAX_STATIONS];
} H;

static double now_s(void) { return Sys_Seconds(); }

static float lerp_angle(float a, float b, float t)
{
	float d = fmodf(b - a, 360.0f);
	if (d > 180.0f)
		d -= 360.0f;
	if (d < -180.0f)
		d += 360.0f;
	return a + d * t;
}

static void clean_pipe(char *dst, size_t n, const char *src)
{
	size_t o = 0;
	for (; src && *src && o + 1 < n; src++) {
		unsigned char c = (unsigned char)*src;
		if (c < 0x20 || c == '|')
			dst[o++] = ' ';
		else
			dst[o++] = (char)c;
	}
	dst[o] = 0;
}

static bool on_hub_map(void)
{
	if (cl.state != ca_active)
		return false;
	char gt[32] = "";
	CL_ServerKey("g_gametype", gt, sizeof(gt));
	if (!Str_ICmp(gt, "hub"))
		return true;
	cvar_t *g = Cvar_Find("g_gametype");
	return sv.active && g && !Str_ICmp(g->string, "hub");
}

static void pick_best_region(char *out, size_t n)
{
	if (H.want_region[0]) {
		Str_Copy(out, H.want_region, n);
		return;
	}
	const stdb_region_t *regs = NULL;
	int nr = STDB_Regions(&regs);
	const stdb_region_t *best = NULL;
	for (int i = 0; i < nr; i++) {
		if (!best) {
			best = &regs[i];
			continue;
		}
		if (regs[i].rtt_ms >= 0 && (best->rtt_ms < 0 || regs[i].rtt_ms < best->rtt_ms))
			best = &regs[i];
	}
	Str_Copy(out, best ? best->id : "na-west", n);
}

static void send_join_region(const char *region_id)
{
	if (!STDB_Registered())
		return;
	cvar_t *hero = Cvar_Find("cg_heroModel");
	cvar_t *tc = Cvar_Find("topcolor");
	cvar_t *bc = Cvar_Find("bottomcolor");
	json_t *args = JSON_New(JSON_ARRAY);
	JSON_Append(args, JSON_NewString(region_id && region_id[0] ? region_id : "na-west"));
	JSON_Append(args, JSON_NewString(hero ? hero->string : ""));
	JSON_Append(args, JSON_NewNumber(tc ? tc->ivalue : 0));
	JSON_Append(args, JSON_NewNumber(bc ? bc->ivalue : 0));
	strbuf_t sb = {0};
	JSON_Write(&sb, args, -1);
	if (STDB_CallReducer("hub_join_region", sb.data))
		H.joined_stdb = true;
	SB_Free(&sb);
	JSON_Free(args);
}

static void send_join_room(uint64_t room_id)
{
	if (!STDB_Registered() || !room_id)
		return;
	cvar_t *hero = Cvar_Find("cg_heroModel");
	cvar_t *tc = Cvar_Find("topcolor");
	cvar_t *bc = Cvar_Find("bottomcolor");
	json_t *args = JSON_New(JSON_ARRAY);
	JSON_Append(args, JSON_NewNumber((double)room_id));
	JSON_Append(args, JSON_NewString(hero ? hero->string : ""));
	JSON_Append(args, JSON_NewNumber(tc ? tc->ivalue : 0));
	JSON_Append(args, JSON_NewNumber(bc ? bc->ivalue : 0));
	strbuf_t sb = {0};
	JSON_Write(&sb, args, -1);
	if (STDB_CallReducer("hub_join_room", sb.data)) {
		H.joined_stdb = true;
		H.room_id = room_id;
		STDB_SetRoomSub(room_id);
	}
	SB_Free(&sb);
	JSON_Free(args);
}

static void hub_clear_local_seat(bool send_unseat)
{
	bool was_seated = H.seated_station[0] != 0;
	H.seated_station[0] = 0;
	H.seated_seat = 0;
	H.seated_changed_at = now_s();
	if (H.cv_seated)
		Cvar_SetDirect(H.cv_seated, "");
	if (send_unseat && was_seated && on_hub_map())
		Cbuf_InsertText("cmd hub_unseat\n");
}

static void start_local_hub_map(void)
{
	const char *map = H.cv_map && H.cv_map->string[0] ? H.cv_map->string : "hub_lounge";
	Cbuf_InsertText(va("disconnect; set background 0; coop 0; deathmatch 1; maxplayers 1; set sv_playerslots 1; set bot_minClients 0; set g_gametype hub; map %s\n", map));
}

void Hub_Enter(const char *region_id)
{
	if (region_id && region_id[0])
		Str_Copy(H.want_region, region_id, sizeof(H.want_region));
	hub_clear_local_seat(false);
	H.return_to_hub = true;
	H.joined_stdb = false;
	H.enter_at = now_s();
	H.state = HUB_CONNECTING;

	/* Ensure live_game is Stiletto before connecting */
	cvar_t *lg = Cvar_Find("live_game");
	if (lg && (!lg->string[0] || !strcmp(lg->string, "bulwark")))
		Cvar_Set("live_game", "stiletto");

	if (STDB_Configured() && !Live_Connected())
		Cbuf_AddText("live_connect\n");

	if (!on_hub_map())
		start_local_hub_map();
	else
		H.state = HUB_ACTIVE;
}

void Hub_Leave(void)
{
	if (STDB_Registered() && H.joined_stdb)
		STDB_CallReducer("hub_leave", "[]");
	STDB_SetRoomSub(0);
	hub_clear_local_seat(false);
	if (H.hud_view) {
		UI_Close(H.hud_view);
		H.hud_view = 0;
	}
	H.state = HUB_OFF;
	H.return_to_hub = false;
	H.joined_stdb = false;
	H.room_id = 0;
	memset(H.av, 0, sizeof(H.av));
	Cvar_SetDirect(H.cv_active, "0");
	Cvar_SetDirect(H.cv_online, "0");
	Cvar_SetDirect(H.cv_av_count, "0");
	Cvar_SetDirect(H.cv_st_count, "0");
	Cvar_SetDirect(H.cv_room_name, "");
	Cvar_SetDirect(H.cv_region, "");
}

void Hub_SetSuspendForServer(void)
{
	if (H.state == HUB_ACTIVE || H.state == HUB_CONNECTING) {
		hub_clear_local_seat(false);
		H.state = HUB_SUSPENDED;
		H.return_to_hub = true;
		H.was_in_remote = false;
		H.intent_sent = false;
		H.remote_since = 0;
	}
}

void Hub_ReturnFromMatch(void)
{
	if (!H.return_to_hub)
		return;
	hub_clear_local_seat(false);
	H.state = HUB_CONNECTING;
	H.joined_stdb = false;
	H.was_in_remote = false;
	H.intent_sent = false;
	H.remote_since = 0;
	start_local_hub_map();
}

bool Hub_Active(void) { return (H.state == HUB_ACTIVE || H.state == HUB_CONNECTING) && on_hub_map(); }
bool Hub_WantReturn(void) { return H.return_to_hub; }

/* --- remote avatar interpolation & CSQC cvar feed --------------------------- */

static void sync_remote_avatars(double t)
{
	const stdb_avatar_t *src = NULL;
	int n = STDB_Avatars(&src);
	uint32_t my_id = Live_MyId();
	const char *my_ident = STDB_MyIdentity();

	/* Mark seen slots */
	for (int i = 0; i < n; i++) {
		if ((my_id && src[i].relay_id == my_id) || (my_ident[0] && !strcmp(src[i].identity, my_ident)))
			continue;
		int slot = -1, free_slot = -1;
		for (int k = 0; k < STDB_MAX_AVATARS; k++) {
			if (H.av[k].used &&
			    ((src[i].relay_id && H.av[k].relay_id == src[i].relay_id) ||
			     (src[i].identity[0] && !strcmp(H.av[k].identity, src[i].identity)))) {
				slot = k;
				break;
			}
			if (!H.av[k].used && free_slot < 0)
				free_slot = k;
		}
		if (slot < 0)
			slot = free_slot;
		if (slot < 0)
			continue;

		interp_av_t *a = &H.av[slot];
		bool is_new = !a->used;
		bool target_changed =
		    is_new || fabsf(a->to_pos[0] - src[i].pos[0]) > 0.25f || fabsf(a->to_pos[1] - src[i].pos[1]) > 0.25f ||
		    fabsf(a->to_pos[2] - src[i].pos[2]) > 0.25f || fabsf(a->to_yaw - src[i].yaw) > 0.5f ||
		    fabsf(a->to_pitch - src[i].pitch) > 0.5f;
		if (is_new) {
			memset(a, 0, sizeof(*a));
			a->used = true;
			memcpy(a->cur_pos, src[i].pos, sizeof(a->cur_pos));
			memcpy(a->from_pos, src[i].pos, sizeof(a->from_pos));
			memcpy(a->to_pos, src[i].pos, sizeof(a->to_pos));
			a->cur_yaw = a->from_yaw = a->to_yaw = src[i].yaw;
			a->cur_pitch = a->from_pitch = a->to_pitch = src[i].pitch;
			a->t_start = t;
		} else if (target_changed) {
			memcpy(a->from_pos, a->cur_pos, sizeof(a->from_pos));
			memcpy(a->to_pos, src[i].pos, sizeof(a->to_pos));
			a->from_yaw = a->cur_yaw;
			a->to_yaw = src[i].yaw;
			a->from_pitch = a->cur_pitch;
			a->to_pitch = src[i].pitch;
			a->t_start = t;
		}
		a->relay_id = src[i].relay_id;
		Str_Copy(a->identity, src[i].identity, sizeof(a->identity));
		a->speed = src[i].speed;
		a->flags = src[i].flags;
		a->spar_hp = src[i].spar_hp;
		a->color_top = src[i].color_top;
		a->color_bottom = src[i].color_bottom;
		Str_Copy(a->hero_id, src[i].hero_id, sizeof(a->hero_id));
		Str_Copy(a->club_tag, src[i].club_tag, sizeof(a->club_tag));
		Str_Copy(a->name, src[i].name, sizeof(a->name));
		Str_Copy(a->bubble_text, src[i].bubble_text, sizeof(a->bubble_text));
		a->t_seen = t;
	}

	/* Interpolate active slots and publish compact pipe-delimited cvars for CSQC */
	int out_count = 0;
	for (int k = 0; k < STDB_MAX_AVATARS; k++) {
		interp_av_t *a = &H.av[k];
		if (!a->used)
			continue;
		if (t - a->t_seen > 0.5) {
			a->used = false;
			continue;
		}
		float alpha = (float)((t - a->t_start) / HUB_INTERP_SEC);
		if (alpha < 0.0f)
			alpha = 0.0f;
		if (alpha > 1.0f)
			alpha = 1.0f;
		for (int c = 0; c < 3; c++)
			a->cur_pos[c] = a->from_pos[c] + (a->to_pos[c] - a->from_pos[c]) * alpha;
		a->cur_yaw = lerp_angle(a->from_yaw, a->to_yaw, alpha);
		a->cur_pitch = lerp_angle(a->from_pitch, a->to_pitch, alpha);

		char c_hero[40], c_tag[16], c_name[64], c_bub[168], line[512];
		clean_pipe(c_hero, sizeof(c_hero), a->hero_id);
		clean_pipe(c_tag, sizeof(c_tag), a->club_tag);
		clean_pipe(c_name, sizeof(c_name), a->name);
		clean_pipe(c_bub, sizeof(c_bub), a->bubble_text);
		snprintf(line, sizeof(line), "%u|%.1f %.1f %.1f|%.1f %.1f|%.1f|%u|%d|%d|%d|%s|%s|%s|%s", a->relay_id,
		         a->cur_pos[0], a->cur_pos[1], a->cur_pos[2], a->cur_yaw, a->cur_pitch, a->speed, a->flags, a->spar_hp,
		         a->color_top, a->color_bottom, c_hero, c_tag, c_name, c_bub);
		if (!H.cv_av[out_count]) {
			char cname[24];
			snprintf(cname, sizeof(cname), "hub_av_%d", out_count);
			H.cv_av[out_count] = Cvar_Get(cname, "", CVAR_READONLY | CVAR_NOSAVE, "Hub remote avatar slot");
		}
		Cvar_SetDirect(H.cv_av[out_count], line);
		out_count++;
	}
	char cnt[16];
	snprintf(cnt, sizeof(cnt), "%d", out_count);
	Cvar_SetDirect(H.cv_av_count, cnt);
}

static void sync_stations_and_spar(void)
{
	const stdb_station_t *sts = NULL;
	int ns = STDB_Stations(&sts);
	int n = ns < STDB_MAX_STATIONS ? ns : STDB_MAX_STATIONS;
	for (int i = 0; i < n; i++) {
		char s0[64], s1[64], line[256];
		clean_pipe(s0, sizeof(s0), sts[i].seat0_name);
		clean_pipe(s1, sizeof(s1), sts[i].seat1_name);
		snprintf(line, sizeof(line), "%s|%d|%s|%s|%u|%llu", sts[i].station_id, sts[i].state, s0, s1,
		         sts[i].host_relay_id, (unsigned long long)sts[i].match_id);
		if (!H.cv_st[i]) {
			char cname[24];
			snprintf(cname, sizeof(cname), "hub_st_%d", i);
			H.cv_st[i] = Cvar_Get(cname, "", CVAR_READONLY | CVAR_NOSAVE, "Hub duel cabinet slot");
		}
		Cvar_SetDirect(H.cv_st[i], line);
	}
	char cnt[16];
	snprintf(cnt, sizeof(cnt), "%d", n);
	Cvar_SetDirect(H.cv_st_count, cnt);

	/* Forward newest sparring event to CSQC */
	const stdb_spar_event_t *evs = NULL;
	int nev = STDB_SparEvents(&evs);
	for (int i = 0; i < nev; i++) {
		if (evs[i].id > H.last_spar_event_id) {
			H.last_spar_event_id = evs[i].id;
			H.spar_seq++;
			char wep[40], line[192], sseq[16];
			clean_pipe(wep, sizeof(wep), evs[i].weapon);
			snprintf(line, sizeof(line), "%llu|%d|%u|%u|%d|%s|%.2f %.2f %.2f", (unsigned long long)evs[i].id,
			         evs[i].kind, evs[i].from_relay_id, evs[i].to_relay_id, evs[i].damage, wep, evs[i].dir[0],
			         evs[i].dir[1], evs[i].dir[2]);
			snprintf(sseq, sizeof(sseq), "%u", H.spar_seq);
			Cvar_SetDirect(H.cv_spar_last, line);
			Cvar_SetDirect(H.cv_spar_seq, sseq);
		}
	}
}

static void publish_local_avatar(double t)
{
	if (!H.have_local || !STDB_Registered() || !H.joined_stdb)
		return;
	bool moved = fabsf(H.loc_pos[0] - H.sent_pos[0]) > 2.0f || fabsf(H.loc_pos[1] - H.sent_pos[1]) > 2.0f ||
	             fabsf(H.loc_pos[2] - H.sent_pos[2]) > 2.0f || fabsf(H.loc_yaw - H.sent_yaw) > 2.0f ||
	             fabsf(H.loc_pitch - H.sent_pitch) > 2.0f || H.loc_flags != H.sent_flags;
	double interval = moved ? HUB_SEND_MOVE_HZ : HUB_SEND_IDLE_HZ;
	if (t - H.last_move_sent < interval)
		return;
	H.last_move_sent = t;
	memcpy(H.sent_pos, H.loc_pos, sizeof(H.sent_pos));
	H.sent_yaw = H.loc_yaw;
	H.sent_pitch = H.loc_pitch;
	H.sent_flags = H.loc_flags;

	json_t *args = JSON_New(JSON_ARRAY);
	JSON_Append(args, JSON_NewNumber(H.loc_pos[0]));
	JSON_Append(args, JSON_NewNumber(H.loc_pos[1]));
	JSON_Append(args, JSON_NewNumber(H.loc_pos[2]));
	JSON_Append(args, JSON_NewNumber(H.loc_yaw));
	JSON_Append(args, JSON_NewNumber(H.loc_pitch));
	JSON_Append(args, JSON_NewNumber(H.loc_vel[0]));
	JSON_Append(args, JSON_NewNumber(H.loc_vel[1]));
	JSON_Append(args, JSON_NewNumber(H.loc_vel[2]));
	JSON_Append(args, JSON_NewNumber(H.loc_speed));
	JSON_Append(args, JSON_NewNumber((double)H.loc_flags));
	JSON_Append(args, JSON_NewString(H.loc_weapon));
	strbuf_t sb = {0};
	JSON_Write(&sb, args, -1);
	STDB_CallReducer("hub_move", sb.data);
	SB_Free(&sb);
	JSON_Free(args);
}

void Hub_Frame(double dt)
{
	(void)dt;
	double t = now_s();

	bool in_hub = on_hub_map();
	if (H.state == HUB_CONNECTING && in_hub) {
		H.state = HUB_ACTIVE;
		H.was_in_remote = false;
		H.intent_sent = false;
	} else if (H.state == HUB_ACTIVE && ((!in_hub && cl.state == ca_active) || (Live_MatchId() && !in_hub))) {
		H.state = HUB_SUSPENDED; /* transitioned to a match or dedicated server */
		H.was_in_remote = (!in_hub && cl.state == ca_active);
		H.remote_since = t;
		H.intent_sent = false;
	} else if (H.state == HUB_SUSPENDED) {
		if (!in_hub && cl.state == ca_active) {
			if (!H.was_in_remote) {
				H.was_in_remote = true;
				H.remote_since = t;
			}
			if (!H.intent_sent && t - H.remote_since >= 0.35) {
				cvar_t *ji = Cvar_Find("hub_join_intent");
				if (ji && ji->string[0]) {
					if (!Str_ICmp(ji->string, "queue"))
						Cbuf_AddText("cmd play\n");
					else if (!Str_ICmp(ji->string, "spectate"))
						Cbuf_AddText("cmd spectate\n");
					Cvar_Set("hub_join_intent", "");
				}
				H.intent_sent = true;
			}
		} else if (H.was_in_remote && cl.state == ca_disconnected && !sv.active && !Lobby_Active() &&
		           !Lobby_GameStarting() && H.return_to_hub) {
			Hub_ReturnFromMatch();
		}
	}

	bool active = Hub_Active();
	Cvar_SetDirect(H.cv_active, active ? "1" : "0");
	Cvar_SetDirect(H.cv_online, (active && STDB_Registered()) ? "1" : "0");

	if (active && !H.hud_view) {
		if (!H.hud_fonts_loaded) {
			UI_AddFont("standard 07_55", "panorama/fonts-battlehub/standard_07_55.ttf", 400);
			UI_AddFont("standard 07_57", "panorama/fonts-battlehub/standard_07_57.ttf", 400);
			UI_AddFont("hooge 05_57", "panorama/fonts-battlehub/hooge_05_57.ttf", 400);
			H.hud_fonts_loaded = true;
		}
		H.hud_view = UI_Open("layout/web/battlehub-ntsc.xml", 0);
	} else if (!active && H.hud_view) {
		UI_Close(H.hud_view);
		H.hud_view = 0;
	}

	if (!active)
		return;

	/* Auto-join regional hub shard once SpacetimeDB + relay are ready */
	if (STDB_Registered() && !H.joined_stdb) {
		if (H.room_id) {
			send_join_room(H.room_id);
		} else {
			char reg[32];
			pick_best_region(reg, sizeof(reg));
			send_join_region(reg);
		}
	}

	/* Discover our assigned room_id from hub_room or hub_avatar and subscribe */
	if (STDB_Registered() && H.joined_stdb) {
		const stdb_avatar_t *me = STDB_MyAvatar();
		if (me && me->room_id && me->room_id != H.room_id) {
			H.room_id = me->room_id;
			STDB_SetRoomSub(H.room_id);
		}
		if (me && t - H.seated_changed_at > 1.5) {
			if (me->station_id[0] && (strcmp(me->station_id, H.seated_station) || me->seat_idx != H.seated_seat)) {
				Str_Copy(H.seated_station, me->station_id, sizeof(H.seated_station));
				H.seated_seat = me->seat_idx;
				Cvar_SetDirect(H.cv_seated, va("%s:%d", H.seated_station, H.seated_seat));
				Cbuf_AddText(va("cmd hub_seat %s %d\n", H.seated_station, H.seated_seat));
			} else if (!me->station_id[0] && H.seated_station[0]) {
				hub_clear_local_seat(true);
			}
		}
		if (!H.room_id) {
			const stdb_room_t *rms = NULL;
			int nr = STDB_Rooms(&rms);
			char reg[32];
			pick_best_region(reg, sizeof(reg));
			for (int i = 0; i < nr; i++) {
				if (!strcmp(rms[i].region_id, reg) && !strcmp(rms[i].game, Live_GameName())) {
					H.room_id = rms[i].id;
					STDB_SetRoomSub(H.room_id);
					break;
				}
			}
		}
		const stdb_room_t *rms = NULL;
		int nr = STDB_Rooms(&rms);
		for (int i = 0; i < nr; i++) {
			if (rms[i].id == H.room_id) {
				Cvar_SetDirect(H.cv_room_name, rms[i].name);
				Cvar_SetDirect(H.cv_region, rms[i].region_id);
				break;
			}
		}
	} else {
		Cvar_SetDirect(H.cv_room_name, "Offline Solo Lounge");
		Cvar_SetDirect(H.cv_region, "local");
	}

	publish_local_avatar(t);
	sync_remote_avatars(t);
	sync_stations_and_spar();

	/* Keep the 4 live Nearby Dedicated Server kiosks fresh while in the Hub */
	static double next_kiosk_refresh;
	if (t >= next_kiosk_refresh) {
		next_kiosk_refresh = t + 20.0;
		CL_MasterRefreshHub();
	}
	CL_MasterSyncHubKiosks();
}

/* --- occupied cabinet 3rd-player shortcut callback -------------------------- */

static void on_station_connect(const char *json, const char *err, void *ctx)
{
	(void)ctx;
	if (err || !json) {
		Con_Printf("^3hub: cabinet connect failed: %s\n", err ? err : "unknown error");
		return;
	}
	char perr[64];
	json_t *j = JSON_Parse(json, perr, sizeof(perr));
	if (!j)
		return;
	uint32_t host_id = (uint32_t)JSON_GetNumber(j, "host_relay_id", 0);
	const char *hname = JSON_GetString(j, "host_name", "host");
	const char *pub = JSON_GetString(j, "public", "");
	const char *lans[4];
	int nlan = 0;
	json_t *jlan = JSON_Get(j, "lan");
	if (jlan && jlan->type == JSON_ARRAY) {
		JSON_FOREACH(e, jlan) {
			if (e->type == JSON_STRING && e->str && nlan < 4)
				lans[nlan++] = e->str;
		}
	}
	if (host_id) {
		Live_IntroducePeer(host_id, hname, pub, lans, nlan);
		Cvar_Set("hub_join_intent", H.cab_intent);
		Hub_SetSuspendForServer();
		Cbuf_AddText(va("disconnect\nconnect live:%u\n", host_id));
	}
	JSON_Free(j);
}

/* --- console commands ------------------------------------------------------- */

static void Hub_Enter_f(int argc, const char **argv) { Hub_Enter(argc > 1 ? argv[1] : ""); }
static void Hub_Leave_f(int argc, const char **argv)
{
	(void)argc, (void)argv;
	Hub_Leave();
	Cbuf_AddText("disconnect\n");
}

static void Hub_PubLocal_f(int argc, const char **argv)
{
	if (argc < 11)
		return;
	H.loc_pos[0] = (float)atof(argv[1]);
	H.loc_pos[1] = (float)atof(argv[2]);
	H.loc_pos[2] = (float)atof(argv[3]);
	H.loc_yaw = (float)atof(argv[4]);
	H.loc_pitch = (float)atof(argv[5]);
	H.loc_vel[0] = (float)atof(argv[6]);
	H.loc_vel[1] = (float)atof(argv[7]);
	H.loc_vel[2] = (float)atof(argv[8]);
	H.loc_speed = (float)atof(argv[9]);
	H.loc_flags = (unsigned)strtoul(argv[10], NULL, 10);
	Str_Copy(H.loc_weapon, argc > 11 ? argv[11] : "", sizeof(H.loc_weapon));
	H.have_local = true;
}

static void Hub_Warp_f(int argc, const char **argv)
{
	if (argc < 2) {
		Con_Printf("usage: hub_warp <plaza|cabinets|servers|sparring|clubs|private>\n");
		return;
	}
	if (H.seated_station[0]) {
		hub_clear_local_seat(false);
		if (STDB_Registered())
			STDB_CallReducer("hub_station_leave", "[]");
	}
	Cbuf_InsertText(va("cmd hub_warp %s\n", argv[1]));
}

static void Hub_Region_f(int argc, const char **argv)
{
	if (argc < 2)
		return;
	hub_clear_local_seat(true);
	Str_Copy(H.want_region, argv[1], sizeof(H.want_region));
	H.room_id = 0;
	send_join_region(argv[1]);
}

static void Hub_Room_f(int argc, const char **argv)
{
	if (argc < 2)
		return;
	hub_clear_local_seat(true);
	send_join_room(strtoull(argv[1], NULL, 10));
}

static void Hub_Sit_f(int argc, const char **argv)
{
	if (argc < 2)
		return;
	int seat = (argc > 2 && atoi(argv[2]) != 0) ? 1 : 0;
	Str_Copy(H.seated_station, argv[1], sizeof(H.seated_station));
	H.seated_seat = seat;
	H.seated_changed_at = now_s();
	if (H.cv_seated)
		Cvar_SetDirect(H.cv_seated, va("%s:%d", H.seated_station, H.seated_seat));
	if (on_hub_map())
		Cbuf_InsertText(va("cmd hub_seat %s %d\n", H.seated_station, H.seated_seat));
	if (!STDB_Registered())
		return;
	json_t *args = JSON_New(JSON_ARRAY);
	JSON_Append(args, JSON_NewString(argv[1]));
	JSON_Append(args, JSON_NewNumber((double)seat));
	strbuf_t sb = {0};
	JSON_Write(&sb, args, -1);
	STDB_CallReducer("hub_station_sit", sb.data);
	STDB_PollStateNow();
	SB_Free(&sb);
	JSON_Free(args);
}

static void Hub_Stand_f(int argc, const char **argv)
{
	(void)argc, (void)argv;
	hub_clear_local_seat(true);
	if (STDB_Registered()) {
		STDB_CallReducer("hub_station_leave", "[]");
		STDB_PollStateNow();
	}
}

static void Hub_StationJoin_f(int argc, const char **argv)
{
	if (argc < 3 || !STDB_Registered())
		return;
	Str_Copy(H.cab_intent, argv[2], sizeof(H.cab_intent));
	STDB_StationConnect(argv[1], on_station_connect, NULL);
}

static void Hub_Chat_f(int argc, const char **argv)
{
	if (argc < 3 || !STDB_Registered())
		return;
	char chan[48];
	if (!strcmp(argv[1], "room"))
		snprintf(chan, sizeof(chan), "room:%llu", (unsigned long long)H.room_id);
	else if (!strcmp(argv[1], "club"))
		snprintf(chan, sizeof(chan), "club:%llu", (unsigned long long)STDB_MyClubId());
	else
		Str_Copy(chan, argv[1], sizeof(chan));
	strbuf_t msg = {0};
	for (int i = 2; i < argc; i++) {
		if (i > 2)
			SB_AppendStr(&msg, " ");
		SB_AppendStr(&msg, argv[i]);
	}
	json_t *args = JSON_New(JSON_ARRAY);
	JSON_Append(args, JSON_NewString(chan));
	JSON_Append(args, JSON_NewNumber(0));
	JSON_Append(args, JSON_NewString(msg.data ? msg.data : ""));
	strbuf_t sb = {0};
	JSON_Write(&sb, args, -1);
	STDB_CallReducer("hub_chat", sb.data);
	SB_Free(&sb);
	SB_Free(&msg);
	JSON_Free(args);
}

static void Hub_Emote_f(int argc, const char **argv)
{
	if (argc < 2 || !STDB_Registered())
		return;
	int eid = atoi(argv[1]);
	strbuf_t stamp = {0};
	for (int i = 2; i < argc; i++) {
		if (i > 2)
			SB_AppendStr(&stamp, " ");
		SB_AppendStr(&stamp, argv[i]);
	}
	json_t *args = JSON_New(JSON_ARRAY);
	JSON_Append(args, JSON_NewNumber((double)eid));
	JSON_Append(args, JSON_NewString(stamp.data ? stamp.data : ""));
	strbuf_t sb = {0};
	JSON_Write(&sb, args, -1);
	STDB_CallReducer("hub_emote", sb.data);
	SB_Free(&sb);
	SB_Free(&stamp);
	JSON_Free(args);
}

static void Hub_SparHit_f(int argc, const char **argv)
{
	if (argc < 4 || !STDB_Registered())
		return;
	json_t *args = JSON_New(JSON_ARRAY);
	JSON_Append(args, JSON_NewNumber((double)strtoul(argv[1], NULL, 10)));
	JSON_Append(args, JSON_NewString(argv[2]));
	JSON_Append(args, JSON_NewNumber((double)atoi(argv[3])));
	JSON_Append(args, JSON_NewNumber(argc > 4 ? atof(argv[4]) : 0.0));
	JSON_Append(args, JSON_NewNumber(argc > 5 ? atof(argv[5]) : 0.0));
	JSON_Append(args, JSON_NewNumber(argc > 6 ? atof(argv[6]) : 0.0));
	strbuf_t sb = {0};
	JSON_Write(&sb, args, -1);
	STDB_CallReducer("hub_spar_hit", sb.data);
	SB_Free(&sb);
	JSON_Free(args);
}

static void Hub_SparAttack_f(int argc, const char **argv)
{
	if (argc < 2 || !STDB_Registered())
		return;
	json_t *args = JSON_New(JSON_ARRAY);
	JSON_Append(args, JSON_NewString(argv[1]));
	JSON_Append(args, JSON_NewNumber(argc > 2 ? atof(argv[2]) : 0.0));
	JSON_Append(args, JSON_NewNumber(argc > 3 ? atof(argv[3]) : 0.0));
	JSON_Append(args, JSON_NewNumber(argc > 4 ? atof(argv[4]) : 0.0));
	strbuf_t sb = {0};
	JSON_Write(&sb, args, -1);
	STDB_CallReducer("hub_spar_attack", sb.data);
	SB_Free(&sb);
	JSON_Free(args);
}

static void Hub_ClubCreate_f(int argc, const char **argv)
{
	if (argc < 5 || !STDB_Registered()) {
		Con_Printf("usage: hub_club_create <tag> <region> <locale> <name...>\n");
		return;
	}
	strbuf_t name = {0};
	for (int i = 4; i < argc; i++) {
		if (i > 4)
			SB_AppendStr(&name, " ");
		SB_AppendStr(&name, argv[i]);
	}
	json_t *args = JSON_New(JSON_ARRAY);
	JSON_Append(args, JSON_NewString(name.data ? name.data : ""));
	JSON_Append(args, JSON_NewString(argv[1]));
	JSON_Append(args, JSON_NewString(argv[2]));
	JSON_Append(args, JSON_NewString(!strcmp(argv[3], "-") ? "" : argv[3]));
	JSON_Append(args, JSON_NewNumber(0));
	JSON_Append(args, JSON_NewString(""));
	strbuf_t sb = {0};
	JSON_Write(&sb, args, -1);
	STDB_CallReducer("club_create", sb.data);
	SB_Free(&sb);
	SB_Free(&name);
	JSON_Free(args);
}

static void Hub_ClubJoin_f(int argc, const char **argv)
{
	if (argc < 2 || !STDB_Registered())
		return;
	char args[32];
	snprintf(args, sizeof(args), "[%llu]", (unsigned long long)strtoull(argv[1], NULL, 10));
	STDB_CallReducer("club_join", args);
}

static void Hub_ClubLeave_f(int argc, const char **argv)
{
	(void)argc, (void)argv;
	if (STDB_Registered())
		STDB_CallReducer("club_leave", "[]");
}

/* --- Panorama bridge (used in Phase 3 & 4) ---------------------------------- */

bool Hub_Query(const char *req, char *out, size_t outsize)
{
	if (!strcmp(req, "gethub")) {
		json_t *root = JSON_New(JSON_OBJECT);
		JSON_SetBool(root, "active", Hub_Active());
		JSON_SetBool(root, "configured", STDB_Configured());
		JSON_SetBool(root, "connected", STDB_Registered());
		JSON_SetNumber(root, "room_id", (double)H.room_id);
		JSON_SetString(root, "room_name", H.cv_room_name ? H.cv_room_name->string : "");
		JSON_SetString(root, "region_id", H.cv_region ? H.cv_region->string : "");
		JSON_SetNumber(root, "rtt", Live_RttMs());
		JSON_SetNumber(root, "my_id", (double)Live_MyId());
		JSON_SetNumber(root, "my_club_id", (double)STDB_MyClubId());
		JSON_SetBool(root, "sparring", (H.loc_flags & HUB_FLAG_SPARRING) != 0);
		JSON_SetString(root, "seated_station", H.seated_station);
		JSON_SetNumber(root, "seated_seat", (double)H.seated_seat);
		JSON_SetString(root, "error", STDB_LastError());

		json_t *jregs = JSON_New(JSON_ARRAY);
		const stdb_region_t *regs = NULL;
		int nr = STDB_Regions(&regs);
		for (int i = 0; i < nr; i++) {
			json_t *o = JSON_New(JSON_OBJECT);
			JSON_SetString(o, "id", regs[i].id);
			JSON_SetString(o, "name", regs[i].name);
			JSON_SetNumber(o, "master_region", regs[i].master_region);
			JSON_SetNumber(o, "rtt", regs[i].rtt_ms);
			JSON_Append(jregs, o);
		}
		JSON_Set(root, "regions", jregs);

		json_t *jrms = JSON_New(JSON_ARRAY);
		const stdb_room_t *rms = NULL;
		int nrm = STDB_Rooms(&rms);
		for (int i = 0; i < nrm; i++) {
			json_t *o = JSON_New(JSON_OBJECT);
			JSON_SetNumber(o, "id", (double)rms[i].id);
			JSON_SetString(o, "region_id", rms[i].region_id);
			JSON_SetString(o, "name", rms[i].name);
			JSON_SetNumber(o, "players", rms[i].player_count);
			JSON_SetNumber(o, "capacity", rms[i].capacity);
			JSON_Append(jrms, o);
		}
		JSON_Set(root, "rooms", jrms);

		json_t *jsts = JSON_New(JSON_ARRAY);
		const stdb_station_t *sts = NULL;
		int nst = STDB_Stations(&sts);
		for (int i = 0; i < nst; i++) {
			json_t *o = JSON_New(JSON_OBJECT);
			JSON_SetString(o, "id", sts[i].station_id);
			JSON_SetNumber(o, "state", sts[i].state);
			JSON_SetString(o, "seat0", sts[i].seat0_name);
			JSON_SetString(o, "seat1", sts[i].seat1_name);
			JSON_SetNumber(o, "host", (double)sts[i].host_relay_id);
			JSON_Append(jsts, o);
		}
		JSON_Set(root, "stations", jsts);

		json_t *jmsgs = JSON_New(JSON_ARRAY);
		const stdb_message_t *msgs = NULL;
		int nm = STDB_Messages(&msgs);
		for (int i = 0; i < nm; i++) {
			json_t *o = JSON_New(JSON_OBJECT);
			JSON_SetNumber(o, "id", (double)msgs[i].id);
			JSON_SetString(o, "channel", msgs[i].channel);
			JSON_SetString(o, "sender", msgs[i].sender_name);
			JSON_SetString(o, "tag", msgs[i].club_tag);
			JSON_SetNumber(o, "kind", msgs[i].kind);
			JSON_SetString(o, "text", msgs[i].text);
			JSON_Append(jmsgs, o);
		}
		JSON_Set(root, "messages", jmsgs);

		const stdb_avatar_t *avs = NULL;
		int nav = STDB_Avatars(&avs);
		const stdb_club_member_t *cms = NULL;
		int ncm = STDB_ClubMembers(&cms);
		const char *cur_reg = (H.cv_region && H.cv_region->string[0]) ? H.cv_region->string : "";

		/* Rank Clubs by proximity: same region -> lowest relay RTT -> active online members -> total members */
		const stdb_club_t *clubs = NULL;
		int nc = STDB_Clubs(&clubs);
		int order[STDB_MAX_CLUBS];
		int c_rtt[STDB_MAX_CLUBS];
		int c_online[STDB_MAX_CLUBS];
		bool c_same[STDB_MAX_CLUBS];
		int ncl = nc < STDB_MAX_CLUBS ? nc : STDB_MAX_CLUBS;
		for (int i = 0; i < ncl; i++) {
			order[i] = i;
			c_same[i] = cur_reg[0] && !strcmp(clubs[i].region_id, cur_reg);
			int rtt = -1;
			for (int r = 0; r < nr; r++) {
				if (!strcmp(regs[r].id, clubs[i].region_id)) {
					rtt = regs[r].rtt_ms;
					break;
				}
			}
			if (rtt < 0 && c_same[i] && Live_RttMs() > 0)
				rtt = Live_RttMs();
			c_rtt[i] = rtt;
			int onl = 0;
			for (int m = 0; m < ncm; m++) {
				if (cms[m].club_id == clubs[i].id && cms[m].room_id != 0)
					onl++;
			}
			if (onl == 0) {
				for (int a = 0; a < nav; a++)
					if (avs[a].club_id == clubs[i].id)
						onl++;
			}
			c_online[i] = onl;
		}
		for (int i = 1; i < ncl; i++) {
			int cur = order[i];
			int j = i - 1;
			while (j >= 0) {
				int prev = order[j];
				bool better = false;
				if (c_same[cur] != c_same[prev]) {
					better = c_same[cur];
				} else {
					int ra = c_rtt[cur] >= 0 ? c_rtt[cur] : 99999;
					int rb = c_rtt[prev] >= 0 ? c_rtt[prev] : 99999;
					if (ra != rb)
						better = ra < rb;
					else if (c_online[cur] != c_online[prev])
						better = c_online[cur] > c_online[prev];
					else
						better = clubs[cur].member_count > clubs[prev].member_count;
				}
				if (!better)
					break;
				order[j + 1] = order[j];
				j--;
			}
			order[j + 1] = cur;
		}

		json_t *jclubs = JSON_New(JSON_ARRAY);
		for (int k = 0; k < ncl; k++) {
			int i = order[k];
			json_t *o = JSON_New(JSON_OBJECT);
			JSON_SetNumber(o, "id", (double)clubs[i].id);
			JSON_SetString(o, "tag", clubs[i].tag);
			JSON_SetString(o, "name", clubs[i].name);
			JSON_SetString(o, "region_id", clubs[i].region_id);
			JSON_SetString(o, "locale", clubs[i].locale);
			JSON_SetString(o, "motd", clubs[i].motd);
			JSON_SetNumber(o, "members", (double)clubs[i].member_count);
			JSON_SetNumber(o, "online_members", (double)c_online[i]);
			JSON_SetNumber(o, "rtt", (double)c_rtt[i]);
			JSON_SetBool(o, "same_region", c_same[i]);
			JSON_Append(jclubs, o);
		}
		JSON_Set(root, "clubs", jclubs);

		json_t *javs = JSON_New(JSON_ARRAY);
		for (int i = 0; i < nav; i++) {
			json_t *o = JSON_New(JSON_OBJECT);
			JSON_SetNumber(o, "relay_id", (double)avs[i].relay_id);
			JSON_SetNumber(o, "room_id", (double)avs[i].room_id);
			JSON_SetString(o, "name", avs[i].name);
			JSON_SetString(o, "tag", avs[i].club_tag);
			JSON_SetString(o, "hero", avs[i].hero_id);
			JSON_SetNumber(o, "flags", (double)avs[i].flags);
			JSON_SetNumber(o, "hp", (double)avs[i].spar_hp);
			JSON_SetString(o, "station", avs[i].station_id);
			JSON_Append(javs, o);
		}
		JSON_Set(root, "avatars", javs);

		json_t *jcm = JSON_New(JSON_ARRAY);
		for (int i = 0; i < ncm; i++) {
			const stdb_avatar_t *online_av = STDB_FindAvatarByRelay(cms[i].relay_id);
			uint64_t mroom = cms[i].room_id ? cms[i].room_id : (online_av ? online_av->room_id : 0);
			const char *mroom_name = "";
			for (int r = 0; mroom && r < nrm; r++) {
				if (rms[r].id == mroom) {
					mroom_name = rms[r].name;
					break;
				}
			}
			json_t *o = JSON_New(JSON_OBJECT);
			JSON_SetNumber(o, "relay_id", (double)cms[i].relay_id);
			JSON_SetNumber(o, "club_id", (double)cms[i].club_id);
			JSON_SetString(o, "name", cms[i].name);
			JSON_SetNumber(o, "role", (double)cms[i].role);
			JSON_SetNumber(o, "room_id", (double)mroom);
			JSON_SetString(o, "room_name", mroom_name);
			JSON_Append(jcm, o);
		}
		JSON_Set(root, "club_members", jcm);

		json_t *jkiosks = JSON_New(JSON_ARRAY);
		for (int k = 0; k < 4; k++) {
			char cname[24];
			snprintf(cname, sizeof(cname), "hub_kiosk_%d", k);
			cvar_t *kv = Cvar_Find(cname);
			if (!kv || !kv->string[0])
				continue;
			char buf[256];
			Str_Copy(buf, kv->string, sizeof(buf));
			char *f[7] = {0};
			int nf = 0;
			char *p = buf;
			while (nf < 7) {
				f[nf++] = p;
				char *bar = strchr(p, '|');
				if (!bar)
					break;
				*bar = 0;
				p = bar + 1;
			}
			if (nf >= 7) {
				json_t *o = JSON_New(JSON_OBJECT);
				JSON_SetNumber(o, "slot", (double)k);
				JSON_SetString(o, "addr", f[0]);
				JSON_SetString(o, "name", f[1]);
				JSON_SetString(o, "map", f[2]);
				JSON_SetString(o, "gametype", f[3]);
				JSON_SetNumber(o, "players", (double)atoi(f[4]));
				JSON_SetNumber(o, "max", (double)atoi(f[5]));
				JSON_SetNumber(o, "ping", (double)atoi(f[6]));
				JSON_Append(jkiosks, o);
			}
		}
		JSON_Set(root, "kiosks", jkiosks);

		strbuf_t sb = {0};
		JSON_Write(&sb, root, -1);
		Str_Copy(out, sb.data ? sb.data : "{}", outsize);
		SB_Free(&sb);
		JSON_Free(root);
		return true;
	}
	if (!strncmp(req, "hub:", 4)) {
		const char *v = req + 4;
		if (!strcmp(v, "close"))
			WC_CloseHubMenu();
		else if (!strcmp(v, "enter"))
			Hub_Enter("");
		else if (!strcmp(v, "leave")) {
			WC_CloseHubMenu();
			Hub_Leave();
			Cbuf_AddText("disconnect\n");
		} else if (!strncmp(v, "warp:", 5)) {
			WC_CloseHubMenu();
			if (H.seated_station[0]) {
				hub_clear_local_seat(false);
				if (STDB_Registered())
					STDB_CallReducer("hub_station_leave", "[]");
			}
			Cbuf_AddText(va("cmd hub_warp %s\n", v + 5));
		} else if (!strncmp(v, "region:", 7)) {
			hub_clear_local_seat(true);
			Str_Copy(H.want_region, v + 7, sizeof(H.want_region));
			H.room_id = 0;
			send_join_region(v + 7);
		} else if (!strncmp(v, "room:", 5)) {
			hub_clear_local_seat(true);
			send_join_room(strtoull(v + 5, NULL, 10));
		} else if (!strncmp(v, "sit:", 4)) {
			char tmp[48];
			Str_Copy(tmp, v + 4, sizeof(tmp));
			char *c = strchr(tmp, ':');
			int seat = 0;
			if (c) {
				*c++ = 0;
				seat = atoi(c);
			}
			WC_CloseHubMenu();
			Cbuf_AddText(va("hub_sit %s %d\n", tmp, seat));
		} else if (!strcmp(v, "stand")) {
			hub_clear_local_seat(true);
			if (STDB_Registered()) {
				STDB_CallReducer("hub_station_leave", "[]");
				STDB_PollStateNow();
			}
		} else if (!strncmp(v, "join_queue:", 11)) {
			WC_CloseHubMenu();
			Str_Copy(H.cab_intent, "queue", sizeof(H.cab_intent));
			STDB_StationConnect(v + 11, on_station_connect, NULL);
		} else if (!strncmp(v, "spectate:", 9)) {
			WC_CloseHubMenu();
			Str_Copy(H.cab_intent, "spectate", sizeof(H.cab_intent));
			STDB_StationConnect(v + 9, on_station_connect, NULL);
		} else if (!strncmp(v, "chat:", 5)) {
			const char *sep = strchr(v + 5, ':');
			if (sep && sep[1] && STDB_Registered()) {
				char ch_arg[32];
				size_t clen = (size_t)(sep - (v + 5));
				if (clen >= sizeof(ch_arg))
					clen = sizeof(ch_arg) - 1;
				memcpy(ch_arg, v + 5, clen);
				ch_arg[clen] = 0;
				char chan[48];
				if (!strcmp(ch_arg, "room"))
					snprintf(chan, sizeof(chan), "room:%llu", (unsigned long long)H.room_id);
				else if (!strcmp(ch_arg, "club"))
					snprintf(chan, sizeof(chan), "club:%llu", (unsigned long long)STDB_MyClubId());
				else
					Str_Copy(chan, ch_arg, sizeof(chan));
				json_t *args = JSON_New(JSON_ARRAY);
				JSON_Append(args, JSON_NewString(chan));
				JSON_Append(args, JSON_NewNumber(0));
				JSON_Append(args, JSON_NewString(sep + 1));
				strbuf_t sb = {0};
				JSON_Write(&sb, args, -1);
				STDB_CallReducer("hub_chat", sb.data);
				SB_Free(&sb);
				JSON_Free(args);
			}
		} else if (!strncmp(v, "emote:", 6)) {
			const char *sep = strchr(v + 6, ':');
			int eid = atoi(v + 6);
			const char *stamp = sep ? sep + 1 : "";
			if (STDB_Registered()) {
				json_t *args = JSON_New(JSON_ARRAY);
				JSON_Append(args, JSON_NewNumber((double)eid));
				JSON_Append(args, JSON_NewString(stamp));
				strbuf_t sb = {0};
				JSON_Write(&sb, args, -1);
				STDB_CallReducer("hub_emote", sb.data);
				SB_Free(&sb);
				JSON_Free(args);
			}
		} else if (!strncmp(v, "club_create:", 12)) {
			/* format: hub:club_create:<tag>|<region>|<locale>|<name> */
			char tmp[192];
			Str_Copy(tmp, v + 12, sizeof(tmp));
			char *p1 = strchr(tmp, '|');
			char *p2 = p1 ? strchr(p1 + 1, '|') : NULL;
			char *p3 = p2 ? strchr(p2 + 1, '|') : NULL;
			if (p1 && p2 && p3 && STDB_Registered()) {
				*p1++ = 0;
				*p2++ = 0;
				*p3++ = 0;
				json_t *args = JSON_New(JSON_ARRAY);
				JSON_Append(args, JSON_NewString(p3));
				JSON_Append(args, JSON_NewString(tmp));
				JSON_Append(args, JSON_NewString(p1[0] ? p1 : (H.cv_region ? H.cv_region->string : "na-west")));
				JSON_Append(args, JSON_NewString(p2));
				JSON_Append(args, JSON_NewNumber(0));
				JSON_Append(args, JSON_NewString(""));
				strbuf_t sb = {0};
				JSON_Write(&sb, args, -1);
				STDB_CallReducer("club_create", sb.data);
				SB_Free(&sb);
				JSON_Free(args);
			}
		} else if (!strncmp(v, "club_join:", 10)) {
			Cbuf_AddText(va("hub_club_join %s\n", v + 10));
		} else if (!strncmp(v, "club_motd:", 10)) {
			if (STDB_Registered()) {
				json_t *args = JSON_New(JSON_ARRAY);
				JSON_Append(args, JSON_NewString(v + 10));
				strbuf_t sb = {0};
				JSON_Write(&sb, args, -1);
				STDB_CallReducer("club_set_motd", sb.data);
				SB_Free(&sb);
				JSON_Free(args);
			}
		} else if (!strcmp(v, "club_leave")) {
			STDB_CallReducer("club_leave", "[]");
		} else if (!strcmp(v, "private_create")) {
			WC_CloseHubMenu();
			Hub_SetSuspendForServer();
			Cbuf_AddText("disconnect\nlobby_create_online\nmenu_webcore_lobby\n");
		} else if (!strcmp(v, "private_lan")) {
			WC_CloseHubMenu();
			Hub_SetSuspendForServer();
			Cbuf_AddText("disconnect\nlobby_create_lan\nmenu_webcore_lobby\n");
		} else if (!strncmp(v, "private_join:", 13)) {
			const char *target = v + 13;
			if (target[0]) {
				WC_CloseHubMenu();
				Hub_SetSuspendForServer();
				Cbuf_AddText(va("disconnect\nlobby_join %s\nmenu_webcore_lobby\n", target));
			}
		} else if (!strncmp(v, "server_join:", 12)) {
			const char *addr = v + 12;
			if (addr[0]) {
				WC_CloseHubMenu();
				Hub_SetSuspendForServer();
				Cbuf_AddText(va("disconnect\nconnect %s\n", addr));
			}
		}
		Str_Copy(out, "ok", outsize);
		return true;
	}
	return false;
}

static void Hub_ClubMotd_f(int argc, const char **argv)
{
	if (argc < 2 || !STDB_Registered())
		return;
	strbuf_t msg = {0};
	for (int i = 1; i < argc; i++) {
		if (i > 1)
			SB_AppendStr(&msg, " ");
		SB_AppendStr(&msg, argv[i]);
	}
	json_t *args = JSON_New(JSON_ARRAY);
	JSON_Append(args, JSON_NewString(msg.data ? msg.data : ""));
	strbuf_t sb = {0};
	JSON_Write(&sb, args, -1);
	STDB_CallReducer("club_set_motd", sb.data);
	SB_Free(&sb);
	SB_Free(&msg);
	JSON_Free(args);
}

static void Hub_MenuToggle_f(int argc, const char **argv)
{
	(void)argc, (void)argv;
	WC_ToggleHubMenu();
}

static void Hub_MenuOpen_f(int argc, const char **argv)
{
	WC_OpenHubMenu(argc > 1 ? argv[1] : "quickplay", argc > 2 ? argv[2] : "");
}

static void Hub_MenuClose_f(int argc, const char **argv)
{
	(void)argc, (void)argv;
	WC_CloseHubMenu();
}

static void Hub_KioskJoin_f(int argc, const char **argv)
{
	if (argc < 2)
		return;
	int idx = -1;
	if (!strncmp(argv[1], "srv_", 4))
		idx = atoi(argv[1] + 4);
	else
		idx = atoi(argv[1]);
	if (idx < 0 || idx > 3) {
		WC_OpenHubMenu("servers", "");
		return;
	}
	char cname[24];
	snprintf(cname, sizeof(cname), "hub_kiosk_%d", idx);
	cvar_t *kv = Cvar_Find(cname);
	if (!kv || !kv->string[0]) {
		WC_OpenHubMenu("servers", "");
		return;
	}
	/* hub_kiosk_<i> format: addr|name|map|mode|players|max|ping */
	char addr[96];
	const char *bar = strchr(kv->string, '|');
	size_t n = bar ? (size_t)(bar - kv->string) : strlen(kv->string);
	if (n >= sizeof(addr))
		n = sizeof(addr) - 1;
	memcpy(addr, kv->string, n);
	addr[n] = 0;
	if (!addr[0]) {
		WC_OpenHubMenu("servers", "");
		return;
	}
	WC_CloseHubMenu();
	Hub_SetSuspendForServer();
	Cbuf_AddText(va("disconnect\nconnect %s\n", addr));
}

void Hub_Init(void)
{
	H.cv_active = Cvar_Get("hub_active", "0", CVAR_READONLY | CVAR_NOSAVE, "1 while inside the Stiletto Online Hub");
	H.cv_online = Cvar_Get("hub_online", "0", CVAR_READONLY | CVAR_NOSAVE, "1 while synced to SpacetimeDB in the Hub");
	H.cv_map = Cvar_Get("hub_map", "hub_lounge", CVAR_ARCHIVE, "Local map loaded for the Stiletto Online Hub");
	H.cv_av_count = Cvar_Get("hub_avatar_count", "0", CVAR_READONLY | CVAR_NOSAVE, "Remote avatar count in the Hub");
	H.cv_st_count = Cvar_Get("hub_station_count", "0", CVAR_READONLY | CVAR_NOSAVE, "Active cabinet count in the Hub");
	H.cv_spar_seq = Cvar_Get("hub_spar_seq", "0", CVAR_READONLY | CVAR_NOSAVE, "Monotonic Hub sparring event counter");
	H.cv_spar_last = Cvar_Get("hub_spar_last", "", CVAR_READONLY | CVAR_NOSAVE, "Latest Hub sparring event");
	H.cv_room_name = Cvar_Get("hub_room_name", "", CVAR_READONLY | CVAR_NOSAVE, "Current Hub shard display name");
	H.cv_region = Cvar_Get("hub_region", "", CVAR_READONLY | CVAR_NOSAVE, "Current Hub latency region id");
	H.cv_seated = Cvar_Get("hub_seated", "", CVAR_READONLY | CVAR_NOSAVE, "Seated Hub Duel Cabinet (cab_0X:seat)");
	Cvar_Get("hub_join_intent", "", CVAR_NOSAVE, "Post-connect intent from an occupied Duel Cabinet (queue|spectate)");

	Cmd_AddD("hub_enter", Hub_Enter_f, "Enter the Stiletto Online Hub: hub_enter [region_id]");
	Cmd_AddD("hub_leave", Hub_Leave_f, "Leave the Online Hub and return to title");
	Cmd_AddD("hub_menu_toggle", Hub_MenuToggle_f, "Toggle the translucent 2D Hub Quick Menu drawer");
	Cmd_AddD("hub_menu_open", Hub_MenuOpen_f, "Open the Hub Quick Menu to a tab: hub_menu_open <tab> [arg]");
	Cmd_AddD("hub_menu_close", Hub_MenuClose_f, "Close the Hub Quick Menu drawer");
	Cmd_AddD("hub_kiosk_join", Hub_KioskJoin_f, "Join a live Nearby Server Kiosk (srv_0..srv_3) or open Nearby Servers");
	Cmd_AddD("hub_pub_local", Hub_PubLocal_f, "Internal: publish local Hub avatar transform to SpacetimeDB");
	Cmd_AddD("hub_warp", Hub_Warp_f, "Fast-travel to a Hub zone: plaza, cabinets, servers, sparring, clubs, private");
	Cmd_AddD("hub_region", Hub_Region_f, "Switch Online Hub region: hub_region <region_id>");
	Cmd_AddD("hub_room", Hub_Room_f, "Switch Online Hub shard: hub_room <room_id>");
	Cmd_AddD("hub_sit", Hub_Sit_f, "Sit at a Hub Duel Cabinet: hub_sit <station_id> [0|1]");
	Cmd_AddD("hub_stand", Hub_Stand_f, "Stand up from a Hub Duel Cabinet");
	Cmd_AddD("hub_station_join", Hub_StationJoin_f, "Join an occupied Duel Cabinet match: hub_station_join <station_id> <queue|spectate>");
	Cmd_AddD("hub_chat", Hub_Chat_f, "Send Hub chat: hub_chat <room|club> <message>");
	Cmd_AddD("hub_emote", Hub_Emote_f, "Trigger Hub emote/stamp: hub_emote <id> [stamp text]");
	Cmd_AddD("hub_spar_attack", Hub_SparAttack_f, "Broadcast a Hub Sparring Pit attack event");
	Cmd_AddD("hub_spar_hit", Hub_SparHit_f, "Report a Hub Sparring Pit hit on a remote player");
	Cmd_AddD("hub_club_create", Hub_ClubCreate_f, "Create a proximity Club: hub_club_create <tag> <region> <locale> <name>");
	Cmd_AddD("hub_club_join", Hub_ClubJoin_f, "Join an open Club: hub_club_join <club_id>");
	Cmd_AddD("hub_club_leave", Hub_ClubLeave_f, "Leave your current Club");
	Cmd_AddD("hub_club_motd", Hub_ClubMotd_f, "Update your Club's message of the day (owner/officers)");
}

void Hub_Shutdown(void)
{
	if (H.state != HUB_OFF)
		Hub_Leave();
}
