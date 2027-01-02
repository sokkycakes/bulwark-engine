/* Bulwark engine - renderer front end: start-up, frames, the client's model
 * list, and the drawing and scene builtins of the client game.
 * ISC licence, see LICENSE. */
#include "r_local.h"
#include "../client/console.h"
#include "../client/vid.h"
#include "../common/cmd.h"
#include "../common/fs.h"
#include "../common/studio.h"
#include "../ui/ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static bool r_active;
double r_time;
unsigned r_framenum;
cvar_t *r_lightmapscale, *r_fullbright, *r_drawentities, *r_drawworld, *r_novis, *r_clearcolor;
cvar_t *r_killer7_ambient, *r_killer7_diffuse, *r_killer7_keylight, *r_killer7_keydir;
cvar_t *gl_texturemode, *r_wireframe, *r_speeds;
static cvar_t *scr_scale, *r_screenshot_format, *jpeg_quality;
/* setcursormode is kept per progs: the client game's and the menu's. The menu
 * has focus while it is open, so its choice wins then; otherwise the client
 * game's does. Nuclide's client sets its own every frame, which must not undo
 * the menu's */
static bool cursor_mode[2];
static char screenshot_pending[256];
static r_capture_fn capture_fn; /* wants the next frame as a JPEG */
static r_grab_fn grab_fn;       /* wants every frame (video capture) */
static void capture_jpeg(r_capture_fn fn);

bool R_Active(void) { return r_active; }

void R_GetSize(int *w, int *h)
{
	*w = r_vwidth;
	*h = r_vheight;
}

/* --- models of the client's precache list ----------------------------------- */

rmodel_t *R_ModelForIndex(int index)
{
	clmodel_t *cm;
	if (index <= 0 || index >= cl.nummodels)
		return NULL;
	cm = &cl.models[index];
	if (!cm->name)
		return NULL;
	if (cm->name[0] == '*') /* world submodels exist once the map is loaded */
		return R_LoadModel(cm->name);
	if (!cm->render)
		cm->render = R_LoadModel(cm->name);
	return cm->render;
}

void R_PrecacheModel(int index)
{
	if (index > 0 && index < cl.nummodels && cl.models[index].name && cl.models[index].name[0] != '*')
		cl.models[index].render = R_LoadModel(cl.models[index].name);
}

bool R_ModelBounds(int index, float *mins, float *maxs)
{
	rmodel_t *m = R_ModelForIndex(index);
	if (!m || !m->loaded)
		return false;
	memcpy(mins, m->mins, sizeof(float) * 3);
	memcpy(maxs, m->maxs, sizeof(float) * 3);
	return true;
}

void R_ClearMap(void)
{
	R_ClearParticles();
	R_FreeWorld();
	R_FreeVoxels();
	R_FreeModels();
	R_ClearRTLights();
	R_ClearStatics();
	R_ClearSkins();
	R_ClearRemaps();
	for (int i = 0; i < cl.nummodels; i++)
		cl.models[i].render = NULL;
}

void R_NewMap(void)
{
	Host_Loading("world_render", cl.mapname, 0.40f);
	if (cl.world && cl.worldpath[0])
		R_LoadWorld(cl.world, cl.worldpath);
	R_LoadRTLights();
	for (int i = 1; i < cl.nummodels; i++) {
		if ((i & 3) == 1)
			Host_Loading("models", cl.mapname, 0.60f + 0.25f * (float)i / (float)cl.nummodels);
		R_PrecacheModel(i);
	}
}

/* --- frames ------------------------------------------------------------------ */

static void update_size(void)
{
	float scale;
	VID_GetSize(&r_pwidth, &r_pheight);
	if (r_pwidth < 1)
		r_pwidth = 1;
	if (r_pheight < 1)
		r_pheight = 1;
	/* the 2D layer works in virtual pixels: scale 0 picks a whole-number
	 * scale keeping at least 480 lines, as menus and HUDs expect */
	scale = scr_scale->value;
	if (scale <= 0)
		scale = BW_MAX(1.0f, floorf(r_pheight / 480.0f));
	r_2dscale = scale;
	r_vwidth = (int)(r_pwidth / scale);
	r_vheight = (int)(r_pheight / scale);
	if (!r_active) {
		r_vwidth = 640;
		r_vheight = 480;
	}
}

static void take_screenshot(const char *name);

void R_BeginFrame(void)
{
	r_time = cl.realtime;
	r_framenum++;
	if (!r_active)
		return;
	update_size();
	qglViewport(0, 0, r_pwidth, r_pheight);
	qglDisable(GL_SCISSOR_TEST);
	{
		float c[3] = {0, 0, 0};
		sscanf(r_clearcolor->string, "%f %f %f", &c[0], &c[1], &c[2]);
		qglClearColor(c[0], c[1], c[2], 1);
	}
	GL_SetDepth(true, true);
	qglClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	R_Begin2D(r_vwidth, r_vheight);
	R_ClearScene();
}

void R_EndFrame(void)
{
	bool game = cl.state == ca_active && cl.csqc;
	if (!r_active)
		return;
	V_Draw(r_vwidth, r_vheight);
	if (!game && !Con_IsActive() && !MQC_Active() && !MQC_Loading() && !UI_WantsInput() && !V_Active() && !ED_Active() &&
	    !WC_TitleStarting()) {
		/* nothing else on screen: show the console. Not in the frames
		 * before the title opens, where it only flashed up */
		static const float black[3] = {0, 0, 0};
		R_DrawFill(0, 0, (float)r_vwidth, (float)r_vheight, black, 1, 0);
		Con_SetActive(true);
	}
	R_DrawOverlays(r_vwidth, r_vheight);
	R_DrawRTLightsOverlay(r_vwidth, r_vheight);
	R_DrawToolsOverlay(r_vwidth, r_vheight);
	CL_DrawCinematic(r_vwidth, r_vheight);
	if (CL_Capturing() && Cvar_String("capturemessage")[0]) {
		static const float white[3] = {1, 1, 1};
		R_DrawString(8, (float)r_vheight - 16, Cvar_String("capturemessage"), 8, 8, white, 1, 0, true);
	}
	{
		float level = CL_VoipMeter();
		if (level >= 0) {
			/* the microphone's loudness, above the hud */
			static const float back[3] = {0, 0, 0}, bar[3] = {0.2f, 0.9f, 0.3f};
			float w = 128, x = (r_vwidth - w) / 2, y = (float)r_vheight - 64;
			R_DrawFill(x - 1, y - 1, w + 2, 6, back, 0.6f, 0);
			R_DrawFill(x, y, w * level, 4, bar, 0.9f, 0);
		}
	}
	EM_Draw(r_vwidth, r_vheight);
	ED_Draw(r_vwidth, r_vheight);
	R_DrawConsole(r_vwidth, r_vheight);
	R_End2D();
	R_ToolsEndFrame();
	VID_SetMouseGrab(((game && !R_CursorMode()) || V_Active()) && !Con_IsActive() && !EM_Active() && !ED_Active() && !UI_WantsInput());
	if (screenshot_pending[0]) {
		take_screenshot(screenshot_pending);
		screenshot_pending[0] = 0;
	}
	if (capture_fn) {
		r_capture_fn fn = capture_fn;
		capture_fn = NULL;
		capture_jpeg(fn);
	}
	if (grab_fn) {
		static uint8_t *px;
		static size_t pxsize;
		size_t need = (size_t)r_pwidth * r_pheight * 3;
		if (need > pxsize)
			px = Mem_Realloc(px, pxsize = need);
		GL_ReadRGB(0, 0, r_pwidth, r_pheight, px);
		grab_fn(px, r_pwidth, r_pheight);
	}
	VID_Swap();
}

