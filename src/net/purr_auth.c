/* Bulwark engine - PurrNet sign-in for Online Hub players.
 * Original code, ISC licence.
 *
 * The game signs in to PurrNet with a device id kept in the user dir
 * (provider "system-uuid", the same request PurrNet's own SDK sends),
 * keeps the session in purr_session.txt, and when the lounge connection is
 * up it asks PurrNet for a one-time server ticket and hands it to the
 * bwlive module's purr_link procedure, which redeems it with PurrNet's
 * server API. The session token never leaves this machine except to
 * PurrNet; the lounge only ever sees the ticket. See docs/spec/purr-accounts.md.
 *
 * Keys: purr_project_key (the project's public pk_pub_ key) is registered by
 * src/net/purr.c for the relay; this file only reads it. The secret sk_ key
 * never belongs in the game. */
#include "purr_auth.h"
#include "http.h"
#include "stdb.h"
#include "../common/cmd.h"
#include "../common/common.h"
#include "../common/cvar.h"
#include "../common/fs.h"
#include "../common/json.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { REQ_NONE, REQ_SIGNIN, REQ_VALIDATE, REQ_TICKET };

static struct {
	char device[40];
	char session[128];
	char player_id[208];
	char display_name[72];
	char linked_identity[80]; /* the lounge identity the link was made for */
	char status[32];          /* signed_out, signing_in, signed_in, linking, linked, error */
	char error[160];
	int req_kind;
	http_t *req;
	bool link_in_flight;
	bool validated, validate_tried;
	double next_link_try;
} P;

static cvar_t *purr_auth_url, *purr_backend_url, *purr_scope, *purr_autolink, *purr_state;

/* --- files -------------------------------------------------------------------- */

static void chomp(char *s)
{
	size_t n = strlen(s);
	while (n && (s[n - 1] == '\n' || s[n - 1] == '\r'))
		s[--n] = 0;
}

static bool read_lines(const char *name, char *a, size_t as, char *b, size_t bs, char *c, size_t cs, char *d,
                       size_t ds)
{
	char path[1024];
	if (!FS_InstancePath(name, path, sizeof(path)))
		return false;
	FILE *f = fopen(path, "r");
	if (!f)
		return false;
	bool ok = a && fgets(a, (int)as, f);
	if (ok)
		chomp(a);
	if (ok && b && fgets(b, (int)bs, f))
		chomp(b);
	if (ok && c && fgets(c, (int)cs, f))
		chomp(c);
	if (ok && c && d && fgets(d, (int)ds, f))
		chomp(d);
	fclose(f);
	return ok;
}

static void write_text(const char *name, const char *text)
{
	char path[1024];
	if (!FS_InstancePath(name, path, sizeof(path)))
		return;
	FS_CreatePath(path);
	FILE *f = fopen(path, "w");
	if (!f)
		return;
	fputs(text, f);
	fclose(f);
}

static void load_device(void)
{
	if (read_lines("purr_device.txt", P.device, sizeof(P.device), NULL, 0, NULL, 0, NULL, 0) && strlen(P.device) >= 16)
		return;
	unsigned char r[16];
	FILE *f = fopen("/dev/urandom", "rb");
	bool got = f && fread(r, 1, sizeof(r), f) == sizeof(r);
	if (f)
		fclose(f);
	if (!got) {
		/* Not a secret: PurrNet treats the device id as a name for this install. */
		unsigned s = (unsigned)(Sys_Seconds() * 1000.0) ^ (unsigned)(uintptr_t)&P;
		for (int i = 0; i < 16; i++) {
			s = s * 1103515245u + 12345u;
			r[i] = (unsigned char)(s >> 16);
		}
	}
	for (int i = 0; i < 16; i++)
		snprintf(P.device + i * 2, 3, "%02x", r[i]);
	char line[64];
	snprintf(line, sizeof(line), "%s\n", P.device);
	write_text("purr_device.txt", line);
}

static void save_session(void)
{
	char buf[640];
	snprintf(buf, sizeof(buf), "%s\n%s\n%s\n%s\n", P.session, P.player_id, P.linked_identity, P.display_name);
	write_text("purr_session.txt", buf);
}

/* --- state ------------------------------------------------------------------------ */

