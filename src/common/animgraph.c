/* Bulwark engine - data-driven skeletal animation graph (<model>.animgraph).
 * ISC licence, see LICENSE. */
#include "animgraph.h"
#include "fs.h"
#include "cmd.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define AG_MAX_NODES    192
#define AG_MAX_MASKS    16
#define AG_MAX_PARAMS   32
#define AG_MAX_TRIGGERS 32
#define AG_MAX_SAMPLES  16
#define AG_MAX_STATES   24
#define AG_MAX_TRANS    128
#define AG_MAX_CONDS    4
#define AG_MAX_ACTIONS  24
#define AG_MAX_AIMBONES 12
#define AG_MAX_DEPTH    16

typedef enum {
	AGN_CLIP,
	AGN_BLEND,
	AGN_BLEND2D,
	AGN_STATEMACHINE,
	AGN_LAYER,
	AGN_ADDITIVE,
	AGN_ACTION,
	AGN_AIMOFFSET
} ag_nodetype_t;

typedef enum {
	AGC_GT,
	AGC_GE,
	AGC_LT,
	AGC_LE,
	AGC_EQ,
	AGC_NE,
	AGC_TRIGGER,
	AGC_DONE
} ag_condop_t;

typedef struct {
	char name[32];
	uint8_t *bones; /* numjoints entries: 0 or 1 */
} ag_mask_t;

typedef struct {
	int param; /* -1 for constant weight */
	float value;
	float minv, maxv; /* remap range when param >= 0 and maxv != minv */
} ag_weight_t;

typedef struct {
	ag_condop_t op;
	int index; /* param or trigger index */
	float value;
} ag_cond_t;

typedef struct {
	char name[32];
	int node;
	float fade;
} ag_state_t;

typedef struct {
	int from; /* -1 for wildcard '*' */
	int to;
	float fade; /* < 0 uses target state's default fade */
	ag_cond_t conds[AG_MAX_CONDS];
	int numconds;
} ag_trans_t;

typedef struct {
	int trigger;
	int clip;    /* clip node index */
	int mask;    /* -1 for full body */
	int refclip; /* -1 for override, >= 0 for additive delta */
	float start; /* clip start offset in seconds (default 0) */
	float end;   /* clip end offset in seconds (<= 0 means full clip duration) */
	float yaw;   /* optional root yaw rotation in degrees around +Z */
	float fadein, fadeout;
	float rate;
	float weight;
} ag_actrule_t;

typedef struct {
	float x, y;
	int node;
} ag_sample_t;

typedef struct {
	int joint;
	float deg;
} ag_aimbone_t;

typedef struct {
	char id[32];
	ag_nodetype_t type;
	union {
		struct {
			int anim;      /* framegroup index on skelmodel_t */
			int loop_mode; /* -1 auto, 0 oneshot, 1 loop */
			bool has_time; /* true = fixed static time */
			float fixed_time;
			float rate;
			int anim_param; /* >= 0: framegroup index read from this param */
			int time_param; /* >= 0: sample time read from this param */
		} clip;
		struct {
			int a, b;
			ag_weight_t w;
		} blend;
		struct {
			int param_x, param_y;
			ag_sample_t samples[AG_MAX_SAMPLES];
			int numsamples;
		} blend2d;
		struct {
			ag_state_t states[AG_MAX_STATES];
			int numstates;
			ag_trans_t trans[AG_MAX_TRANS];
			int numtrans;
		} sm;
		struct {
			int base, overlay;
			int mask;
			ag_weight_t w;
		} layer;
		struct {
			int base, add, ref;
			int mask;
			ag_weight_t w;
		} additive;
		struct {
			int base;
			ag_actrule_t rules[AG_MAX_ACTIONS];
			int numrules;
		} action;
		struct {
			int base;
			int param;
			float axis[3];
			ag_aimbone_t bones[AG_MAX_AIMBONES];
			int numbones;
		} aim;
	} u;
} ag_node_t;

struct animgraph_s {
	const skelmodel_t *model;
	char path[160];
	ag_mask_t masks[AG_MAX_MASKS];
	int nummasks;
	ag_node_t nodes[AG_MAX_NODES];
	int numnodes;
	char params[AG_MAX_PARAMS][32];
	int numparams;
	char triggers[AG_MAX_TRIGGERS][32];
	int numtriggers;
	int output;
	bool is_static;
	struct animgraph_s *next;
};

typedef struct {
	int cur, prev;
	float state_time;
	float fade_time, fade_dur;
	bool has_snap;
	trs_t *snap;
} ag_smstate_t;

typedef struct {
	int active_rule; /* -1 if idle */
	float time;
	float duration;
} ag_actstate_t;

struct animgraph_inst_s {
	const animgraph_t *graph;
	float params[AG_MAX_PARAMS];
	uint32_t triggers; /* bitmask for pending triggers */
	float clip_time[AG_MAX_NODES];
	float b2d_phase[AG_MAX_NODES];
	ag_smstate_t *sm_state;  /* indexed by node index (only allocated for sm nodes) */
	ag_actstate_t *act_state; /* indexed by node index */
};

/* --- cache ------------------------------------------------------------------- */

typedef struct ag_cache_s {
	const skelmodel_t *model;
	animgraph_t *graph; /* NULL cached when no file exists */
	struct ag_cache_s *next;
} ag_cache_t;

static ag_cache_t *ag_cache;

/* --- parser helpers ---------------------------------------------------------- */

static bool is_number(const char *s)
{
	char *end;
	if (!s || !*s)
		return false;
	(void)strtod(s, &end);
	return end != s && *end == 0;
}

/* Parses next token only if it appears on the same line (before '\n' or '}' or EOF). */
static const char *parse_sameline(const char *p, char *tok, size_t size)
{
	const char *s = p;
	if (!s)
		return NULL;
	while (*s) {
		if (*s == '\n' || *s == '\r')
			return NULL;
		if ((unsigned char)*s <= ' ') {
			s++;
			continue;
		}
		if (s[0] == '/' && s[1] == '/')
			return NULL;
		if (s[0] == '/' && s[1] == '*') {
			s += 2;
			while (*s && !(s[0] == '*' && s[1] == '/')) {
				if (*s == '\n')
					return NULL;
				s++;
			}
			if (*s)
				s += 2;
			continue;
		}
		if (*s == '}')
			return NULL;
		break;
	}
	if (!*s)
		return NULL;
	return COM_Parse(s, tok, size);
}

static int find_node(const animgraph_t *g, const char *id)
{
	for (int i = 0; i < g->numnodes; i++)
		if (!Str_ICmp(g->nodes[i].id, id))
			return i;
	return -1;
}

static int find_mask(const animgraph_t *g, const char *id)
{
	for (int i = 0; i < g->nummasks; i++)
		if (!Str_ICmp(g->masks[i].name, id))
			return i;
	return -1;
}

static int intern_param(animgraph_t *g, const char *name)
{
	for (int i = 0; i < g->numparams; i++)
		if (!Str_ICmp(g->params[i], name))
			return i;
	if (g->numparams >= AG_MAX_PARAMS)
		return -1;
	Str_Copy(g->params[g->numparams], name, sizeof(g->params[0]));
	return g->numparams++;
}

