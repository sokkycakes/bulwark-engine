/* Bulwark engine - Settings dialog backend (settings_* fte_query protocol).
 * ISC licence, see LICENSE. */
#include "cl_settings.h"
#include "client.h"
#include "keys.h"
#include "../common/cmd.h"
#include "../common/cvar.h"
#include "../common/fs.h"
#include "../render/render.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SETTINGS_SPRAY_MAX_BYTES 7680
#define SETTINGS_VIDEO_TIMEOUT   15.0
#define SETTINGS_CAPTURE_TIMEOUT 8.0
#define SETTINGS_MAX_STAGE_BYTES 65536
#define SETTINGS_MAX_ACTIONS     256
#define SETTINGS_MAX_SPRAYS      256

/* Cvars the Settings UI may inspect and modify. Anything outside this list
 * is ignored so a page can never touch rcon/passwords or arbitrary cvars. */
static const char *const settings_cvars[] = {
	/* Mouse */
	"sensitivity", "m_pitch", "m_filter", "in_rawinput", "m_accel", "cl_run",
	/* Controller */
	"joy_enable", "joy_yawspeed", "joy_pitchspeed", "joy_invert",
	"joy_deadzone", "joy_curve", "joy_movescale", "joy_rumble",
	/* Audio */
	"volume", "bgmvolume", "dsp_volume",
	/* Video */
	"vid_width", "vid_height", "vid_fullscreen", "vid_vsync",
	"gl_texturemode", "vid_gamma", "vid_brightness", "r_lightmapscale",
	"cl_maxfps", "r_pixelated_sharp",
	/* Voice */
	"cl_voip_play", "cl_voip_micamp", "cl_voip_ducking",
	"cl_voip_noisefilter", "cl_voip_autogain", "cl_voip_send",
	"cl_voip_vad_threshhold", "cl_voip_test",
	/* Multiplayer & Advanced */
	"name", "topcolor", "bottomcolor", "rate",
	"crosshair", "crosshairsize", "crosshairalpha", "crosshaircolor",
	"cg_playerColorTint", "cg_hudAspect",
	"r_viewmodel_fov", "cg_viewmodelScale", "cg_viewmodelMotionScale",
	"cg_viewmodelLag", "cg_damageShake",
	"fov", "cl_showfps", "cl_drawhud", "_cl_playerspray",
	NULL
};

/* Game-owned archive cvars that may not exist yet before csprogs loads on
 * the title screen; pre-registered with safe defaults so Settings works
 * immediately at startup and persists them. */
static const struct {
	const char *name;
	const char *def;
} settings_ensure_cvars[] = {
	{"_cl_playerspray", ""},
	{"cg_playerColorTint", "0.5"},
	{"cg_hudAspect", "0"},
	{"cg_viewmodelScale", "1"},
	{"cg_viewmodelMotionScale", "1"},
	{"cg_viewmodelLag", "1"},
	{"cg_damageShake", "1"},
};

typedef enum {
	CAP_IDLE = 0,
	CAP_ARMED,
	CAP_DONE,
	CAP_CANCELLED,
	CAP_TIMEOUT
} cap_state_t;

static struct {
	strbuf_t stage;

	/* 15-second display mode confirmation */
	bool video_pending;
	double video_deadline;
	char prev_width[32];
	char prev_height[32];
	char prev_fullscreen[32];

	/* Mic test state owned by Settings */
	bool mic_active;

	/* Armed key-capture state */
	cap_state_t cap_state;
	double cap_deadline;
	char cap_key[64];
	bool cap_valid;
	bool cap_reserved;
	int cap_swallow_key; /* swallow the key-up of the just-captured key */
} st;

/* --- JSON helpers ------------------------------------------------------------------------- */