/* --- screenshots ------------------------------------------------------------- */

#define STBIW_MALLOC(sz) Mem_Alloc(sz)
#define STBIW_REALLOC(p, sz) Mem_Realloc(p, sz)
#define STBIW_FREE(p) Mem_Free(p)
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "../thirdparty/stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

static void write_func(void *ctx, void *data, int size) { fwrite(data, 1, (size_t)size, (FILE *)ctx); }

static void take_screenshot(const char *name)
{
	char rel[600], path[1024];
	uint8_t *px = Mem_Alloc((size_t)r_pwidth * r_pheight * 3);
	FILE *f;
	GL_ReadRGB(0, 0, r_pwidth, r_pheight, px);
	/* "*" numbers the shot; "*jpg" and the like pick the format too */
	const char *ext = name[0] == '*' && name[1] ? name + 1 : r_screenshot_format->string;
	if (!Str_ICmp(ext, "jpeg"))
		ext = "jpg";
	if (Str_ICmp(ext, "jpg") && Str_ICmp(ext, "tga") && Str_ICmp(ext, "bmp"))
		ext = "png";
	if (name[0] == '*') {
		for (int i = 0; i < 10000; i++) {
			snprintf(rel, sizeof(rel), "screenshots/shot%04d.%s", i, ext);
			if (!FS_FileExists(rel))
				break;
		}
	} else {
		snprintf(rel, sizeof(rel), "screenshots/%s%s%s", name, strchr(name, '.') ? "" : ".", strchr(name, '.') ? "" : ext);
	}
	if (!FS_WritePath(rel, path, sizeof(path)) || !FS_CreatePath(path) || !(f = fopen(path, "wb"))) {
		Con_Printf("screenshot: can't write %s\n", rel);
		Mem_Free(px);
		return;
	}
	stbi_flip_vertically_on_write(1);
	if (strstr(rel, ".jpg"))
		stbi_write_jpg_to_func(write_func, f, r_pwidth, r_pheight, 3, px, BW_CLAMP(jpeg_quality->ivalue, 1, 100));
	else if (strstr(rel, ".tga"))
		stbi_write_tga_to_func(write_func, f, r_pwidth, r_pheight, 3, px);
	else if (strstr(rel, ".bmp"))
		stbi_write_bmp_to_func(write_func, f, r_pwidth, r_pheight, 3, px);
	else
		stbi_write_png_to_func(write_func, f, r_pwidth, r_pheight, 3, px, r_pwidth * 3);
	fclose(f);
	Con_Printf("wrote %s\n", rel);
	Mem_Free(px);
}

static void sb_write(void *ctx, void *data, int size) { SB_Append((strbuf_t *)ctx, data, (size_t)size); }

/* the frame as a JPEG in memory, for screenshots sent to the server */
static void capture_jpeg(r_capture_fn fn)
{
	strbuf_t sb = {0};
	uint8_t *px = Mem_Alloc((size_t)r_pwidth * r_pheight * 3);
	GL_ReadRGB(0, 0, r_pwidth, r_pheight, px);
	stbi_flip_vertically_on_write(1);
	stbi_write_jpg_to_func(sb_write, &sb, r_pwidth, r_pheight, 3, px, 70);
	Mem_Free(px);
	fn(sb.data, sb.len);
	SB_Free(&sb);
}

void R_SetFrameGrab(r_grab_fn fn) { grab_fn = fn; }

/* rgb rows bottom up, as read from the screen; ext picks the format */
bool R_EncodeImage(const char *ext, const uint8_t *rgb, int w, int h, int quality, strbuf_t *out)
{
	stbi_flip_vertically_on_write(1);
	if (!Str_ICmp(ext, "jpg") || !Str_ICmp(ext, "jpeg"))
		return stbi_write_jpg_to_func(sb_write, out, w, h, 3, rgb, BW_CLAMP(quality, 1, 100)) != 0;
	if (!Str_ICmp(ext, "tga"))
		return stbi_write_tga_to_func(sb_write, out, w, h, 3, rgb) != 0;
	if (!Str_ICmp(ext, "bmp"))
		return stbi_write_bmp_to_func(sb_write, out, w, h, 3, rgb) != 0;
	if (!Str_ICmp(ext, "png"))
		return stbi_write_png_to_func(sb_write, out, w, h, 3, rgb, w * 3) != 0;
	return false;
}

bool R_CaptureScreen(r_capture_fn fn)
{
	if (!r_active)
		return false;
	capture_fn = fn;
	return true;
}

static void Screenshot_f(int argc, const char **argv)
{
	Str_Copy(screenshot_pending, argc > 1 ? argv[1] : "*", sizeof(screenshot_pending));
}

/* jpeg/screenshot_jpeg [name], screenshot_tga [name] */
static void ScreenshotFormat_f(int argc, const char **argv)
{
	const char *ext = strstr(argv[0], "tga") ? "tga" : "jpg";
	if (argc > 1)
		snprintf(screenshot_pending, sizeof(screenshot_pending), "%s%s%s", argv[1], strchr(argv[1], '.') ? "" : ".",
		         strchr(argv[1], '.') ? "" : ext);
	else
		snprintf(screenshot_pending, sizeof(screenshot_pending), "*%s", ext);
}

/* "sky <name>": a skybox from env/<name>_rt and friends, as sent by games */
static void Sky_f(int argc, const char **argv)
{
	if (argc < 2) {
		Con_Printf("sky is \"%s\"%s\n", r_world.skyname, r_world.skybox ? "" : " (no cubemap loaded)");
		return;
	}
	/* loaded when the sky is next drawn, as a path or from env/ */
	Str_Copy(r_world.skyname, argv[1], sizeof(r_world.skyname));
	r_world.skybox = NULL;
}

/* "fog <density> [r g b] [alpha] [start]": overrides the map's fog, as
 * games send it; "fog 0" turns it off. With r_fog_linear set the first
 * number is instead the distance at which fog is complete. */
static cvar_t *r_fog_linear;
static void Fog_f(int argc, const char **argv)
{
	float d;
	if (argc < 2) {
		if (r_world.hasfog)
			Con_Printf("fog %g %g %g %g\n", r_world.fog[3], r_world.fog[0], r_world.fog[1], r_world.fog[2]);
		else
			Con_Printf("no fog\n");
		return;
	}
	d = (float)atof(argv[1]);
	if (r_fog_linear->ivalue && d > 0)
		d = 64 * 1.732f / d; /* about 95% fogged at that distance */
	r_world.fog[3] = d;
	if (argc > 4) {
		r_world.fog[0] = (float)atof(argv[2]);
		r_world.fog[1] = (float)atof(argv[3]);
		r_world.fog[2] = (float)atof(argv[4]);
	} else if (!r_world.hasfog) {
		r_world.fog[0] = r_world.fog[1] = r_world.fog[2] = 0.3f;
	}
	r_world.hasfog = d > 0;
}