static int intern_trigger(animgraph_t *g, const char *name)
{
	for (int i = 0; i < g->numtriggers; i++)
		if (!Str_ICmp(g->triggers[i], name))
			return i;
	if (g->numtriggers >= AG_MAX_TRIGGERS)
		return -1;
	Str_Copy(g->triggers[g->numtriggers], name, sizeof(g->triggers[0]));
	return g->numtriggers++;
}

static int resolve_anim(const skelmodel_t *m, const char *tok)
{
	int idx = Skel_FindAnim(m, tok);
	if (idx >= 0)
		return idx;
	if (is_number(tok)) {
		idx = atoi(tok);
		if (idx >= 0 && idx < m->numanims)
			return idx;
	}
	return -1;
}

static const char *parse_weight(animgraph_t *g, const char *p, ag_weight_t *w)
{
	char tok[64], tmin[64], tmax[64];
	const char *np;
	w->param = -1;
	w->value = 0;
	w->minv = 0;
	w->maxv = 1;
	if (!(p = COM_Parse(p, tok, sizeof(tok))))
		return NULL;
	if (is_number(tok)) {
		w->value = (float)atof(tok);
		return p;
	}
	w->param = intern_param(g, tok);
	if ((np = parse_sameline(p, tmin, sizeof(tmin))) && is_number(tmin)) {
		const char *np2 = parse_sameline(np, tmax, sizeof(tmax));
		if (np2 && is_number(tmax)) {
			w->minv = (float)atof(tmin);
			w->maxv = (float)atof(tmax);
			return np2;
		}
	}
	return p;
}

static void mark_subtree(const skelmodel_t *m, uint8_t *bones, int root)
{
	if (root < 0 || root >= m->numjoints)
		return;
	bones[root] = 1;
	/* parents always have lower indices in skelmodel_t */
	for (int j = root + 1; j < m->numjoints; j++) {
		int p = m->joints[j].parent;
		if (p >= 0 && bones[p])
			bones[j] = 1;
	}
}

static bool parse_cond_op(const char *s, ag_condop_t *op)
{
	if (!strcmp(s, ">"))       { *op = AGC_GT; return true; }
	if (!strcmp(s, ">="))      { *op = AGC_GE; return true; }
	if (!strcmp(s, "<"))       { *op = AGC_LT; return true; }
	if (!strcmp(s, "<="))      { *op = AGC_LE; return true; }
	if (!strcmp(s, "=="))      { *op = AGC_EQ; return true; }
	if (!strcmp(s, "!="))      { *op = AGC_NE; return true; }
	return false;
}

static int find_state(const ag_node_t *sm, const char *name)
{
	for (int i = 0; i < sm->u.sm.numstates; i++)
		if (!Str_ICmp(sm->u.sm.states[i].name, name))
			return i;
	return -1;
}

/* --- graph parsing ----------------------------------------------------------- */