static void json_str(strbuf_t *sb, const char *s)
{
	SB_AppendStr(sb, "\"");
	for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
		unsigned char c = *p;
		if (c == '"' || c == '\\')
			SB_Printf(sb, "\\%c", c);
		else if (c == '\b')
			SB_AppendStr(sb, "\\b");
		else if (c == '\f')
			SB_AppendStr(sb, "\\f");
		else if (c == '\n')
			SB_AppendStr(sb, "\\n");
		else if (c == '\r')
			SB_AppendStr(sb, "\\r");
		else if (c == '\t')
			SB_AppendStr(sb, "\\t");
		else if (c < 0x20)
			SB_Printf(sb, "\\u%04x", c);
		else
			SB_Append(sb, (const char *)p, 1);
	}
	SB_AppendStr(sb, "\"");
}

static bool cvar_allowed(const char *name)
{
	if (!name || !*name)
		return false;
	for (int i = 0; settings_cvars[i]; i++)
		if (!Str_ICmp(settings_cvars[i], name))
			return true;
	return false;
}

static bool is_video_mode_cvar(const char *name)
{
	return !Str_ICmp(name, "vid_width") || !Str_ICmp(name, "vid_height") || !Str_ICmp(name, "vid_fullscreen");
}

/* --- kb_act.lst / kb_def.lst parsing ------------------------------------------------------ */

typedef struct {
	bool heading;
	char cmd[128];
	char label[128];
} action_row_t;

static void trim_heading(const char *in, char *out, size_t size)
{
	const char *s = in ? in : "";
	while (*s == ' ' || *s == '\t' || *s == '=' || *s == '-' || *s == '\r')
		s++;
	size_t n = strlen(s);
	while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '=' || s[n - 1] == '-' || s[n - 1] == '\r'))
		n--;
	if (n >= size)
		n = size - 1;
	memcpy(out, s, n);
	out[n] = 0;
}

static int load_actions(action_row_t *rows, int maxrows)
{
	static const char *const files[] = {"gfx/shell/kb_act.lst", "scripts/kb_act.lst", "bindlist.lst"};
	static const char *const fallback[][2] = {
		{"blank", "Movement"},
		{"+forward", "Move forward"},
		{"+back", "Move back"},
		{"+moveleft", "Move left (strafe)"},
		{"+moveright", "Move right (strafe)"},
		{"+jump", "Jump"},
		{"+duck", "Duck"},
		{"+speed", "Walk"},
		{"blank", "Combat"},
		{"+attack", "Primary attack"},
		{"+attack2", "Secondary attack"},
		{"+reload", "Reload weapon"},
		{"+use", "Use item / interact"},
		{"weapnext", "Next weapon"},
		{"weapprev", "Previous weapon"},
		{"blank", "Communication"},
		{"messagemode", "Chat message"},
		{"messagemode2", "Team message"},
		{"+voip", "Use voice communication"},
		{"blank", "Miscellaneous"},
		{"impulse 201", "Spray logo"},
		{"+showscores", "Display scores"},
		{"screenshot", "Take screen shot"},
		{"toggleconsole", "Toggle console"},
	};

	for (size_t f = 0; f < BW_ARRAY_COUNT(files); f++) {
		char *text = FS_LoadFile(files[f], NULL);
		int count = 0;
		if (!text)
			continue;
		for (char *line = text; line && *line && count < maxrows;) {
			char *end = strchr(line, '\n');
			char tok[3][128];
			int n = 0;
			if (end)
				*end = 0;
			for (const char *d = line; n < 3 && (d = COM_Parse(d, tok[n], sizeof(tok[n]))); n++)
				;
			if (n == 1 && line[strspn(line, " \t")] == '"') {
				char h[128];
				trim_heading(tok[0], h, sizeof(h));
				if (h[0]) {
					rows[count].heading = true;
					rows[count].cmd[0] = 0;
					Str_Copy(rows[count].label, h, sizeof(rows[count].label));
					count++;
				}
			} else if (n >= 1 && (!Str_ICmp(tok[0], "blank") || !strcmp(tok[0], "-"))) {
				char h[128];
				trim_heading(n > 1 ? tok[1] : "", h, sizeof(h));
				if (h[0]) {
					rows[count].heading = true;
					rows[count].cmd[0] = 0;
					Str_Copy(rows[count].label, h, sizeof(rows[count].label));
					count++;
				}
			} else if (n >= 1) {
				rows[count].heading = false;
				Str_Copy(rows[count].cmd, tok[0], sizeof(rows[count].cmd));
				Str_Copy(rows[count].label, n > 1 ? tok[1] : tok[0], sizeof(rows[count].label));
				count++;
			}
			line = end ? end + 1 : NULL;
		}
		Mem_Free(text);
		if (count > 0)
			return count;
	}

	int count = 0;
	for (size_t i = 0; i < BW_ARRAY_COUNT(fallback) && count < maxrows; i++) {
		if (!strcmp(fallback[i][0], "blank")) {
			rows[count].heading = true;
			rows[count].cmd[0] = 0;
			Str_Copy(rows[count].label, fallback[i][1], sizeof(rows[count].label));
		} else {
			rows[count].heading = false;
			Str_Copy(rows[count].cmd, fallback[i][0], sizeof(rows[count].cmd));
			Str_Copy(rows[count].label, fallback[i][1], sizeof(rows[count].label));
		}
		count++;
	}
	return count;
}