static void publish(const char *status, const char *err)
{
	if (status)
		Str_Copy(P.status, status, sizeof(P.status));
	if (err)
		Str_Copy(P.error, err, sizeof(P.error));
	json_t *j = JSON_New(JSON_OBJECT);
	JSON_SetString(j, "status", P.status);
	JSON_SetBool(j, "signed_in", P.session[0] != 0);
	JSON_SetBool(j, "linked", P.linked_identity[0] && !strcmp(P.linked_identity, STDB_MyIdentity()));
	JSON_SetString(j, "name", P.display_name);
	JSON_SetString(j, "error", P.error);
	strbuf_t sb = {0};
	JSON_Write(&sb, j, -1);
	Cvar_SetDirect(purr_state, sb.data ? sb.data : "{}");
	SB_Free(&sb);
	JSON_Free(j);
}

static const char *project_key(void)
{
	const char *k = Cvar_String("purr_project_key");
	return k ? k : "";
}

static bool key_ok(void)
{
	const char *k = project_key();
	if (!k[0]) {
		publish("error", "purr_project_key is not set (the project's pk_pub_ key)");
		return false;
	}
	if (!strncmp(k, "sk_", 3) || !strncmp(k, "ak_", 3)) {
		/* A secret or admin key in the game would hand out every player's data. */
		publish("error", "purr_project_key must be the public pk_pub_ key, never sk_ or ak_");
		return false;
	}
	return true;
}

static void base_of(cvar_t *v, char *out, size_t n)
{
	Str_Copy(out, v->string, n);
	size_t l = strlen(out);
	while (l && out[l - 1] == '/')
		out[--l] = 0;
}

static bool start(int kind, const char *method, cvar_t *base, const char *path, const char *body, bool session)
{
	if (P.req) {
		HTTP_Free(P.req);
		P.req = NULL;
	}
	char url[600], hdrs[600], b[512];
	base_of(base, b, sizeof(b));
	if (strncmp(b, "https://", 8) && strncmp(b, "http://127.0.0.1", 16) && strncmp(b, "http://localhost", 16)) {
		publish("error", "PurrNet URLs must be https://");
		return false;
	}
	snprintf(url, sizeof(url), "%s%s", b, path);
	int n = snprintf(hdrs, sizeof(hdrs), "Authorization: Bearer %s\r\nX-Purr-Scope: %s\r\n", project_key(),
	                 purr_scope->string[0] ? purr_scope->string : "production");
	if (session && n > 0 && (size_t)n < sizeof(hdrs))
		snprintf(hdrs + n, sizeof(hdrs) - (size_t)n, "X-Player-Session: %s\r\n", P.session);
	P.req = HTTP_Request(method, url, body ? "application/json" : NULL, body, body ? strlen(body) : 0, hdrs);
	if (!P.req) {
		publish("error", "could not start the PurrNet request");
		return false;
	}
	P.req_kind = kind;
	return true;
}

/* --- sign-in ----------------------------------------------------------------------- */

static void signin(const char *name)
{
	if (!key_ok())
		return;
	json_t *j = JSON_New(JSON_OBJECT);
	JSON_SetString(j, "provider", "system-uuid");
	json_t *cr = JSON_New(JSON_OBJECT);
	JSON_SetString(cr, "deviceId", P.device);
	if (name && name[0])
		JSON_SetString(cr, "displayName", name);
	JSON_Set(j, "credentials", cr);
	strbuf_t sb = {0};
	JSON_Write(&sb, j, -1);
	if (start(REQ_SIGNIN, "POST", purr_auth_url, "/api/lobby/auth", sb.data, false))
		publish("signing_in", "");
	SB_Free(&sb);
	JSON_Free(j);
}

static void forget_session(void)
{
	P.session[0] = P.player_id[0] = P.display_name[0] = P.linked_identity[0] = 0;
	P.validated = false;
	save_session();
}