animgraph_t *AnimGraph_Parse(const skelmodel_t *m, const char *path, const char *text)
{
	animgraph_t *g;
	char tok[128], outname[32];
	const char *p = text;
	bool any_dynamic = false;
	if (!m || !text)
		return NULL;
	if (!(p = COM_Parse(p, tok, sizeof(tok))) || Str_ICmp(tok, "animgraph") ||
	    !(p = COM_Parse(p, tok, sizeof(tok))) || strcmp(tok, "{")) {
		Con_Printf("animgraph: %s: expected animgraph { }\n", path ? path : "<mem>");
		return NULL;
	}
	g = Mem_Alloc(sizeof(*g));
	g->model = m;
	Str_Copy(g->path, path ? path : "", sizeof(g->path));
	g->output = -1;
	outname[0] = 0;

	while ((p = COM_Parse(p, tok, sizeof(tok))) && strcmp(tok, "}")) {
		if (!Str_ICmp(tok, "mask")) {
			char id[32], mode[32], a[64], b[64];
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, mode, sizeof(mode))))
				break;
			if (g->nummasks >= AG_MAX_MASKS)
				continue;
			ag_mask_t *mk = &g->masks[g->nummasks];
			Str_Copy(mk->name, id, sizeof(mk->name));
			mk->bones = Mem_Alloc((size_t)BW_MAX(1, m->numjoints));
			if (!Str_ICmp(mode, "subtree")) {
				if ((p = COM_Parse(p, a, sizeof(a)))) {
					int j = Skel_FindJoint(m, a);
					if (j < 0)
						Con_Printf("animgraph: %s: mask %s unknown joint %s\n", g->path, id, a);
					else
						mark_subtree(m, mk->bones, j);
				}
			} else if (!Str_ICmp(mode, "invert")) {
				if ((p = COM_Parse(p, a, sizeof(a)))) {
					int src = find_mask(g, a);
					if (src < 0)
						Con_Printf("animgraph: %s: mask %s unknown source mask %s\n", g->path, id, a);
					else
						for (int j = 0; j < m->numjoints; j++)
							mk->bones[j] = g->masks[src].bones[j] ? 0 : 1;
				}
			} else if (!Str_ICmp(mode, "range")) {
				if ((p = COM_Parse(p, a, sizeof(a))) && (p = COM_Parse(p, b, sizeof(b)))) {
					int ja = Skel_FindJoint(m, a), jb = Skel_FindJoint(m, b);
					if (ja < 0 || jb < 0 || jb < ja)
						Con_Printf("animgraph: %s: mask %s bad range %s..%s\n", g->path, id, a, b);
					else
						for (int j = ja; j <= jb; j++)
							mk->bones[j] = 1;
				}
			} else {
				/* shorthand: mask <id> <first> <last> */
				int ja = Skel_FindJoint(m, mode), jb = -1;
				if ((p = COM_Parse(p, b, sizeof(b))))
					jb = Skel_FindJoint(m, b);
				if (ja >= 0 && jb >= ja)
					for (int j = ja; j <= jb; j++)
						mk->bones[j] = 1;
			}
			g->nummasks++;
		} else if (!Str_ICmp(tok, "clip")) {
			char id[32], anim[64], opt[64];
			const char *np;
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, anim, sizeof(anim))))
				break;
			if (g->numnodes >= AG_MAX_NODES)
				continue;
			ag_node_t *n = &g->nodes[g->numnodes++];
			Str_Copy(n->id, id, sizeof(n->id));
			n->type = AGN_CLIP;
			n->u.clip.anim = resolve_anim(m, anim);
			n->u.clip.loop_mode = -1;
			n->u.clip.has_time = false;
			n->u.clip.fixed_time = 0;
			n->u.clip.rate = 1.0f;
			n->u.clip.anim_param = -1;
			n->u.clip.time_param = -1;
			while ((np = parse_sameline(p, opt, sizeof(opt)))) {
				p = np;
				if (!Str_ICmp(opt, "animparam") || !Str_ICmp(opt, "timeparam")) {
					/* The game picks the clip and/or its time each frame:
					 * e.g. an attack drawn on the networked attack clock. */
					char v[32];
					if ((np = parse_sameline(p, v, sizeof(v)))) {
						p = np;
						if (!Str_ICmp(opt, "animparam"))
							n->u.clip.anim_param = intern_param(g, v);
						else
							n->u.clip.time_param = intern_param(g, v);
						any_dynamic = true;
					}
				} else if (!Str_ICmp(opt, "fallback")) {
					char fallback[64];
					if ((np = parse_sameline(p, fallback, sizeof(fallback)))) {
						p = np;
						if (n->u.clip.anim < 0)
							n->u.clip.anim = resolve_anim(m, fallback);
					}
				} else if (!Str_ICmp(opt, "loop")) {
					n->u.clip.loop_mode = 1;
				} else if (!Str_ICmp(opt, "oneshot") || !Str_ICmp(opt, "clamp")) {
					n->u.clip.loop_mode = 0;
				} else if (!Str_ICmp(opt, "time")) {
					char v[32];
					if ((np = parse_sameline(p, v, sizeof(v)))) {
						p = np;
						n->u.clip.has_time = true;
						n->u.clip.fixed_time = (float)atof(v);
					}
				} else if (!Str_ICmp(opt, "rate")) {
					char v[32];
					if ((np = parse_sameline(p, v, sizeof(v)))) {
						p = np;
						n->u.clip.rate = (float)atof(v);
					}
				} else if (is_number(opt)) {
					/* backward compat: clip <id> <anim> <fixed_time> */
					n->u.clip.has_time = true;
					n->u.clip.fixed_time = (float)atof(opt);
				}
			}
			if (n->u.clip.anim < 0)
				Con_Printf("animgraph: %s: clip %s unknown anim %s\n", g->path, id, anim);
			if (!n->u.clip.has_time)
				any_dynamic = true;
		} else if (!Str_ICmp(tok, "blend")) {
			char id[32], na[32], nb[32];
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, na, sizeof(na))) ||
			    !(p = COM_Parse(p, nb, sizeof(nb))))
				break;
			if (g->numnodes >= AG_MAX_NODES)
				continue;
			ag_node_t *n = &g->nodes[g->numnodes++];
			Str_Copy(n->id, id, sizeof(n->id));
			n->type = AGN_BLEND;
			n->u.blend.a = find_node(g, na);
			n->u.blend.b = find_node(g, nb);
			p = parse_weight(g, p, &n->u.blend.w);
			if (n->u.blend.w.param >= 0)
				any_dynamic = true;
		} else if (!Str_ICmp(tok, "blend2d")) {
			char id[32], px[32], py[32], btok[64];
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, px, sizeof(px))) ||
			    !(p = COM_Parse(p, py, sizeof(py))) || !(p = COM_Parse(p, btok, sizeof(btok))) ||
			    strcmp(btok, "{"))
				break;
			if (g->numnodes >= AG_MAX_NODES)
				continue;
			ag_node_t *n = &g->nodes[g->numnodes++];
			Str_Copy(n->id, id, sizeof(n->id));
			n->type = AGN_BLEND2D;
			n->u.blend2d.param_x = intern_param(g, px);
			n->u.blend2d.param_y = intern_param(g, py);
			any_dynamic = true;
			while ((p = COM_Parse(p, btok, sizeof(btok))) && strcmp(btok, "}")) {
				if (!Str_ICmp(btok, "sample")) {
					char sx[32], sy[32], snode[32];
					if (!(p = COM_Parse(p, sx, sizeof(sx))) || !(p = COM_Parse(p, sy, sizeof(sy))) ||
					    !(p = COM_Parse(p, snode, sizeof(snode))))
						break;
					if (n->u.blend2d.numsamples < AG_MAX_SAMPLES) {
						ag_sample_t *s = &n->u.blend2d.samples[n->u.blend2d.numsamples++];
						s->x = (float)atof(sx);
						s->y = (float)atof(sy);
						s->node = find_node(g, snode);
					}
				}
			}
		} else if (!Str_ICmp(tok, "statemachine")) {
			char id[32], btok[64];
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, btok, sizeof(btok))) ||
			    strcmp(btok, "{"))
				break;
			if (g->numnodes >= AG_MAX_NODES)
				continue;
			ag_node_t *n = &g->nodes[g->numnodes++];
			Str_Copy(n->id, id, sizeof(n->id));
			n->type = AGN_STATEMACHINE;
			any_dynamic = true;
			while ((p = COM_Parse(p, btok, sizeof(btok))) && strcmp(btok, "}")) {
				if (!Str_ICmp(btok, "state")) {
					char sname[32], snode[32], opt[32];
					const char *np;
					if (!(p = COM_Parse(p, sname, sizeof(sname))) || !(p = COM_Parse(p, snode, sizeof(snode))))
						break;
					if (n->u.sm.numstates < AG_MAX_STATES) {
						ag_state_t *st = &n->u.sm.states[n->u.sm.numstates++];
						Str_Copy(st->name, sname, sizeof(st->name));
						st->node = find_node(g, snode);
						st->fade = 0.15f;
						while ((np = parse_sameline(p, opt, sizeof(opt)))) {
							p = np;
							if (!Str_ICmp(opt, "fade")) {
								char fv[32];
								if ((np = parse_sameline(p, fv, sizeof(fv)))) {
									p = np;
									st->fade = (float)atof(fv);
								}
							}
						}
					}
				} else if (!Str_ICmp(btok, "transition")) {
					char sfrom[32], sto[32], ct[64];
					const char *np;
					if (!(p = COM_Parse(p, sfrom, sizeof(sfrom))) || !(p = COM_Parse(p, sto, sizeof(sto))))
						break;
					if (n->u.sm.numtrans < AG_MAX_TRANS) {
						ag_trans_t *tr = &n->u.sm.trans[n->u.sm.numtrans];
						memset(tr, 0, sizeof(*tr));
						tr->from = !strcmp(sfrom, "*") ? -1 : find_state(n, sfrom);
						tr->to = find_state(n, sto);
						tr->fade = -1.0f;
						while ((np = parse_sameline(p, ct, sizeof(ct)))) {
							p = np;
							if (!strcmp(ct, "&&")) {
								continue;
							} else if (!Str_ICmp(ct, "fade")) {
								char fv[32];
								if ((np = parse_sameline(p, fv, sizeof(fv)))) {
									p = np;
									tr->fade = (float)atof(fv);
								}
							} else if (!Str_ICmp(ct, "done")) {
								if (tr->numconds < AG_MAX_CONDS) {
									tr->conds[tr->numconds++].op = AGC_DONE;
								}
							} else if (!Str_ICmp(ct, "trigger")) {
								char tname[32];
								if ((np = parse_sameline(p, tname, sizeof(tname)))) {
									p = np;
									if (tr->numconds < AG_MAX_CONDS) {
										ag_cond_t *c = &tr->conds[tr->numconds++];
										c->op = AGC_TRIGGER;
										c->index = intern_trigger(g, tname);
									}
								}
							} else {
								char opstr[16], valstr[32];
								ag_condop_t op;
								if ((np = parse_sameline(p, opstr, sizeof(opstr))) && parse_cond_op(opstr, &op)) {
									p = np;
									if ((np = parse_sameline(p, valstr, sizeof(valstr)))) {
										p = np;
										if (tr->numconds < AG_MAX_CONDS) {
											ag_cond_t *c = &tr->conds[tr->numconds++];
											c->op = op;
											c->index = intern_param(g, ct);
											c->value = (float)atof(valstr);
										}
									}
								}
							}
						}
						if (tr->to >= 0 && (tr->from >= 0 || !strcmp(sfrom, "*")))
							n->u.sm.numtrans++;
					}
				}
			}
		} else if (!Str_ICmp(tok, "layer")) {
			char id[32], base[32], ov[32], mk[32];
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, base, sizeof(base))) ||
			    !(p = COM_Parse(p, ov, sizeof(ov))) || !(p = COM_Parse(p, mk, sizeof(mk))))
				break;
			if (g->numnodes >= AG_MAX_NODES)
				continue;
			ag_node_t *n = &g->nodes[g->numnodes++];
			Str_Copy(n->id, id, sizeof(n->id));
			n->type = AGN_LAYER;
			n->u.layer.base = find_node(g, base);
			n->u.layer.overlay = find_node(g, ov);
			n->u.layer.mask = find_mask(g, mk);
			p = parse_weight(g, p, &n->u.layer.w);
			if (n->u.layer.w.param >= 0)
				any_dynamic = true;
		} else if (!Str_ICmp(tok, "additive")) {
			char id[32], base[32], add[32], ref[32], opt[32];
			const char *np;
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, base, sizeof(base))) ||
			    !(p = COM_Parse(p, add, sizeof(add))) || !(p = COM_Parse(p, ref, sizeof(ref))))
				break;
			if (g->numnodes >= AG_MAX_NODES)
				continue;
			ag_node_t *n = &g->nodes[g->numnodes++];
			Str_Copy(n->id, id, sizeof(n->id));
			n->type = AGN_ADDITIVE;
			n->u.additive.base = find_node(g, base);
			n->u.additive.add = find_node(g, add);
			n->u.additive.ref = find_node(g, ref);
			n->u.additive.mask = -1;
			p = parse_weight(g, p, &n->u.additive.w);
			if (n->u.additive.w.param >= 0)
				any_dynamic = true;
			while ((np = parse_sameline(p, opt, sizeof(opt)))) {
				p = np;
				if (!Str_ICmp(opt, "mask")) {
					char mk[32];
					if ((np = parse_sameline(p, mk, sizeof(mk)))) {
						p = np;
						n->u.additive.mask = find_mask(g, mk);
					}
				}
			}
		} else if (!Str_ICmp(tok, "action")) {
			char id[32], base[32], btok[64];
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, base, sizeof(base))) ||
			    !(p = COM_Parse(p, btok, sizeof(btok))) || strcmp(btok, "{"))
				break;
			if (g->numnodes >= AG_MAX_NODES)
				continue;
			ag_node_t *n = &g->nodes[g->numnodes++];
			Str_Copy(n->id, id, sizeof(n->id));
			n->type = AGN_ACTION;
			n->u.action.base = find_node(g, base);
			any_dynamic = true;
			while ((p = COM_Parse(p, btok, sizeof(btok))) && strcmp(btok, "}")) {
				if (!Str_ICmp(btok, "on")) {
					char tname[32], cname[32], opt[32];
					const char *np;
					if (!(p = COM_Parse(p, tname, sizeof(tname))) || !(p = COM_Parse(p, cname, sizeof(cname))))
						break;
					if (n->u.action.numrules < AG_MAX_ACTIONS) {
						ag_actrule_t *r = &n->u.action.rules[n->u.action.numrules++];
						r->trigger = intern_trigger(g, tname);
						r->clip = find_node(g, cname);
						r->mask = -1;
						r->refclip = -1;
						r->start = 0.0f;
						r->end = -1.0f;
						r->fadein = 0.06f;
						r->fadeout = 0.12f;
						r->rate = 1.0f;
						r->weight = 1.0f;
						while ((np = parse_sameline(p, opt, sizeof(opt)))) {
							p = np;
							if (!Str_ICmp(opt, "mask")) {
								char v[32];
								if ((np = parse_sameline(p, v, sizeof(v)))) {
									p = np;
									r->mask = find_mask(g, v);
								}
							} else if (!Str_ICmp(opt, "additive")) {
								char v[32];
								if ((np = parse_sameline(p, v, sizeof(v)))) {
									p = np;
									r->refclip = find_node(g, v);
								}
							} else if (!Str_ICmp(opt, "start")) {
								char v[32];
								if ((np = parse_sameline(p, v, sizeof(v)))) {
									p = np;
									r->start = (float)atof(v);
								}
							} else if (!Str_ICmp(opt, "end")) {
								char v[32];
								if ((np = parse_sameline(p, v, sizeof(v)))) {
									p = np;
									r->end = (float)atof(v);
								}
							} else if (!Str_ICmp(opt, "yaw")) {
								char v[32];
								if ((np = parse_sameline(p, v, sizeof(v)))) {
									p = np;
									r->yaw = (float)atof(v);
								}
							} else if (!Str_ICmp(opt, "fadein")) {
								char v[32];
								if ((np = parse_sameline(p, v, sizeof(v)))) {
									p = np;
									r->fadein = (float)atof(v);
								}
							} else if (!Str_ICmp(opt, "fadeout")) {
								char v[32];
								if ((np = parse_sameline(p, v, sizeof(v)))) {
									p = np;
									r->fadeout = (float)atof(v);
								}
							} else if (!Str_ICmp(opt, "rate")) {
								char v[32];
								if ((np = parse_sameline(p, v, sizeof(v)))) {
									p = np;
									r->rate = (float)atof(v);
								}
							} else if (!Str_ICmp(opt, "weight")) {
								char v[32];
								if ((np = parse_sameline(p, v, sizeof(v)))) {
									p = np;
									r->weight = (float)atof(v);
								}
							}
						}
					}
				}
			}
		} else if (!Str_ICmp(tok, "aimoffset")) {
			char id[32], base[32], pname[32], ax[32], ay[32], az[32], btok[64];
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, base, sizeof(base))) ||
			    !(p = COM_Parse(p, pname, sizeof(pname))) || !(p = COM_Parse(p, ax, sizeof(ax))) ||
			    !(p = COM_Parse(p, ay, sizeof(ay))) || !(p = COM_Parse(p, az, sizeof(az))) ||
			    !(p = COM_Parse(p, btok, sizeof(btok))) || strcmp(btok, "{"))
				break;
			if (g->numnodes >= AG_MAX_NODES)
				continue;
			ag_node_t *n = &g->nodes[g->numnodes++];
			Str_Copy(n->id, id, sizeof(n->id));
			n->type = AGN_AIMOFFSET;
			n->u.aim.base = find_node(g, base);
			n->u.aim.param = intern_param(g, pname);
			n->u.aim.axis[0] = (float)atof(ax);
			n->u.aim.axis[1] = (float)atof(ay);
			n->u.aim.axis[2] = (float)atof(az);
			any_dynamic = true;
			while ((p = COM_Parse(p, btok, sizeof(btok))) && strcmp(btok, "}")) {
				if (!Str_ICmp(btok, "bone")) {
					char jname[64], deg[32];
					if (!(p = COM_Parse(p, jname, sizeof(jname))) || !(p = COM_Parse(p, deg, sizeof(deg))))
						break;
					int j = Skel_FindJoint(m, jname);
					if (j >= 0 && n->u.aim.numbones < AG_MAX_AIMBONES) {
						n->u.aim.bones[n->u.aim.numbones].joint = j;
						n->u.aim.bones[n->u.aim.numbones].deg = (float)atof(deg);
						n->u.aim.numbones++;
					}
				}
			}
		} else if (!Str_ICmp(tok, "output")) {
			if (!(p = COM_Parse(p, outname, sizeof(outname))))
				break;
		} else {
			Con_Printf("animgraph: %s: unknown directive %s\n", g->path, tok);
			break;
		}
	}

	if (outname[0])
		g->output = find_node(g, outname);
	else if (g->numnodes > 0)
		g->output = g->numnodes - 1;
	if (g->output < 0) {
		Con_Printf("animgraph: %s: no valid output node (%s)\n", g->path, outname);
		AnimGraph_Free(g);
		return NULL;
	}
	g->is_static = !any_dynamic;
	return g;
}