/* Resolve a key name from kb_def.lst or JS, including common FTE gamepad aliases. */
static int key_num_resolve(const char *name)
{
	if (!name || !*name)
		return -1;
	int k = Key_NumForName(name);
	if (k >= 0)
		return k;
	if (!Str_ICmp(name, "GP_L1"))
		return K_GP_LSHOULDER;
	if (!Str_ICmp(name, "GP_R1"))
		return K_GP_RSHOULDER;
	if (!Str_ICmp(name, "GP_L2"))
		return K_GP_LTRIGGER;
	if (!Str_ICmp(name, "GP_R2"))
		return K_GP_RTRIGGER;
	if (!Str_ICmp(name, "GP_L3") || !Str_ICmp(name, "GP_LSTICK"))
		return K_GP_LTHUMB;
	if (!Str_ICmp(name, "GP_R3") || !Str_ICmp(name, "GP_RSTICK"))
		return K_GP_RTHUMB;
	if (!Str_ICmp(name, "GP_SELECT"))
		return K_GP_VIEW;
	return -1;
}

static bool key_reserved(int key)
{
	return key == K_ESCAPE || key == '`' || key == '~';
}

static void write_defaults_json(strbuf_t *out)
{
	static const char *const files[] = {"gfx/shell/kb_def.lst", "scripts/kb_def.lst"};
	SB_AppendStr(out, "{");
	bool first = true;
	for (size_t f = 0; f < BW_ARRAY_COUNT(files); f++) {
		char *text = FS_LoadFile(files[f], NULL);
		if (!text)
			continue;
		for (char *line = text; line && *line;) {
			char *end = strchr(line, '\n');
			char tok[2][128];
			int n = 0;
			if (end)
				*end = 0;
			for (const char *d = line; n < 2 && (d = COM_Parse(d, tok[n], sizeof(tok[n]))); n++)
				;
			if (n == 2) {
				int k = key_num_resolve(tok[0]);
				const char *kname = k >= 0 ? Key_NameForNum(k) : NULL;
				if (k >= 0 && kname && *kname && !key_reserved(k)) {
					if (!first)
						SB_AppendStr(out, ",");
					first = false;
					json_str(out, kname);
					SB_AppendStr(out, ":");
					json_str(out, tok[1]);
				}
			}
			line = end ? end + 1 : NULL;
		}
		Mem_Free(text);
		break;
	}
	SB_AppendStr(out, "}");
}

/* --- settings_get ------------------------------------------------------------------------- */

static int video_seconds_left(void)
{
	if (!st.video_pending)
		return 0;
	double rem = st.video_deadline - Sys_Seconds();
	int sec = (int)ceil(rem);
	return sec > 0 ? sec : 0;
}