bool R_Init(bool headless)
{
	r_lightmapscale = Cvar_Get("r_lightmapscale", "2", CVAR_ARCHIVE, "Brightness multiplier for lightmaps (Q3 maps are stored at half brightness)");
	r_fullbright = Cvar_Get("r_fullbright", "0", 0, "Draw everything without lighting");
	r_drawentities = Cvar_Get("r_drawentities", "1", 0, "Draw models and brush entities");
	r_drawworld = Cvar_Get("r_drawworld", "1", 0, "Draw the world");
	r_drawvoxels = Cvar_Get("r_drawvoxels", "1", 0, "Draw the voxel world");
	r_voxel_light = Cvar_Get("r_voxel_light", "1", 0, "Light voxel blocks from light blocks and the sky (0: fixed shade)");
	r_voxel_daylight = Cvar_Get("r_voxel_daylight", "255 255 255", 0, "Voxel day share, CSO's Color (day): its first number 0-255 mixes block light only (0, night) with block and sky light (255, day)");
	r_voxel_invlight = Cvar_Get("r_voxel_invlight", "255 255 255", 0, "CSO's Color (Back), r g b 0-255: tints voxel block faces by side");
	r_voxel_fulldark = Cvar_Get("r_voxel_fulldark", "0", 0, "CSO's Remove default key light: unlit voxel faces and models go fully dark");
	r_novis = Cvar_Get("r_novis", "0", 0, "Ignore visibility data");
	r_clearcolor = Cvar_Get("r_clearcolor", "0 0 0", CVAR_ARCHIVE, "Colour behind everything");
	gl_texturemode = Cvar_Get("gl_texturemode", "linear", CVAR_ARCHIVE, "Texture filtering: linear or nearest");
	r_wireframe = Cvar_Get("r_wireframe", "0", 0, NULL);
	r_speeds = Cvar_Get("r_speeds", "0", 0, NULL);
	r_showclip = Cvar_Get("r_showclip", "0", 0, "Draw collision brushes: 1 the ones added for props and displacements, 2 all");
	r_draw2d = Cvar_Get("r_draw2d", "1", 0, "Draw the HUD, menus and console (0 for clean screenshots)");
	r_debugview = Cvar_Get("r_debugview", "", 0, "Put the camera at \"x y z pitch yaw\", whatever the game says");
	scr_scale = Cvar_Get("scr_scale", "0", CVAR_ARCHIVE, "2D scale: virtual pixels per screen pixel, 0 for automatic");
	r_screenshot_format = Cvar_Get("r_screenshot_format", "png", CVAR_ARCHIVE, "Screenshot format: png, jpg, tga or bmp");
	jpeg_quality = Cvar_Get("jpeg_quality", "90", CVAR_ARCHIVE, "JPEG screenshot quality, 1-100");
	Cmd_Add("screenshot", Screenshot_f);
	Cmd_AddD("jpeg", ScreenshotFormat_f, "jpeg [name]: a JPEG screenshot");
	Cmd_AddD("screenshot_jpeg", ScreenshotFormat_f, "screenshot_jpeg [name]: a JPEG screenshot");
	Cmd_AddD("screenshot_tga", ScreenshotFormat_f, "screenshot_tga [name]: a TGA screenshot");
	Cmd_Add("sky", Sky_f);
	r_fog_linear = Cvar_Get("r_fog_linear", "0", 0, "fog's first number is the full-fog distance instead of a density");
	r_killer7_ambient = Cvar_Get("r_killer7_ambient", "0.2", 0, "Killer7 cel-shader ambient lighting term");
	r_killer7_diffuse = Cvar_Get("r_killer7_diffuse", "1.0", 0, "Killer7 cel-shader diffuse lighting term");
	r_killer7_keylight = Cvar_Get("r_killer7_keylight", "1", 0, "Killer7 cel-shader keylight mode (0 lightgrid, 1 camera, 2 world)");
	r_killer7_keydir = Cvar_Get("r_killer7_keydir", "-0.45 0.55 0.7", 0, "Killer7 cel-shader keylight direction");
	Cmd_AddD("fog", Fog_f, "fog <density> [r g b]: set the fog (0 turns it off)");
	R_InitTools();
	R_InitRTLights();
	V_Init();
	R_InitModelShots();
	R_InitScene();
	r_active = false;
	if (!headless && VID_Active()) {
		if (!GL_LoadFunctions(VID_GetProcAddress)) {
			Con_Printf("OpenGL 3.3 entry points missing, running without a renderer\n");
		} else {
			Con_Printf("GL_VENDOR: %s\nGL_RENDERER: %s\nGL_VERSION: %s\n", qglGetString(GL_VENDOR),
			           qglGetString(GL_RENDERER), qglGetString(GL_VERSION));
			if (R_InitPrograms())
				r_active = true;
		}
	}
	R_InitImages();
	R_InitMaterials();
	R_InitDraw(); /* after the images: it uploads the built-in font */
	update_size();
	return r_active;
}

void R_Shutdown(void)
{
	R_ClearMap();
	R_ShutdownParticles();
	R_ShutdownMaterials();
	R_ShutdownDraw();
	R_ShutdownImages();
	if (r_active) {
		R_ShutdownPrograms();
		R_ShutdownStream();
	}
	r_active = false;
}

/* --- 2D builtins ------------------------------------------------------------- */

static int drawfont_ofs(qcvm_t *vm)
{
	static qcvm_t *last;
	static int ofs = -1;
	if (vm != last) {
		last = vm;
		ofs = QC_GlobalOfs(vm, "drawfont");
	}
	return ofs;
}

static void use_drawfont(qcvm_t *vm) { R_SetDrawFont((int)QC_GFloat(vm, drawfont_ofs(vm))); }

static int argflags(qcvm_t *vm, int n) { return vm->argc > n ? (int)QC_PFLOAT(vm, n) : 0; }

/* pictures drawn by another module (web views made with gecko_create) */
static r_pichook_t pichook;
void R_SetPicHook(r_pichook_t fn) { pichook = fn; }

static void r_drawpic(qcvm_t *vm)
{
	float *pos = QC_PVEC(vm, 0), *size = QC_PVEC(vm, 2);
	static const float white[3] = {1, 1, 1};
	const float *rgb = vm->argc > 3 ? QC_PVEC(vm, 3) : white;
	float alpha = vm->argc > 4 ? QC_PFLOAT(vm, 4) : 1;
	if (pichook && pichook(QC_PSTR(vm, 1), pos[0], pos[1], size[0], size[1], rgb, alpha, NULL)) {
		QC_ReturnFloat(vm, 1);
		return;
	}
	R_DrawPic(pos[0], pos[1], size[0], size[1], R_FindMaterial(QC_PSTR(vm, 1), MATF_2D), 0, 0, 1, 1, rgb, alpha,
	          argflags(vm, 5));
	QC_ReturnFloat(vm, 1);
}

static void r_drawsubpic(qcvm_t *vm)
{
	float *pos = QC_PVEC(vm, 0), *size = QC_PVEC(vm, 1), *src = QC_PVEC(vm, 3), *srcsz = QC_PVEC(vm, 4);
	R_DrawPic(pos[0], pos[1], size[0], size[1], R_FindMaterial(QC_PSTR(vm, 2), MATF_2D), src[0], src[1],
	          src[0] + srcsz[0], src[1] + srcsz[1], QC_PVEC(vm, 5), QC_PFLOAT(vm, 6), argflags(vm, 7));
}

static void r_drawfill(qcvm_t *vm)
{
	float *pos = QC_PVEC(vm, 0), *size = QC_PVEC(vm, 1);
	R_DrawFill(pos[0], pos[1], size[0], size[1], QC_PVEC(vm, 2), QC_PFLOAT(vm, 3), argflags(vm, 4));
	QC_ReturnFloat(vm, 1);
}

