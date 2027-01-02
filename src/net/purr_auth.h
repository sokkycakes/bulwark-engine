/* Bulwark engine - PurrNet sign-in and lounge account link (purr_auth.c).
 * Original code, ISC licence. */
#ifndef BW_PURR_AUTH_H
#define BW_PURR_AUTH_H

/* The Stiletto PurrNet project's PUBLIC key (pk_pub_, ships in every build;
 * never put an sk_ key here). Also the relay's default (src/net/purr.c). */
#define PURR_DEFAULT_PROJECT_KEY "pk_pub_c704e924f58b7c38fa7c676d0bed57180507bf124b3cb025b638b45071ccf90a"

void PurrAuth_Init(void);
void PurrAuth_Frame(void);
void PurrAuth_Shutdown(void);

#endif
