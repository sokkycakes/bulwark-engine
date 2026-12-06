/* Bulwark engine - WebCore/Panorama Settings dialog backend.
 * Serves the settings_* fte_query protocol (cvar snapshot, staged apply,
 * key-binding capture, 15s display-mode auto-revert, voice mic test, spray
 * catalog). Pure client C: no Panorama dependency. ISC licence, see LICENSE. */
#ifndef BW_CL_SETTINGS_H
#define BW_CL_SETTINGS_H

#include "../common/common.h"

void Settings_Init(void);
void Settings_Frame(void);
void Settings_OnClose(void);
bool Settings_Query(const char *req, strbuf_t *out);
bool Settings_KeyEvent(int key, bool down, int unicode);
bool Settings_IsCapturing(void);
bool Settings_VideoPending(void);

#endif