static void text_builtin(qcvm_t *vm, bool usemarkup)
{
	float *pos = QC_PVEC(vm, 0), *size = QC_PVEC(vm, 2);
	static const float white[3] = {1, 1, 1};
	float sx = vm->argc > 2 ? size[0] : 8, sy = vm->argc > 2 ? size[1] : 8;
	const float *rgb = vm->argc > 3 ? QC_PVEC(vm, 3) : white;
	float alpha = vm->argc > 4 ? QC_PFLOAT(vm, 4) : 1;
	use_drawfont(vm);
	QC_ReturnFloat(vm, R_DrawString(pos[0], pos[1], QC_PSTR(vm, 1), sx, sy, rgb, alpha, argflags(vm, 5), usemarkup));
}

static void r_drawstring(qcvm_t *vm) { text_builtin(vm, true); }
static void r_drawrawstring(qcvm_t *vm) { text_builtin(vm, false); }

static void r_drawcharacter(qcvm_t *vm)
{
	float *pos = QC_PVEC(vm, 0), *size = QC_PVEC(vm, 2);
	int c = (int)QC_PFLOAT(vm, 1);
	char s[8] = {0};
	if (c < 0x80)
		s[0] = (char)c;
	else if (c < 0x800)
		s[0] = (char)(0xc0 | (c >> 6)), s[1] = (char)(0x80 | (c & 0x3f));
	else
		s[0] = (char)(0xe0 | (c >> 12)), s[1] = (char)(0x80 | ((c >> 6) & 0x3f)), s[2] = (char)(0x80 | (c & 0x3f));
	use_drawfont(vm);
	R_DrawString(pos[0], pos[1], s, size[0], size[1], QC_PVEC(vm, 3), QC_PFLOAT(vm, 4), argflags(vm, 5), false);
	QC_ReturnFloat(vm, 1);
}

static void r_stringwidth(qcvm_t *vm)
{
	float sx = 8, sy = 8;
	if (vm->argc > 2) {
		sx = QC_PVEC(vm, 2)[0];
		sy = QC_PVEC(vm, 2)[1];
		if (sy <= 0)
			sy = sx;
	}
	use_drawfont(vm);
	QC_ReturnFloat(vm, R_StringWidth(QC_PSTR(vm, 0), sx, sy, QC_PFLOAT(vm, 1) != 0));
}

/* drawfontscale scales all text: 1 is an 8 pixel cell */
static void text_scale(qcvm_t *vm, float *sx, float *sy)
{
	static qcvm_t *last;
	static int ofs = -1;
	if (vm != last) {
		last = vm;
		ofs = QC_GlobalOfs(vm, "drawfontscale");
	}
	*sx = *sy = 8;
	if (ofs >= 0) {
		const float *s = &vm->globals[ofs].f;
		if (s[0] > 0)
			*sx = 8 * s[0];
		if (s[1] > 0)
			*sy = 8 * s[1];
	}
}

static void r_drawtextfield(qcvm_t *vm)
{
	/* word wrapped text in a box. Alignment bits: 1 left, 2 top, 4 right,
	 * 8 bottom; an axis with both or neither bit set is centred */
	enum { MAX_LINES = 256 };
	float *pos = QC_PVEC(vm, 0), *size = QC_PVEC(vm, 1);
	int align = (int)QC_PFLOAT(vm, 2);
	const char *text = QC_PSTR(vm, 3);
	static const float white[3] = {1, 1, 1};
	/* the lines packed end to end: each character of the text lands in one
	 * line at most, so the text's length and a terminator per line is enough */
	static char *lines;
	static size_t linescap;
	int lineofs[MAX_LINES];
	size_t used = 0, need = strlen(text) + MAX_LINES + 1;
	float sx, sy, y, lineh;
	int nlines = 0, shown;
	size_t n = 0;
	const char *p = text, *lastspace = NULL;
	char line[1024];
	if (need > linescap) {
		linescap = need;
		lines = Mem_Realloc(lines, linescap);
	}
	text_scale(vm, &sx, &sy);
	use_drawfont(vm);
	lineh = sy * R_DrawFontScale(); /* text is drawn at that height */
	while (*p || n) {
		bool flush = !*p || *p == '\n';
		if (!flush) {
			line[n] = *p;
			line[n + 1] = 0;
			if (*p == ' ')
				lastspace = p;
			if (R_StringWidth(line, sx, sy, true) > size[0] && lastspace) {
				/* break at the last space */
				n -= (size_t)(p - lastspace);
				p = lastspace;
				flush = true;
			} else if (n < sizeof(line) - 2) {
				n++;
			}
		}
		if (flush) {
			line[n] = 0;
			if (nlines < MAX_LINES) {
				lineofs[nlines] = (int)used;
				memcpy(lines + used, line, n + 1);
				used += n + 1;
			}
			nlines++;
			n = 0;
			lastspace = NULL;
			if (!*p)
				break;
		}
		p++;
	}
	shown = nlines < MAX_LINES ? nlines : MAX_LINES;
	/* only whole lines that fit are drawn */
	while (shown > 0 && shown * lineh > size[1] + 0.5f)
		shown--;
	switch (align & (2 | 8)) {
	case 2: y = pos[1]; break;
	case 8: y = pos[1] + size[1] - shown * lineh; break;
	default: y = pos[1] + (size[1] - shown * lineh) / 2; break;
	}
	for (int i = 0; i < shown; i++, y += lineh) {
		float w = R_StringWidth(lines + lineofs[i], sx, sy, true), x;
		switch (align & (1 | 4)) {
		case 1: x = pos[0]; break;
		case 4: x = pos[0] + size[0] - w; break;
		default: x = pos[0] + (size[0] - w) / 2; break;
		}
		R_DrawString(x, y, lines + lineofs[i], sx, sy, white, 1, 0, true);
	}
	QC_ReturnFloat(vm, (float)nlines);
}

static void r_drawsetcliparea(qcvm_t *vm)
{
	R_SetClip(QC_PFLOAT(vm, 0), QC_PFLOAT(vm, 1), QC_PFLOAT(vm, 2), QC_PFLOAT(vm, 3));
}

static void r_drawresetcliparea(qcvm_t *vm) { R_ResetClip(); }

static void r_drawgetimagesize(qcvm_t *vm)
{
	material_t *m;
	float v[3] = {0, 0, 0};
	if (pichook && pichook(QC_PSTR(vm, 0), 0, 0, 0, 0, NULL, 0, v)) {
		QC_ReturnVector(vm, v);
		return;
	}
	m = R_FindMaterial(QC_PSTR(vm, 0), MATF_2D);
	if (m && !(m->diffuse && m->diffuse->missing && !m->fromfile)) {
		v[0] = (float)m->width;
		v[1] = (float)m->height;
	}
	QC_ReturnVector(vm, v);
}

static void r_precache_pic(qcvm_t *vm)
{
	const char *name = QC_PSTR(vm, 0);
	material_t *m = R_FindMaterial(name, MATF_2D);
	int flags = argflags(vm, 1);
	/* PRECACHE_PIC_TEST: an empty result says it failed */
	if ((flags & 512) && m->diffuse->missing && !m->fromfile)
		QC_ReturnString(vm, "");
	else
		QC_ReturnString(vm, name);
}

static void r_iscachedpic(qcvm_t *vm)
{
	material_t *m = R_FindMaterial(QC_PSTR(vm, 0), MATF_2D);
	QC_ReturnFloat(vm, m && (m->fromfile || !m->diffuse->missing) ? 1 : 0);
}

static void r_freepic(qcvm_t *vm) { (void)vm; }