static void q_settings_get(strbuf_t *out)
{
	action_row_t actions[SETTINGS_MAX_ACTIONS];
	int num_actions = load_actions(actions, SETTINGS_MAX_ACTIONS);

	SB_AppendStr(out, "{\"cvars\":{");
	for (int i = 0; settings_cvars[i]; i++) {
		const char *name = settings_cvars[i];
		cvar_t *v = Cvar_Find(name);
		if (i)
			SB_AppendStr(out, ",");
		json_str(out, name);
		SB_AppendStr(out, ":[");
		json_str(out, v ? v->string : "");
		SB_Printf(out, ",%s]", v ? "true" : "false");
	}
	SB_AppendStr(out, "},\"actions\":[");
	for (int i = 0; i < num_actions; i++) {
		if (i)
			SB_AppendStr(out, ",");
		if (actions[i].heading) {
			SB_AppendStr(out, "{\"heading\":");
			json_str(out, actions[i].label);
			SB_AppendStr(out, "}");
		} else {
			SB_AppendStr(out, "{\"cmd\":");
			json_str(out, actions[i].cmd);
			SB_AppendStr(out, ",\"label\":");
			json_str(out, actions[i].label);
			SB_AppendStr(out, "}");
		}
	}
	SB_AppendStr(out, "],\"defaults\":");
	write_defaults_json(out);

	/* Keyboard & mouse binds grouped by command (canonicalized to action cmd
	 * case when matching a known action). Copy key names because Key_NameForNum
	 * returns a shared static buffer for single-character keys. */
	typedef struct {
		char cmd[128];
		char keys[2][32];
		int count;
	} bind_group_t;
	bind_group_t groups[256];
	int ngroups = 0;

	for (int k = 0; k < K_MAX; k++) {
		if (Key_IsPad(k) || key_reserved(k))
			continue;
		const char *b = Key_GetBinding(k);
		const char *kname = Key_NameForNum(k);
		if (!b || !*b || !kname || !*kname)
			continue;
		/* Canonicalize command casing against actions list */
		const char *canon = b;
		for (int a = 0; a < num_actions; a++) {
			if (!actions[a].heading && !Str_ICmp(actions[a].cmd, b)) {
				canon = actions[a].cmd;
				break;
			}
		}
		int g = -1;
		for (int i = 0; i < ngroups; i++) {
			if (!Str_ICmp(groups[i].cmd, canon)) {
				g = i;
				break;
			}
		}
		if (g < 0 && ngroups < (int)BW_ARRAY_COUNT(groups)) {
			g = ngroups++;
			Str_Copy(groups[g].cmd, canon, sizeof(groups[g].cmd));
			groups[g].count = 0;
		}
		if (g >= 0 && groups[g].count < 2)
			Str_Copy(groups[g].keys[groups[g].count++], kname, sizeof(groups[g].keys[0]));
	}

	SB_AppendStr(out, ",\"binds\":{");
	for (int i = 0; i < ngroups; i++) {
		if (i)
			SB_AppendStr(out, ",");
		json_str(out, groups[i].cmd);
		SB_AppendStr(out, ":[");
		for (int j = 0; j < groups[i].count; j++) {
			if (j)
				SB_AppendStr(out, ",");
			json_str(out, groups[i].keys[j]);
		}
		SB_AppendStr(out, "]");
	}
	SB_AppendStr(out, "},\"padBinds\":{");
	bool first_pad = true;
	for (int k = K_GP_DPAD_UP; k <= K_GP_LAST; k++) {
		const char *b = Key_GetBinding(k);
		const char *kname = Key_NameForNum(k);
		if (!b || !*b || !kname || !*kname)
			continue;
		if (!first_pad)
			SB_AppendStr(out, ",");
		first_pad = false;
		json_str(out, kname);
		SB_AppendStr(out, ":");
		json_str(out, b);
	}
	SB_Printf(out, "},\"bindsAvailable\":true,\"mic\":%s,\"video\":{\"pending\":%s,\"seconds\":%d}}",
	          Cvar_Value("cl_voip_test") != 0 ? "true" : "false",
	          st.video_pending ? "true" : "false",
	          video_seconds_left());
}

/* --- video revert / keep ------------------------------------------------------------------ */

static void video_revert(void)
{
	if (!st.video_pending)
		return;
	st.video_pending = false;
	if (st.prev_width[0])
		Cvar_Set("vid_width", st.prev_width);
	if (st.prev_height[0])
		Cvar_Set("vid_height", st.prev_height);
	if (st.prev_fullscreen[0])
		Cvar_Set("vid_fullscreen", st.prev_fullscreen);
	Cbuf_AddText("vid_restart\n");
}

