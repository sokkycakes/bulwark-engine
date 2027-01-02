/* Bulwark engine - renderer internals. ISC licence, see LICENSE.
 *
 * The layout follows the split Source uses, written fresh: a material
 * system (images, materials, GLSL programs), a world renderer for BSP
 * surfaces and lightmap pages, a model renderer, a 2D layer for the client
 * game's HUD and menus, and a view/scene front end driven by csprogs. */
#ifndef BW_R_LOCAL_H
#define BW_R_LOCAL_H

#include "render.h"
#include "r_gl.h"
#include "../client/client.h"
#include "../common/cvar.h"

/* --- images -------------------------------------------------------------- */

typedef struct image_s {
	char name[128];
	GLuint tex;
	GLenum target;
	int width, height;
	int flags;    /* IMG_* flags used when uploaded */
	bool alpha;   /* has transparent pixels */
	bool missing; /* no file was found: the checker texture stands in */
	bool flipy;   /* a render target: its rows run bottom up */
	struct image_s *next;
} image_t;

#define IMG_CLAMP 1
#define IMG_NOMIP 2
#define IMG_NEAREST 4
/* UI art drawn smaller than its pixels: a mip chain built with alpha-weighted
 * averaging (so transparent texels don't darken edges), always trilinear */
#define IMG_UIMIP 8

image_t *R_FindImage(const char *name, int flags); /* never NULL */
image_t *R_FindUIImage(const char *name);          /* mipmapped UI art, never NULL */
image_t *R_ImageFromPixels(const char *name, const uint8_t *rgba, int w, int h, int flags);
image_t *R_LoadCubemap(const char *basename);    /* basename_rt.tga ... or NULL */
bool R_ImageExists(const char *name);
const uint8_t *R_Palette(void);
void R_InitImages(void);
void R_ShutdownImages(void);
extern image_t *r_whiteimage, *r_blackimage, *r_checkerimage, *r_flatnormal, *r_whitecube;
/* decodes an image file into RGBA (Mem_Free the result) */
uint8_t *R_LoadPixels(const char *name, int *w, int *h);
uint8_t *R_DecodeImage(const uint8_t *data, size_t len, int *w, int *h);
/* r_svg.c */
bool R_LooksLikeSVG(const uint8_t *data, size_t len);
uint8_t *R_DecodeSVG(const uint8_t *data, size_t len, int *w, int *h);

/* --- materials ----------------------------------------------------------- */

enum { MP_DEFAULT, MP_WALL, MP_SKIN, MP_UNLIT, MP_SKY, MP_WATER, MP_KILLER7, MP_KILLER7_BOSS, MP_KILLER7_CHALLENGER };

enum { BLEND_OPAQUE, BLEND_ALPHA, BLEND_ADD, BLEND_FILTER, BLEND_CUSTOM };

#define MAT_MAX_STAGES 6
typedef struct {
	image_t *image;
	bool lightmap;   /* $lightmap */
	int blend;
	GLenum src, dst;
	float color[4];  /* rgbGen/alphaGen const */
	bool vertexcolor;
	bool entitycolor;
	bool unlit;
	bool lighting;
	float scroll[2], scale[2], rotate;
	bool alphatest;
} mstage_t;

typedef struct material_s {
	char name[128];
	int program;
	image_t *diffuse, *normal, *fullbright, *specular, *upper, *lower;
	mstage_t stages[MAT_MAX_STAGES];
	int numstages;
	int blend;            /* for the whole surface when drawn with a program */
	GLenum src, dst;
	bool alphatest;
	bool twosided;
	bool cullfront;       /* cull front faces (inverted shell / outline pass) */
	bool use_mesh_diffuse;/* stage referenced $diffuse: keep each mesh's diffuse under forceshader */
	bool nodraw;          /* caulk, clip, triggers... */
	bool sky;
	bool polygonoffset;
	bool fromfile;        /* came from a .mat or shader script */
	image_t *skybox;      /* cubemap for sky materials */
	float alpha;
	int width, height;    /* the size drawgetimagesize reports */
	struct material_s *next;
} material_t;