static void r_loadfont(qcvm_t *vm)
{
	QC_ReturnFloat(vm, (float)R_LoadFont(QC_PSTR(vm, 0), QC_PSTR(vm, 1), QC_PSTR(vm, 2),
	                                     vm->argc > 3 ? (int)QC_PFLOAT(vm, 3) : -1));
}

static void r_findfont(qcvm_t *vm) { QC_ReturnFloat(vm, (float)R_FindFont(QC_PSTR(vm, 0))); }

static void r_drawline(qcvm_t *vm)
{
	float w = QC_PFLOAT(vm, 0), *a = QC_PVEC(vm, 1), *b = QC_PVEC(vm, 2);
	static const float white[3] = {1, 1, 1};
	float dx = b[0] - a[0], dy = b[1] - a[1], len = sqrtf(dx * dx + dy * dy);
	float nx, ny, xy[8];
	static const float st[8] = {0, 0, 1, 0, 1, 1, 0, 1};
	const float *rgb = vm->argc > 3 ? QC_PVEC(vm, 3) : white;
	float alpha = vm->argc > 4 ? QC_PFLOAT(vm, 4) : 1;
	float rgba[3] = {rgb[0], rgb[1], rgb[2]};
	if (len <= 0)
		return;
	if (w < 1)
		w = 1;
	nx = -dy / len * w * 0.5f;
	ny = dx / len * w * 0.5f;
	xy[0] = a[0] + nx, xy[1] = a[1] + ny;
	xy[2] = b[0] + nx, xy[3] = b[1] + ny;
	xy[4] = b[0] - nx, xy[5] = b[1] - ny;
	xy[6] = a[0] - nx, xy[7] = a[1] - ny;
	R_BeginPolygon("$white", argflags(vm, 5), true);
	for (int i = 0; i < 4; i++) {
		float p[3] = {xy[i * 2], xy[i * 2 + 1], 0}, tc[3] = {st[i * 2], st[i * 2 + 1], 0};
		R_PolygonVertex(p, tc, rgba, alpha);
	}
	R_EndPolygon();
}

static void rotpic(qcvm_t *vm, const float *pivot, const float *mins, const float *maxs, const char *pic,
                   const float *tc0, const float *tcsz, const float *rgb, float alpha, float angle)
{
	float s = sinf(angle * (float)M_PI / 180), c = cosf(angle * (float)M_PI / 180);
	float corners[4][2] = {{mins[0], mins[1]}, {maxs[0], mins[1]}, {maxs[0], maxs[1]}, {mins[0], maxs[1]}};
	float st[4][2] = {{tc0[0], tc0[1]}, {tc0[0] + tcsz[0], tc0[1]}, {tc0[0] + tcsz[0], tc0[1] + tcsz[1]}, {tc0[0], tc0[1] + tcsz[1]}};
	R_BeginPolygon(pic, 0, true);
	for (int i = 0; i < 4; i++) {
		float p[3] = {pivot[0] + corners[i][0] * c - corners[i][1] * s, pivot[1] + corners[i][0] * s + corners[i][1] * c, 0};
		float t[3] = {st[i][0], st[i][1], 0};
		R_PolygonVertex(p, t, rgb, alpha);
	}
	R_EndPolygon();
	(void)vm;
}

static void r_drawrotpic(qcvm_t *vm)
{
	static const float tc0[2] = {0, 0}, tcsz[2] = {1, 1};
	rotpic(vm, QC_PVEC(vm, 0), QC_PVEC(vm, 1), QC_PVEC(vm, 2), QC_PSTR(vm, 3), tc0, tcsz, QC_PVEC(vm, 4),
	       QC_PFLOAT(vm, 5), QC_PFLOAT(vm, 6));
}

static void r_drawrotsubpic(qcvm_t *vm)
{
	float *aa = QC_PVEC(vm, 7);
	rotpic(vm, QC_PVEC(vm, 0), QC_PVEC(vm, 1), QC_PVEC(vm, 2), QC_PSTR(vm, 3), QC_PVEC(vm, 4), QC_PVEC(vm, 5),
	       QC_PVEC(vm, 6), aa[0], aa[1]);
}

static void r_getresolution(qcvm_t *vm)
{
	static const int modes[][2] = {{640, 480}, {800, 600}, {1024, 768}, {1280, 720}, {1280, 1024}, {1600, 900}, {1920, 1080}, {2560, 1440}};
	int m = (int)QC_PFLOAT(vm, 0);
	float v[3] = {0, 0, 0};
	if (m == -1) {
		v[0] = (float)r_pwidth;
		v[1] = (float)r_pheight;
	} else if (m >= 0 && m < (int)BW_ARRAY_COUNT(modes)) {
		v[0] = (float)modes[m][0];
		v[1] = (float)modes[m][1];
	}
	QC_ReturnVector(vm, v);
}

/* --- scene builtins ------------------------------------------------------------ */

enum {
	VF_MIN = 1, VF_MIN_X, VF_MIN_Y, VF_SIZE, VF_SIZE_X, VF_SIZE_Y, VF_VIEWPORT, VF_FOV, VF_FOV_X, VF_FOV_Y,
	VF_ORIGIN, VF_ORIGIN_X, VF_ORIGIN_Y, VF_ORIGIN_Z, VF_ANGLES, VF_ANGLES_X, VF_ANGLES_Y, VF_ANGLES_Z,
	VF_DRAWWORLD, VF_DRAWENGINESBAR, VF_DRAWCROSSHAIR, VF_MINDIST = 23, VF_MAXDIST = 24,
	VF_CL_VIEWANGLES = 33, VF_CL_VIEWANGLES_X, VF_CL_VIEWANGLES_Y, VF_CL_VIEWANGLES_Z,
	VF_SKYROOM_CAMERA = 222, VF_PERSPECTIVE = 200, VF_ACTIVESEAT = 202, VF_AFOV = 203, VF_SCREENVSIZE = 204, VF_SCREENPSIZE = 205,
	VF_VIEWENTITY = 206,
	VF_DIM = 400 /* Bulwark: darken the scene except RF_NODIM entities and view models */
};

static void r_clearscene(qcvm_t *vm) { R_ClearScene(); }

static void r_addentities(qcvm_t *vm) { R_AddEntities(vm, (int)QC_PFLOAT(vm, 0)); }

static void r_addentity(qcvm_t *vm) { R_AddEntityFromQC(vm, QC_PENT(vm, 0)); }

static void r_removeentity(qcvm_t *vm)
{
	int ent = QC_PENT(vm, 0), out = 0;
	for (int i = 0; i < r_scene.numents; i++)
		if (r_scene.ents[i].qcent != ent || r_scene.ents[i].vm != vm)
			r_scene.ents[out++] = r_scene.ents[i];
	r_scene.numents = out;
}