static void on_link(const char *json, const char *err, void *ctx)
{
	(void)ctx;
	P.link_in_flight = false;
	if (err || !json) {
		Con_Printf("PurrNet link failed: %s\n", err ? err : "no answer");
		P.next_link_try = Sys_Seconds() + 60.0;
		publish("signed_in", err ? err : "link failed");
		return;
	}
	Str_Copy(P.linked_identity, STDB_MyIdentity(), sizeof(P.linked_identity));
	save_session();
	char perr[64];
	json_t *j = JSON_Parse(json, perr, sizeof(perr));
	Con_Printf("PurrNet account linked to the lounge (fighter record: %s)\n",
	           j ? JSON_GetString(j, "record", "?") : "?");
	JSON_Free(j);
	STDB_FetchCard(0);
	publish("linked", "");
}

static void finish(void)
{
	/* Detach first: a handler below may start the next request. */
	http_t *req = P.req;
	int kind = P.req_kind;
	P.req = NULL;
	P.req_kind = REQ_NONE;
	int st = HTTP_State(req);
	int code = HTTP_Code(req);
	size_t blen = 0;
	const char *body = HTTP_Body(req, &blen);
	char perr[64];
	json_t *j = (st == HTTP_DONE && body && blen) ? JSON_Parse(body, perr, sizeof(perr)) : NULL;
	char err[160] = "";
	if (st == HTTP_FAILED)
		snprintf(err, sizeof(err), "PurrNet unreachable: %s", HTTP_Error(req));
	else if (code < 200 || code >= 300)
		snprintf(err, sizeof(err), "PurrNet: %s (HTTP %d)", j ? JSON_GetString(j, "code", "error") : "error", code);

	switch (kind) {
	case REQ_SIGNIN:
		if (!err[0] && j && JSON_GetString(j, "sessionToken", NULL)) {
			Str_Copy(P.session, JSON_GetString(j, "sessionToken", ""), sizeof(P.session));
			Str_Copy(P.player_id, JSON_GetString(j, "playerId", ""), sizeof(P.player_id));
			Str_Copy(P.display_name, JSON_GetString(j, "displayName", ""), sizeof(P.display_name));
			P.linked_identity[0] = 0;
			P.validated = true;
			save_session();
			Con_Printf("Signed in to PurrNet as %s\n", P.display_name);
			publish("signed_in", "");
		} else {
			publish("error", err[0] ? err : "PurrNet sign-in failed");
		}
		break;
	case REQ_VALIDATE:
		if (!err[0] && j) {
			char dn[72];
			Str_Copy(dn, JSON_GetString(j, "displayName", P.display_name), sizeof(dn));
			Str_Copy(P.display_name, dn, sizeof(P.display_name));
			P.validated = true;
			save_session();
			publish(NULL, "");
		} else if (code == 401 || code == 403) {
			/* The session ended (7 days, or signed out elsewhere): sign in again quietly. */
			forget_session();
			signin(Cvar_String("name"));
		} else {
			publish(NULL, err);
		}
		break;
	case REQ_TICKET:
		if (!err[0] && j && JSON_GetString(j, "ticket", NULL)) {
			json_t *args = JSON_New(JSON_ARRAY);
			JSON_Append(args, JSON_NewString(P.player_id));
			JSON_Append(args, JSON_NewString(JSON_GetString(j, "ticket", "")));
			strbuf_t sb = {0};
			JSON_Write(&sb, args, -1);
			P.link_in_flight = true;
			publish("linking", "");
			STDB_CallProcedure("purr_link", sb.data, on_link, NULL);
			SB_Free(&sb);
			JSON_Free(args);
		} else {
			P.next_link_try = Sys_Seconds() + 60.0;
			if (code == 401 || code == 403)
				forget_session();
			publish(P.session[0] ? "signed_in" : "signed_out", err[0] ? err : "no ticket");
		}
		break;
	}
	JSON_Free(j);
	HTTP_Free(req);
}

static void request_link(void)
{
	if (P.req || P.link_in_flight || !P.session[0] || !key_ok())
		return;
	start(REQ_TICKET, "POST", purr_backend_url, "/api/player/ticket", NULL, true);
}