#define MATF_2D 1    /* defaults suit a HUD picture: no lightmap */
#define MATF_MODEL 2 /* defaults suit a model skin */
material_t *R_FindMaterial(const char *name, int flags);
material_t *R_MaterialFromText(const char *name, const char *text, int flags); /* unless it exists */
bool R_MaterialFileExists(const char *name);
/* numeric handles for shaderforname and .forceshader; 0 is none */
int R_MaterialHandle(material_t *m);
material_t *R_MaterialForHandle(int h);
material_t *R_MaterialForImage(const char *name, image_t *img, int flags);
void R_InitMaterials(void);
void R_ShutdownMaterials(void);

/* --- GLSL programs ------------------------------------------------------- */

enum { ATTR_POS, ATTR_TC, ATTR_LMTC, ATTR_NORMAL, ATTR_COLOR, ATTR_COUNT };

typedef struct {
	GLuint prog;
	GLint u_mvp, u_model, u_tex, u_lightmap, u_cube, u_color, u_lmscale, u_vieworg, u_light_ambient;
	GLint u_light_dir, u_light_diffuse, u_tcmod, u_alphatest, u_fog, u_time, u_dlights, u_numdlights;
	GLint u_dlightcolors, u_fullbright, u_usefullbright, u_upper, u_lower, u_uppercolor, u_lowercolor;
	GLint u_k7_ramp, u_k7_grade, u_k7_keydir, u_k7_params, u_k7_colormod;
	GLint u_outline, u_outline_z, u_sharp, u_fatness;
} glprog_t;

enum { PROG_2D, PROG_WORLD, PROG_MODEL, PROG_KILLER7, PROG_UNLIT, PROG_SKY, PROG_OUTLINE, PROG_OUTLINE2, PROG_2D_SHARP, PROG_COUNT };
extern glprog_t r_progs[PROG_COUNT];
bool R_InitPrograms(void);
void R_ShutdownPrograms(void);
void R_UseProgram(int p);

/* --- geometry ------------------------------------------------------------ */

/* the one vertex layout used for 3D geometry */
typedef struct {
	float xyz[3];
	float st[2];
	float lm[2];
	float normal[3];
	uint8_t color[4];
} rvert_t;

void R_SetupVertexAttribs(void); /* for rvert_t in the bound buffer */
void R_ShutdownStream(void);

/* streamed geometry (polygons, sprites, 2D) */
void R_StreamDraw(GLenum mode, const rvert_t *verts, int numverts, const uint16_t *idx, int numidx);

/* GL state, cached */
void GL_SetBlend(int blend, GLenum src, GLenum dst);
int R_SpriteFormat(const char *name);
void GL_SetDepth(bool test, bool write);
void GL_SetCull(bool cull);
void GL_BindTexture(int unit, GLenum target, GLuint tex);
void GL_SetCoverageAlpha(bool on);
void GL_DeleteTextures(int n, const GLuint *tex);
/* glReadPixels as tightly packed RGB (WebGL 2 reads only RGBA) */
void GL_ReadRGB(int x, int y, int w, int h, void *px);

/* --- models -------------------------------------------------------------- */

typedef enum { MOD_NONE, MOD_BRUSH, MOD_ALIAS, MOD_IQM, MOD_SPRITE } modtype_t;

typedef struct {
	material_t *material;
	int lightmap;     /* page, -1 for none */
	int firstindex, numindexes;
	float mins[3], maxs[3];
	int type;         /* BSP surface type */
	int orig;         /* index in the file, before sorting */
	int visframe;     /* marked visible in this frame */
	bool novis;       /* in no leaf's face list (Source displacements): always drawn */
} rsurface_t;

struct alias_s;
struct iqm_s;
struct sprite_s;

typedef struct rmodel_s {
	char name[128];
	modtype_t type;
	float mins[3], maxs[3];
	float radius;
	/* brush models: a range of the world's surfaces */
	int firstsurface, numsurfaces;
	struct alias_s *alias;
	struct iqm_s *iqm;
	struct sprite_s *sprite;
	int numframes;
	bool loaded, failed;
} rmodel_t;