static void r_setproperty(qcvm_t *vm)
{
	int prop = (int)QC_PFLOAT(vm, 0);
	float *v = QC_PVEC(vm, 1), f = v[0];
	switch (prop) {
	case VF_MIN: r_scene.vx = v[0], r_scene.vy = v[1]; break;
	case VF_MIN_X: r_scene.vx = f; break;
	case VF_MIN_Y: r_scene.vy = f; break;
	case VF_SIZE: r_scene.vw = v[0], r_scene.vh = v[1]; break;
	case VF_SIZE_X: r_scene.vw = f; break;
	case VF_SIZE_Y: r_scene.vh = f; break;
	case VF_VIEWPORT: {
		float *s = QC_PVEC(vm, 2);
		r_scene.vx = v[0], r_scene.vy = v[1], r_scene.vw = s[0], r_scene.vh = s[1];
		break;
	}
	case VF_FOV: r_scene.fov_x = v[0], r_scene.fov_y = v[1]; break;
	case VF_FOV_X: r_scene.fov_x = f; break;
	case VF_FOV_Y: r_scene.fov_y = f; break;
	case VF_AFOV: r_scene.afov = f, r_scene.fov_x = r_scene.fov_y = 0; break;
	case VF_ORIGIN: memcpy(r_scene.origin, v, sizeof(float) * 3); break;
	case VF_ORIGIN_X: case VF_ORIGIN_Y: case VF_ORIGIN_Z: r_scene.origin[prop - VF_ORIGIN_X] = f; break;
	case VF_ANGLES: memcpy(r_scene.angles, v, sizeof(float) * 3); break;
	case VF_ANGLES_X: case VF_ANGLES_Y: case VF_ANGLES_Z: r_scene.angles[prop - VF_ANGLES_X] = f; break;
	case VF_DRAWWORLD: r_scene.drawworld = f != 0; break;
	case VF_DRAWCROSSHAIR: r_scene.drawcrosshair = f != 0; break;
	case VF_MINDIST: r_scene.nearclip = f; break;
	case VF_MAXDIST: r_scene.farclip = f; break;
	case VF_CL_VIEWANGLES: memcpy(cl.viewangles, v, sizeof(float) * 3); break;
	case VF_CL_VIEWANGLES_X: case VF_CL_VIEWANGLES_Y: case VF_CL_VIEWANGLES_Z:
		cl.viewangles[prop - VF_CL_VIEWANGLES_X] = f;
		break;
	case VF_PERSPECTIVE: r_scene.perspective = f != 0; break;
	case VF_ACTIVESEAT: CSQC_SetActiveSeat((int)f); break;
	case VF_VIEWENTITY: r_scene.viewentity = (int)f; break;
	case VF_DIM: r_scene.dim = BW_CLAMP(f, 0, 1); break;
	case VF_SKYROOM_CAMERA: memcpy(r_scene.skyroom_origin, v, sizeof(float) * 3), r_scene.skyroom = true; break;
	default: break;
	}
	QC_ReturnFloat(vm, 1);
}

static void r_getproperty(qcvm_t *vm)
{
	int prop = (int)QC_PFLOAT(vm, 0);
	float v[3] = {0, 0, 0};
	switch (prop) {
	case VF_MIN: v[0] = r_scene.vx, v[1] = r_scene.vy; break;
	case VF_MIN_X: v[0] = r_scene.vx; break;
	case VF_MIN_Y: v[0] = r_scene.vy; break;
	case VF_SIZE: v[0] = r_scene.vw, v[1] = r_scene.vh; break;
	case VF_SIZE_X: v[0] = r_scene.vw; break;
	case VF_SIZE_Y: v[0] = r_scene.vh; break;
	case VF_FOV: case VF_FOV_X: case VF_FOV_Y: {
		float fx = r_scene.fov_x, fy = r_scene.fov_y;
		if (fx <= 0) {
			float aspect = r_scene.vh > 0 ? r_scene.vw / r_scene.vh : 4.0f / 3;
			float ty = tanf((r_scene.afov > 0 ? r_scene.afov : 90) * (float)M_PI / 360.0f) * 0.75f;
			fy = atanf(ty) * 360.0f / (float)M_PI;
			fx = atanf(ty * aspect) * 360.0f / (float)M_PI;
		}
		if (prop == VF_FOV)
			v[0] = fx, v[1] = fy;
		else
			v[0] = prop == VF_FOV_X ? fx : fy;
		break;
	}
	case VF_AFOV: v[0] = r_scene.afov; break;
	case VF_ORIGIN: memcpy(v, r_scene.origin, sizeof(v)); break;
	case VF_ORIGIN_X: case VF_ORIGIN_Y: case VF_ORIGIN_Z: v[0] = r_scene.origin[prop - VF_ORIGIN_X]; break;
	case VF_ANGLES: memcpy(v, r_scene.angles, sizeof(v)); break;
	case VF_ANGLES_X: case VF_ANGLES_Y: case VF_ANGLES_Z: v[0] = r_scene.angles[prop - VF_ANGLES_X]; break;
	case VF_DRAWWORLD: v[0] = r_scene.drawworld; break;
	case VF_DRAWCROSSHAIR: v[0] = r_scene.drawcrosshair; break;
	case VF_MINDIST: v[0] = r_scene.nearclip; break;
	case VF_MAXDIST: v[0] = r_scene.farclip; break;
	case VF_CL_VIEWANGLES: memcpy(v, cl.viewangles, sizeof(v)); break;
	case VF_CL_VIEWANGLES_X: case VF_CL_VIEWANGLES_Y: case VF_CL_VIEWANGLES_Z:
		v[0] = cl.viewangles[prop - VF_CL_VIEWANGLES_X];
		break;
	case VF_PERSPECTIVE: v[0] = r_scene.perspective; break;
	case VF_ACTIVESEAT: v[0] = (float)cl.seat; break;
	case VF_SCREENVSIZE: v[0] = (float)r_vwidth, v[1] = (float)r_vheight; break;
	case VF_SCREENPSIZE: v[0] = (float)r_pwidth, v[1] = (float)r_pheight; break;
	case VF_VIEWENTITY: v[0] = (float)r_scene.viewentity; break;
	case VF_DIM: v[0] = r_scene.dim; break;
	default: break;
	}
	QC_ReturnVector(vm, v);
}

static void r_renderscene(qcvm_t *vm) { R_RenderScene(); }

static void r_dynamiclight_add(qcvm_t *vm)
{
	QC_ReturnFloat(vm, (float)R_AddDynamicLight(QC_PVEC(vm, 0), QC_PFLOAT(vm, 1), QC_PVEC(vm, 2)));
}

static void r_beginpolygon(qcvm_t *vm)
{
	R_BeginPolygon(QC_PSTR(vm, 0), argflags(vm, 1), vm->argc > 2 && QC_PFLOAT(vm, 2) != 0);
}

static void r_polygonvertex(qcvm_t *vm)
{
	R_PolygonVertex(QC_PVEC(vm, 0), QC_PVEC(vm, 1), QC_PVEC(vm, 2), QC_PFLOAT(vm, 3));
}

static void r_endpolygon(qcvm_t *vm) { R_EndPolygon(); }
static void r_endpolygonribbon(qcvm_t *vm) { R_EndPolygonRibbon(QC_PFLOAT(vm, 0), QC_PVEC(vm, 1)); }

static void r_project(qcvm_t *vm)
{
	float out[3];
	R_Project(QC_PVEC(vm, 0), out);
	QC_ReturnVector(vm, out);
}

static void r_unproject(qcvm_t *vm)
{
	float out[3];
	R_Unproject(QC_PVEC(vm, 0), out);
	QC_ReturnVector(vm, out);
}

/* shaderforname(name, optional body): the body text makes the material
 * when nothing of that name exists yet */
static void r_shaderforname(qcvm_t *vm)
{
	const char *body = vm->argc > 1 ? QC_PSTR(vm, 1) : "";
	material_t *m = *body ? R_MaterialFromText(QC_PSTR(vm, 0), body, 0) : R_FindMaterial(QC_PSTR(vm, 0), 0);
	QC_ReturnFloat(vm, (float)R_MaterialHandle(m));
}

/* r_uploadimage(name, width, height, pixels, datasize, format): raw RGBA,
 * or with a data size, an image file to decode */