static void video_keep(void)
{
	if (!st.video_pending)
		return;
	st.video_pending = false;
	Cbuf_AddText("cfg_save_ifmodified\n");
}

/* --- spray application & listing ---------------------------------------------------------- */

static bool spray_path_valid(const char *path)
{
	static const char *const exts[] = {".png", ".jpg", ".jpeg", ".tga", ".bmp"};
	if (!path || !*path)
		return true; /* empty clears spray */
	if (Str_NICmp(path, "logos/", 6) || strstr(path, "..") || strchr(path, '"') || strchr(path, '\n') ||
	    strchr(path, ';'))
		return false;
	const char *dot = strrchr(path, '.');
	if (!dot)
		return false;
	bool ok_ext = false;
	for (size_t i = 0; i < BW_ARRAY_COUNT(exts); i++)
		if (!Str_ICmp(dot, exts[i]))
			ok_ext = true;
	if (!ok_ext)
		return false;
	size_t size = 0;
	void *d = FS_LoadFile(path, &size);
	Mem_Free(d);
	return d != NULL && size > 0 && size <= SETTINGS_SPRAY_MAX_BYTES;
}

static void apply_spray(const char *path)
{
	Cvar_Get("_cl_playerspray", "", CVAR_ARCHIVE, "The spray image (under logos/), sent as the spray user info blob");
	Cvar_Set("_cl_playerspray", path);
	if (!path || !*path) {
		Cbuf_AddText("setinfoblob spray \"\"\n");
		return;
	}
	const char *dot = strrchr(path, '.');
	int spraytype = (dot && !Str_ICmp(dot, ".bmp")) ? 1 : 0;
	Cbuf_AddText(va("setinfoblob spray \"%s\"\nsetinfo spraytype %d\n", path, spraytype));
	const cvar_t *sc = Cvar_Find("spraycolor");
	if (!sc || !(sc->flags & CVAR_USERINFO) || !sc->string[0])
		Cbuf_AddText("setinfo spraycolor \"1 1 1\"\n");
}

typedef struct {
	char path[128];
	size_t size;
} spray_entry_t;

typedef struct {
	spray_entry_t items[SETTINGS_MAX_SPRAYS];
	int count;
} spray_list_t;

static void list_spray_cb(const char *name, const char *searchpath, void *ctx)
{
	static const char *const exts[] = {".png", ".jpg", ".jpeg", ".tga", ".bmp"};
	(void)searchpath;
	spray_list_t *list = ctx;
	if (list->count >= SETTINGS_MAX_SPRAYS)
		return;
	const char *dot = strrchr(name, '.');
	bool ok = false;
	for (size_t i = 0; dot && i < BW_ARRAY_COUNT(exts); i++)
		ok |= !Str_ICmp(dot, exts[i]);
	if (!ok)
		return;
	for (int i = 0; i < list->count; i++)
		if (!Str_ICmp(list->items[i].path, name))
			return;
	size_t size = 0;
	void *d = FS_LoadFile(name, &size);
	Mem_Free(d);
	if (!d || size == 0 || size > SETTINGS_SPRAY_MAX_BYTES)
		return;
	Str_Copy(list->items[list->count].path, name, sizeof(list->items[list->count].path));
	list->items[list->count].size = size;
	list->count++;
}

static int cmp_spray(const void *a, const void *b)
{
	const spray_entry_t *sa = a, *sb = b;
	return Str_ICmp(sa->path, sb->path);
}