rmodel_t *R_ModelForIndex(int index);
rmodel_t *R_LoadModel(const char *name); /* cached by name */
int R_SpriteFrameCount(const rmodel_t *m);
material_t *R_SpriteFrame(const rmodel_t *m, int frame, float *rect); /* rect: left right top bottom */
void R_FreeModels(void);
int R_ModelNumFrames(rmodel_t *m);

/* --- world --------------------------------------------------------------- */

typedef struct {
	bool loaded;
	char name[128];
	rsurface_t *surfaces;
	int numsurfaces;
	GLuint vao, vbo, ebo;
	GLuint *lightmaps;
	int numlightmaps;
	int lightmapsize;
	int lightmaprows;  /* rows uploaded over all pages, when pages are cut shorter (0: all full) */
	bool deluxe;       /* odd pages hold light directions */
	rmodel_t *submodels;
	int numsubmodels;
	/* light grid for lighting models (Q3 BSP) */
	uint8_t *lightgrid;
	int gridbounds[3];
	float gridorigin[3], gridsize[3];
	char skyname[64];
	image_t *skybox;
	float fog[4];
	bool hasfog;
	/* density r g b alpha depthbias, from worldspawn or waterfog/skyroomfog */
	float waterfog[6], skyroomfog[6];
	/* visibility: the collision map's tree and leafs, and each file surface's
	 * place in the sorted list */
	bspmap_t *bsp;
	int *surfmap;
	int visframe;
	int viewcluster;
} rworld_t;

extern rworld_t r_world;
void R_LoadWorld(bspmap_t *bsp, const char *path);
void R_FreeWorld(void);
void R_WorldUpload(const rvert_t *v, int numverts, const uint32_t *idx, int numidx);
bool R_LoadQ1World(bspmap_t *bsp, const char *path, const uint8_t *d, size_t size);
void R_FreeQ1World(void);
bool R_LoadSourceWorld(bspmap_t *bsp, const char *path, const uint8_t *d, size_t size);
bool R_Q1LightPoint(const float *p, float *ambient, float *diffuse, float *dir);

/* --- decals and surface queries (r_decal.c) -------------------------------- */

void R_WorldKeepGeometry(const rvert_t *v, int numverts, const uint32_t *idx, int numidx);
void R_FreeWorldGeometry(void);
int R_SurfacesInBox(const float *mins, const float *maxs, int *out, int max);
int R_SurfaceNearPoint(const rmodel_t *m, const float *p);
const rsurface_t *R_ModelSurface(const rmodel_t *m, int s);
int R_SurfacePoints(const rsurface_t *rs, const rvert_t **out, int max);
const rvert_t *R_SurfaceTriangle(const rsurface_t *rs, int tri, int corner);
void R_SurfaceAxes(const rsurface_t *rs, float *saxis, float *taxis, float *normal);
void R_SpawnDecal(material_t *mat, int blend, GLenum src, GLenum dst, const float *org, const float *normal,
                  float radius, float angle, const float *tc, const float *rgba, float alphadelta, float life);
void R_AddDecal(material_t *mat, const float *org, const float *up, const float *side, const float *rgb, float alpha);
void R_ClearTempDecals(void);
void R_ClearDecals(void);
void R_UpdateDecals(void);
void R_DrawDecals(void);
void R_InitDecals(void);
void R_PickBlend(const material_t *m, int blend, GLenum src, GLenum dst, int *ob, GLenum *os, GLenum *od);
void R_BlendColor(GLenum src, const float *rgba, float *out);

/* --- particles (r_part.c) ------------------------------------------------ */

const char *R_ParticleEffectName(int index);
void R_UpdateParticles(void);
void R_AddParticleLights(void);
void R_DrawParticles(void);
void R_ClearParticles(void);
void R_InitParticles(void);
/* r_pcf.c: Source particle systems, run beside the r_part effects */
bool R_PCF_Spawn(const char *name, const float *org, const float *dir);
bool R_PCF_Exists(const char *name);
void R_PCF_Update(float dt);
void R_PCF_Draw(void);
void R_PCF_Clear(void);
int R_PCF_Count(void);
void R_PCF_Init(void);
void R_PCF_Shutdown(void);
void R_ShutdownParticles(void);
void R_DrawWorldModel(rmodel_t *m, const float *mvp, const float *model, float alpha, bool translucentpass);
void R_DrawSky(const float *viewproj_noorigin);
void R_DrawBackgroundSky(const float *mvp);
bool R_VoxelLightPoint(const float *p, float *rgb);
/* voxel worlds (r_voxel.c) */
extern cvar_t *r_drawvoxels, *r_voxel_light, *r_voxel_daylight, *r_voxel_invlight, *r_voxel_fulldark;
void R_DrawVoxels(bool translucentpass);
void R_FreeVoxels(void);
void R_LightPoint(const float *p, float *ambient, float *diffuse, float *dir);