static void r_uploadimage(qcvm_t *vm)
{
	const char *name = QC_PSTR(vm, 0);
	int w = QC_PINT(vm, 1), h = QC_PINT(vm, 2), size = vm->argc > 4 ? QC_PINT(vm, 4) : 0;
	uint32_t ptr = (uint32_t)QC_PINT(vm, 3);
	if (size > 0) {
		const uint8_t *data = QC_Pointer(vm, ptr, (size_t)size);
		int iw, ih;
		uint8_t *px = data ? R_DecodeImage(data, (size_t)size, &iw, &ih) : NULL;
		if (px) {
			R_ImageFromPixels(name, px, iw, ih, IMG_NOMIP | IMG_CLAMP);
			Mem_Free(px);
		} else {
			Con_DPrintf("r_uploadimage: couldn't decode %s\n", name);
		}
		return;
	}
	if (w > 0 && h > 0 && w <= 8192 && h <= 8192) {
		const uint8_t *px = QC_Pointer(vm, ptr, (size_t)w * h * 4);
		if (px)
			R_ImageFromPixels(name, px, w, h, IMG_NOMIP | IMG_CLAMP);
	}
}

static void r_getlight(qcvm_t *vm)
{
	float amb[3], dif[3], dir[3], v[3];
	R_LightPoint(QC_PVEC(vm, 0), amb, dif, dir);
	/* in Quake light units: 255 shows a texture at its own brightness */
	for (int k = 0; k < 3; k++)
		v[k] = (amb[k] + dif[k]) * 255;
	QC_ReturnVector(vm, v);
}

static rmodel_t *model_arg(qcvm_t *vm, int n) { return R_ModelForIndex((int)QC_PFLOAT(vm, n)); }

/* a GoldSrc studio model's sequences are answered from the model file, as
   the server answers them, rather than from its skeleton's animations */
static const studio_model_t *studio_arg(qcvm_t *vm) { return QC_StudioModel(vm, (int)QC_PFLOAT(vm, 0)); }

static void r_modelframecount(qcvm_t *vm)
{
	const studio_model_t *sm = studio_arg(vm);
	QC_ReturnFloat(vm, sm ? (float)sm->numseqs : (float)R_ModelNumFrames(model_arg(vm, 0)));
}

static void r_frameforname(qcvm_t *vm)
{
	const studio_model_t *sm = studio_arg(vm);
	for (int i = 0; sm && i < sm->numseqs; i++)
		if (!Str_ICmp(sm->seqs[i].label, QC_PSTR(vm, 1))) {
			QC_ReturnFloat(vm, (float)i);
			return;
		}
	QC_ReturnFloat(vm, sm ? -1 : (float)R_FrameForName(model_arg(vm, 0), QC_PSTR(vm, 1)));
}

static void r_frametoname(qcvm_t *vm)
{
	const studio_model_t *sm = studio_arg(vm);
	int f = (int)QC_PFLOAT(vm, 1);
	if (sm)
		QC_ReturnString(vm, f >= 0 && f < sm->numseqs ? sm->seqs[f].label : "");
	else
		QC_ReturnString(vm, R_FrameToName(model_arg(vm, 0), f));
}

static void r_frameduration(qcvm_t *vm)
{
	const studio_model_t *sm = studio_arg(vm);
	int f = (int)QC_PFLOAT(vm, 1);
	QC_ReturnFloat(vm, sm ? Studio_SeqDuration(sm, f) : R_FrameDuration(model_arg(vm, 0), f));
}
static void r_zero(qcvm_t *vm) { QC_ReturnInt(vm, 0); }
static void r_nop(qcvm_t *vm) { (void)vm; }

/* --- effects and surfaces ---------------------------------------------------- */

static void r_pointparticles(qcvm_t *vm)
{
	R_PointParticles((int)QC_PFLOAT(vm, 0), QC_PVEC(vm, 1), vm->argc > 2 ? QC_PVEC(vm, 2) : NULL,
	                 vm->argc > 3 ? QC_PFLOAT(vm, 3) : 1);
}

static void r_trailparticles(qcvm_t *vm)
{
	/* trailparticles(effect, entity, start, end): the entity keeps the trail's
	 * state between frames (world shares one) */
	R_TrailParticles((int)QC_PFLOAT(vm, 0), 0x40000000 | (QC_PENT(vm, 1) & 0x3fffffff), QC_PVEC(vm, 2), QC_PVEC(vm, 3));
}

static void r_particleeffectquery(qcvm_t *vm)
{
	QC_ReturnString(vm, QC_PFLOAT(vm, 1) ? "" : R_ParticleEffectName((int)QC_PFLOAT(vm, 0)));
}

static void r_adddecal(qcvm_t *vm)
{
	material_t *m = R_FindMaterial(QC_PSTR(vm, 0), 0);
	R_AddDecal(m, QC_PVEC(vm, 1), QC_PVEC(vm, 2), QC_PVEC(vm, 3), QC_PVEC(vm, 4), QC_PFLOAT(vm, 5));
}

/* the brush model an entity shows, and its origin; the world for entity 0 */
static rmodel_t *surface_model(qcvm_t *vm, int ent, float *origin)
{
	int mi;
	VectorClear(origin);
	if (ent <= 0)
		return r_world.loaded && r_world.numsubmodels ? &r_world.submodels[0] : NULL;
	mi = (int)QC_EFloat(vm, ent, QC_FieldOfs(vm, "modelindex"));
	{
		qcval_t *o = QC_EField(vm, ent, QC_FieldOfs(vm, "origin"));
		if (o)
			VectorCopy(&o->f, origin);
	}
	{
		rmodel_t *m = R_ModelForIndex(mi);
		return m && m->type == MOD_BRUSH ? m : NULL;
	}
}

static const rsurface_t *surface_arg(qcvm_t *vm, float *origin)
{
	return R_ModelSurface(surface_model(vm, QC_PENT(vm, 0), origin), (int)QC_PFLOAT(vm, 1));
}

static void r_getsurfacenearpoint(qcvm_t *vm)
{
	float o[3], p[3];
	rmodel_t *m = surface_model(vm, QC_PENT(vm, 0), o);
	const float *in = QC_PVEC(vm, 1);
	for (int k = 0; k < 3; k++)
		p[k] = in[k] - o[k];
	QC_ReturnFloat(vm, (float)R_SurfaceNearPoint(m, p));
}

static void r_getsurfacetexture(qcvm_t *vm)
{
	float o[3];
	const rsurface_t *rs = surface_arg(vm, o);
	QC_ReturnString(vm, rs ? rs->material->name : "");
}

static void r_getsurfacenormal(qcvm_t *vm)
{
	float o[3], s[3], t[3], n[3] = {0, 0, 0};
	const rsurface_t *rs = surface_arg(vm, o);
	if (rs)
		R_SurfaceAxes(rs, s, t, n);
	QC_ReturnVector(vm, n);
}

static void r_getsurfacenumpoints(qcvm_t *vm)
{
	float o[3];
	const rsurface_t *rs = surface_arg(vm, o);
	const rvert_t *pts[256];
	QC_ReturnFloat(vm, rs ? (float)R_SurfacePoints(rs, pts, 256) : 0);
}