static void q_settings_sprays(strbuf_t *out)
{
	spray_list_t list;
	list.count = 0;
	FS_List("logos/*", true, list_spray_cb, &list);
	if (list.count > 1)
		qsort(list.items, (size_t)list.count, sizeof(list.items[0]), cmp_spray);

	const cvar_t *cur = Cvar_Find("_cl_playerspray");
	SB_AppendStr(out, "{\"current\":");
	json_str(out, cur ? cur->string : "");
	SB_Printf(out, ",\"limit\":%d,\"sprays\":[", SETTINGS_SPRAY_MAX_BYTES);
	for (int i = 0; i < list.count; i++) {
		if (i)
			SB_AppendStr(out, ",");
		SB_AppendStr(out, "[");
		json_str(out, list.items[i].path);
		SB_Printf(out, ",%lu]", (unsigned long)list.items[i].size);
	}
	SB_AppendStr(out, "],\"import\":false,\"folder\":false}");
}

/* --- settings_stage / settings_apply ------------------------------------------------------ */

static void q_settings_stage(const char *arg, strbuf_t *out)
{
	if (!strcmp(arg, "reset")) {
		SB_Free(&st.stage);
		SB_AppendStr(out, "{\"ok\":true}");
		return;
	}
	if (st.stage.len + strlen(arg) > SETTINGS_MAX_STAGE_BYTES) {
		SB_AppendStr(out, "{\"ok\":false,\"error\":\"stage overflow\"}");
		return;
	}
	SB_AppendStr(&st.stage, arg);
	SB_AppendStr(out, "{\"ok\":true}");
}

static void q_settings_apply(const char *tail, strbuf_t *out)
{
	if (tail && *tail) {
		if (st.stage.len + strlen(tail) > SETTINGS_MAX_STAGE_BYTES) {
			SB_Free(&st.stage);
			SB_AppendStr(out, "{\"ok\":false,\"error\":\"payload too large\"}");
			return;
		}
		SB_AppendStr(&st.stage, tail);
	}

	strbuf_t errors = {0};
	int errcount = 0;
	bool video_changed = false;
	bool texmode_changed = false;
	bool any_applied = false;

	char *buf = st.stage.data ? Mem_Strdup(st.stage.data) : Mem_Strdup("");
	SB_Free(&st.stage);

	for (char *line = buf; line && *line;) {
		char *nl = strchr(line, '\n');
		if (nl)
			*nl = 0;
		size_t len = strlen(line);
		if (len > 0 && line[len - 1] == '\r')
			line[--len] = 0;

		if (len >= 2 && line[1] == '\t') {
			char kind = line[0];
			char *rest = line + 2;
			if (kind == 'c') {
				char *tab = strchr(rest, '\t');
				if (tab) {
					*tab = 0;
					const char *cname = rest;
					const char *cval = tab + 1;
					if (!cvar_allowed(cname)) {
						if (errcount++)
							SB_AppendStr(&errors, ",");
						json_str(&errors, va("cvar denied: %s", cname));
					} else {
						cvar_t *v = Cvar_Find(cname);
						if (!v) {
							if (errcount++)
								SB_AppendStr(&errors, ",");
							json_str(&errors, va("unknown cvar: %s", cname));
						} else if (strcmp(v->string, cval) != 0) {
							if (is_video_mode_cvar(cname)) {
								if (!st.video_pending && !video_changed) {
									cvar_t *vw = Cvar_Find("vid_width");
									cvar_t *vh = Cvar_Find("vid_height");
									cvar_t *vf = Cvar_Find("vid_fullscreen");
									Str_Copy(st.prev_width, vw ? vw->string : "", sizeof(st.prev_width));
									Str_Copy(st.prev_height, vh ? vh->string : "", sizeof(st.prev_height));
									Str_Copy(st.prev_fullscreen, vf ? vf->string : "", sizeof(st.prev_fullscreen));
								}
								video_changed = true;
							}
							if (!Str_ICmp(cname, "gl_texturemode"))
								texmode_changed = true;
							Cvar_Set(cname, cval);
							any_applied = true;
						}
					}
				}
			} else if (kind == 'b') {
				char *tab = strchr(rest, '\t');
				if (tab) {
					*tab = 0;
					const char *kname = rest;
					const char *cmd = tab + 1;
					int k = key_num_resolve(kname);
					if (k < 0 || key_reserved(k)) {
						if (errcount++)
							SB_AppendStr(&errors, ",");
						json_str(&errors, va("cannot bind key: %s", kname));
					} else {
						Key_SetBinding(k, cmd);
						any_applied = true;
					}
				}
			} else if (kind == 's') {
				if (!spray_path_valid(rest)) {
					if (errcount++)
						SB_AppendStr(&errors, ",");
					json_str(&errors, "invalid spray image");
				} else {
					apply_spray(rest);
					any_applied = true;
				}
			}
		}

		line = nl ? nl + 1 : NULL;
	}
	Mem_Free(buf);

	if (texmode_changed)
		R_ApplyTextureMode();

	if (video_changed) {
		st.video_pending = true;
		st.video_deadline = Sys_Seconds() + SETTINGS_VIDEO_TIMEOUT;
		Cbuf_AddText("vid_restart\n");
	} else if (any_applied) {
		Cbuf_AddText("cfg_save_ifmodified\n");
	}

	SB_Printf(out, "{\"ok\":true,\"videoConfirm\":%s,\"seconds\":%d,\"errors\":[%s]}",
	          video_changed ? "true" : "false",
	          video_changed ? (int)SETTINGS_VIDEO_TIMEOUT : 0,
	          errors.data ? errors.data : "");
	SB_Free(&errors);
}