/* --- scene --------------------------------------------------------------- */

typedef struct {
	int entnum;
	rmodel_t *model;
	int modelindex;
	float origin[3];
	float angles[3];
	float axis[3][3];
	float scale;
	float alpha;
	float fatness;
	float colormod[3];
	float glowmod[3];
	float uppercolor[3];
	float lowercolor[3];
	int frame, frame2;
	float lerpfrac;
	float frame1time, frame2time;
	int skin;
	int renderflags;
	int effects;
	int drawflags;
	bool mirrored; /* axis has a negative determinant: cull the other face */
	material_t *forceshader;
	struct qcvm_s *vm;
	int qcent;        /* entity in that vm */
	int skeletonindex; /* a skeleton object of that vm posing the model, 0 for none */
	const float (*override_bones)[12]; /* optional relative bone pose (e.g. modelviewer animgraph) */
	int override_numbones;
	const struct rskin_s *customskin; /* setcustomskin: geomsets and surface replacements */
	float outline[3];  /* RF_OUTLINE: the outline's colour, 0 to 1 */
	float mins[3], maxs[3]; /* the entity's box, for the outline's fade */
} rentity_t;

/* custom skins (r_skin.c) */
typedef struct rskin_s rskin_t;
int R_SkinGeomset(const rskin_t *s, int group); /* the sub-model to draw, 0 by default */
material_t *R_SkinReplace(const rskin_t *s, const char *surface);
bool R_SkinColor(const rskin_t *s, bool lower, float *rgb);
const rskin_t *R_EntitySkin(struct qcvm_s *vm, int ent);
void R_ClearSkins(void);
material_t *R_Q1TextureMaterial(const uint8_t *mt, size_t avail, int *w, int *h, bool hl);
void R_ClearRemaps(void);
/* QC dynamic lights (dynamiclight_spawnstatic), r_rtlights.c */
void R_AddQCLights(void);

typedef struct {
	float origin[3];
	float radius;
	float color[3];
} rdlight_t;

#ifdef BW_LOWMEM
#define R_MAX_ENTITIES 1024 /* as many as the server's and client game's edicts; lqdm1 draws about 50 */
#else
#define R_MAX_ENTITIES 4096
#endif
#define R_MAX_DLIGHTS 64

typedef struct {
	float vx, vy, vw, vh;        /* viewport, in virtual pixels */
	float fov_x, fov_y, afov;
	float origin[3], angles[3];
	float nearclip, farclip;
	bool drawworld;
	bool perspective;
	bool drawcrosshair; /* VF_DRAWCROSSHAIR: renderscene ends with the crosshair */
	int viewentity;
	float cl_viewangles[3];
	rentity_t ents[R_MAX_ENTITIES];
	int numents;
	rdlight_t dlights[R_MAX_DLIGHTS];
	int numdlights;
	/* matrices for the frame being drawn */
	float view[16], proj[16], viewproj[16];
	float vmviewproj[16]; /* the projection view models use */
	float forward[3], right[3], up[3];
	/* the last view that filled most of the screen, for console tests and
	 * the screenshots that redraw it */
	float mainorigin[3], mainforward[3], mainangles[3], mainfov[2];
	float mainviewproj[16], mainvp[4]; /* its matrix and viewport (virtual pixels) */
	bool havemain, maindrawworld;
	/* VF_SKYROOM_CAMERA: where the skyroom is seen from, through the sky */
	bool skyroom;
	float skyroom_origin[3];
	bool noskyroom; /* set while drawing the skyroom itself */
	/* a model shot (r_modelshot.c): only the scene's entities, lit by the
	   light below rather than the world's, on a transparent background,
	   leaving particles, polygons and the main view alone */
	bool isolated;
	/* VF_DIM: 0-1, how much everything drawn is darkened before the
	   RF_NODIM entities (and view models) are drawn again on top */
	float dim;
	float isolight[3][3]; /* ambient, diffuse, direction */
} rscene_t;