void AnimGraph_Free(animgraph_t *g)
{
	if (!g)
		return;
	for (int i = 0; i < g->nummasks; i++)
		Mem_Free(g->masks[i].bones);
	Mem_Free(g);
}

animgraph_t *AnimGraph_Load(const skelmodel_t *m)
{
	char path[160];
	const char *dot, *slash;
	char *text;
	animgraph_t *g;
	ag_cache_t *c;
	if (!m || !m->name[0])
		return NULL;
	for (c = ag_cache; c; c = c->next)
		if (c->model == m)
			return c->graph;
	dot = strrchr(m->name, '.');
	slash = strrchr(m->name, '/');
	if (dot && (!slash || dot > slash))
		snprintf(path, sizeof(path), "%.*s.animgraph", (int)(dot - m->name), m->name);
	else
		snprintf(path, sizeof(path), "%s.animgraph", m->name);
	text = FS_LoadFile(path, NULL);
	g = text ? AnimGraph_Parse(m, path, text) : NULL;
	Mem_Free(text);
	if (g)
		Con_DPrintf("animgraph: loaded %s (%d nodes, %d params, %d triggers)\n", path, g->numnodes, g->numparams,
		            g->numtriggers);
	c = Mem_Alloc(sizeof(*c));
	c->model = m;
	c->graph = g;
	c->next = ag_cache;
	ag_cache = c;
	return g;
}