void PurrAuth_Frame(void)
{
	if (P.req && HTTP_State(P.req) != HTTP_RUNNING)
		finish();
	if (P.req || P.link_in_flight || !P.session[0])
		return;
	/* A saved session is checked once, after the command line and configs
	 * have set purr_project_key; an ended one signs in again. */
	if (!P.validate_tried && project_key()[0]) {
		P.validate_tried = true;
		start(REQ_VALIDATE, "GET", purr_auth_url, "/api/lobby/auth", NULL, true);
		return;
	}
	const char *cur = STDB_MyIdentity();
	bool linked_now = P.linked_identity[0] && cur && !strcmp(P.linked_identity, cur);
	if (linked_now && strcmp(P.status, "linked") && strcmp(P.status, "error"))
		publish("linked", NULL);
	if (!purr_autolink->ivalue)
		return;
	const char *me = STDB_MyIdentity();
	if (!STDB_Connected() || !me || !me[0] || !strcmp(P.linked_identity, me))
		return;
	if (Sys_Seconds() < P.next_link_try)
		return;
	/* The module needs our hello before it knows us. */
	if (!STDB_Registered())
		return;
	request_link();
}

/* --- commands ------------------------------------------------------------------------ */

static void Signin_f(int argc, const char **argv)
{
	signin(argc > 1 ? argv[1] : Cvar_String("name"));
}

static void Signout_f(int argc, const char **argv)
{
	(void)argc, (void)argv;
	if (P.linked_identity[0] && STDB_Connected())
		STDB_CallReducer("purr_unlink", "[]");
	forget_session();
	publish("signed_out", "");
	Con_Printf("Signed out of PurrNet on this PC\n");
}

static void Link_f(int argc, const char **argv)
{
	(void)argc, (void)argv;
	if (!P.session[0]) {
		Con_Printf("purr_link: sign in first (purr_signin)\n");
		return;
	}
	if (!STDB_Connected()) {
		Con_Printf("purr_link: not connected to the lounge\n");
		return;
	}
	P.next_link_try = 0;
	request_link();
}

static void Status_f(int argc, const char **argv)
{
	(void)argc, (void)argv;
	Con_Printf("purr: %s, player %s (%s), lounge link %s%s%s\n", P.status, P.player_id[0] ? P.player_id : "-",
	           P.display_name[0] ? P.display_name : "-",
	           P.linked_identity[0] && !strcmp(P.linked_identity, STDB_MyIdentity()) ? "yes" : "no",
	           P.error[0] ? ", last error: " : "", P.error);
}

void PurrAuth_Init(void)
{
	purr_auth_url = Cvar_Get("purr_auth_url", "https://purrnet.dev", CVAR_ARCHIVE, "PurrNet sign-in server");
	purr_backend_url =
	    Cvar_Get("purr_backend_url", "https://backend.purrnet.dev", CVAR_ARCHIVE, "PurrNet backend (tickets, data)");
	purr_scope = Cvar_Get("purr_scope", "production", CVAR_ARCHIVE, "PurrNet scope (production, staging, ...)");
	purr_autolink = Cvar_Get("purr_autolink", "1", CVAR_ARCHIVE,
	                         "Link the signed-in PurrNet account to the lounge on connect");
	/* Shared with the relay (src/net/purr.c); Cvar_Get returns it if that registered it first. */
	Cvar_Get("purr_project_key", PURR_DEFAULT_PROJECT_KEY, CVAR_ARCHIVE, "PurrNet project public key (pk_pub_...), for sign-in and the relay");
	purr_state = Cvar_Get("purr_state", "{}", CVAR_READONLY | CVAR_NOSAVE, "PurrNet sign-in state as JSON, for menus");
	load_device();
	read_lines("purr_session.txt", P.session, sizeof(P.session), P.player_id, sizeof(P.player_id), P.linked_identity,
	           sizeof(P.linked_identity), P.display_name, sizeof(P.display_name));
	Str_Copy(P.status, P.session[0] ? "signed_in" : "signed_out", sizeof(P.status));
	Cmd_AddD("purr_signin", Signin_f, "Sign in to PurrNet with this PC (purr_signin [display name])");
	Cmd_AddD("purr_signout", Signout_f, "Sign out of PurrNet on this PC and unlink it from the lounge");
	Cmd_AddD("purr_link", Link_f, "Link the signed-in PurrNet account to your lounge player now");
	Cmd_AddD("purr_status", Status_f, "Show PurrNet sign-in and lounge link state");
	publish(NULL, NULL);
}

void PurrAuth_Shutdown(void)
{
	if (P.req)
		HTTP_Free(P.req);
	P.req = NULL;
}
