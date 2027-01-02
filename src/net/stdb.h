/* Bulwark engine - SpacetimeDB WebSocket + HTTP client for Bulwark Live and
 * the Stiletto Online Hub (v1.json.spacetimedb). Original code, ISC licence. */
#ifndef BW_STDB_H
#define BW_STDB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define STDB_MAX_REGIONS 16
#define STDB_MAX_ROOMS 64
#define STDB_MAX_AVATARS 64
#define STDB_MAX_STATIONS 32
#define STDB_MAX_SPAR_EVENTS 64
#define STDB_MAX_MESSAGES 64
#define STDB_MAX_CLUBS 128
#define STDB_MAX_CLUB_MEMBERS 64

/* Bitmask matching bwlive_core::hub::avatar_flag */
#define HUB_FLAG_CROUCH   (1u << 0)
#define HUB_FLAG_AIR      (1u << 1)
#define HUB_FLAG_SPARRING (1u << 2)
#define HUB_FLAG_QUEUED   (1u << 3)
#define HUB_FLAG_SEATED   (1u << 4)
#define HUB_FLAG_IN_MATCH (1u << 5)

/* States matching bwlive_core::hub::station_state */
#define HUB_STATION_OPEN      0
#define HUB_STATION_WAITING   1
#define HUB_STATION_LAUNCHING 2
#define HUB_STATION_PLAYING   3

/* Sparring event kinds matching bwlive_core::hub::spar_event */
#define HUB_SPAR_ATTACK  0
#define HUB_SPAR_HIT     1
#define HUB_SPAR_KILL    2
#define HUB_SPAR_RESPAWN 3

typedef struct {
	char id[32];
	char name[64];
	char relay_addr[128];
	int master_region;
	int rtt_ms; /* -1 = unmeasured */
} stdb_region_t;

typedef struct {
	uint64_t id;
	char game[32];
	char region_id[32];
	int shard_index;
	char name[64];
	char map_name[64];
	int capacity;
	int player_count;
} stdb_room_t;

typedef struct {
	char identity[80];
	uint32_t relay_id;
	uint64_t room_id;
	char name[64];
	uint64_t club_id;
	char club_tag[16];
	char hero_id[40];
	int color_top;
	int color_bottom;
	float pos[3];
	float yaw;
	float pitch;
	float vel[3];
	float speed;
	unsigned flags;
	int spar_hp;
	char spar_weapon[40];
	char station_id[32];
	int seat_idx;
	int emote;
	char bubble_text[168];
	double updated_local;
} stdb_avatar_t;

typedef struct {
	uint64_t id;
	uint64_t room_id;
	uint32_t from_relay_id;
	uint32_t to_relay_id;
	int kind;
	char weapon[40];
	int damage;
	float dir[3];
	double received_local;
} stdb_spar_event_t;

typedef struct {
	char key[64];
	uint64_t room_id;
	char station_id[32];
	uint32_t seat0_relay;
	uint32_t seat1_relay;
	char seat0_name[64];
	char seat1_name[64];
	uint32_t host_relay_id;
	uint64_t match_id;
	int state;
} stdb_station_t;

typedef struct {
	uint64_t id;
	char channel[48];
	uint32_t sender_relay_id;
	char sender_name[64];
	char club_tag[16];
	int kind;
	char text[168];
} stdb_message_t;

typedef struct {
	uint64_t id;
	char game[32];
	char tag[16];
	char name[48];
	char region_id[32];
	char locale[48];
	int join_policy;
	char motd[136];
	uint32_t member_count;
} stdb_club_t;

typedef struct {
	char identity[80];
	uint32_t relay_id;
	uint64_t club_id;
	char name[64];
	int role;
	uint64_t room_id;
} stdb_club_member_t;

/* Callback invoked when a station_connect procedure succeeds. */
typedef void (*stdb_station_cb_t)(const char *json, const char *err, void *ctx);

void STDB_Init(void);
void STDB_Shutdown(void);
void STDB_Frame(void);

bool STDB_Configured(void);
bool STDB_Connected(void);
bool STDB_Registered(void); /* hello reducer succeeded with relay_id */
const char *STDB_MyIdentity(void);
const char *STDB_LastError(void);
uint32_t STDB_StateSeq(void);

void STDB_Connect(void);
void STDB_Disconnect(void);

/* Calls a SpacetimeDB reducer over the active WebSocket (args_json must be a JSON array or object string). */
bool STDB_CallReducer(const char *reducer, const char *args_json);
bool STDB_CallReducerQuiet(const char *reducer, const char *args_json);

/* Updates room / club SQL subscriptions on the WebSocket. */
void STDB_SetRoomSub(uint64_t room_id);
void STDB_SetClubSub(uint64_t club_id);

/* Triggers an immediate state() / card() / station_connect() procedure call. */
void STDB_PollStateNow(void);
void STDB_FetchCard(uint32_t relay_id);
void STDB_FetchPlaylists(void);
void STDB_StationConnect(const char *station_id, stdb_station_cb_t cb, void *ctx);
/* any procedure; cb gets its Ok string or an error (HTTP, or the procedure's Err) */
void STDB_CallProcedure(const char *proc, const char *args_json, stdb_station_cb_t cb, void *ctx);

/* Read-only accessors for the live subscription cache. */
int STDB_Regions(const stdb_region_t **out);
void STDB_SetRegionRtt(const char *region_id, int rtt_ms);
int STDB_Rooms(const stdb_room_t **out);
int STDB_Avatars(const stdb_avatar_t **out);
const stdb_avatar_t *STDB_FindAvatarByRelay(uint32_t relay_id);
const stdb_avatar_t *STDB_MyAvatar(void);
int STDB_Stations(const stdb_station_t **out);
int STDB_SparEvents(const stdb_spar_event_t **out);
int STDB_Messages(const stdb_message_t **out);
int STDB_Clubs(const stdb_club_t **out);
int STDB_ClubMembers(const stdb_club_member_t **out);
uint64_t STDB_MyClubId(void);

#endif