void AnimGraph_FreeAll(void)
{
	while (ag_cache) {
		ag_cache_t *next = ag_cache->next;
		AnimGraph_Free(ag_cache->graph);
		Mem_Free(ag_cache);
		ag_cache = next;
	}
}

bool AnimGraph_IsStatic(const animgraph_t *g) { return g ? g->is_static : true; }

/* --- runtime instances ------------------------------------------------------- */

animgraph_inst_t *AnimGraph_CreateInst(const animgraph_t *g)
{
	animgraph_inst_t *inst;
	bool has_sm = false, has_act = false;
	if (!g)
		return NULL;
	inst = Mem_Alloc(sizeof(*inst));
	inst->graph = g;
	for (int i = 0; i < g->numnodes; i++) {
		if (g->nodes[i].type == AGN_STATEMACHINE)
			has_sm = true;
		else if (g->nodes[i].type == AGN_ACTION)
			has_act = true;
	}
	if (has_sm)
		inst->sm_state = Mem_Alloc(sizeof(ag_smstate_t) * (size_t)g->numnodes);
	if (has_act) {
		inst->act_state = Mem_Alloc(sizeof(ag_actstate_t) * (size_t)g->numnodes);
		for (int i = 0; i < g->numnodes; i++)
			inst->act_state[i].active_rule = -1;
	}
	return inst;
}

void AnimGraph_FreeInst(animgraph_inst_t *inst)
{
	if (!inst)
		return;
	if (inst->sm_state) {
		for (int i = 0; i < inst->graph->numnodes; i++)
			Mem_Free(inst->sm_state[i].snap);
		Mem_Free(inst->sm_state);
	}
	Mem_Free(inst->act_state);
	Mem_Free(inst);
}

void AnimGraph_SetParam(animgraph_inst_t *inst, const char *name, float value)
{
	const animgraph_t *g;
	if (!inst || !name)
		return;
	g = inst->graph;
	for (int i = 0; i < g->numparams; i++)
		if (!Str_ICmp(g->params[i], name)) {
			inst->params[i] = value;
			return;
		}
}

float AnimGraph_GetParam(const animgraph_inst_t *inst, const char *name)
{
	const animgraph_t *g;
	if (!inst || !name)
		return 0;
	g = inst->graph;
	for (int i = 0; i < g->numparams; i++)
		if (!Str_ICmp(g->params[i], name))
			return inst->params[i];
	return 0;
}

void AnimGraph_Trigger(animgraph_inst_t *inst, const char *name)
{
	const animgraph_t *g;
	if (!inst || !name)
		return;
	g = inst->graph;
	for (int i = 0; i < g->numtriggers; i++)
		if (!Str_ICmp(g->triggers[i], name)) {
			inst->triggers |= 1u << i;
			return;
		}
}

/* --- evaluation helpers ------------------------------------------------------ */

static float eval_weight(const animgraph_inst_t *inst, const ag_weight_t *w)
{
	float v = w->param >= 0 ? inst->params[w->param] : w->value;
	if (w->param >= 0 && fabsf(w->maxv - w->minv) > 1e-6f)
		v = (v - w->minv) / (w->maxv - w->minv);
	if (v < 0.0f)
		v = 0.0f;
	if (v > 1.0f)
		v = 1.0f;
	return v;
}

static float smoothstep(float x)
{
	if (x <= 0.0f)
		return 0.0f;
	if (x >= 1.0f)
		return 1.0f;
	return x * x * (3.0f - 2.0f * x);
}

static float clip_duration(const animgraph_t *g, int node_idx)
{
	if (node_idx < 0 || node_idx >= g->numnodes)
		return 0;
	const ag_node_t *n = &g->nodes[node_idx];
	if (n->type != AGN_CLIP)
		return 0;
	return Skel_AnimDuration(g->model, n->u.clip.anim);
}

static bool clip_loops(const animgraph_t *g, const ag_node_t *n)
{
	if (n->u.clip.loop_mode == 1)
		return true;
	if (n->u.clip.loop_mode == 0)
		return false;
	if (n->u.clip.anim >= 0 && n->u.clip.anim < g->model->numanims)
		return g->model->anims[n->u.clip.anim].loop;
	return false;
}

