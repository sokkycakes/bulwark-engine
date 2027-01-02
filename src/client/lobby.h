/* Bulwark engine - the pre-game lobby: a host-authoritative, mapless party
 * that agrees on a map and rules, then hands everyone to the game server.
 * Behaviour in docs/spec/lobby.md. ISC licence, see LICENSE. */
#ifndef BW_LOBBY_H
#define BW_LOBBY_H

#include "../common/common.h"
#include "../net/net.h"
#include "../qcvm/qcvm.h"
#include "../common/json.h"

typedef enum {
	LOBBY_IDLE,
	LOBBY_CREATING,
	LOBBY_JOINING,
	LOBBY_WAITING,
	LOBBY_COUNTDOWN,
	LOBBY_STARTING,
	LOBBY_INGAME,
	LOBBY_CLOSING
} lobby_phase_t;

void Lobby_Init(void);
void Lobby_Shutdown(void);
void Lobby_Frame(void); /* once per client frame */
/* puts back the cvars a lobby listen game set, once its server has stopped */
void Lobby_ServerCheck(void);
lobby_phase_t Lobby_Phase(void);
bool Lobby_Active(void); /* a session exists (any phase but IDLE) */
/* a host turned this guest away for its password: the lobby page asks for
 * it (joinpass:) and stays open meanwhile */
bool Lobby_AskingPassword(void);
/* a lobby game is on its way to this client (from Start until it is in
 * that game, or the start fails): the title page stays shut meanwhile,
 * though the session itself may already be over */
bool Lobby_GameStarting(void);
/* this client is in a real game: the hand-off is done */
void Lobby_GameArrived(void);
/* the game this client is in was started by a lobby (from Start until
 * this client has left it) */
bool Lobby_InLobbyGame(void);
/* back to the lobby that started the last game: the host opens it again
 * with the same settings, a guest joins it again. False when there is no
 * such lobby; the lobby page should be opened when true */
bool Lobby_Return(void);
/* don't go back to that lobby after all (a player who left its set for
 * matchmaking or the main menu) */
void Lobby_ForgetReturn(void);
/* the lobby's room code, "" for none (yet) */
const char *Lobby_RoomCode(void);
/* CL_Connect is about to connect to this server: once that is not the
 * lobby game's, the password and rcon settings the lobby set go back */
void Lobby_ClientConnecting(const netadr_t *to);
/* this client is leaving that server (the "disconnect" command, or the
 * server dropped it or shut down; not a timeout): the lobby's game is over
 * for it, so the password and rcon settings go back */
void Lobby_ClientDisconnecting(const netadr_t *from);

/* the WebCore bridge requests: getlobby, getlobbychat, lobby_action:<a>,
 * hostcache_refresh, gethostcache; false for other requests */
bool Lobby_Query(const char *request, strbuf_t *reply);

/* the lobby's catalog (scripts/lobby.txt) for the pause page's host
 * flyout: [{id, name}] maps and [{id, name, map, available}] rulesets */
json_t *Lobby_MapsJSON(void);
json_t *Lobby_RulesetsJSON(void);
bool Lobby_MapListed(const char *id);
const char *Lobby_MapTitle(const char *id); /* the id itself when unlisted */
bool Lobby_RulesetRuns(const char *id);

/* MenuQC: lobby_registermode, lobby_addteam */
extern const qc_builtin_t lobby_builtins[];

#endif
