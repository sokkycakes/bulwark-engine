/* Bulwark engine - Stiletto Online Hub client controller: local hub_lounge
 * lifecycle, 10 Hz avatar publish, 120 ms remote avatar interpolation,
 * CSQC cvar feed, cabinet/sparring/club actions, and Panorama bridge.
 * Original code, ISC licence. */
#ifndef BW_HUB_H
#define BW_HUB_H

#include <stdbool.h>
#include <stddef.h>

void Hub_Init(void);
void Hub_Shutdown(void);
void Hub_Frame(double dt);

bool Hub_Active(void);
bool Hub_WantReturn(void);
void Hub_Enter(const char *region_id);
void Hub_Leave(void);
void Hub_ReturnFromMatch(void);
void Hub_SetSuspendForServer(void);

/* Panorama fte_query("gethub") and fte_query("hub:<verb>") handlers. */
bool Hub_Query(const char *req, char *out, size_t outsize);

#endif