/* K-nearest (up to 3) smooth kernel weights for a 2D blendspace. */
static void blend2d_weights(const ag_node_t *n, float px, float py, int out_idx[3], float out_w[3], int *out_k)
{
	int ns = n->u.blend2d.numsamples;
	float dist[AG_MAX_SAMPLES];
	int order[AG_MAX_SAMPLES];
	*out_k = 0;
	if (ns <= 0)
		return;
	for (int i = 0; i < ns; i++) {
		float dx = px - n->u.blend2d.samples[i].x;
		float dy = py - n->u.blend2d.samples[i].y;
		dist[i] = sqrtf(dx * dx + dy * dy);
		order[i] = i;
	}
	/* partial selection sort for the nearest 3 samples */
	int need = BW_MIN(ns, 3);
	for (int i = 0; i < need; i++) {
		int best = i;
		for (int j = i + 1; j < ns; j++)
			if (dist[order[j]] < dist[order[best]])
				best = j;
		int tmp = order[i];
		order[i] = order[best];
		order[best] = tmp;
	}
	if (dist[order[0]] < 1e-4f || ns == 1) {
		out_idx[0] = order[0];
		out_w[0] = 1.0f;
		*out_k = 1;
		return;
	}
	if (ns == 2) {
		float d0 = dist[order[0]], d1 = dist[order[1]];
		float s = d0 + d1;
		out_idx[0] = order[0];
		out_idx[1] = order[1];
		out_w[0] = d1 / s;
		out_w[1] = d0 / s;
		*out_k = 2;
		return;
	}
	/* 3+ samples: smooth cutoff at the 3rd-nearest sample (or inverse-dist^2 if all tied) */
	float d0 = dist[order[0]], d2 = dist[order[2]];
	if (d2 - d0 < 1e-4f) {
		out_idx[0] = order[0];
		out_w[0] = 1.0f;
		*out_k = 1;
		return;
	}
	/* Include a 4th sample distance as cutoff if available so the 3rd gets smooth non-zero weight */
	float cutoff = d2;
	if (ns > 3) {
		int fourth = order[3];
		for (int j = 4; j < ns; j++)
			if (dist[order[j]] < dist[fourth])
				fourth = order[j];
		if (dist[fourth] > d2 + 1e-4f)
			cutoff = dist[fourth];
	}
	float w[3], sum = 0;
	for (int i = 0; i < 3; i++) {
		float u = 1.0f - dist[order[i]] / cutoff;
		w[i] = u > 0.0f ? u * u : 0.0f;
		sum += w[i];
	}
	if (sum < 1e-6f) {
		out_idx[0] = order[0];
		out_w[0] = 1.0f;
		*out_k = 1;
		return;
	}
	for (int i = 0; i < 3; i++) {
		if (w[i] > 1e-5f) {
			out_idx[*out_k] = order[i];
			out_w[*out_k] = w[i] / sum;
			(*out_k)++;
		}
	}
}

static void eval_node_trs(animgraph_inst_t *inst, int node_idx, int depth, trs_t *out);

/* Scratch pool for recursive TRS evaluation (one buffer per recursion level). */
static trs_t *scratch_trs(int level, int njoints)
{
	static trs_t *pool[AG_MAX_DEPTH * 2];
	static int cap[AG_MAX_DEPTH * 2];
	if (level < 0 || level >= AG_MAX_DEPTH * 2)
		return NULL;
	if (njoints > cap[level]) {
		cap[level] = njoints;
		pool[level] = Mem_Realloc(pool[level], sizeof(trs_t) * (size_t)njoints);
	}
	return pool[level];
}

static void reset_node_clips(animgraph_inst_t *inst, int node_idx, int depth)
{
	const animgraph_t *g = inst->graph;
	if (node_idx < 0 || node_idx >= g->numnodes || depth >= AG_MAX_DEPTH)
		return;
	const ag_node_t *n = &g->nodes[node_idx];
	switch (n->type) {
	case AGN_CLIP:
		if (!n->u.clip.has_time && !clip_loops(g, n))
			inst->clip_time[node_idx] = 0.0f;
		break;
	case AGN_BLEND:
		reset_node_clips(inst, n->u.blend.a, depth + 1);
		reset_node_clips(inst, n->u.blend.b, depth + 1);
		break;
	case AGN_LAYER:
		reset_node_clips(inst, n->u.layer.base, depth + 1);
		reset_node_clips(inst, n->u.layer.overlay, depth + 1);
		break;
	case AGN_ADDITIVE:
		reset_node_clips(inst, n->u.additive.base, depth + 1);
		reset_node_clips(inst, n->u.additive.add, depth + 1);
		break;
	default:
		break;
	}
}

static bool node_is_done(const animgraph_inst_t *inst, int node_idx, float state_time)
{
	const animgraph_t *g = inst->graph;
	if (node_idx < 0 || node_idx >= g->numnodes)
		return true;
	const ag_node_t *n = &g->nodes[node_idx];
	if (n->type == AGN_CLIP) {
		float dur = clip_duration(g, node_idx);
		float rate = fabsf(n->u.clip.rate) > 1e-4f ? fabsf(n->u.clip.rate) : 1.0f;
		if (dur <= 0)
			return true;
		return inst->clip_time[node_idx] >= dur - 0.01f * rate;
	}
	return state_time >= 0.25f;
}

static bool eval_trans_conds(const animgraph_inst_t *inst, const ag_trans_t *tr, int cur_node, float state_time)
{
	if (tr->numconds == 0)
		return false;
	for (int i = 0; i < tr->numconds; i++) {
		const ag_cond_t *c = &tr->conds[i];
		float pv = (c->index >= 0 && c->index < AG_MAX_PARAMS) ? inst->params[c->index] : 0.0f;
		switch (c->op) {
		case AGC_GT: if (!(pv > c->value)) return false; break;
		case AGC_GE: if (!(pv >= c->value)) return false; break;
		case AGC_LT: if (!(pv < c->value)) return false; break;
		case AGC_LE: if (!(pv <= c->value)) return false; break;
		case AGC_EQ: if (!(fabsf(pv - c->value) < 1e-4f)) return false; break;
		case AGC_NE: if (!(fabsf(pv - c->value) >= 1e-4f)) return false; break;
		case AGC_TRIGGER:
			if (c->index < 0 || c->index >= AG_MAX_TRIGGERS || !(inst->triggers & (1u << c->index)))
				return false;
			break;
		case AGC_DONE:
			if (!node_is_done(inst, cur_node, state_time))
				return false;
			break;
		}
	}
	return true;
}

