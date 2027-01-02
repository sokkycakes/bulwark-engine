/* Bullet/projectile trail probe (docs/spec/particles.md "Beams and bullet trails"). CSQC only.
 * Top row: weapon_nailgun.trail (a beam) on a projectile moving 1000 u/s, drawn every frame.
 * Lower row: one weapon_shotgun.tracer hitscan line on world. Brighten the shot to compare. */
#pragma target fte_5768
#pragma forcecrc 54730
#define CSQC
#include "fteextensions.qc"
float fr, t0, nail, tracer;
entity e1;
vector cur;
void CSQC_Init(float apilevel, string enginename, float engineversion) { e1 = spawn(); }
void CSQC_UpdateView(float w, float h, float focus)
{

	clearscene();
	setviewprop(VF_ORIGIN, '3000 3000 3000');
	setviewprop(VF_ANGLES, '0 0 0');
	setviewprop(VF_FOV, '90 73.74');
	setviewprop(VF_DRAWWORLD, 1);
	nail = particleeffectnum("weapon_nailgun.trail");
	tracer = particleeffectnum("weapon_shotgun.tracer");
	fr++;
	if (fr == 30) { t0 = time; cur = '3300 3280 3060'; }
	if (fr > 30 && cur_y > 2720) {
		vector n = '3300 3280 3060' - '0 1000 0' * (time - t0);
		if (n_y < 2720) n_y = 2720;
		trailparticles(nail, e1, cur, n);
		cur = n;
	}
	if (fr == 60)
		trailparticles(tracer, world, '3300 3280 2960', '3300 2720 2960');
	if (fr == 72) localcmd("screenshot beamprobe.png\n");
	if (fr == 85) localcmd("quit\n");
	addentities(MASK_ENGINE);
	renderscene();
}
