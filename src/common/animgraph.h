/* Bulwark engine - data-driven skeletal animation graph (<model>.animgraph).
 * Shared between gameplay entities (via skeleton objects) and the model viewer.
 * Evaluates clips, 1D/2D phase-synced blends, crossfading state machines,
 * bone-masked layers, triggered one-shot/additive actions, and procedural bone
 * offsets in TRS space before converting to relative bone matrices.
 * ISC licence, see LICENSE. */
#ifndef BW_ANIMGRAPH_H
#define BW_ANIMGRAPH_H

#include "skel.h"

typedef struct animgraph_s animgraph_t;
typedef struct animgraph_inst_s animgraph_inst_t;

/* Loads "<model_no_ext>.animgraph" for m, cached per skelmodel_t.
 * Returns NULL if no graph file exists or it fails to parse. */
animgraph_t *AnimGraph_Load(const skelmodel_t *m);
/* Parses a graph directly from text (for unit tests). Caller frees with AnimGraph_Free. */
animgraph_t *AnimGraph_Parse(const skelmodel_t *m, const char *path, const char *text);
void AnimGraph_Free(animgraph_t *g);
void AnimGraph_FreeAll(void);

/* True if the graph has only static-time poses (no advancing clips/states). */
bool AnimGraph_IsStatic(const animgraph_t *g);

/* Per-entity runtime instance. */
animgraph_inst_t *AnimGraph_CreateInst(const animgraph_t *g);
void AnimGraph_FreeInst(animgraph_inst_t *inst);

void AnimGraph_SetParam(animgraph_inst_t *inst, const char *name, float value);
float AnimGraph_GetParam(const animgraph_inst_t *inst, const char *name);
void AnimGraph_Trigger(animgraph_inst_t *inst, const char *name);

/* Advances state machines, crossfades, action layers, and clip timers by dt. */
void AnimGraph_Update(animgraph_inst_t *inst, float dt);

/* Evaluates the output node into relative bone matrices (out_rel[m->numjoints]). */
void AnimGraph_Eval(animgraph_inst_t *inst, bonemat_t *out_rel);
/* Evaluates the output node into TRS poses (out_trs[m->numjoints]). */
void AnimGraph_EvalTRS(animgraph_inst_t *inst, trs_t *out_trs);

/* Short human-readable status (active state, action, blend) for HUD/modelviewer. */
void AnimGraph_Status(const animgraph_inst_t *inst, char *buf, size_t size);

#endif