/* --- key capture -------------------------------------------------------------------------- */

static void q_settings_capture(const char *arg, strbuf_t *out)
{
	if (!strcmp(arg, "start")) {
		st.cap_state = CAP_ARMED;
		st.cap_deadline = Sys_Seconds() + SETTINGS_CAPTURE_TIMEOUT;
		st.cap_key[0] = 0;
		st.cap_valid = false;
		st.cap_reserved = false;
		st.cap_swallow_key = -1;
		SB_AppendStr(out, "{\"state\":\"armed\"}");
		return;
	}
	if (!strcmp(arg, "cancel")) {
		st.cap_state = CAP_IDLE;
		st.cap_swallow_key = -1;
		SB_AppendStr(out, "{\"state\":\"idle\"}");
		return;
	}
	if (!strcmp(arg, "poll")) {
		if (st.cap_state == CAP_ARMED && Sys_Seconds() >= st.cap_deadline)
			st.cap_state = CAP_TIMEOUT;
		switch (st.cap_state) {
		case CAP_ARMED:
			SB_AppendStr(out, "{\"state\":\"armed\"}");
			break;
		case CAP_DONE:
			SB_AppendStr(out, "{\"state\":\"done\",\"key\":");
			json_str(out, st.cap_key);
			SB_Printf(out, ",\"valid\":%s,\"reserved\":%s}",
			          st.cap_valid ? "true" : "false",
			          st.cap_reserved ? "true" : "false");
			st.cap_state = CAP_IDLE;
			break;
		case CAP_CANCELLED:
			SB_AppendStr(out, "{\"state\":\"cancelled\"}");
			st.cap_state = CAP_IDLE;
			break;
		case CAP_TIMEOUT:
			SB_AppendStr(out, "{\"state\":\"timeout\"}");
			st.cap_state = CAP_IDLE;
			break;
		default:
			SB_AppendStr(out, "{\"state\":\"idle\"}");
			break;
		}
		return;
	}
	SB_AppendStr(out, "{\"state\":\"idle\"}");
}

bool Settings_IsCapturing(void)
{
	return st.cap_state == CAP_ARMED;
}

bool Settings_KeyEvent(int key, bool down, int unicode)
{
	(void)unicode;
	if (!down && st.cap_swallow_key >= 0 && key == st.cap_swallow_key) {
		st.cap_swallow_key = -1;
		return true;
	}
	if (st.cap_state != CAP_ARMED)
		return false;
	if (!down)
		return true; /* swallow stray releases (e.g. click that opened capture modal) */

	if (key == K_ESCAPE) {
		st.cap_state = CAP_CANCELLED;
		st.cap_swallow_key = key;
		return true;
	}
	if (key == '`' || key == '~') {
		st.cap_state = CAP_DONE;
		Str_Copy(st.cap_key, "`", sizeof(st.cap_key));
		st.cap_valid = false;
		st.cap_reserved = true;
		st.cap_swallow_key = key;
		return true;
	}
	const char *name = Key_NameForNum(key);
	if (!name || !*name) {
		st.cap_state = CAP_DONE;
		st.cap_key[0] = 0;
		st.cap_valid = false;
		st.cap_reserved = false;
		st.cap_swallow_key = key;
		return true;
	}
	st.cap_state = CAP_DONE;
	Str_Copy(st.cap_key, name, sizeof(st.cap_key));
	st.cap_valid = true;
	st.cap_reserved = false;
	st.cap_swallow_key = key;
	return true;
}