static void r_getsurfacepointattribute(qcvm_t *vm)
{
	/* getsurfacepointattribute(e, s, n, attribute), and getsurfacepoint(e, s, n) as attribute 0 */
	float o[3], v[3] = {0, 0, 0}, sa[3], ta[3], na[3];
	const rsurface_t *rs = surface_arg(vm, o);
	const rvert_t *pts[256];
	int n = (int)QC_PFLOAT(vm, 2), attr = vm->argc > 3 ? (int)QC_PFLOAT(vm, 3) : 0;
	if (rs && n >= 0 && n < R_SurfacePoints(rs, pts, 256)) {
		const rvert_t *p = pts[n];
		R_SurfaceAxes(rs, sa, ta, na);
		switch (attr) {
		case 0:
			for (int k = 0; k < 3; k++)
				v[k] = p->xyz[k] + o[k];
			break;
		case 1: VectorCopy(sa, v); break;
		case 2: VectorCopy(ta, v); break;
		case 3: VectorCopy(p->normal, v); break;
		case 4: v[0] = p->st[0], v[1] = p->st[1]; break;
		case 5: v[0] = p->lm[0], v[1] = p->lm[1]; break;
		case 6: for (int k = 0; k < 3; k++) v[k] = p->color[k] / 255.0f; break;
		default: break;
		}
	}
	QC_ReturnVector(vm, v);
}

static void r_getsurfacenumtriangles(qcvm_t *vm)
{
	float o[3];
	const rsurface_t *rs = surface_arg(vm, o);
	QC_ReturnFloat(vm, rs ? (float)(rs->numindexes / 3) : 0);
}

static void r_getsurfacetriangle(qcvm_t *vm)
{
	/* the triangle's corners as indices into getsurfacepoint's numbering */
	float o[3], v[3] = {0, 0, 0};
	const rsurface_t *rs = surface_arg(vm, o);
	const rvert_t *pts[256];
	if (rs) {
		int np = R_SurfacePoints(rs, pts, 256);
		for (int c = 0; c < 3; c++) {
			const rvert_t *p = R_SurfaceTriangle(rs, (int)QC_PFLOAT(vm, 2), c);
			for (int i = 0; i < np; i++)
				if (pts[i] == p)
					v[c] = (float)i;
		}
	}
	QC_ReturnVector(vm, v);
}

static void r_getsurfaceclippedpoint(qcvm_t *vm)
{
	/* the nearest point of the surface to p */
	float o[3], p[3], best[3], bestd = 1e30f;
	const rsurface_t *rs = surface_arg(vm, o);
	const float *in = QC_PVEC(vm, 2);
	for (int k = 0; k < 3; k++)
		p[k] = in[k] - o[k];
	VectorCopy(in, best);
	if (rs) {
		const rvert_t *pts[256];
		int np = R_SurfacePoints(rs, pts, 256);
		for (int i = 0; i < np; i++) {
			float d[3], dd;
			for (int k = 0; k < 3; k++)
				d[k] = pts[i]->xyz[k] - p[k];
			dd = DotProduct(d, d);
			if (dd < bestd) {
				bestd = dd;
				for (int k = 0; k < 3; k++)
					best[k] = pts[i]->xyz[k] + o[k];
			}
		}
	}
	QC_ReturnVector(vm, best);
}

bool R_CursorMode(void) { return cursor_mode[MQC_Active()]; }
void R_ResetCursorMode(qcvm_t *vm) { cursor_mode[vm->kind == QCVM_MENU] = false; }

static void r_setcursormode(qcvm_t *vm) { cursor_mode[vm->kind == QCVM_MENU] = QC_PFLOAT(vm, 0) != 0; }
static void r_getcursormode(qcvm_t *vm) { QC_ReturnFloat(vm, cursor_mode[vm->kind == QCVM_MENU] ? 1 : 0); }

static void r_getmousepos(qcvm_t *vm)
{
	float v[3] = {in_mouse_x / r_2dscale, in_mouse_y / r_2dscale, 0};
	QC_ReturnVector(vm, v);
}

static void r_setwindowcaption(qcvm_t *vm) { VID_SetCaption(QC_PSTR(vm, 0)); }

/* string(string model, int frame, float time): a name drawpic accepts. Sprite
 * frames past the first are named "model:N" (frame groups count each member) */
static void r_spriteframe(qcvm_t *vm)
{
	const char *model = QC_PSTR(vm, 0);
	int frame = QC_PINT(vm, 1);
	if (frame > 0 && strstr(model, ".spr"))
		QC_ReturnString(vm, va("%s:%d", model, frame));
	else
		QC_ReturnString(vm, model);
}

const qc_builtin_t r_builtins[] = {
	{"drawpic", r_drawpic}, {"drawsubpic", r_drawsubpic}, {"drawfill", r_drawfill}, {"drawstring", r_drawstring},
	{"drawrawstring", r_drawrawstring}, {"drawcharacter", r_drawcharacter}, {"stringwidth", r_stringwidth},
	{"drawtextfield", r_drawtextfield}, {"drawsetcliparea", r_drawsetcliparea},
	{"drawresetcliparea", r_drawresetcliparea}, {"drawgetimagesize", r_drawgetimagesize},
	{"precache_pic", r_precache_pic}, {"iscachedpic", r_iscachedpic}, {"freepic", r_freepic},
	{"loadfont", r_loadfont}, {"findfont", r_findfont}, {"drawline", r_drawline}, {"drawrotpic", r_drawrotpic},
	{"drawrotsubpic", r_drawrotsubpic}, {"getresolution", r_getresolution},
	{"clearscene", r_clearscene}, {"addentities", r_addentities}, {"addentity", r_addentity},
	{"addentity_lighting", r_addentity}, {"removeentity", r_removeentity}, {"setproperty", r_setproperty},
	{"getproperty", r_getproperty}, {"renderscene", r_renderscene}, {"dynamiclight_add", r_dynamiclight_add},
	{"R_BeginPolygon", r_beginpolygon}, {"R_PolygonVertex", r_polygonvertex}, {"R_EndPolygon", r_endpolygon},
	{"R_EndPolygonRibbon", r_endpolygonribbon},
	{"project", r_project}, {"unproject", r_unproject}, {"shaderforname", r_shaderforname},
	{"getlight", r_getlight}, {"modelframecount", r_modelframecount}, {"frameforname", r_frameforname},
	{"frametoname", r_frametoname}, {"frameduration", r_frameduration},
	{"setcursormode", r_setcursormode},
	{"getcursormode", r_getcursormode}, {"getmousepos", r_getmousepos}, {"setwindowcaption", r_setwindowcaption},
	{"spriteframe", r_spriteframe},
	{"pointparticles", r_pointparticles}, {"trailparticles", r_trailparticles},
	{"particleeffectquery", r_particleeffectquery}, {"adddecal", r_adddecal},
	{"getsurfacenearpoint", r_getsurfacenearpoint}, {"getsurfacetexture", r_getsurfacetexture},
	{"getsurfacenormal", r_getsurfacenormal}, {"getsurfacenumpoints", r_getsurfacenumpoints},
	{"getsurfacepoint", r_getsurfacepointattribute}, {"getsurfacepointattribute", r_getsurfacepointattribute},
	{"getsurfacenumtriangles", r_getsurfacenumtriangles}, {"getsurfacetriangle", r_getsurfacetriangle},
	{"getsurfaceclippedpoint", r_getsurfaceclippedpoint},
	/* not done yet: accepted so games carry on */
	{"boxparticles", r_nop},

	{"skinforname", r_zero}, {"cin_open", r_zero}, {"cin_close", r_nop}, {"cin_setstate", r_nop},
	{"cin_getstate", r_zero}, {"cin_restart", r_nop}, {"clipboard_set", r_nop}, {"setmousepos", r_nop},
	{"r_uploadimage", r_uploadimage},
	{NULL, NULL}};

uint8_t *R_DecodeImageFile(const uint8_t *data, size_t len, int *w, int *h) { return R_DecodeImage(data, len, w, h); }