void AnimGraph_Update(animgraph_inst_t *inst, float dt)
{
	const animgraph_t *g;
	if (!inst || !inst->graph)
		return;
	g = inst->graph;
	if (dt < 0.0f)
		dt = 0.0f;
	if (dt > 0.25f)
		dt = 0.25f;

	/* 1. Advance clip timers */
	for (int i = 0; i < g->numnodes; i++) {
		const ag_node_t *n = &g->nodes[i];
		if (n->type == AGN_CLIP && !n->u.clip.has_time) {
			float dur = clip_duration(g, i);
			inst->clip_time[i] += dt * n->u.clip.rate;
			if (dur > 0.0f) {
				if (clip_loops(g, n)) {
					inst->clip_time[i] = fmodf(inst->clip_time[i], dur);
					if (inst->clip_time[i] < 0.0f)
						inst->clip_time[i] += dur;
				} else {
					if (inst->clip_time[i] > dur)
						inst->clip_time[i] = dur;
					if (inst->clip_time[i] < 0.0f)
						inst->clip_time[i] = 0.0f;
				}
			}
		} else if (n->type == AGN_BLEND2D) {
			float px = n->u.blend2d.param_x >= 0 ? inst->params[n->u.blend2d.param_x] : 0;
			float py = n->u.blend2d.param_y >= 0 ? inst->params[n->u.blend2d.param_y] : 0;
			int idx[3], k;
			float w[3], avg_dur = 0;
			blend2d_weights(n, px, py, idx, w, &k);
			for (int s = 0; s < k; s++) {
				int sn = n->u.blend2d.samples[idx[s]].node;
				float d = clip_duration(g, sn);
				float rate = (sn >= 0 && g->nodes[sn].type == AGN_CLIP && g->nodes[sn].u.clip.rate > 0)
				                 ? g->nodes[sn].u.clip.rate
				                 : 1.0f;
				avg_dur += w[s] * (d > 0 ? d / rate : 1.0f);
			}
			if (avg_dur > 1e-4f) {
				inst->b2d_phase[i] = fmodf(inst->b2d_phase[i] + dt / avg_dur, 1.0f);
				if (inst->b2d_phase[i] < 0.0f)
					inst->b2d_phase[i] += 1.0f;
			}
		}
	}

	/* 2. Update state machines and evaluate transitions */
	if (inst->sm_state) {
		for (int i = 0; i < g->numnodes; i++) {
			const ag_node_t *n = &g->nodes[i];
			if (n->type != AGN_STATEMACHINE || n->u.sm.numstates == 0)
				continue;
			ag_smstate_t *st = &inst->sm_state[i];
			st->state_time += dt;
			if (st->fade_dur > 0.0f) {
				st->fade_time += dt;
				if (st->fade_time >= st->fade_dur) {
					st->fade_dur = 0.0f;
					st->fade_time = 0.0f;
					st->has_snap = false;
				}
			}
			int cur_node = n->u.sm.states[st->cur].node;
			for (int t = 0; t < n->u.sm.numtrans; t++) {
				const ag_trans_t *tr = &n->u.sm.trans[t];
				if (tr->from >= 0 && tr->from != st->cur)
					continue;
				if (tr->from < 0 && tr->to == st->cur)
					continue;
				if (!eval_trans_conds(inst, tr, cur_node, st->state_time))
					continue;
				float fade = tr->fade >= 0.0f ? tr->fade : n->u.sm.states[tr->to].fade;
				if (fade > 0.0f && st->fade_dur > 0.0f) {
					/* mid-crossfade re-transition: snapshot blended pose so there is no pop */
					if (!st->snap)
						st->snap = Mem_Alloc(sizeof(trs_t) * (size_t)BW_MAX(1, g->model->numjoints));
					eval_node_trs(inst, i, 0, st->snap);
					st->has_snap = true;
				} else {
					st->has_snap = false;
				}
				st->prev = st->cur;
				st->cur = tr->to;
				st->state_time = 0.0f;
				st->fade_time = 0.0f;
				st->fade_dur = fade;
				reset_node_clips(inst, n->u.sm.states[st->cur].node, 0);
				break;
			}
		}
	}

	/* 3. Update triggered action layers */
	if (inst->act_state) {
		for (int i = 0; i < g->numnodes; i++) {
			const ag_node_t *n = &g->nodes[i];
			if (n->type != AGN_ACTION)
				continue;
			ag_actstate_t *as = &inst->act_state[i];
			for (int r = 0; r < n->u.action.numrules; r++) {
				const ag_actrule_t *rl = &n->u.action.rules[r];
				if (rl->trigger >= 0 && rl->trigger < AG_MAX_TRIGGERS && (inst->triggers & (1u << rl->trigger))) {
					float dur = clip_duration(g, rl->clip);
					float start = rl->start > 0.0f ? rl->start : 0.0f;
					float end = (rl->end > 0.0f && (dur <= 0.0f || rl->end < dur)) ? rl->end : dur;
					float span = end - start;
					float rate = rl->rate > 1e-4f ? rl->rate : 1.0f;
					as->active_rule = r;
					as->time = 0.0f;
					as->duration = span > 0.02f ? span / rate : 0.25f;
					break;
				}
			}
			if (as->active_rule >= 0) {
				as->time += dt;
				if (as->time >= as->duration) {
					as->active_rule = -1;
					as->time = 0.0f;
				}
			}
		}
	}

	/* Triggers are one-shot per update step */
	inst->triggers = 0;
}