/* the fog for the view being drawn: rgb and density */
extern float r_viewfog[4];

extern rscene_t r_scene;

/* counters for r_speeds, per view */
typedef struct {
	int worldsurfs, culled, entities, polys, particles;
} rstats_t;
extern rstats_t r_stats;
extern double r_time;
extern unsigned r_framenum; /* counts R_BeginFrame calls */

void R_ClearScene(void);
rentity_t *R_AllocEntity(void);
/* sets e's player-colour layers to the local player's top/bottom colours */
void R_LocalPlayerColors(rentity_t *e);
void R_RenderScene(void);
void R_DrawModelEntity(rentity_t *e, bool translucentpass);
/* r_srcworld.c: a Source map's prop_static models */
void R_DrawStaticProps(bool translucentpass);
void R_FreeStaticProps(void);
void R_DrawPolygons(bool twod);
void R_BeginPolygon(const char *shader, int flags, bool twod);
void R_PolygonVertex(const float *org, const float *tc, const float *rgb, float alpha);
void R_EndPolygon(void);
void R_EndPolygonRibbon(float radius, const float *tcbias);
void R_AddEntityFromQC(struct qcvm_s *vm, int ent);
/* render flag: draw the entity mirrored left to right (Bulwark's own) */
#define RF_MIRROR 65536
/* render flag: draw a teammate outline around the entity, seen through walls
 * (Bulwark's own; the colour is the entity's .outlinecolor) */
#define RF_OUTLINE 131072
/* stays at full brightness when the scene is dimmed (VF_DIM) */
#define RF_NODIM 262144
void R_DrawOutlines(void);
bool R_EntityMirrored(int renderflags);
void R_AddEntities(struct qcvm_s *vm, int mask);
void R_ClearStatics(void);
int R_AddDynamicLight(const float *org, float radius, const float *color);
void R_SetupView(void);
void R_Project(const float *in, float *out);
void R_Unproject(const float *in, float *out);
void R_InitScene(void);
int R_FrameForName(rmodel_t *m, const char *name);
const char *R_FrameToName(rmodel_t *m, int frame);
float R_FrameDuration(rmodel_t *m, int frame);

/* --- 2D ------------------------------------------------------------------ */

void R_Begin2D(int w, int h);
void R_End2D(void);
void R_Flush2D(void);
void R_DrawPic(float x, float y, float w, float h, material_t *mat, float s1, float t1, float s2, float t2,
               const float *rgb, float alpha, int flags);
void R_DrawOverlays(int w, int h);
void R_DrawFill(float x, float y, float w, float h, const float *rgb, float alpha, int flags);
float R_DrawString(float x, float y, const char *text, float sx, float sy, const float *rgb, float alpha,
                   int flags, bool markup);
float R_StringWidth(const char *text, float sx, float sy, bool markup);
void R_SetClip(float x, float y, float w, float h);
void R_ResetClip(void);
void R_DrawConsole(int w, int h);
int R_UseConsoleFont(float *size);
void R_RestoreDrawFont(int saved);
void R_InitDraw(void);
int R_LoadFont(const char *name, const char *path, const char *sizes, int slot);
int R_FindFont(const char *name);
void R_SetDrawFont(int slot);
float R_DrawFontScale(void);
const char *R_FontRenderer(int slot);
const char *R_FontEntry(int slot);
void R_ShutdownDraw(void);

/* --- GDI-compatible TrueType text (r_gdifont.c) --------------------------- */

typedef struct rgfont_s rgfont_t;
typedef struct rgsize_s rgsize_t;
typedef struct {
	int x, y, w, h; /* atlas rectangle of the glyph's ink */
	int left, top;  /* ink offset from the pen and the cell top, in pixels */
	int adv;        /* advance in pixels (A+B+C) */
} rgglyph_t;

