/* Bulwark engine - animgraph parser self-tests. ISC licence, see LICENSE.
 * usage: animgraphtest */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../../src/common/common.h"
#include "../../src/common/skel.h"
#include "../../src/common/animgraph.h"

static int checks, failures;

#define CHECK(cond)                                                              \
	do {                                                                         \
		checks++;                                                                \
		if (!(cond)) {                                                           \
			failures++;                                                          \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);               \
		}                                                                        \
	} while (0)

/* One joint, two one-frame clips: "idle" sits at x=1, "walk" at x=2;
 * "move" has two frames at 10 fps, x=3 then x=5. */
static skeljoint_t joints[1] = {{"root", -1}};
static float base[10] = {0, 0, 0, 0, 0, 0, 1, 1, 1, 1};
static float frames[40] = {
	1, 0, 0, 0, 0, 0, 1, 1, 1, 1,
	2, 0, 0, 0, 0, 0, 1, 1, 1, 1,
	3, 0, 0, 0, 0, 0, 1, 1, 1, 1,
	5, 0, 0, 0, 0, 0, 1, 1, 1, 1,
};
static framegroup_t anims[3] = {
	{0, 1, 10, true, "idle"},
	{1, 1, 10, true, "walk"},
	{2, 2, 10, false, "move"},
};

static void init_model(skelmodel_t *m)
{
	memset(m, 0, sizeof(*m));
	Str_Copy(m->name, "animgraphtest", sizeof(m->name));
	m->numjoints = 1;
	m->joints = joints;
	m->base = base;
	m->numframes = 4;
	m->frames = frames;
	m->anims = anims;
	m->numanims = 3;
}

/* Parses a one-clip graph, sets params "a" and "t", and returns the root x
 * translation it poses, or -1. */
static float pose_x_params(const skelmodel_t *m, const char *clipline, float a, float t)
{
	char text[256];
	animgraph_t *g;
	animgraph_inst_t *inst;
	trs_t out[1];

	snprintf(text, sizeof(text), "animgraph {\n%s\noutput c\n}\n", clipline);
	if (!(g = AnimGraph_Parse(m, "animgraphtest", text)))
		return -1;
	if (!(inst = AnimGraph_CreateInst(g))) {
		AnimGraph_Free(g);
		return -1;
	}
	AnimGraph_SetParam(inst, "a", a);
	AnimGraph_SetParam(inst, "t", t);
	AnimGraph_Update(inst, 0);
	AnimGraph_EvalTRS(inst, out);
	AnimGraph_FreeInst(inst);
	AnimGraph_Free(g);
	return out[0][0];
}

static float pose_x(const skelmodel_t *m, const char *clipline)
{
	return pose_x_params(m, clipline, 0, 0);
}

int main(void)
{
	skelmodel_t m;
	init_model(&m);

	/* plain clips still resolve by name */
	CHECK(pose_x(&m, "clip c idle") == 1);
	CHECK(pose_x(&m, "clip c walk") == 2);
	/* fallback is ignored when the primary anim exists */
	CHECK(pose_x(&m, "clip c idle fallback walk") == 1);
	/* fallback is used when the primary anim is missing */
	CHECK(pose_x(&m, "clip c no_such_anim fallback walk") == 2);
	/* other options still parse after a fallback */
	CHECK(pose_x(&m, "clip c no_such_anim fallback walk loop rate 2") == 2);
	CHECK(pose_x(&m, "clip c no_such_anim loop fallback idle") == 1);
	/* a numeric fallback index works like a numeric primary */
	CHECK(pose_x(&m, "clip c no_such_anim fallback 1") == 2);

	/* animparam picks the clip by framegroup index; out of range keeps the named one */
	CHECK(pose_x_params(&m, "clip c idle animparam a", 1, 0) == 2);
	CHECK(pose_x_params(&m, "clip c idle animparam a", -1, 0) == 1);
	CHECK(pose_x_params(&m, "clip c idle animparam a", 9, 0) == 1);
	/* timeparam samples at the given time instead of the clip's own clock */
	CHECK(fabsf(pose_x_params(&m, "clip c move oneshot timeparam t", 0, 0.05f) - 4) < 1e-4f);
	/* both together: a game-clocked clip of the game's choosing */
	CHECK(fabsf(pose_x_params(&m, "clip c idle oneshot animparam a timeparam t", 2, 0.1f) - 5) < 1e-4f);
	/* a fixed time with animparam: frame 0 of the chosen clip (additive reference) */
	CHECK(pose_x_params(&m, "clip c idle animparam a time 0", 2, 0.1f) == 3);

	printf("animgraph: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