static void eval_node_trs(animgraph_inst_t *inst, int node_idx, int depth, trs_t *out)
{
	const animgraph_t *g = inst->graph;
	const skelmodel_t *m = g->model;
	int nj = m->numjoints;
	if (node_idx < 0 || node_idx >= g->numnodes || depth >= AG_MAX_DEPTH) {
		Skel_SampleTRS(m, -1, 0, -1, out);
		return;
	}
	const ag_node_t *n = &g->nodes[node_idx];
	switch (n->type) {
	case AGN_CLIP: {
		float t = n->u.clip.has_time ? n->u.clip.fixed_time : inst->clip_time[node_idx];
		int anim = n->u.clip.anim;
		if (n->u.clip.time_param >= 0)
			t = inst->params[n->u.clip.time_param];
		if (n->u.clip.anim_param >= 0) {
			anim = (int)inst->params[n->u.clip.anim_param];
			if (anim < 0 || anim >= m->numanims)
				anim = n->u.clip.anim;
		}
		Skel_SampleTRS(m, anim, t, n->u.clip.loop_mode, out);
		break;
	}
	case AGN_BLEND: {
		float w = eval_weight(inst, &n->u.blend.w);
		if (w <= 0.0f) {
			eval_node_trs(inst, n->u.blend.a, depth + 1, out);
		} else if (w >= 1.0f) {
			eval_node_trs(inst, n->u.blend.b, depth + 1, out);
		} else {
			trs_t *tmp = scratch_trs(depth * 2, nj);
			eval_node_trs(inst, n->u.blend.a, depth + 1, out);
			eval_node_trs(inst, n->u.blend.b, depth + 1, tmp);
			Skel_BlendTRS(nj, out, tmp, w);
		}
		break;
	}
	case AGN_BLEND2D: {
		float px = n->u.blend2d.param_x >= 0 ? inst->params[n->u.blend2d.param_x] : 0;
		float py = n->u.blend2d.param_y >= 0 ? inst->params[n->u.blend2d.param_y] : 0;
		int idx[3], k;
		float w[3];
		blend2d_weights(n, px, py, idx, w, &k);
		if (k <= 0) {
			Skel_SampleTRS(m, -1, 0, -1, out);
			break;
		}
		float acc_w = 0;
		trs_t *tmp = scratch_trs(depth * 2, nj);
		for (int s = 0; s < k; s++) {
			int sn = n->u.blend2d.samples[idx[s]].node;
			trs_t *dst = (s == 0) ? out : tmp;
			if (sn >= 0 && sn < g->numnodes && g->nodes[sn].type == AGN_CLIP) {
				float dur = clip_duration(g, sn);
				float t = inst->b2d_phase[node_idx] * dur;
				Skel_SampleTRS(m, g->nodes[sn].u.clip.anim, t, 1, dst);
			} else {
				eval_node_trs(inst, sn, depth + 1, dst);
			}
			if (s == 0) {
				acc_w = w[0];
			} else {
				acc_w += w[s];
				Skel_BlendTRS(nj, out, tmp, w[s] / acc_w);
			}
		}
		break;
	}
	case AGN_STATEMACHINE: {
		if (!inst->sm_state || n->u.sm.numstates == 0) {
			Skel_SampleTRS(m, -1, 0, -1, out);
			break;
		}
		const ag_smstate_t *st = &inst->sm_state[node_idx];
		int cur_node = n->u.sm.states[st->cur].node;
		if (st->fade_dur > 0.0f && st->fade_time < st->fade_dur) {
			float alpha = smoothstep(st->fade_time / st->fade_dur);
			trs_t *tmp = scratch_trs(depth * 2, nj);
			if (st->has_snap && st->snap)
				memcpy(out, st->snap, sizeof(trs_t) * (size_t)nj);
			else
				eval_node_trs(inst, n->u.sm.states[st->prev].node, depth + 1, out);
			eval_node_trs(inst, cur_node, depth + 1, tmp);
			Skel_BlendTRS(nj, out, tmp, alpha);
		} else {
			eval_node_trs(inst, cur_node, depth + 1, out);
		}
		break;
	}
	case AGN_LAYER: {
		float w = eval_weight(inst, &n->u.layer.w);
		eval_node_trs(inst, n->u.layer.base, depth + 1, out);
		if (w > 0.0f) {
			const uint8_t *mask = (n->u.layer.mask >= 0 && n->u.layer.mask < g->nummasks)
			                          ? g->masks[n->u.layer.mask].bones
			                          : NULL;
			trs_t *tmp = scratch_trs(depth * 2, nj);
			eval_node_trs(inst, n->u.layer.overlay, depth + 1, tmp);
			Skel_BlendTRSMask(nj, out, tmp, w, mask);
		}
		break;
	}
	case AGN_ADDITIVE: {
		float w = eval_weight(inst, &n->u.additive.w);
		eval_node_trs(inst, n->u.additive.base, depth + 1, out);
		if (w > 0.0f) {
			const uint8_t *mask = (n->u.additive.mask >= 0 && n->u.additive.mask < g->nummasks)
			                          ? g->masks[n->u.additive.mask].bones
			                          : NULL;
			trs_t *add = scratch_trs(depth * 2, nj);
			trs_t *ref = scratch_trs(depth * 2 + 1, nj);
			eval_node_trs(inst, n->u.additive.add, depth + 1, add);
			eval_node_trs(inst, n->u.additive.ref, depth + 1, ref);
			Skel_AddDeltaTRS(nj, out, add, ref, w, mask);
		}
		break;
	}
	case AGN_ACTION: {
		eval_node_trs(inst, n->u.action.base, depth + 1, out);
		if (!inst->act_state)
			break;
		const ag_actstate_t *as = &inst->act_state[node_idx];
		if (as->active_rule < 0 || as->active_rule >= n->u.action.numrules)
			break;
		const ag_actrule_t *rl = &n->u.action.rules[as->active_rule];
		float alpha = 1.0f;
		if (rl->fadein > 0.0f && as->time < rl->fadein)
			alpha = smoothstep(as->time / rl->fadein);
		float rem = as->duration - as->time;
		if (rl->fadeout > 0.0f && rem < rl->fadeout)
			alpha = BW_MIN(alpha, smoothstep(rem / rl->fadeout));
		alpha *= rl->weight;
		if (alpha <= 0.0f)
			break;
		const uint8_t *mask = (rl->mask >= 0 && rl->mask < g->nummasks) ? g->masks[rl->mask].bones : NULL;
		trs_t *pose = scratch_trs(depth * 2, nj);
		if (rl->clip >= 0 && rl->clip < g->numnodes && g->nodes[rl->clip].type == AGN_CLIP) {
			float rate = rl->rate > 1e-4f ? rl->rate : 1.0f;
			float start = rl->start > 0.0f ? rl->start : 0.0f;
			Skel_SampleTRS(m, g->nodes[rl->clip].u.clip.anim, start + as->time * rate, 0, pose);
		} else {
			eval_node_trs(inst, rl->clip, depth + 1, pose);
		}
		if (fabsf(rl->yaw) > 1e-4f) {
			float rad = rl->yaw * (3.14159265358979323846f / 180.0f);
			float c = cosf(rad), s = sinf(rad);
			float cz = cosf(rad * 0.5f), sz = sinf(rad * 0.5f);
			for (int i = 0; i < nj; i++) {
				if (m->joints[i].parent >= 0)
					continue;
				float tx = pose[i][0], ty = pose[i][1];
				pose[i][0] = c * tx - s * ty;
				pose[i][1] = s * tx + c * ty;
				float qx = pose[i][3], qy = pose[i][4], qz = pose[i][5], qw = pose[i][6];
				pose[i][3] = cz * qx - sz * qy;
				pose[i][4] = cz * qy + sz * qx;
				pose[i][5] = cz * qz + sz * qw;
				pose[i][6] = cz * qw - sz * qz;
			}
		}
		if (rl->refclip >= 0 && rl->refclip < g->numnodes && g->nodes[rl->refclip].type == AGN_CLIP) {
			trs_t *ref = scratch_trs(depth * 2 + 1, nj);
			Skel_SampleTRS(m, g->nodes[rl->refclip].u.clip.anim, 0.0f, 0, ref);
			Skel_AddDeltaTRS(nj, out, pose, ref, alpha, mask);
		} else {
			Skel_BlendTRSMask(nj, out, pose, alpha, mask);
		}
		break;
	}
	case AGN_AIMOFFSET: {
		eval_node_trs(inst, n->u.aim.base, depth + 1, out);
		float pv = n->u.aim.param >= 0 ? inst->params[n->u.aim.param] : 0.0f;
		if (pv < -1.0f)
			pv = -1.0f;
		if (pv > 1.0f)
			pv = 1.0f;
		if (fabsf(pv) > 1e-5f && n->u.aim.numbones > 0) {
			int joints[AG_MAX_AIMBONES];
			float rads[AG_MAX_AIMBONES];
			for (int i = 0; i < n->u.aim.numbones; i++) {
				joints[i] = n->u.aim.bones[i].joint;
				rads[i] = pv * n->u.aim.bones[i].deg * (3.14159265358979323846f / 180.0f);
			}
			Skel_ApplyModelSpaceRotationsTRS(m, out, n->u.aim.axis, joints, rads, n->u.aim.numbones);
		}
		break;
	}
	}
}

void AnimGraph_EvalTRS(animgraph_inst_t *inst, trs_t *out_trs)
{
	if (!inst || !inst->graph || !out_trs)
		return;
	eval_node_trs(inst, inst->graph->output, 0, out_trs);
}

void AnimGraph_Eval(animgraph_inst_t *inst, bonemat_t *out_rel)
{
	static trs_t *buf;
	static int cap;
	int nj;
	if (!inst || !inst->graph || !out_rel)
		return;
	nj = inst->graph->model->numjoints;
	if (nj > cap) {
		cap = nj;
		buf = Mem_Realloc(buf, sizeof(trs_t) * (size_t)nj);
	}
	eval_node_trs(inst, inst->graph->output, 0, buf);
	Skel_TRSToRel(nj, buf, out_rel);
}

void AnimGraph_Status(const animgraph_inst_t *inst, char *buf, size_t size)
{
	const animgraph_t *g;
	if (!buf || !size)
		return;
	buf[0] = 0;
	if (!inst || !inst->graph)
		return;
	g = inst->graph;
	/* Report the first state machine's state if present, else the output node */
	if (inst->sm_state) {
		for (int i = 0; i < g->numnodes; i++) {
			if (g->nodes[i].type == AGN_STATEMACHINE && g->nodes[i].u.sm.numstates > 0) {
				const ag_smstate_t *st = &inst->sm_state[i];
				if (st->fade_dur > 0.0f)
					snprintf(buf, size, "animgraph %s  state %s->%s (%.0f%%)", g->nodes[g->output].id,
					         g->nodes[i].u.sm.states[st->prev].name, g->nodes[i].u.sm.states[st->cur].name,
					         (st->fade_time / st->fade_dur) * 100.0f);
				else
					snprintf(buf, size, "animgraph %s  state %s", g->nodes[g->output].id,
					         g->nodes[i].u.sm.states[st->cur].name);
				return;
			}
		}
	}
	snprintf(buf, size, "animgraph %s (%d nodes)", g->nodes[g->output].id, g->numnodes);
}