void RG_Init(void);
bool RG_Enabled(void);
rgfont_t *RG_Load(const char *spec);
void RG_Free(rgfont_t *f);
rgsize_t *RG_Size(rgfont_t *f, int tall);
int RG_Ascent(const rgsize_t *s);
image_t *RG_Atlas(const rgsize_t *s);
const rgglyph_t *RG_Glyph(rgsize_t *s, int cp);
void RG_Upload(rgsize_t *s);
int RG_AtlasSize(void);

/* --- bitmap fonts: BDF, PCF and pixel TrueType (r_bmfont.c) -------------- */

typedef struct bffont_s bffont_t;
typedef struct bfsize_s bfsize_t;

void BF_Init(void);
bool BF_PixelFontsEnabled(void);
bffont_t *BF_Load(const char *spec);
void BF_Free(bffont_t *f);
int BF_Cell(const bffont_t *f);              /* the font's own cell height in pixels */
int BF_Scale(const bffont_t *f, int tall);   /* the whole multiple text tall pixels high is drawn at */
bfsize_t *BF_Size(bffont_t *f, int k);
const rgglyph_t *BF_Glyph(bffont_t *f, bfsize_t *s, int cp);
image_t *BF_Atlas(const bfsize_t *s);
void BF_Upload(bfsize_t *s);
int BF_AtlasSize(void);
extern int r_vwidth, r_vheight; /* virtual 2D screen size */
extern int r_pwidth, r_pheight; /* physical framebuffer size */
extern float r_2dscale;

/* --- maths --------------------------------------------------------------- */

void Mat4_Identity(float *m);
void Mat4_Multiply(float *out, const float *a, const float *b);
void Mat4_Perspective(float *m, float fovx, float fovy, float znear, float zfar);
void Mat4_Ortho(float *m, float l, float r, float b, float t, float n, float f);
void Mat4_FromAxis(float *m, const float axis[3][3], const float *origin, float scale);
void Mat4_View(float *m, const float *origin, const float *angles);
void Mat4_Transform(const float *m, const float *in, float *out4);
bool Mat4_Invert(float *out, const float *m);
void AnglesToAxis(const float *angles, float axis[3][3]);

/* --- tools (r_tools.c) and the accessors they use ------------------------ */

void R_ForEachImage(void (*fn)(image_t *img, void *ctx), void *ctx);
void R_ForEachMaterial(void (*fn)(material_t *m, void *ctx), void *ctx);
int R_NumModels(void);
rmodel_t *R_ModelAt(int i);
size_t R_ModelMemory(const rmodel_t *m, int *verts, int *tris);
void R_ForEachWadTexture(void (*fn)(const char *wad, const char *name, int type, int size, void *ctx), void *ctx);
int R_NumWads(void);
bool R_ProgramSource(int p, const char **name, const char **vs, const char **fs);
const char *R_GLSLHeader(void);
bool R_FontInfo(int slot, const char **name, bool *truetype, int *sizes, int *numsizes);
bool R_ToolsRedrawing(void);   /* a screenshot tool is drawing the scene again */
void R_DrawToolsWorld(void);   /* pointfile and route lines, in the 3D pass */
void R_DrawToolsOverlay(int w, int h); /* showpic pictures */
void R_ToolsEndFrame(void);    /* the cubemap, 360, stereo and mega screenshots */
void R_InitTools(void);

/* r_rtlights.c */
void R_InitRTLights(void);
void R_LoadRTLights(void);
void R_ClearRTLights(void);
void R_AddRTLights(void);
void R_DrawRTLightsOverlay(int w, int h);
void R_DrawHud(int w, int h); /* r_hud.c */
void R_ReloadImage(const char *name);
void R_ToolsMapLoaded(void);  /* skygroup overrides */

extern cvar_t *r_lightmapscale, *r_fullbright, *r_drawentities, *r_drawworld, *r_novis, *r_clearcolor;
extern cvar_t *r_killer7_ambient, *r_killer7_diffuse, *r_killer7_keylight, *r_killer7_keydir;
extern cvar_t *gl_texturemode, *r_wireframe, *r_speeds;
extern cvar_t *r_showclip, *r_debugview, *r_draw2d;
void R_DrawClipBrushes(void);
void R_DebugView(void);

#endif
