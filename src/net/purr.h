/* Bulwark engine - PurrNet's relay (PurrLay) as a transport for Bulwark
 * Live matches. ISC licence, see LICENSE.
 *
 * The match's host opens a PurrLay room named after the match and its
 * guests join it, over UDP (LiteNetLib's wire format). Only game traffic
 * between the host and its guests goes this way; matchmaking, the Hub and
 * everything else stays where it was (SpacetimeDB or a bwlive server), and
 * any packet this transport can't carry yet falls back to that path. */
#ifndef BW_PURR_H
#define BW_PURR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The Stiletto PurrNet project's public key (pk_pub_, ships in every build).
 * The same define lives in purr_auth.h (PurrNet sign-in); keep them equal. */
#ifndef PURR_DEFAULT_PROJECT_KEY
#define PURR_DEFAULT_PROJECT_KEY "pk_pub_c704e924f58b7c38fa7c676d0bed57180507bf124b3cb025b638b45071ccf90a"
#endif

void Purr_Init(void);
void Purr_Shutdown(void);
void Purr_Frame(void);
/* live_relay is "purr" */
bool Purr_Wanted(void);

/* a Live match was made: the host opens the room, guests join it */
void Purr_StartMatch(uint64_t match_id, uint32_t host_id, uint32_t my_id);
void Purr_Stop(void);

/* Sends one Live packet (its two virtual port bytes, then the data) to a
 * player; false when the room can't reach that player yet. */
/* the room reaches this player right now */
bool Purr_Reaches(uint32_t to);
bool Purr_Send(uint32_t to, uint8_t srcport, uint8_t dstport, const void *data, size_t len);

/* implemented in live.c: a packet that came through the room */
void Live_PurrPacket(uint32_t from, const uint8_t *payload, size_t len);

#endif