/* --- mic test ----------------------------------------------------------------------------- */

static void q_settings_mic(const char *arg, strbuf_t *out)
{
	bool on = atoi(arg) != 0;
	st.mic_active = on;
	Cvar_Set("cl_voip_test", on ? "1" : "0");
	SB_Printf(out, "{\"ok\":true,\"mic\":%s}", on ? "true" : "false");
}

static void q_settings_miclevel(const char *arg, strbuf_t *out)
{
	const char *colon = strchr(arg, ':');
	if (colon) {
		char play[32];
		size_t n = (size_t)(colon - arg);
		if (n >= sizeof(play))
			n = sizeof(play) - 1;
		memcpy(play, arg, n);
		play[n] = 0;
		if (play[0])
			Cvar_Set("cl_voip_play", play);
		if (colon[1])
			Cvar_Set("cl_voip_micamp", colon + 1);
	}
	SB_AppendStr(out, "{\"ok\":true}");
}

/* --- public entry points ------------------------------------------------------------------ */

void Settings_Init(void)
{
	for (size_t i = 0; i < BW_ARRAY_COUNT(settings_ensure_cvars); i++)
		Cvar_Get(settings_ensure_cvars[i].name, settings_ensure_cvars[i].def, CVAR_ARCHIVE, NULL);
}

void Settings_Frame(void)
{
	if (st.video_pending && Sys_Seconds() >= st.video_deadline)
		video_revert();
	if (st.cap_state == CAP_ARMED && Sys_Seconds() >= st.cap_deadline)
		st.cap_state = CAP_TIMEOUT;
}

void Settings_OnClose(void)
{
	st.cap_state = CAP_IDLE;
	st.cap_swallow_key = -1;
	SB_Free(&st.stage);
	if (st.mic_active) {
		st.mic_active = false;
		Cvar_Set("cl_voip_test", "0");
	}
	if (st.video_pending)
		video_revert();
}

bool Settings_VideoPending(void)
{
	return st.video_pending;
}

bool Settings_Query(const char *req, strbuf_t *out)
{
	if (!strcmp(req, "settings_get")) {
		q_settings_get(out);
		return true;
	}
	if (!strncmp(req, "settings_stage:", 15)) {
		q_settings_stage(req + 15, out);
		return true;
	}
	if (!strncmp(req, "settings_apply:", 15)) {
		q_settings_apply(req + 15, out);
		return true;
	}
	if (!strcmp(req, "settings_video:keep")) {
		video_keep();
		SB_AppendStr(out, "{\"ok\":true}");
		return true;
	}
	if (!strcmp(req, "settings_video:revert")) {
		video_revert();
		SB_AppendStr(out, "{\"ok\":true}");
		return true;
	}
	if (!strncmp(req, "settings_mic:", 13)) {
		q_settings_mic(req + 13, out);
		return true;
	}
	if (!strncmp(req, "settings_miclevel:", 18)) {
		q_settings_miclevel(req + 18, out);
		return true;
	}
	if (!strncmp(req, "settings_capture:", 17)) {
		q_settings_capture(req + 17, out);
		return true;
	}
	if (!strcmp(req, "settings_sprays")) {
		q_settings_sprays(out);
		return true;
	}
	if (!strcmp(req, "settings_paddefaults")) {
		Cbuf_AddText("in_paddefaults\n");
		SB_AppendStr(out, "{\"ok\":true}");
		return true;
	}
	if (!strcmp(req, "settings_close")) {
		WC_CloseSettings();
		SB_AppendStr(out, "{\"ok\":true}");
		return true;
	}
	return false;
}
